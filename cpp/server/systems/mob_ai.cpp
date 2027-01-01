#include "server/systems/mob_ai.h"
#include "server/workers.h"
#include "server/systems/flower_mobs.h"

#include "server/loot_eligibility.h"
#include "server/systems/combat.h"
#include "server/systems/movement.h"
#include "shared/game/config.h"
#include "shared/game/body_contact.h"
#include "shared/game/constants.h"
#include "shared/game/rarity.h"
#include "shared/game/map_elements.h"
#include "server/systems/spawning.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace flix {
namespace {

/// Below this a vector carries no usable direction and normalising it would
/// produce a heading out of pure rounding noise.
constexpr double kDirectionEpsilonSq = 1e-9;

/// A pet's owner counts as standing still below this, in units per second.
constexpr double kSandstormOwnerMovingSpeed = 1.0;

/// A pet orders its prey by tier first, distance second. One tier is worth
/// more than every unit of range a pet can have, so the sum stays an exact
/// ordering and one ascending sort key carries both rules.
constexpr double kPetTargetTierStride = 1e6;

/// How often the provocation watermarks are swept for mobs that have since
/// died. Nothing tells this system a mob was reaped, and a per-tick scan of
/// the whole table would cost far more than the handful of stale doubles it
/// reclaims -- ten seconds of them is a few dozen entries.
constexpr std::uint64_t kLedgerSweepTicks = 300;

double holeTargetLimit(const World& world, Entity shooter) {
    const auto* type = world.tryGet<MobType>(shooter);
    if (type && type->configIndex < content().mobCount()) {
        const auto& mob = content().mob(type->configIndex);
        if (mob.gravityForce != 0.0 &&
            (mob.id == "void_black_hole" || mob.id == "void_white_hole")) {
            return mob.projectile.distance;
        }
    }
    return std::numeric_limits<double>::infinity();
}

bool isBabyAnt(const MobConfig& config) {
    return config.id == "baby_ant" || config.id == "baby_fire_ant";
}

/// Whether a flower is wearing something that makes it MORE conspicuous -- a
/// bulb's glow -- rather than less (poo) or neither. Only such a flower is
/// noticed by a neutral mob; see steerAggressive.
bool aggroRaised(const PlayerModifiers& mods) {
    return mods.aggroRadiusBonus > 0.0 || mods.aggroRangeScale > 1.0;
}

// A working bulb reveals the flower to mob AI without changing underground
// collision or damage eligibility.
bool canSenseFlower(const World& world, Entity mob, Entity flower) {
    if (canNoticeBurrowed(world, mob, flower)) return true;
    const auto* mods = world.tryGet<PlayerModifiers>(flower);
    return mods && mods->litAggroBulb;
}

/// Where a worn cursor sends a pet of `petRarity`: true when the owner wears
/// one of a HIGHER tier, with `pointer` the owner's pointer in the world.
///
/// Held to the screen the owner claims (PlayerLocation, which the server has
/// already clamped), not to the pet's own view box: a zoomed-out player can
/// point past that box, and the pointer is wherever they can see. The claim is
/// also what keeps a client from naming a point across the map.
bool petPointer(World& world, Entity owner, Rarity petRarity, Vec2 ownerPosition,
                Vec2 petPosition, Vec2& pointer) {
    const auto* mods = world.tryGet<PlayerModifiers>(owner);
    const auto* input = world.tryGet<PlayerInput>(owner);
    if (!mods || !mods->controlsPets || !input) return false;
    const bool coordinate = petalTier(petRarity) <= mods->coordinateControlTier;
    Entity source = owner;
    Vec2 sourcePosition = ownerPosition;
    if (coordinate && input->coordinateInputSource != NULL_ENTITY) {
        const Entity active = input->coordinateInputSource;
        const auto* activeInput = world.tryGet<PlayerInput>(active);
        const auto* activeAt = world.tryGet<Transform>(active);
        const auto* ownerAt = world.tryGet<Transform>(owner);
        if (activeInput && activeAt && ownerAt && activeAt->realm == ownerAt->realm &&
            !world.has<Dead>(active)) {
            input = activeInput;
            source = active;
            sourcePosition = activeAt->position;
        }
    }
    const auto& frame = input->current;
    const bool directional = coordinate && (frame.flags & net::InputPetMoveDirection) &&
                             frame.moveStrength > 0.0;
    const auto cursor = mods->petControlRarity;
    const bool commanded = petalGameplayRarity(cursor) == Rarity::Ascendant
        ? petalRank(petRarity) <= petalRank(cursor)
        : petalTier(petRarity) < petalTier(cursor);
    if (!directional && ((!coordinate && !commanded) ||
                         (frame.flags & net::InputNoPetPointer))) return false;

    const auto* location = world.tryGet<PlayerLocation>(source);
    const Vec2 half = (location ? location->viewport : Vec2{kViewportWidth, kViewportHeight}) * 0.5;
    const Vec2 centre = directional ? ownerPosition : sourcePosition;
    const Vec2 offset = directional
        ? petPosition - centre + Vec2::fromAngle(frame.moveAngle,
              kPetPointerSlowDistance * std::min(1.0, frame.moveStrength))
        : Vec2::fromAngle(frame.aimAngle, frame.aimDistance);
    pointer = centre + Vec2{clamp(offset.x, -half.x, half.x), clamp(offset.y, -half.y, half.y)};
    return true;
}

/// Whether a mob is close enough to a player to be worth simulating fully.
///
/// An EMPTY list is the permissive case, as it is in the reference: with
/// nobody connected there is nothing to save the work for, and a caller that
/// forgot to pass its players gets unmodified behaviour rather than a world
/// silently running at a fifth speed.

/// What a web, a honey pool or a pincer leaves of a mob's speed this tick.
///
/// A slow changes what the mob ASKS for, not how physics answers it, so it is
/// folded into the desired speed here rather than into the movement
/// integrator -- applied in both places it would land twice on one tick.
double slowFactorOf(World& world, Entity self, double nowMillis) {
    const Afflictions* afflictions = world.tryGet<Afflictions>(self);
    const auto* ai = world.tryGet<MobAi>(self);
    constexpr double kGarbageContactSpeed = 0.75;
    const double contact = ai && nowMillis < ai->garbageContactUntilMillis ? kGarbageContactSpeed : 1.0;
    if (!afflictions) return contact;
    const double slow = afflictions->slowed(nowMillis) ? afflictions->slowFactor : 1.0;
    return std::min({contact, clamp(slow, 0.0, 1.0), afflictions->frostSpeed(nowMillis),
                     afflictions->freezeSpeed(nowMillis)});
}

/// Whether a mob's last decision left it drifting rather than doing something.
///
/// The reference keeps this as a tag its AI maintains and its passive
/// integrator reads, which is exactly what lets that integrator run with no
/// distance gate. Here it is derived from the same facts the tag is written
/// from: what the mob is, whether it is holding a target, and whether it walks
/// to a point instead of hopping.
bool idleDrifting(World& world, Entity self, const MobAi& ai) {
    if (ai.kind == AiKind::Stationary || ai.kind == AiKind::Sandstorm) return false;
    // Chasing something.
    if (ai.target != NULL_ENTITY) return false;
    // Marching home to its nest: it has somewhere to be, and the reference
    // clears the idle tag for exactly this case, so a tethered mob dragged out
    // of range walks back a stride at a time rather than hopping at full rate.
    const HoleTether* tether = world.tryGet<HoleTether>(self);
    if (tether != nullptr && tether->returning) return false;
    // A chain head crawls or strolls to a point; the reference does not tag it
    // idle either, so it stops when its stride does.
    return !world.has<BodySegment>(self);
}

/// Whether a stinger shooter has its tail on the bearing closely enough to let
/// the volley go. Measured off the nose's OFFSET from the bearing, so it does
/// not care which side of the wrap the mob's absolute angle landed on.
bool stingerAimed(double bearing, double current) {
    return kPi - std::fabs(angleDelta(bearing, current)) <= kStingerAimTolerance;
}

/// Where a stinger shooter points at the end of THIS tick -- one step of a
/// swing, already rate-limited, so the caller adopts it outright.
///
/// Worked as an OFFSET from the bearing rather than as an absolute heading,
/// and only the offset's magnitude ever changes. That is what makes the second
/// leg retrace the first instead of carrying on round: steering an ordinary
/// shortest-path turn from exactly tail-on back to nose-on is a coin flip --
/// the two directions are the same half turn to the radian -- and the coin
/// lands the same way it landed on the way out, which spins the mob through a
/// full revolution per shot. Keeping the SIDE and unwinding the magnitude
/// takes it back the way it came.
///
/// `side` is the mob's own, carried between ticks, and that is load-bearing:
/// at the top of the swing the offset is within a hair of +/-pi, and which of
/// the two an angleDelta reports depends on whichever way the bearing has just
/// drifted. Re-derived each tick, a flower strafing the opposite way to the
/// swing flips it at exactly the moment it matters and the mob unwinds the far
/// way round -- the whole bug this function exists to prevent, only now
/// invisible against a flower that happens to stand still.
double stingerFacing(double bearing, double current, bool winding, double step,
                     std::int8_t& side) {
    const double offset = angleDelta(bearing, current);
    // Magnitude off the live offset, so the swing still tracks a flower that
    // moves: the sign may have wrapped, but |offset| is continuous across the
    // tail and the step below stays a step.
    const double magnitude = std::fabs(offset);
    // Chosen while the mob is still near nose-on, where the two sides really
    // are a choice, and held for the rest of the swing. Inside the deadzone it
    // is the same side every time rather than the sign of a resting mob's
    // fraction of a degree of lag; outside it the mob is already wound and
    // keeps its wind. See kStingerSideDeadzone.
    if (side == 0) side = (offset < 0.0 && magnitude > kStingerSideDeadzone) ? -1 : 1;
    const double want = winding ? std::min(kPi, magnitude + step)
                                : std::max(0.0, magnitude - step);
    // Home. The next swing picks its side afresh rather than inheriting this
    // one, so a mob is never committed to a direction it chose a volley ago.
    if (!(want > 0.0)) { side = 0; return wrapAngle(bearing); }
    return wrapAngle(bearing + side * want);
}

/// One projectile, resolved where the mob decided to shoot and assembled at
/// flush time. Creating the entity from inside the mob walk would relocate the
/// very columns that walk is holding.
struct VolleyShot {
    Vec2 from;
    double angle = 0;
    double speed = 0;
    double radius = 0;
    double distance = 0;
    double damage = 0;
    /// The pool that makes the shot penetrate rather than being eaten by the
    /// first thing it touches.
    double health = kProjectileDefaultHealth;
    /// The shooter's own velocity at the moment of firing, added to the launch
    /// vector. A mob strafing across a flower leads its own volley.
    Vec2 inherited;
    /// The shooter's realm; the shot is born into the same space.
    Realm realm = Realm::Overworld;
    Entity owner = NULL_ENTITY;
    Entity creditTo = NULL_ENTITY;
    Faction faction;
    double seekRange = 0;
    double seekCone = 0;
    /// A weaving shot; zero amplitude is the straight one every other mob fires.
    double waveAmplitude = 0;
    double waveFrequency = 0;
    std::uint16_t petalIndex = kNoPetal;
    Rarity rarity = Rarity::Common;
    std::uint32_t netId = 0;
    bool identified = false;
    /// Whether touching the shot glitches a flower; see Projectile.
    bool glitchInfecting = false;
    /// How long the shot lasts, when that is not its range restated as a
    /// flight time: a dropped shot never moves, so only this can end it.
    double lifetimeSeconds = 0;
};

// A permanent summon fights at Apex, but its descendants keep its visual tier.
Rarity derivativeVisualRarity(const World& world, Entity owner, Rarity gameplayRarity) {
    if (gameplayRarity == Rarity::Apex) {
        const auto* art = world.tryGet<Replicated>(owner);
        if (art && art->rarity == Rarity::PermanentHyper) return art->rarity;
    }
    return gameplayRarity;
}

/// The same archetype a petal's shot is built with -- a mob's projectile is
/// the same object fired by the other side, and combat resolves both through
/// one path.
void spawnShot(World& world, const VolleyShot& shot) {
    const Entity e = world.create();
    world.add<ProjectileTag>(e);
    world.add<Transform>(e, Transform{shot.from, shot.angle, shot.realm});
    world.add<Motion>(e, Motion{Vec2::fromAngle(shot.angle, shot.speed) + shot.inherited});
    // Mass is area on the same scale a mob's body uses, so a bigger shooter's
    // bigger shot shoves proportionally harder instead of only looking heavier.
    world.add<Body>(e, Body{shot.radius, projectileMass(shot.radius)});
    world.add<Faction>(e, shot.faction);
    world.add<Health>(e, Health{shot.health, shot.health});
    // Added at spawn, never mid-flight: arming this during the hit loop would
    // relocate the shot out from under it.
    world.add<HitCooldowns>(e, HitCooldowns{});

    Projectile projectile;
    projectile.owner = shot.owner;
    projectile.creditTo = shot.creditTo;
    projectile.damage = shot.damage;
    if (shot.rarity == Rarity::Ascendant) {
        const auto* mob = world.tryGet<Replicated>(shot.owner);
        if (mob && mob->rarity == Rarity::Zenith && !world.has<Pet>(shot.owner))
            projectile.damage *= kUniqueMobDamageScale;
    }
    projectile.remainingDistance = shot.distance;
    projectile.petalConfigIndex = shot.petalIndex;
    projectile.rarity = shot.rarity;
    projectile.seekRange = shot.seekRange;
    projectile.seekCone = shot.seekCone;
    projectile.waveAmplitude = shot.waveAmplitude;
    projectile.waveFrequency = shot.waveFrequency;
    projectile.glitchInfecting = shot.glitchInfecting;
    // A shot that has not moved yet has flown a segment of zero length.
    projectile.lastPosition = shot.from;
    world.add<Projectile>(e, projectile);

    // Distance is the authority on range; the lifetime is the same limit
    // expressed in time, so a shot that never hits anything still dies on
    // schedule even if nothing decrements the distance. A dropped shot has no
    // flight to restate and states its lifetime outright.
    world.add<Lifetime>(e, Lifetime{shot.lifetimeSeconds > 0.0 ? shot.lifetimeSeconds
                                                               : shot.distance / shot.speed});

    Replicated replicated;
    replicated.kind = net::EntityKind::Projectile;
    replicated.typeIndex = shot.petalIndex;
    replicated.rarity = derivativeVisualRarity(world, shot.owner, shot.rarity);
    world.add<Replicated>(e, replicated);
    if (shot.identified) world.add<NetId>(e, NetId{shot.netId});
}

/// One web, resolved where the mob decided to lay it and built at flush time,
/// for the reason a volley is.
struct WebDrop {
    Vec2 at;
    /// Only what the web is DRAWN turned by: gardn rolls one per web so a trail
    /// of them does not read as one stamp repeated.
    double angle = 0;
    Realm realm = Realm::Overworld;
    Entity owner = NULL_ENTITY;
    /// A copy of the layer's side, so the web keeps it after the spider is
    /// gone -- an orphaned field with no side hurts everything (see teamOf).
    Faction faction;
    double radius = 0;
    double slowFactor = 1.0;
    double lifetimeSeconds = 0;
    Rarity rarity = Rarity::Common;
    std::uint32_t netId = 0;
    bool identified = false;
};

/// The same archetype a Web petal's field is built with (emitGroundEffect),
/// plus the Faction above and the flag that lets it catch a flower.
void spawnWeb(World& world, const WebDrop& web) {
    const Entity e = world.create();
    world.add<GroundEffectTag>(e);
    world.add<Transform>(e, Transform{web.at, web.angle, web.realm});
    GroundEffect effect;
    effect.kind = GroundEffectKind::Web;
    effect.owner = web.owner;
    effect.radius = web.radius;
    effect.slowFactor = web.slowFactor;
    effect.rarity = web.rarity;
    effect.slowsFlowers = true;
    world.add<GroundEffect>(e, effect);
    world.add<Faction>(e, web.faction);
    world.add<Lifetime>(e, Lifetime{web.lifetimeSeconds});

    Replicated replicated;
    replicated.kind = net::EntityKind::Effect;
    replicated.typeIndex = static_cast<std::uint16_t>(GroundEffectKind::Web);
    replicated.rarity = derivativeVisualRarity(world, web.owner, web.rarity);
    world.add<Replicated>(e, replicated);
    if (web.identified) world.add<NetId>(e, NetId{web.netId});
}

} // namespace

// ---------------------------------------------------------------------------
// Facing
// ---------------------------------------------------------------------------

double steerFacing(double current, Vec2 travel, bool hideRotation, bool reversed, double maxTurn) {
    // Drawn upright whatever it is doing: a hole and a sandstorm have no front.
    if (hideRotation) return 0.0;
    // No heading to adopt -- hold the last one. Falling back to zero here is
    // what would make a mob snap east every time it stopped.
    if (!(travel.lengthSq() > kDirectionEpsilonSq)) return wrapAngle(current);

    double want = travel.angle();
    if (reversed) want = wrapAngle(want + kPi);
    // Written as a failed > so a NaN step turns nothing rather than poisoning
    // the angle for the rest of the entity's life.
    if (!(maxTurn > 0.0)) return wrapAngle(current);

    const double delta = angleDelta(current, want);
    return wrapAngle(current + clamp(delta, -maxTurn, maxTurn));
}

// ---------------------------------------------------------------------------
// Standoff
// ---------------------------------------------------------------------------

double shooterStandoff(double shotReach, double ownRadius, double targetRadius) {
    // What the reference holds, measured from the two skins so the number
    // means the same thing at every tier.
    const double wanted = kShooterStandoffGap + ownRadius + targetRadius;
    // What the weapon can actually cross. Without this a mob whose authored
    // `distance` is short would back out of its own range and plink missiles
    // into the dirt for the rest of the engagement.
    const double usable = (shotReach + targetRadius) * kShooterStandoffReachFraction;
    return std::min(wanted, std::max(0.0, usable));
}

bool shotCanReach(double gap, double shotReach, double targetRadius) {
    return gap <= shotReach + targetRadius;
}

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------

MobAiSystem::MobAiSystem(World& world, std::uint64_t seed)
    : mobs_(world), pets_(world), segments_(world), nests_(world), rings_(world),
      seeds_(world), playerModifiers_(world), rng_(seed) {
    // A pet is not a wild mob with a different target list: it follows an
    // owner, pops back to them and is retired off their screen, so it runs its
    // own pass below. Dead mobs still exist until the reaper runs, and a corpse
    // must not keep steering.
    mobs_.without<Dead, Pet>();
    pets_.without<Dead>();
    segments_.without<Dead>();
    playerModifiers_.without<Dead>();
    // nests_ deliberately keeps Dead spawners: a dying nest is exactly when its
    // brood has to be released.
    rings_.without<Dead>();
    // seeds_ deliberately keeps Dead ones OUT but nothing else: an orphan has
    // to be found whatever state its mob left it in.
    seeds_.without<Dead>();
}

// ---------------------------------------------------------------------------
// Content
// ---------------------------------------------------------------------------

MobAiSystem::Drive MobAiSystem::driveFor(std::uint16_t configIndex, Rarity rarity) {
    const ContentRegistry& registry = content();

    // Content is immutable once loaded, so the per-tier numbers can be cached
    // for the life of the process; a hot reload changes the hash and throws the
    // whole table away rather than leaving one stale row behind.
    if (registry.contentHash() != drivesHash_) {
        drives_.clear();
        drivesHash_ = registry.contentHash();
    }

    // An index from outside the tables gets an inert Drive and is never given a
    // row: sizing the cache from an arbitrary u16 would reserve half a million
    // entries for one corrupt mob.
    if (configIndex >= registry.mobCount()) return Drive{};

    const std::size_t tier = static_cast<std::size_t>(ladderIndex(clampRarity(rarityIndex(rarity))));
    const std::size_t key = static_cast<std::size_t>(configIndex) * kLadderRarityCount + tier;
    if (key >= drives_.size()) drives_.resize(registry.mobCount() * kLadderRarityCount);

    Drive& drive = drives_[key];
    if (!drive.valid) {
        const MobConfig& config = registry.mob(configIndex);
        const MobStats stats = registry.mobStats(configIndex, rarity);
        drive.healthScaledSpeed = config.id == "roach";
        drive.speed = stats.speed;
        drive.chaseSpeed = stats.chaseSpeed > 0.0 ? stats.chaseSpeed : stats.speed;
        drive.wildPace = config.wildSpeedScale;
        drive.attackCooldownMillis = stats.attackCooldownMillis;
        drive.ai = stats.ai;
        drive.hideRotation = config.hideRotation;
        drive.reversed = config.reversed;
        // mobs.json's `bee_ai`. gardn runs hornets and wasps on
        // tick_bee_passive as well as the bee: the stingers are bees that
        // shoot, and off a target they cruise and weave rather than hopping
        // like something that walks -- but they close on a flower straight.
        drive.beeFlight = config.beeFlight;
        drive.cruise = beeCruiseDrive(stats.speed, stats.cruiseSpeed);
        drive.beeChaseWeave = config.beeChaseWeave;
        drive.crabStrafe = config.crabStrafe;
        // Read only by a chain head (steerIdle), so the flag goes on the body
        // too: a piece cut off the chain is a head of its own, and crawls as
        // gardn's does.
        drive.centipedeCrawl = config.centipedeCrawl;
        drive.diggerAi = config.diggerAi;
        drive.blinkMillis = config.blinkMillis;
        drive.hornetStrafe = config.hornetStrafe;
        drive.jumps = config.jump.present;
        drive.jumpDistance = config.jump.distance;
        drive.jumpPauseMillis = config.jump.pauseMillis;
        drive.gardnMotion = stats.gardnMotion;
        drive.shoots = config.projectile.present &&
                       config.projectile.ammoPetalIndex != kInvalidIndex;
        // Stated in COMMON-TIER units: `distance` IS the reach a common shooter
        // gets, and a higher tier reaches further in proportion to its body.
        // See kProjectileReachReferenceScale. Deliberately the tier scale and
        // not the mob's own authored size (which the shot's CALIBRE uses): two
        // same-tier mobs of different sizes shoot equally far, they just fire
        // different-calibre shots.
        drive.shotReach = drive.shoots ? config.projectile.distance *
                                             kMobSizeScale[tier] /
                                             kProjectileReachReferenceScale
                                       : 0.0;
        // Only meaningful for something that actually shoots, and only for
        // something with a heading to turn: the flag decides which way a VOLLEY
        // leaves, a mob with no volley would spend its life flying backwards
        // for nothing, and a mob drawn upright has no tail to bring round --
        // the aim gate would simply never open and it would never fire.
        drive.stingerShooter =
            drive.shoots && config.stingerShooter && !config.hideRotation;
        drive.laysWeb = config.web.present &&
                        rarityIndex(rarity) >= rarityIndex(config.web.minRarity);
        drive.dropsProjectile = config.dropProjectile.present;
        drive.recovers = config.recover.present;
        drive.recoverBelow = config.recover.belowFraction;
        drive.recoverMillis = config.recover.durationMillis;
        drive.valid = true;
    }
    return drive;
}

MobAiSystem::Drive MobAiSystem::wildDriveFor(std::uint16_t configIndex, Rarity rarity) {
    Drive drive = driveFor(configIndex, rarity);
    if (drive.wildPace != 1.0) {
        drive.speed *= drive.wildPace;
        drive.chaseSpeed *= drive.wildPace;
        // The spawner gave it a stationary brain; the idle machines read the
        // drive instead, and must agree that there is nothing to drift with.
        if (drive.wildPace == 0.0) drive.ai = AiKind::Stationary;
    }
    return drive;
}

void MobAiSystem::equipBehaviour(World& world, Entity self, const Drive& drive, double nowMillis) {
    // What the mob is ACTUALLY running, which is what decides the components it
    // needs: a summon or a test may hand a mob a behaviour its config never
    // asked for. Read out by value up front because the adds below relocate the
    // row it comes from.
    const MobAi* brain = world.tryGet<MobAi>(self);
    const AiKind kind = brain != nullptr ? brain->kind : drive.ai;

    // Only a mob that can move idles: a hole has nothing to drift with, and
    // giving it the columns costs an archetype per nest for no behaviour.
    if (drive.speed > 0.0 && drive.ai != AiKind::Stationary) {
        if (!world.has<PassiveMotion>(self)) {
            world.add<PassiveMotion>(self, PassiveMotion{PassiveState::Idle, nowMillis, Vec2{0, 0}});
        }
        if (drive.beeFlight && !world.has<Wobble>(self)) {
            // The phase is per-bee so a field of them weaves out of step with
            // itself rather than moving as one body.
            world.add<Wobble>(self, Wobble{rng_.angle()});
        }
        // The two movers that walk to a POINT rather than hopping on a
        // heading: a chain head, whose turns have to stay long enough for the
        // body to trace, and a storm, which blows toward one.
        if ((world.has<BodySegment>(self) || kind == AiKind::Sandstorm) &&
            !world.has<WanderTarget>(self)) {
            world.add<WanderTarget>(self);
        }
    }
    // Due at once: gardn lays on `lifetime % TPS == 0`, which a mob first
    // passes on the tick it is born.
    if (drive.laysWeb && !world.has<WebClock>(self)) {
        world.add<WebClock>(self, WebClock{nowMillis});
    }
    // Due at once too, as a web is.
    if (drive.dropsProjectile && !world.has<DropClock>(self)) {
        world.add<DropClock>(self, DropClock{nowMillis});
    }
}

void MobAiSystem::layWeb(World& world, Entity self, double nowMillis,
                         CommandBuffer& commands) {
    WebClock* clock = world.tryGet<WebClock>(self);
    if (clock == nullptr || nowMillis < clock->nextMillis) return;
    const MobAi* ai = world.tryGet<MobAi>(self);
    if (!ai || !world.has<PlayerTag>(ai->target) || !isStanding(world, ai->target)) return;
    const Transform* target = world.tryGet<Transform>(ai->target);
    const Transform* origin = world.tryGet<Transform>(self);
    if (!target || !origin || target->realm != origin->realm) return;
    const MobType* type = world.tryGet<MobType>(self);
    const Transform* transform = world.tryGet<Transform>(self);
    const Body* body = world.tryGet<Body>(self);
    const Faction* faction = world.tryGet<Faction>(self);
    if (type == nullptr || transform == nullptr || body == nullptr || faction == nullptr) return;
    const WebSpec& spec = content().mob(type->configIndex).web;
    if (!spec.present) return;

    // Stepped from the deadline rather than from now, so a mob whose turns
    // arrive on the far stride still lays one a second on average; resynced
    // when it falls a whole interval behind rather than laying a burst.
    clock->nextMillis += spec.intervalMillis;
    if (clock->nextMillis <= nowMillis) clock->nextMillis = nowMillis + spec.intervalMillis;

    WebDrop web;
    web.at = transform->position;
    web.angle = rng_.angle();
    web.realm = transform->realm;
    web.owner = self;
    web.faction = *faction;
    // Off the body that is actually there, so a big roll or a big tier lays a
    // web in proportion to the animal that laid it.
    web.radius = body->radius * spec.radiusScale;
    web.slowFactor = spec.slowFactor;
    web.lifetimeSeconds = spec.lifetimeMillis / 1000.0;
    web.rarity = type->rarity;
    web.identified = static_cast<bool>(allocateNetId);
    web.netId = web.identified ? allocateNetId() : 0;
    commands.defer([web](World& deferred) { spawnWeb(deferred, web); });
}

void MobAiSystem::dropProjectile(World& world, Entity self, double nowMillis,
                                 CommandBuffer& commands) {
    DropClock* clock = world.tryGet<DropClock>(self);
    if (clock == nullptr || nowMillis < clock->nextMillis) return;
    const MobType* type = world.tryGet<MobType>(self);
    const Transform* transform = world.tryGet<Transform>(self);
    const Body* body = world.tryGet<Body>(self);
    if (type == nullptr || transform == nullptr || body == nullptr) return;
    const ContentRegistry& registry = content();
    const MobConfig& config = registry.mob(type->configIndex);
    const DropProjectileSpec& spec = config.dropProjectile;
    if (!spec.present) return;

    // Stepped from the deadline, as a web's clock is.
    clock->nextMillis += spec.intervalMillis;
    if (clock->nextMillis <= nowMillis) clock->nextMillis = nowMillis + spec.intervalMillis;

    // Graded at the DROPPER's tier, as a volley's ammunition is.
    const PetalStats ammo = registry.petalStats(spec.petalIndex, type->rarity);
    // The petal as it looks on a flower's ring, grown with the body that
    // dropped it -- not fireVolley's calibre ladder, which is a THROWN shot's
    // size and would make the pollen a third of the petal it is.
    const double ownerScale = std::max(0.05, body->radius / kMobBaseRadius);

    // Out of the tail: behind where the mob is going, or behind where it
    // faces when it is not going anywhere.
    const Motion* motion = world.tryGet<Motion>(self);
    const double heading = motion != nullptr && motion->velocity.lengthSq() > kDirectionEpsilonSq
                               ? motion->velocity.angle()
                               : transform->angle;

    VolleyShot shot;
    shot.from = transform->position - Vec2::fromAngle(heading, body->radius);
    shot.angle = wrapAngle(heading);
    shot.realm = transform->realm;
    shot.radius = std::max(1.0, ammo.radius * ownerScale);
    // Born still and never pushed (combat does not shove a shot), so the
    // range is never spent and only the lifetime below ends it.
    shot.speed = 0.0;
    shot.distance = kWorldSize;
    shot.lifetimeSeconds = spec.lifetimeMillis / 1000.0;
    shot.damage = ammo.damage;
    if (const auto* summoned = world.tryGet<Pet>(self)) shot.damage *= summoned->damageTalentScale;
    shot.health = ammo.breakable && ammo.health > 0.0 ? ammo.health : kProjectileDefaultHealth;
    shot.owner = self;
    // A pet's drop answers to its player, exactly as its volley does.
    const Pet* pet = world.tryGet<Pet>(self);
    shot.creditTo = pet != nullptr ? pet->owner : self;
    const Faction* own = world.tryGet<Faction>(self);
    shot.faction = own != nullptr ? *own : Faction{Team::Hostiles, false};
    shot.petalIndex = spec.petalIndex;
    shot.rarity = type->rarity;
    shot.glitchInfecting = config.glitchInfecting;
    shot.identified = static_cast<bool>(allocateNetId);
    shot.netId = shot.identified ? allocateNetId() : 0;
    commands.defer([shot](World& deferred) { spawnShot(deferred, shot); });
}

void MobAiSystem::recover(World& world, Entity self, const Drive& drive, double nowMillis,
                          double dt) {
    MobAi* ai = world.tryGet<MobAi>(self);
    Health* health = world.tryGet<Health>(self);
    if (ai == nullptr || health == nullptr || !health->alive() || !(health->max > 0.0)) return;
    if (!(ai->recoverPerSecond > 0.0)) {
        if (health->current >= health->max * drive.recoverBelow) return;
        // Fixed here and not re-derived each tick: a rate that chased the
        // deficit would mend every hit taken on the way as well, and finish on
        // time however hard the mob was being hit.
        ai->recoverPerSecond = (health->max - health->current) / (drive.recoverMillis / 1000.0);
    }
    // A dandelion's lockout holds the heal without ending it: the mob keeps
    // running, and picks up where it left off once the lockout lapses.
    if (!CombatSystem::healingBlocked(world, self, nowMillis)) {
        CombatSystem::landHeal(world, self, *health, ai->recoverPerSecond * dt);
    }
    if (health->current >= health->max) ai->recoverPerSecond = 0.0;
}

// ---------------------------------------------------------------------------
// Targeting
// ---------------------------------------------------------------------------

bool MobAiSystem::deepBulbApplies(const World& world, Entity self, Realm realm, Vec2 at) const {
    if (!worldMaps || !realmAggro_[realmIndex(realm)].litBulb) return false;
    const MapData* map = worldMaps->forRealm(realm);
    if (!map || !map->prestige() ||
        (map->templateId() != "sewers" && map->templateId() != "computer")) return false;
    const auto* ambient = world.tryGet<AmbientMob>(self);
    const auto* type = world.tryGet<MobType>(self);
    const auto* ai = world.tryGet<MobAi>(self);
    if (!ambient || ambient->zone == kInvalidIndex || !type || !ai ||
        isBossRarity(type->rarity) || ai->kind != AiKind::Hostile) return false;
    for (const auto& band : map->elements()) {
        if (band.isSpawnBand() && band.contains(at))
            return !band.singular && band.forceRarity < 0 && band.difficulty >= 70.0;
    }
    return false;
}

Entity MobAiSystem::acquireTarget(const World& world, const Terrain& terrain, const SpatialGrid& grid,
                                  Entity self, Vec2 from, Realm realm, double range,
                                  bool raisedOnly, TargetScratch& scratch,
                                  double trainingClearance) const {
    // Never acquire what holdTarget() drops on the very next tick. A range
    // that grows with body size passes the retention radius at the top of the
    // ladder -- a unique queen ant's is over 14,000 units against 9,600 -- and
    // past it the mob would lock on, let go and scan again every tick.
    const bool ghost = world.has<GhostTag>(self);
    const auto& limits = realmAggro_[realmIndex(realm)];
    const double deepBonus = deepBulbApplies(world, self, realm, from)
        ? std::min(150.0, 0.15 * range) : 0.0;
    const double targetLimit = std::min(kMobTargetRetainRadius, holeTargetLimit(world, self));
    const double reach = std::min(range * limits.scale + limits.bonus + deepBonus, targetLimit);
    grid.query(realm, from, reach, scratch.entities, scratch.query);
    auto& candidates = scratch.candidates;
    candidates.clear();
    for (const Entity candidate : scratch.entities) {
        if (candidate == self) continue;
        if (!world.has<PlayerTag>(candidate) || isTrainingProtected(world, candidate)) continue;
        if (ghost) {
            const auto* visuals = world.tryGet<PlayerVisuals>(candidate);
            if (!visuals || !visuals->canSeeGhost(world.tryGet<MobType>(self)->rarity)) continue;
        }
        if (!canSenseFlower(world,self,candidate) ||
            CombatSystem::gamblerIgnores(world, self, candidate)) continue;
        if (!isStanding(world, candidate)) continue;
        const Transform* transform = world.tryGet<Transform>(candidate);
        if (transform == nullptr) continue;

        // Each flower is noticed inside its own circle: poo shrinks the range
        // and a bulb grows it, and a raised aggro radius then adds on top. How far inside that
        // circle the flower stands is one number for both "is anyone in range"
        // and "who is the most conspicuous". All of it is measured from the
        // mob's centre, the point it meets the world with (kMobWallRadius),
        // so poo shrinks the whole circle -- the body under it included.
        const PlayerModifiers* mods = world.tryGet<PlayerModifiers>(candidate);
        if (mods && mods->disguise) {
            const auto* mob=world.tryGet<MobType>(self);
            if (mob && mob->configIndex+1==mods->disguise && mob->rarity<=Rarity::Ultra &&
                rarityIndex(mob->rarity)+1<mods->disguiseTier) {
                const auto* bounty=world.tryGet<Bounty>(self);
                if (!bounty || std::none_of(bounty->contributors.begin(),bounty->contributors.end(),
                    [&](const auto& row){return row.player==candidate && row.damage>0;})) continue;
            }
        }
        if (raisedOnly && (mods == nullptr || !aggroRaised(*mods))) continue;
        const double bonus = mods != nullptr ? mods->aggroRadiusBonus : 0.0;
        const double scale = mods != nullptr ? mods->aggroRangeScale : 1.0;
        const double gap = distance(from, transform->position);
        if (gap > targetLimit) continue;
        const double score = gap - (range * scale + bonus + (mods && mods->litAggroBulb ? deepBonus : 0.0));
        if (score > 0.0) continue;
        candidates.push_back(Candidate{candidate, transform->position, score});
    }

    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate& a, const Candidate& b) { return a.score < b.score; });

    // Nearest-first, stopping at the first one actually visible. Raycasting
    // every candidate is what turns a crowded spawn into a quadratic tick, so
    // the walk is capped -- past the cap the mob simply notices nobody this
    // decision and looks again on the next one.
    const std::size_t rays = std::min<std::size_t>(candidates.size(),
                                                   static_cast<std::size_t>(kTargetLosRayCap));
    for (std::size_t i = 0; i < rays; ++i) {
        const auto& target = candidates[i];
        if (trainingClearance > 0.0 &&
            trainingSegmentBlocked(trainingZones_, realm, from, target.position, trainingClearance)) continue;
        if (!terrain.segmentBlocked(from, target.position, realm)) return target.entity;
    }
    return NULL_ENTITY;
}

Entity MobAiSystem::acquirePetTarget(const World& world, const Terrain& terrain, Entity self, Vec2 from, Realm realm,
                                     double range, TargetScratch& scratch) const {
    const auto& pets = petsByRealm_[realmIndex(realm)];
    if (pets.empty()) return NULL_ENTITY;

    // Not counted as a target scan: the stat exists to report what the
    // broadphase cost, and this is a walk over a list a player's summons fit
    // in twice over.
    const double boundedRange = std::min(range, holeTargetLimit(world, self));
    const double reachSq = boundedRange * boundedRange;
    auto& candidates = scratch.candidates;
    candidates.clear();
    for (const Candidate& pet : pets) {
        if (pet.entity == self) continue;
        // Strictly inside, and with no aggro bonus applied: a bonus is
        // something a FLOWER carries to make itself conspicuous, and a summon
        // carries none of it.
        const double gapSq = distanceSq(from, pet.position);
        if (!(gapSq < reachSq) || CombatSystem::gamblerIgnores(world, self, pet.entity)) continue;
        candidates.push_back(Candidate{pet.entity, pet.position, gapSq});
    }

    // Squared distance sorts in the same order the distance does, so the scan
    // never takes a square root it does not have to.
    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate& a, const Candidate& b) { return a.score < b.score; });
    const std::size_t rays = std::min<std::size_t>(candidates.size(),
                                                   static_cast<std::size_t>(kTargetLosRayCap));
    for (std::size_t i = 0; i < rays; ++i) {
        if (!terrain.segmentBlocked(from, candidates[i].position, realm)) return candidates[i].entity;
    }
    return NULL_ENTITY;
}

Entity MobAiSystem::nearestAttacker(World& world, Entity self, Vec2 from, Realm realm,
                                    double radius) const {
    // Bounty is the ledger combat already keeps of who hurt this mob, so
    // working out who to turn on is a walk over a handful of entries rather
    // than another broadphase query -- which is what lets retaliation happen on
    // the tick the hit lands.
    const Bounty* bounty = world.tryGet<Bounty>(self);
    if (bounty == nullptr) return NULL_ENTITY;

    Entity best = NULL_ENTITY;
    double bestSq = radius * radius;
    for (const Bounty::Share& share : bounty->contributors) {
        if (share.damage <= 0.0) continue;
        // Connection-keyed: a respawned flower still counts as the hitter.
        const Entity body = liveContributorBody(world, share);
        if (body == NULL_ENTITY || !isStanding(world, body) || isTrainingProtected(world, body) ||
            CombatSystem::gamblerIgnores(world, self, body)) continue;
        const Transform* transform = world.tryGet<Transform>(body);
        if (transform == nullptr) continue;
        if (transform->realm != realm) continue;
        const double gapSq = distanceSq(from, transform->position);
        // Nearest rather than biggest contributor: the ledger accumulates over
        // the mob's entire life, so the heaviest hitter is often someone who
        // left minutes ago, while whoever is standing next to it is who a
        // player expects it to round on.
        if (gapSq <= bestSq) {
            bestSq = gapSq;
            best = body;
        }
    }
    return best;
}

bool MobAiSystem::holdTarget(const World& world, const Terrain& terrain, Entity self, Vec2 from, Realm realm,
                             MobAi& ai, double range, double nowMillis) const {
    const Entity target = ai.target;
    if (isTrainingProtected(world, target)) return false;
    if (!isStanding(world, target) || CombatSystem::gamblerIgnores(world, self, target)) return false;
    const Transform* transform = world.tryGet<Transform>(target);
    if (transform == nullptr) return false;
    // Another map is gone for good, as it is over there.
    if (transform->realm != realm) return false;
    const double gapSq = distanceSq(from, transform->position);
    const double limit = holeTargetLimit(world, self);
    if (gapSq > limit * limit) return false;
    const MapData* map = worldMaps ? worldMaps->forRealm(realm) : nullptr;
    const bool pyramid = map && map->biome() == "pyramid";
    if (pyramid && terrain.segmentBlocked(from, transform->position, realm)) return false;

    // In other biomes, gardn's neutral AI (tick_default_neutral) has no lose clause at all:
    // what hurt it is chased until it dies, walls or no walls. The five
    // viewports stand in for gardn's culling, which is what ends that chase
    // over there -- a mob nobody can see forgets its target.
    if (ai.kind == AiKind::Neutral) {
        return gapSq <= kMobTargetRetainRadius * kMobTargetRetainRadius;
    }

    // gardn's _focus_lose_clause: a hostile mob lets go past half as far again
    // as the circle it noticed the target in. The circle is the one
    // acquireTarget() measured -- the flower's own, bulb and poo included -- so
    // nothing it can acquire is let go of on the next tick.
    double noticed = range;
    if (!world.has<Pet>(target)) {
        if (const PlayerModifiers* mods = world.tryGet<PlayerModifiers>(target)) {
            noticed = range * mods->aggroRangeScale + mods->aggroRadiusBonus;
            if (mods->litAggroBulb && deepBulbApplies(world, self, realm, from))
                noticed += std::min(150.0, 0.15 * range);
        }
    }
    const double leash = std::min(noticed * kMobTargetLeashScale, kMobTargetRetainRadius);
    if (gapSq > leash * leash) return false;

    // ...and once a wall has hidden it for kMobSightGraceMillis straight, not
    // on the first ray that hits one: dropping at once made hugging a wall a
    // free escape from every mob in the game.
    if (pyramid || !terrain.segmentBlocked(from, transform->position, realm)) {
        ai.unseenTarget = NULL_ENTITY;
        return true;
    }
    if (ai.unseenTarget != target) {
        ai.unseenTarget = target;
        ai.unseenSinceMillis = nowMillis;
    }
    return nowMillis - ai.unseenSinceMillis < kMobSightGraceMillis;
}

void MobAiSystem::collectChain(World& world, Entity self, std::vector<Entity>& out) const {
    out.clear();
    out.push_back(self);
    if (!world.has<BodySegment>(self)) return;

    // Bounded by the number of links that exist rather than by reaching the
    // tail: repairChains() cuts cycles in the pass AFTER this one, so a chain
    // that closed on itself this tick must not be walked forever.
    Entity ahead = self;
    for (std::size_t links = followerOf_.size(); links > 0; --links) {
        const auto next = followerOf_.find(ahead);
        if (next == followerOf_.end()) return;
        out.push_back(next->second);
        ahead = next->second;
    }
}

Entity MobAiSystem::freshProvoker(World& world, Entity self, Vec2 from, Realm realm) {
    collectChain(world, self, chainScratch_);

    double total = 0.0;
    for (const Entity part : chainScratch_) {
        const Bounty* bounty = world.tryGet<Bounty>(part);
        if (bounty == nullptr) continue;
        for (const Bounty::Share& share : bounty->contributors) total += share.damage;
    }
    if (!(total > 0.0)) return NULL_ENTITY;

    // No watermark means this mob has never been looked at, and it is looked
    // at on the first tick of its life, so anything already on the ledger got
    // there since it was born and counts as fresh.
    const auto seen = ledgerSeen_.find(self);
    const double before = seen != ledgerSeen_.end() ? seen->second : 0.0;
    if (seen != ledgerSeen_.end()) seen->second = total;
    else ledgerSeen_.emplace(self, total);
    if (!(total > before)) return NULL_ENTITY;

    // Nearest contributor rather than whichever share grew: the ledger records
    // how much each player has taken off the animal, never who took it last,
    // and with one attacker -- which is nearly every fight -- they are the same
    // player anyway. The radius is a cost bound and not a rule: the reference
    // provokes from any distance at all, and a provocation from further out
    // than this is dropped by the retention test on the very same tick.
    Entity best = NULL_ENTITY;
    double bestSq = kMobTargetRetainRadius * kMobTargetRetainRadius;
    for (const Entity part : chainScratch_) {
        const Entity found = nearestAttacker(world, part, from, realm, kMobTargetRetainRadius);
        if (found == NULL_ENTITY) continue;
        const Transform* at = world.tryGet<Transform>(found);
        if (at == nullptr) continue;
        const double gapSq = distanceSq(from, at->position);
        if (gapSq <= bestSq) {
            bestSq = gapSq;
            best = found;
        }
    }
    return best;
}

void MobAiSystem::stampAttack(World& world, Entity self, MobAi& ai, double nowMillis,
                              const Drive& drive) {
    double cooldown = drive.attackCooldownMillis;
    if (!(cooldown > 0.0)) {
        const ContactDamage* contact = world.tryGet<ContactDamage>(self);
        cooldown = contact != nullptr ? contact->intervalMillis : kMobHitIntervalMillis;
    }
    if (nowMillis - ai.lastAttackMillis < cooldown) return;

    // Combat owns the per-victim ledger; the AI only reads it, so the two can
    // never disagree about whether this victim has already been hit.
    const HitCooldowns* hits = world.tryGet<HitCooldowns>(self);
    if (hits != nullptr && !hits->ready(ai.target, nowMillis)) return;

    ai.lastAttackMillis = nowMillis;
    ++stats_.attacks;
}

void MobAiSystem::fireVolley(World& world, Entity shooter, const MobType& type, MobAi& ai,
                             const Drive& drive, Vec2 from, double aimAngle,
                             Vec2 shooterVelocity, double nowMillis, CommandBuffer& commands) {
    const ContentRegistry& registry = content();
    const ProjectileSpec& spec = registry.mob(type.configIndex).projectile;
    if (!spec.present || spec.ammoPetalIndex == kInvalidIndex) return;

    // The mob's own cadence. Two thousand milliseconds is the fallback for a
    // config that states none, not the rate every shooter fires at.
    const double cooldown = drive.attackCooldownMillis > 0.0 ? drive.attackCooldownMillis
                                                             : kDefaultVolleyCooldownMillis;

    // A BURST is several volleys off one cooldown -- a mantis's three peas --
    // and the only difference it makes here is which clock the next shot is
    // gated on: the burst's own gap while it runs, the mob's full cadence to
    // start a new one.
    //
    // The authored gap fires AS WRITTEN. Not scaled by the tier, not capped
    // against the cadence, not floored by how big the shots have grown -- all
    // three were tried and all three are the same mistake, which is an engine
    // that quietly fires a number other than the one in the data. The failure
    // is silent and it is infuriating: the author edits mobs.json, nothing
    // moves, and there is nothing on screen to say why.
    //
    // The thing those adjustments were reaching for is real -- a shot's calibre
    // grows with the shooter's body, so at the very top of the ladder an apex
    // mantis's peas are wider than the gap a short interval leaves between
    // them and the burst can arrive as one blob. That is still the author's to
    // fix, in `burstIntervalMillis`, where they can see it: speed is stated in
    // the file and no longer grows with the shot (see below), so nothing here
    // silently compensates. The interval fires as written.
    const int burst = std::max(1, spec.burstCount);
    const double burstInterval = spec.burstIntervalMillis;

    // The staleness test is what keeps a burst from outliving the engagement
    // that started it. A mob whose target walks out of range mid-burst stops
    // being asked to fire at all, so its remainder would otherwise sit there
    // and go off the instant something wandered back in -- two peas with no
    // wind-up, from a mob that had been idle for a minute.
    //
    // Measured against the burst's OWN gap and not against the cooldown: those
    // are different clocks, a burst is perfectly entitled to fire slower than
    // the mob re-arms, and a window tied to the cadence would silently cut a
    // burst short the moment a config asked for a gap that long.
    const bool inBurst = ai.burstRemaining > 0 &&
                         nowMillis - ai.lastProjectileMillis < burstInterval * kBurstStaleFactor;
    if (!inBurst) ai.burstRemaining = 0;
    const double gate = inBurst ? burstInterval : cooldown;
    if (nowMillis - ai.lastProjectileMillis < gate) return;

    const std::size_t tier = static_cast<std::size_t>(ladderIndex(clampRarity(rarityIndex(type.rarity))));
    const double scaling = kMobSizeScale[tier];

    // Ammunition is graded at the SHOOTER's tier rather than at the rarity its
    // config names, so an apex hornet fires apex missiles.
    PetalStats ammo = registry.petalStats(spec.ammoPetalIndex,
        type.rarity == Rarity::Ascendant ? Rarity::Apex : type.rarity);
    if (spec.mobBaseDamage)
        ammo.damage = *spec.mobBaseDamage * petalStrengthScale(type.rarity);
    // Keep the imported hornet's existing raw hit budget when restoring icicle ammunition.
    if (registry.mob(type.configIndex).id == "arctic_ice_hornet")
        ammo.damage = registry.petalStats(registry.petalIndex("arctic_electron_missile"),
            type.rarity == Rarity::Ascendant ? Rarity::Apex : type.rarity).damage;
    // Three visible snowballs share the former single-shot budget.
    if (registry.mob(type.configIndex).id == "arctic_snowman")
        ammo.damage /= std::max(1, spec.count);
    if (type.rarity == Rarity::Ascendant) ammo.damage *= 1.10;

    const double speed = spec.speed > 0.0 ? spec.speed : kDefaultProjectileSpeed;
    // The same number the standoff is measured against -- taken off the Drive
    // rather than recomputed, so a mob can never hold a gap its own missiles
    // cannot cross. See Drive::shotReach.
    const double reach = drive.shotReach;
    if (!(reach > 0.0) || !(speed > 0.0)) return;

    // How much bigger than a stock body this shooter is. It carries BOTH the
    // rarity step and the mob's own authored `size`, which is the difference
    // from the bare tier scale it replaces: a hornet is a size-1.3 mob, and
    // its missiles are now 1.3x an ordinary shooter's rather than identical to
    // them. For a size-1 mob this is exactly kMobSizeScale[tier] and nothing
    // about its volley moves.
    const Body* shooterBody = world.tryGet<Body>(shooter);
    const double ownerScale =
        shooterBody != nullptr ? mobShotOwnerScale(shooterBody->radius) : scaling;

    VolleyShot shot;
    if (const Transform* shooterAt = world.tryGet<Transform>(shooter)) shot.realm = shooterAt->realm;
    // The shot's calibre comes off the ammunition petal's `size` stat, then is
    // scaled by the SHOOTER's body on its own divisor -- reach and size grow at
    // different rates with rarity. Off `size` and not off the ammunition's
    // radius, matching the reference (`petalStats.size * scaling / 3` into a
    // `size * 20 / 2` body): a hornet's missile is the same calibre it always
    // was however the petal it is made of collides.
    //
    // The stock calibre -- the same shot off a size-1 common shooter -- is kept
    // beside it because the weave is stated against it.
    const double stockRadius = mobShotRadius(ammo.size, 1.0);
    shot.radius = mobShotRadius(ammo.size, ownerScale);
    // A stinger shooter has already turned its tail onto the target (see
    // steerAggressive), so the shot leaves the tail end of the sprite, from
    // where the client has been drawing it loaded. Everything else fires from
    // its centre, as the reference does.
    shot.from = drive.stingerShooter && shooterBody != nullptr
                    ? from + Vec2::fromAngle(aimAngle, stingerMuzzleDistance(shooterBody->radius,
                                                                             shot.radius))
                    : from;
    // SPEED does NOT ride the calibre. `speed` in mobs.json is what a shot of
    // this mob flies at whatever size it came out, so an apex missile is a
    // common one drawn bigger rather than a faster weapon, and the file stays
    // the only authority on how fast anything travels.
    //
    // What that costs is real and is accepted: a big shot is wider than the
    // clear air a short `burstInterval` leaves between shots of stock size, so
    // a burst tightens as the ladder climbs, and a reach that grows with the
    // tier now takes proportionally longer to cross. Both are the author's to
    // tune in mobs.json -- the engine firing a speed nobody wrote is worse
    // than either.
    //
    // The calibre is still needed for the weave below.
    const double calibreScale = shot.radius / stockRadius;
    shot.speed = speed;
    shot.distance = reach;
    shot.damage = ammo.damage;
    const Pet* pet = world.tryGet<Pet>(shooter);
    if (pet != nullptr) {
        shot.damage *= pet->damageTalentScale;
        if (shot.damage == 0.0 && registry.mob(type.configIndex).id == "void_unabomber" &&
            registry.petal(spec.ammoPetalIndex).id == "bomb") {
            // The bomb uses visual-only ammunition. The summon already
            // carries the tier- and talent-scaled damage in its body stats.
            if (const auto* contact = world.tryGet<ContactDamage>(shooter)) shot.damage = contact->amount;
        }
    }
    // Graded at the shooter's tier alongside the damage, so an apex hornet's
    // missiles punch through what a common hornet's are stopped by.
    shot.health = ammo.breakable && ammo.health > 0.0 ? ammo.health : kProjectileDefaultHealth;
    // The shooter's own travel, carried into the volley.
    shot.inherited = shooterVelocity;
    shot.owner = shooter;
    // A pet's shot is fired by the pet and answerable to the player, so a kill
    // it lands credits the flower that summoned it.
    shot.creditTo = pet != nullptr ? pet->owner : shooter;
    const Faction* own = world.tryGet<Faction>(shooter);
    shot.faction = own != nullptr ? *own : Faction{Team::Hostiles, false};
    // Poison, knockback and the slow are NOT stamped on the shot: combat
    // resolves them from the ammunition index and the tier it was fired at, so
    // the two sides of a hit can never disagree about what the tier means.
    shot.seekRange = spec.seekRange;
    shot.seekCone = spec.seekCone;
    // The weave belongs to the AMMUNITION, not to the shooter: a wasp missile
    // snakes whoever throws it. Amplitude is stated against the shot's own
    // radius, so it needs no tier scaling of its own -- the calibre above
    // already carries the whole ladder.
    //
    // The PITCH has to ride the same ladder or the weave is not a shape: a
    // wavelength is speed over frequency, and what the weave wants is a
    // wavelength proportional to the calibre, so that an apex missile draws a
    // common missile's curve at four times the size instead of swinging four
    // times as wide between crossings spaced for a smaller shot.
    //
    // Speed is the same at every size, so the pitch is the only place that
    // growth can come from: the authored frequency over the calibre.
    const PetalConfig& ammoConfig = registry.petal(spec.ammoPetalIndex);
    shot.waveAmplitude = ammoConfig.waveAmplitude * shot.radius;
    shot.waveFrequency = ammoConfig.waveFrequency / calibreScale;
    shot.petalIndex = spec.ammoPetalIndex;
    shot.rarity = type.rarity;
    // The reference stamps the shooter's TYPE on every shot so the player
    // hook can ask isGlitchInfectingType() of it later; the answer to that
    // question is all this side needs.
    shot.glitchInfecting = registry.mob(type.configIndex).glitchInfecting;

    ai.lastProjectileMillis = nowMillis;
    // Counted down from the shot that OPENS the burst, so `burstRemaining` is
    // what is still owed after this one and a burstless mob never leaves zero.
    ai.burstRemaining = inBurst ? static_cast<std::uint8_t>(ai.burstRemaining - 1)
                                : static_cast<std::uint8_t>(burst - 1);
    // A stinger's sting IS the missile, so it has just left and the mob is
    // bare until the next one is due. Its own clock, not lastProjectileMillis:
    // the wind-up rewinds that one to telegraph an opening shot, and a sting
    // read off it would vanish from a mob that has not fired at all.
    if (drive.stingerShooter) {
        ai.stingLoadedAtMillis = nowMillis + (ai.burstRemaining > 0 ? burstInterval : cooldown);
    }

    const int count = std::max(1, spec.count);
    for (int i = 0; i < count; ++i) {
        // spreadAngle is the STEP between adjacent shots, so a volley is
        // centred on the bearing and a single shot takes it untouched.
        shot.angle = count > 1
                         ? wrapAngle(aimAngle + (i - (count - 1) * 0.5) * spec.spreadAngle)
                         : wrapAngle(aimAngle);
        shot.identified = static_cast<bool>(allocateNetId);
        shot.netId = shot.identified ? allocateNetId() : 0;
        commands.defer([shot](World& deferred) { spawnShot(deferred, shot); });
    }

    // Recoil. The whole volley's momentum, repaid to the shooter at a small
    // fraction and capped low: this game's kick is a rock backwards on the
    // shot, not diep.io's reverse thruster, and it is the reason a firing mob
    // reads as firing at all when its missile is off-screen.
    //
    // Written straight to the position and not to Knockback, which holds one
    // pending shove that the next petal hit replaces: a mob firing into a ring
    // would lose its kick to it. FLOWERS
    // get none of this at all: their movement is eased from the wire with no
    // prediction, so a server-side kick arrives as a rubber-band rather than
    // as recoil.
    if (Transform* transform = world.tryGet<Transform>(shooter)) {
        // Re-fetched rather than reusing shooterBody: the defers above only
        // queue work, but a component pointer held across anything that could
        // touch the world is the bug this file is one archetype away from.
        const double mass = bodyMass(world.tryGet<Body>(shooter));
        const double kick = std::min(
            kProjectileMaxRecoil,
            kProjectileRecoilScale * count *
                projectilePush(projectileMass(shot.radius), speed, mass));
        if (kick > 0.0) transform->position -= Vec2::fromAngle(aimAngle, kick);
    }
}

// ---------------------------------------------------------------------------
// Behaviours
// ---------------------------------------------------------------------------

Vec2 gardnStep(Vec2 velocity, Vec2 terminal, double dt) {
    // gardn applies (1 - friction) once per 20 Hz tick; this is the same decay
    // spread over whatever step the caller takes, so the mob covers the same
    // ground per second at any tick rate.
    const double decay = std::pow(1.0 - kGardnFriction, dt * kGardnTicksPerSecond);
    return velocity * decay + terminal * (1.0 - decay);
}

void MobAiSystem::driftPassive(World& world, Entity self, Motion& motion, MobAi& ai,
                               const Drive& drive, double slow, double nowMillis, double dt) {
    const double speed = drive.speed * slow;
    PassiveMotion* passive = world.tryGet<PassiveMotion>(self);
    // An immobile mob never drifts, and one that was never given the machine
    // has nothing to run: either way it holds still rather than coasting on
    // whatever it was doing before.
    if (passive == nullptr || !(speed > 0.0)) {
        motion.velocity = Vec2{0, 0};
        return;
    }

    if (const Wobble* wobble = world.tryGet<Wobble>(self)) {
        // Bees do not hop. They cruise -- see stepBeeCruise -- and the cruise's
        // state lives in the mob's own components: the heading in the AI, the
        // clock in the drift machine, the phase in the Wobble.
        BeeCruise cruise{ai.wanderAngle, passive->stateStartMillis, passive->velocity,
                         wobble->phase};
        // The slow scales the thrust, which for an unstated cruise is
        // exactly `speed` above.
        passive->velocity = stepBeeCruise(cruise, drive.cruise.thrust * slow,
                                          drive.cruise.ceiling, nowMillis, dt, rng_);
        ai.wanderAngle = cruise.heading;
        passive->stateStartMillis = cruise.headingPickedMillis;
        motion.velocity = passive->velocity;
        return;
    }

    // Where the ramp stands this tick, as r - r^2: zero while idle and while
    // coasting, peaking at a quarter halfway through the ramp.
    double ramp = 0.0;
    const double elapsed = nowMillis - passive->stateStartMillis;
    if (passive->state == PassiveState::Idle) {
        if (elapsed >= kPassiveIdleMillis) {
            // The heading is drawn at the transition, so the mob turns to face
            // it while still standing still and only then sets off.
            ai.wanderAngle = rng_.angle();
            passive->state = PassiveState::Moving;
            passive->stateStartMillis = nowMillis;
        }
    } else if (elapsed >= kPassiveMoveMillis) {
        passive->state = PassiveState::Idle;
        passive->stateStartMillis = nowMillis;
    } else if (elapsed >= kPassiveCoastMillis) {
        // Half a second of coasting on friction alone -- the mob is in the
        // Moving state but is not being pushed yet -- then a parabolic ramp
        // peaking halfway through the two seconds after it.
        const double r = (elapsed - kPassiveCoastMillis) / kPassiveRampMillis;
        ramp = r - r * r;
    }

    if (drive.gardnMotion) {
        // gardn's hop: neither the mob's speed nor its size plays any part, so
        // a ladybug covers the ground an ant does and a mythic covers what a
        // common does. Integrated on the mob's one carried velocity, so a
        // chase that has just ended coasts out through the idle second instead
        // of stopping dead -- and a recoil off a flower carries into the drift.
        const double terminal = kGardnHopPeakSpeed * 4.0 * ramp * slow;
        motion.velocity =
            gardnStep(motion.velocity, Vec2::fromAngle(ai.wanderAngle, terminal), dt);
        passive->velocity = motion.velocity;
        return;
    }

    // Distance per hop is the sum of the accelerations divided by the friction,
    // so the authored speed is what sets how far a hop carries; the mob's size
    // plays no part.
    const double accel = speed * kPassiveAccelScale;
    const Vec2 push = Vec2::fromAngle(ai.wanderAngle, accel * 2.0 * ramp);

    // Friction is per TICK, not per second: this is a fixed-step integrator and
    // spreading it over dt changes how far every idle mob in the world travels.
    passive->velocity = (passive->velocity * (1.0 - kPassiveFriction) + push)
                            .clampedLength(kMaxWanderSpeed);
    motion.velocity = passive->velocity;
}

Vec2 steerCrab(MobAi& ai, Vec2 toTarget, double ownRadius, double strafeSpeed, double nowMillis,
               Vec2& facing) {
    // Just engaged: begin sidling.
    if (ai.crabPhase == CrabPhase::None) {
        ai.crabPhase = CrabPhase::Strafe;
        ai.crabPhaseMillis = nowMillis;
    }
    const double elapsed = nowMillis - ai.crabPhaseMillis;

    if (ai.crabPhase == CrabPhase::Charge) {
        if (elapsed >= kCrabChargeMillis) {
            ai.crabPhase = CrabPhase::Strafe;
            ai.crabPhaseMillis = nowMillis;
        } else {
            // Locked in: along the heading chosen at the commit, wherever the
            // flower has gone since.
            facing = Vec2::fromAngle(ai.crabHeading);
            return facing * (strafeSpeed * kCrabChargeScale);
        }
    }

    if (ai.crabPhase == CrabPhase::Strafe && elapsed >= kCrabStrafeMillis) {
        // Commit to the charge: the heading toward the flower right now.
        ai.crabPhase = CrabPhase::Charge;
        ai.crabPhaseMillis = nowMillis;
        ai.crabHeading = toTarget.angle();
        facing = Vec2::fromAngle(ai.crabHeading);
        return facing * (strafeSpeed * kCrabChargeScale);
    }

    const double gap = toTarget.length();
    if (!(gap > 0.0)) return Vec2{0, 0};
    // Face the flower while walking sideways across it.
    const Vec2 toward = toTarget * (1.0 / gap);
    facing = toward;
    const double sign =
        static_cast<long long>(std::floor((nowMillis - ai.crabPhaseMillis) / kCrabSegmentMillis)) % 2 == 0
            ? 1.0
            : -1.0;
    const Vec2 side{-toward.y * sign, toward.x * sign};
    // Positive closes the gap, negative backs off.
    const double radial = std::clamp((gap - ownRadius - kCrabStrafeGap) / kCrabRadialEase,
                                     -kCrabRadialClamp, kCrabRadialClamp);
    const Vec2 walk = side + toward * radial;
    const double length = walk.length();
    return length > 0.0 ? walk * (strafeSpeed / length) : Vec2{0, 0};
}

Vec2 steerJump(MobAi& ai, Vec2 toTarget, double distance, double pauseMillis, double slow,
               double nowMillis, double dt, Vec2& facing) {
    // Landed and rested: take off at where the target is now. Standing right
    // on it, there is no heading to jump along, so it waits.
    if (!(ai.jumpRemaining > 0.0) && nowMillis - ai.jumpStartMillis >= kMobJumpMillis + pauseMillis &&
        toTarget.lengthSq() > kDirectionEpsilonSq) {
        ai.jumpStartMillis = nowMillis;
        ai.jumpHeading = toTarget.angle();
        ai.jumpRemaining = distance;
    }
    if (ai.jumpRemaining > 0.0) {
        // In the air it goes where it was aimed, wherever the target has gone.
        facing = Vec2::fromAngle(ai.jumpHeading);
        return jumpFlight(ai, distance, slow, nowMillis, dt);
    }
    // On the ground it sits still, turned toward the target.
    facing = toTarget;
    return Vec2{0, 0};
}

double turnOffWalls(const Terrain& terrain, Vec2 at, Realm realm, double heading) {
    const Vec2 ahead = Vec2::fromAngle(heading);
    const Vec2 probe = at + ahead * kWallProbeDistance;
    // As a point, the way a mob meets the world (kMobWallRadius). The way the
    // resolver pushes the probe back out is the wall's normal there.
    const Terrain::WallResolution hit = terrain.resolveWall(probe, kMobWallRadius, realm);
    if (!hit.collided) return heading;
    const Vec2 push = hit.position - probe;
    if (!(push.lengthSq() > kDirectionEpsilonSq)) return heading;
    const Vec2 normal = push.normalized();
    const double into = ahead.x * normal.x + ahead.y * normal.y;
    // Already turning away -- a corner it reflected off last tick, or a probe
    // a thin wall pushed out through its far face.
    if (!(into < 0.0)) return heading;
    return (ahead - normal * (2.0 * into)).angle();
}

Vec2 jumpFlight(MobAi& ai, double distance, double slow, double nowMillis, double dt) {
    if (!(ai.jumpRemaining > 0.0) || !(dt > 0.0)) return Vec2{0, 0};
    // Where the ease-out stands at the END of this tick: what is left of the
    // jump falls as (1 - t)^2. Booked against what was left rather than
    // against last tick's time, so the steps add up to `distance` exactly
    // even when the server's step and its clock disagree.
    const double rest =
        1.0 - std::min((nowMillis - ai.jumpStartMillis + dt * 1000.0) / kMobJumpMillis, 1.0);
    const double left = std::min(ai.jumpRemaining, distance * rest * rest);
    const double step = ai.jumpRemaining - left;
    ai.jumpRemaining = left;
    return Vec2::fromAngle(ai.jumpHeading, step * slow / dt);
}

BeeCruiseDrive beeCruiseDrive(double speed, double cruiseSpeed) {
    if (!(cruiseSpeed > 0.0)) return BeeCruiseDrive{speed, kBeeCruiseSpeed};
    const double ceiling = std::min(cruiseSpeed, kMaxWanderSpeed);
    return BeeCruiseDrive{ceiling / (kBeeCruiseTerminalPerSpeed * kBeePulseScale), ceiling};
}

Vec2 stepBeeCruise(BeeCruise& cruise, double speed, double ceiling, double nowMillis, double dt,
                   Rng& rng) {
    const double accel = speed * kPassiveAccelScale;
    // The heading sways at 1.5 rad/s scaled by sin(2t) -- which integrates to
    // the +-0.75 rad weave of the flight line -- around a base heading
    // re-picked every five seconds.
    if (nowMillis - cruise.headingPickedMillis >= kBeeHeadingMillis) {
        cruise.heading = rng.angle();
        cruise.headingPickedMillis = nowMillis;
    }
    const double t = nowMillis / 1000.0 + cruise.phase;
    cruise.heading = wrapAngle(cruise.heading + kBeeWobbleRate * std::sin(2.0 * t) * dt);

    // Sustained rather than ramped, and pulsed down for the first third of
    // every window, which is what gives the cruise its beat.
    double magnitude = accel * kBeeCruiseAccelScale;
    if (std::fmod(t * 1000.0, kBeePulsePeriodMillis) < kBeePulseMillis) {
        magnitude *= kBeePulseScale;
    }
    const Vec2 push = Vec2::fromAngle(cruise.heading, magnitude);
    // The hop's ceiling, and the cruise's own tighter one under it; see
    // kBeeCruiseSpeed. Friction is per TICK, as it is for the hop.
    const double limit = std::min(kMaxWanderSpeed, ceiling);
    cruise.velocity = (cruise.velocity * (1.0 - kPassiveFriction) + push).clampedLength(limit);
    return cruise.velocity;
}

Vec2 MobAiSystem::wanderToPoint(WanderTarget& wander, Vec2 from, double speed, double nowMillis) {
    if (wander.pickedAtMillis <= 0.0 || nowMillis - wander.pickedAtMillis > kWanderRepickMillis) {
        const double range = kEnemyWanderRange;
        wander.destination = from + Vec2{rng_.range(-range, range), rng_.range(-range, range)};
        wander.pickedAtMillis = nowMillis;
    }
    if (!(speed > 0.0)) return Vec2{0, 0};

    const Vec2 offset = wander.destination - from;
    const double gap = offset.length();
    // Arrived: stop rather than jitter across the last unit of it.
    if (!(gap > kWanderArriveDistance)) return Vec2{0, 0};
    return offset * (std::min(speed * kMobWanderSpeedScale, kMaxWanderSpeed) / gap);
}

Vec2 MobAiSystem::crawl(const Terrain& terrain, const Transform& transform, MobAi& ai,
                        const Drive& drive, double speed, double dt) {
    // Bent from where the head POINTS, as gardn bends its angle: a chase that
    // has just ended carries straight on into the crawl instead of snapping
    // back to whatever heading the crawl last held.
    double heading = drive.hideRotation ? ai.wanderAngle
                                        : transform.angle + (drive.reversed ? kPi : 0.0);
    if (ai.crawlTurn == 0) ai.crawlTurn = rng_.chance(0.5) ? 1 : -1;
    if (rng_.chance(dt / kCentipedeFlipSeconds)) ai.crawlTurn = static_cast<std::int8_t>(-ai.crawlTurn);
    heading += ai.crawlTurn * kCentipedeTurnRate * dt;
    heading = wrapAngle(turnOffWalls(terrain, transform.position, transform.realm, heading));
    ai.wanderAngle = heading;
    if (!(speed > 0.0)) return Vec2{0, 0};
    return Vec2::fromAngle(heading, std::min(speed * kMobWanderSpeedScale, kMaxWanderSpeed));
}

void MobAiSystem::roam(const Terrain& terrain, const Transform& transform, Motion& motion,
                       MobAi& ai, const Drive& drive, double speed, double nowMillis, double dt) {
    if (nowMillis >= ai.nextHeadingMillis) {
        ai.nextHeadingMillis = nowMillis + kDiggerRoamMillis;
        ai.wanderAngle = rng_.angle();
    }
    ai.wanderAngle = wrapAngle(turnOffWalls(terrain, transform.position, transform.realm,
                                            ai.wanderAngle));
    const Vec2 push = Vec2::fromAngle(ai.wanderAngle, std::min(std::max(speed, 0.0), kMaxWanderSpeed));
    motion.velocity = drive.gardnMotion ? gardnStep(motion.velocity, push, dt) : push;
}

Vec2 MobAiSystem::steerIdle(World& world, const Terrain& terrain, Entity self,
                            const Transform& transform, Motion& motion, MobAi& ai,
                            const Drive& drive, double slow, double nowMillis, double dt) {
    // A chain head never hops: a chain that stopped dead every second would
    // read as a broken animal rather than a crawling one, and the head is what
    // the whole body traces. A centipede crawls on gardn's bending heading;
    // any other chain keeps the destination wander.
    if (world.has<BodySegment>(self)) {
        if (drive.centipedeCrawl) {
            motion.velocity = crawl(terrain, transform, ai, drive, drive.speed * slow, dt);
            return Vec2::fromAngle(ai.wanderAngle);
        }
        if (WanderTarget* wander = world.tryGet<WanderTarget>(self)) {
            motion.velocity =
                wanderToPoint(*wander, transform.position, drive.speed * slow, nowMillis);
            return motion.velocity;
        }
    }
    // A jumper holds still and keeps its heading: no hop, no turn. A jump
    // already in the air when the target was lost lands first.
    if (drive.jumps) {
        // Losing the target mid-flight must not apply the idle walking bonus
        // to the remaining jump. Match the targeted jump's slow factor.
        motion.velocity = jumpFlight(ai, drive.jumpDistance, slowFactorOf(world, self, nowMillis),
                                     nowMillis, dt);
        return motion.velocity;
    }
    // A wild digger roams the map. A pet one hops where its owner stands, as
    // every pet does: five seconds on one heading would walk it off its
    // owner's screen and back on every cycle.
    if (drive.diggerAi && !world.has<Pet>(self)) {
        roam(terrain, transform, motion, ai, drive, drive.speed * slow, nowMillis, dt);
        return Vec2::fromAngle(ai.wanderAngle);
    }

    driftPassive(world, self, motion, ai, drive, slow, nowMillis, dt);
    // Facing follows the HEADING rather than the velocity here: the machine
    // turns the mob when it picks a direction, while it is still at rest, and
    // accelerates along it afterwards.
    return Vec2::fromAngle(ai.wanderAngle);
}

Vec2 MobAiSystem::steerSandstorm(World& world, const Terrain& terrain, const SpatialGrid& grid,
                                 Entity self,
                                 const MobType& type, const Transform& transform, MobAi& ai,
                                 double speed, double nowMillis, double dt) {
    // Bulb attraction steers the storm without giving it a combat target.
    ai.target = NULL_ENTITY;

    WanderTarget* wander = world.tryGet<WanderTarget>(self);
    // Nothing to blow toward yet -- equipBehaviour hands the storm one on the
    // first tick it thinks -- and a storm holding still for a tick is better
    // than one blowing along a heading it never picked.
    if (wander == nullptr) return Vec2{0, 0};

    // Re-rolled OUTRIGHT, three times a second, on the storm's own clock.
    // Swinging the previous heading instead is what turns this into a cloud on
    // a course: the reference's storm doubles back on itself constantly and
    // covers a fraction of the ground per second that a drifting one does.
    if (nowMillis >= ai.nextHeadingMillis) {
        ai.nextHeadingMillis = nowMillis + kSandstormHeadingMillis;
        ai.wanderAngle = rng_.angle();
        wander->destination =
            transform.position + Vec2::fromAngle(ai.wanderAngle, kSandstormWanderRange);
        wander->pickedAtMillis = nowMillis;
    }

    Vec2 blow{0, 0};
    Vec2 offset = wander->destination - transform.position;
    const bool wave = world.has<WaveEnemy>(self);
    if (wave || realmAggro_[realmIndex(transform.realm)].raised) {
        const double range = (ai.aggroRange > 0.0 ? ai.aggroRange : kEnemyChaseRange) * 1.30;
        ++stats_.targetScans;
        const Entity glow = acquireTarget(world, terrain, grid, self, transform.position,
                                          transform.realm, range, !wave, targetScratch_);
        if (glow != NULL_ENTITY) {
            offset = world.get<Transform>(glow).position - transform.position;
        }
    }
    const double gap = offset.length();
    // Weather travels at its FULL speed, not the stroll a mob walks a wander
    // destination at.
    if (speed > 0.0 && gap > kWanderArriveDistance) blow = offset * (speed / gap);

    // Measured from where the storm ENDS this tick, which is the order the
    // reference resolves the two in: it takes its own step and then drags.
    if (rarityIndex(type.rarity) >= rarityIndex(kSandstormSuckRarity)) {
        suckPlayers(world, grid, transform.position + blow * dt, transform.realm, dt);
    }
    return blow;
}

void MobAiSystem::suckPlayers(World& world, const SpatialGrid& grid, Vec2 from, Realm realm,
                              double dt) {
    grid.query(realm, from, kSandstormSuckRange, gridScratch_);
    for (const Entity candidate : gridScratch_) {
        if (!world.has<PlayerTag>(candidate) || isTrainingProtected(world,candidate)) continue;
        if (!isStanding(world, candidate)) continue;
        Transform* at = world.tryGet<Transform>(candidate);
        if (at == nullptr) continue;

        const Vec2 offset = from - at->position;
        const double gap = offset.length();
        if (!(gap > 0.0) || !(gap < kSandstormSuckRange)) continue;

        // Written straight into the position: the drag is not a force the
        // flower gets to fight with its own movement, and it does not stop at
        // walls either -- which is the whole threat of standing near a storm.
        // Two overlapping storms compound within the tick, because the second
        // reads the position the first just wrote.
        const double pull = kSandstormSuckSpeed * (1.0 - gap / kSandstormSuckRange) * dt;
        at->position += offset * (pull / gap);
    }
}

bool MobAiSystem::walkHome(World& world, Entity self, const Transform& transform, MobAi& ai,
                           double chaseSpeed, double nowMillis, Vec2& desired,
                           CommandBuffer& commands) {
    HoleTether* tether = world.tryGet<HoleTether>(self);
    if (tether == nullptr) return false;

    // The nest is gone, so there is nothing left to defend: the child is
    // unparented and roams free from here on rather than guarding a hole that
    // no longer exists. Deferred, because dropping a component relocates the
    // very rows the mob walk above is holding.
    if (!isStanding(world, tether->hole)) {
        tether->hole = NULL_ENTITY;
        tether->returning = false;
        commands.removeComponent<HoleTether>(self);
        return false;
    }

    const Transform* nest = world.tryGet<Transform>(tether->hole);
    // Read live rather than remembered, because a queen carries her brood's
    // home around with her; the spawn point is only the fallback for a parent
    // with no position of its own.
    const Vec2 home = nest != nullptr ? nest->position : tether->home;
    const Vec2 offset = home - transform.position;
    const double gap = offset.length();
    // Both distances are measured from the nest's RIM, not its centre. A
    // size-3 server is 630 units across the radius at ultra, so a leash
    // measured from the middle lies inside its own body: every escort it
    // spawned marched straight back into it and could never leave again.
    const Body* nestBody = world.tryGet<Body>(tether->hole);
    const double rim = nestBody != nullptr ? nestBody->radius : 0.0;

    if (!tether->returning && gap > rim + kSummonRetreatRadius * tether->retreatScale) {
        // The target is DROPPED, not merely ignored for the walk: an escort
        // that kept it would turn round and resume the chase the moment it got
        // home, which is the kiting this leash exists to stop.
        ai.target = NULL_ENTITY;
        tether->returning = true;
    }
    if (!tether->returning) return false;

    if (gap < rim + kSummonArriveDistance) {
        tether->returning = false;
        // Home, and idling from a standing start rather than partway through
        // whatever hop the machine was in when it was dragged away.
        if (PassiveMotion* passive = world.tryGet<PassiveMotion>(self)) {
            passive->state = PassiveState::Idle;
            passive->stateStartMillis = nowMillis;
        }
        return false;
    }

    // Home at the pace it would chase at: the walk back is a march, and an
    // escort that ambled would be picked off on the way.
    desired = offset * (chaseSpeed / gap);
    return true;
}

bool MobAiSystem::steerAggressive(World& world, const Terrain& terrain, const SpatialGrid& grid,
                                  Entity self, const MobType& type, const Transform& transform,
                                  const Body& body, MobAi& ai, const Drive& drive,
                                  double chaseSpeed, double nowMillis, double dt, Vec2& desired,
                                  Vec2& facing, CommandBuffer& commands, const TargetPlan* plan) {
    // Measured from the mob's CENTRE, the point it meets the world with
    // (kMobWallRadius), not from the skin of its body. That leaves no big mob
    // blind: the range grows on the same size ladder as the body, so a mob's
    // circle reaches the same multiple of its own radius at every tier -- a
    // super wasp's is 3,355 units against a 436-unit body.
    const double range = (ai.aggroRange > 0.0 ? ai.aggroRange : kEnemyChaseRange) * 1.30;

    // Provocation first, which is where gardn has it: over there it happens in
    // the damage phase (inflict_damage targets the attacker of any mob with no
    // live target) and the AI merely validates what it left behind, so a
    // hostile mob sniped from past its leash loses the target again on this
    // very tick. Asked every tick, not only while the mob is free, so the
    // ledger's watermark keeps up: a hit taken DURING a chase provokes nothing
    // over there, and must not provoke a fresh chase here once that one ends.
    const Entity provoker = freshProvoker(world, self, transform.position, transform.realm);
    if (nowMillis < ai.aggroSuppressedUntilMillis) {
        ai.target = NULL_ENTITY;
        ai.unseenTarget = NULL_ENTITY;
        return false;
    }
    if (ai.target == NULL_ENTITY) ai.target = provoker;

    // Both halves run every tick. Keeping a target is a pointer chase, a
    // distance and one ray; gaining one is a broadphase query and a fan of
    // rays, and is much the more expensive -- but the reference pays it per
    // mob per tick, and a mob that only looks on a clock ignores a player who
    // walks up to it for as long as the clock says, which reads as the whole
    // field lagging behind the flower. The LOD stride is what bounds this.
    if (ai.target != NULL_ENTITY) {
        bool retained;
        if (plan && plan->checked == ai.target) {
            retained = plan->retained;
            ai.unseenTarget = plan->unseen;
            ai.unseenSinceMillis = plan->unseenSince;
        } else {
            retained = canSenseFlower(world, self, ai.target) &&
                holdTarget(world, terrain, self, transform.position, transform.realm, ai, range, nowMillis);
        }
        const auto* targetVisuals = world.tryGet<PlayerVisuals>(ai.target);
        if (!retained || (world.has<GhostTag>(self) && (!targetVisuals || !targetVisuals->canSeeGhost(world.tryGet<MobType>(self)->rarity)))) {
            ai.target = NULL_ENTITY;
            // A later chase of the same flower gets a grace of its own.
            ai.unseenTarget = NULL_ENTITY;
        }
    }
    const auto acquire = [&](bool raisedOnly) {
        ++stats_.targetScans;
        if (plan && plan->scanned) return plan->acquired;
        return acquireTarget(world, terrain, grid, self, transform.position, transform.realm,
                             range, raisedOnly, targetScratch_);
    };
    // A neutral mob goes looking for one thing only: a flower whose glow it can
    // see. A bulb draws it in inside the same circle a hostile mob notices that
    // flower from, and a bare or stinking flower walks past it as ever -- its
    // only other target is the one that hurt it. No pets: a summon carries no
    // glow. Skipped outright while nobody glows, so a world without a bulb in
    // it never pays a neutral mob's broadphase query.
    if (ai.kind == AiKind::Neutral && ai.target == NULL_ENTITY &&
        realmAggro_[realmIndex(transform.realm)].raised) {
        ai.target = acquire(true);
    }
    if (ai.kind == AiKind::Hostile) {
        // The player scan runs even while a pet is being chased: a flower
        // outranks a summon, so it takes the mob over the moment one comes
        // into range rather than waiting for the pet to die or walk off.
        if (ai.target == NULL_ENTITY || world.has<Pet>(ai.target)) {
            const Entity player = acquire(false);
            if (player != NULL_ENTITY) ai.target = player;
        }
        // A pet is what is left when no player is in range, which is what lets
        // a summon soak the aggro it was sent out to soak.
        if (ai.target == NULL_ENTITY) {
            ai.target = plan && plan->petScanned
                ? plan->acquiredPet
                : acquirePetTarget(world, terrain, self, transform.position, transform.realm, range,
                                   targetScratch_);
        }
    }
    if (ai.target == NULL_ENTITY) {
        // The next target is engaged from the top of a sidle, as gardn's crab
        // engages from a passive state.
        ai.crabPhase = CrabPhase::None;
        return false;
    }
    if (ai.recoverPerSecond > 0.0) {
        return fleeTarget(world, transform, ai, chaseSpeed, desired);
    }
    return pursueTarget(world, self, type, transform, body, ai, drive, chaseSpeed, nowMillis, dt,
                        desired, facing, commands);
}

bool MobAiSystem::fleeTarget(World& world, const Transform& transform, MobAi& ai,
                             double chaseSpeed, Vec2& desired) {
    const Transform* threat = world.tryGet<Transform>(ai.target);
    if (threat == nullptr) {
        ai.target = NULL_ENTITY;
        ai.crabPhase = CrabPhase::None;
        return false;
    }
    // A crab that turns tail mid-charge re-engages from the top of a sidle.
    ai.crabPhase = CrabPhase::None;
    const Vec2 away = transform.position - threat->position;
    const double gap = away.length();
    // Standing exactly on its target, any way out is away from it.
    desired = gap > 0.0 ? away * (chaseSpeed / gap) : Vec2::fromAngle(transform.angle, chaseSpeed);
    return true;
}

bool MobAiSystem::pursueTarget(World& world, Entity self, const MobType& type,
                               const Transform& transform, const Body& body, MobAi& ai,
                               const Drive& drive, double chaseSpeed, double nowMillis, double dt,
                               Vec2& desired, Vec2& facing, CommandBuffer& commands) {
    const Transform* threat = world.tryGet<Transform>(ai.target);
    if (threat == nullptr) {
        ai.target = NULL_ENTITY;
        ai.crabPhase = CrabPhase::None;
        return false;
    }

    // Taken BEFORE the mob moves, and the volley is aimed along it: a shot led
    // by one tick of the shooter's own travel is a different weapon.
    const Vec2 toTarget = threat->position - transform.position;
    const double gap = toTarget.length();
    const Body* threatBody = world.tryGet<Body>(ai.target);
    const double threatRadius = threatBody != nullptr ? threatBody->radius : 0.0;
    const double reach = body.radius + threatRadius + kMobContactSlack;
    if (gap <= reach) stampAttack(world, self, ai, nowMillis, drive);

    const auto& flowerKind=content().mob(type.configIndex).id;
    if(isFlowerMob(flowerKind)) {
        desired=flowerMobPursuit(world,self,toTarget,body.radius,threatRadius,chaseSpeed,
                                 flowerKind=="gambler");
        facing=toTarget;
        return true;
    }

    if (drive.crabStrafe) {
        desired = steerCrab(ai, toTarget, body.radius, chaseSpeed, nowMillis, facing);
        return true;
    }
    if (drive.jumps) {
        desired = steerJump(ai, toTarget, drive.jumpDistance, drive.jumpPauseMillis,
                            slowFactorOf(world, self, nowMillis), nowMillis, dt, facing);
        return true;
    }

    double closingSpeed = chaseSpeed;
    if (!drive.shoots && gap > 0.0 && dt > 0.0 && threatBody != nullptr &&
        world.has<MobTag>(ai.target) && world.has<Pet>(self) != world.has<Pet>(ai.target)) {
        const MobType* targetType = world.tryGet<MobType>(ai.target);
        if (targetType != nullptr) {
            const auto& attacker = content().mob(type.configIndex);
            const auto& defender = content().mob(targetType->configIndex);
            if (!attacker.noMobCollision && !defender.noMobCollision) {
                // Walk into contact range, not into the other mob's centre.
                // Combat allows the separation buffer for this pair.
                const double contact = body.radius * mobBodyContactScale(attacker.id) +
                    threatRadius * mobBodyContactScale(defender.id) + kMobCollisionBuffer * 0.5;
                closingSpeed = std::min(chaseSpeed, std::max(0.0, gap - contact) / dt);
                const double selfHalf=squareMobHalfExtent(world,self);
                const double targetHalf=squareMobHalfExtent(world,ai.target);
                if(selfHalf>0 || targetHalf>0) {
                    const auto shaped=shapedBodyContact(transform.position,
                        body.radius*mobBodyContactScale(attacker.id),selfHalf,transform.angle,
                        threat->position,threatRadius*mobBodyContactScale(defender.id),
                        targetHalf,threat->angle,kMobCollisionBuffer*.5);
                    closingSpeed=std::min(chaseSpeed,std::max(0.0,-shaped.depth)/dt);
                }
            }
        }
    }
    desired = gap > 0.0 ? toTarget * (closingSpeed / gap) : Vec2{0, 0};
    // A `bee_ai: "always"` mob weaves across its bearing rather than flying a
    // straight line at the flower, off the same per-mob phase so a swarm on
    // one flower weaves out of step with itself. The sideways part is sized
    // off the pursuit so the heading swings the cruise's full angle however
    // fast the mob is going, and never takes from the closing rate; see
    // kBeeChaseWeave. Off the SLOWED chase speed, so a web slows both at once
    // and a stuck bee is not left shaking on the spot.
    if (drive.beeChaseWeave && gap > 0.0) {
        if (const Wobble* wobble = world.tryGet<Wobble>(self)) {
            const double t = nowMillis / 1000.0 + wobble->phase;
            const double sway = -kBeeChaseWeave * std::cos(2.0 * t);
            const Vec2 side{-toTarget.y / gap, toTarget.x / gap};
            desired += side * (closingSpeed * std::tan(sway));
        }
    }
    // Look where you are going, unless the weapon is at the other end.
    facing = closingSpeed < chaseSpeed ? toTarget : desired;
    if (drive.shoots) {
        const double bearing = toTarget.angle();
        // A mob with a gun closes to its standoff and then HOLDS -- it keeps
        // facing the flower, it keeps firing, and it stops travelling. What it
        // never does is give ground: there is no branch here for "too close",
        // and adding one is how a shooter becomes something a flower can never
        // reach. Walking into it is the counterplay, and this is the line that
        // leaves that counterplay in the game.
        //
        // Held even while the target is a pet, and held whatever the mob's
        // chase speed is: the gap is the behaviour, not a consequence of being
        // slower than what it is shooting at.
        const bool waveStinger = drive.stingerShooter && world.has<WaveEnemy>(self);
        const double standardStandoff = shooterStandoff(drive.shotReach, body.radius, threatRadius);
        const double standoff = waveStinger ? std::max(standardStandoff,
            std::min(standardStandoff * 1.18, (drive.shotReach + threatRadius) * 0.90)) : standardStandoff;
        // How far into the hold the mob is: 0 out past the ease band, 1 on or
        // inside the ring.
        double held = 0.0;
        if (gap <= standoff) {
            desired = Vec2{0, 0};
            held = 1.0;
        } else if (gap < standoff + kShooterStandoffEase) {
            // Settling onto the ring rather than slamming into it; see
            // kShooterStandoffEase.
            desired *= (gap - standoff) / kShooterStandoffEase;
            held = 1.0 - (gap - standoff) / kShooterStandoffEase;
        }
        // gardn's hornet circles where it holds, always the same way round:
        // its push is the bearing turned a quarter, {-y, x}. Faded in across
        // the ease band, as the closing speed fades out, so the hold does not
        // switch between a dive and a sidestep from one tick to the next.
        if ((drive.hornetStrafe || waveStinger) && held > 0.0 && gap > 0.0) {
            const Vec2 side{-toTarget.y / gap, toTarget.x / gap};
            const double direction = waveStinger && entityIndex(self) % 2 != 0 ? -1.0 : 1.0;
            const double strafe = drive.hornetStrafe ? kHornetStrafeScale : kHornetStrafeScale * 0.5;
            desired += side * (direction * chaseSpeed * strafe * held);
        }
        // Off the BEARING and not off `desired`, which is now zero whenever the
        // mob is holding its ground: a shooter at its standoff still points at
        // the flower, and a zero facing would hand it to the fallback in
        // steerMob and leave it aimed wherever it last walked.
        if (gap > 0.0) facing = toTarget * (1.0 / gap);
        // What the volley carries is the shooter's real travel this tick: on
        // gardn's integrator that is the carried velocity easing toward
        // `desired`, not `desired` itself.
        Vec2 travel = desired;
        if (drive.gardnMotion) {
            if (const Motion* motion = world.tryGet<Motion>(self)) {
                travel = gardnStep(motion->velocity, desired, dt);
            }
        }
        // Out of the weapon's range: close first. Returning before the volley
        // cycle also keeps a stinger shooter from spending the approach
        // swinging its tail at something it cannot hit yet -- it flies nose-on
        // like anything else and starts the wind-up once in range.
        if (!shotCanReach(gap, drive.shotReach, threatRadius)) return true;
        if (!drive.stingerShooter) {
            fireVolley(world, self, type, ai, drive, transform.position, bearing, travel,
                       nowMillis, commands);
            return true;
        }
        // The hornet and the wasp both draw their stinger at the BACK of the
        // sprite, so the shot leaves the tail. The family runs a three-beat
        // cycle against its own volley clock, which is all the state this
        // needs -- `lastProjectileMillis` already says where in the cycle the
        // mob is, so no component grows a field:
        //
        //   * WIND UP, from a swing's worth of time plus a hold before the
        //     volley is due: turn the rear onto the flower, sit there while
        //     the client's ease catches up, and fire the moment BOTH the
        //     cooldown and the alignment allow it. Starting early is what
        //     keeps the mob's real cadence the one its config asks for AND
        //     what puts the missile out of a mob the player can see is
        //     pointing the right way.
        //   * RECOVER, the rest of the time: retrace the swing back to nose-on
        //     at the same rate, and sit there until the next wind-up.
        //
        // The alignment gate is the whole behaviour. Firing on the tick the
        // aim is decided would put the missile out before the client had drawn
        // any of the swing -- the client eases a mob's facing rather than
        // replaying it -- and the mob would read as shooting out of its face
        // after all.
        facing = stingerVolley(world, self, type, ai, drive, transform, bearing, travel,
                               nowMillis, dt, commands);
    }
    return true;
}

Vec2 MobAiSystem::stingerVolley(World& world, Entity self, const MobType& type, MobAi& ai,
                                const Drive& drive, const Transform& transform, double bearing,
                                Vec2 travel, double nowMillis, double dt,
                                CommandBuffer& commands) {
    const double cooldown = drive.attackCooldownMillis > 0.0 ? drive.attackCooldownMillis
                                                             : kDefaultVolleyCooldownMillis;
    // A mob idle for longer than its cooldown is due a volley the instant it
    // comes round, so the OPENING shot of an engagement would leave a mob
    // the client has not finished turning -- the one shot a player is most
    // likely to be looking straight at. Defer readiness to the end of a
    // full wind-up and hold instead, so the first missile is telegraphed
    // like every other one. `stingerSide` is what says the mob is at rest
    // rather than part way through a swing, and the clock only ever moves
    // FORWARD from one that had already expired, so this can neither grant
    // a shot early nor accumulate across ticks.
    if (ai.stingerSide == 0 && nowMillis - ai.lastProjectileMillis > cooldown) {
        ai.lastProjectileMillis =
            nowMillis - cooldown + kStingerWindupMillis + kStingerAimHoldMillis;
    }
    // A burst still owing shots counts as wound up whatever the clock says:
    // the mob is already rear-on with the flower in its sights, and sending
    // it back through a full swing between two shots of the same burst
    // would be a different weapon -- three separate volleys, not a burst.
    const bool winding =
        ai.burstRemaining > 0 ||
        nowMillis - ai.lastProjectileMillis >=
            cooldown - kStingerWindupMillis - kStingerAimHoldMillis;
    // Off the mob's own angle and the bearing, never off `desired`: a mob
    // slowed to a standstill by a web still has a flower to swing about,
    // and a zero desired would hand it to the fallback in steerMob.
    const Vec2 facing = Vec2::fromAngle(
        stingerFacing(bearing, transform.angle, winding, kStingerTurnRate * dt,
                      ai.stingerSide));
    // fireVolley re-checks the cooldown, so a mob that comes round early
    // simply holds the pose until its volley is due.
    if (winding && stingerAimed(bearing, transform.angle)) {
        fireVolley(world, self, type, ai, drive, transform.position, bearing, travel,
                   nowMillis, commands);
    }
    return facing;
}

// ---------------------------------------------------------------------------
// Level of detail
// ---------------------------------------------------------------------------

bool MobAiSystem::stepsThisTick(World& world, Entity self, Vec2 position, Realm realm, Rarity rarity) const {
    // A boss is never off: see the header. It is a few mobs' worth of full-rate
    // AI in exchange for the one class of mob whose behaviour anybody watches
    // from a distance.
    if (fullSimulation_ || alwaysSimulatesAsBoss(world, self, rarity)) return true;
    if (activePlayersIndex_.near(position, realm)) return true;
    return (tick_ + entityIndex(self)) % static_cast<std::uint64_t>(kMobFarStride) == 0;
}

void MobAiSystem::driftUnwatched(World& world, const Terrain& terrain, Entity self,
                                 double nowMillis, double dt) {
    Motion* motion = world.tryGet<Motion>(self);
    if (motion == nullptr) return;

    MobAi* ai = world.tryGet<MobAi>(self);
    const MobType* type = world.tryGet<MobType>(self);
    if (ai == nullptr || type == nullptr || !idleDrifting(world, self, *ai)) {
        // Nothing decided this tick means nothing travelled this tick.
        motion->velocity = Vec2{0, 0};
        return;
    }

    // A mob that has never thought has never been handed the drift machine
    // either; driftPassive() holds it still until its first step equips it.
    const Drive drive = wildDriveFor(type->configIndex, type->rarity);
    // A jumper has no drift, and turning it to the drift's heading would be
    // the one rotation it never makes.
    if (drive.jumps) {
        motion->velocity = Vec2{0, 0};
        return;
    }
    const double slow = slowFactorOf(world, self, nowMillis);
    Transform* transform = world.tryGet<Transform>(self);
    // A roamer keeps roaming rather than dropping into a hop it never makes.
    // No pet comes through here, so this one is always a wild digger.
    if (drive.diggerAi && transform != nullptr) {
        roam(terrain, *transform, *motion, *ai, drive, drive.speed * slow, nowMillis, dt);
    } else {
        driftPassive(world, self, *motion, *ai, drive, slow, nowMillis, dt);
    }

    // The drift's heading IS the mob's facing over there -- the same ungated
    // integrator writes both -- so the angle keeps full rate as well, rather
    // than trailing the heading by up to a stride's worth of ticks.
    if (transform != nullptr) {
        transform->angle = steerFacing(transform->angle, Vec2::fromAngle(ai->wanderAngle),
                                       drive.hideRotation, drive.reversed, kPi);
    }
}

// ---------------------------------------------------------------------------
// One mob
// ---------------------------------------------------------------------------

void MobAiSystem::steerMob(World& world, const Terrain& terrain, const SpatialGrid& grid,
                           Entity self, Transform& transform, Motion& motion, const Body& body,
                           const MobType& type, MobAi& ai, const Drive& drive, double nowMillis,
                           double dt, CommandBuffer& commands, const TargetPlan* plan) {
    // The ten player-speed chasers never read `speed` while pursuing, so the
    // slow has to reach the override as well or a web slows every mob in the
    // game except the ones it is for.
    double factor = slowFactorOf(world, self, nowMillis);
    if (drive.healthScaledSpeed) {
        const auto* health = world.tryGet<Health>(self);
        if (health && health->max > 0.0)
            factor *= 0.55 + 0.45 * clamp(health->current / health->max, 0.0, 1.0);
    }
    const auto* waveEnemy = world.tryGet<WaveEnemy>(self);
    if (waveEnemy && waveEnemy->rushing) factor *= 1.25;
    const double speed = drive.speed * factor * 1.20;
    const double chaseSpeed = drive.chaseSpeed * factor * 1.30;

    Vec2 desired{0, 0};
    // Where the mob points, when that is not simply where it is going. Only a
    // stinger shooter ever separates the two, and it reports a heading already
    // stepped for this tick; for everything else the pursuit branch reports
    // `desired` and nothing below can tell the difference.
    Vec2 facing{0, 0};
    // True when the mob is actively holding a velocity of its own -- a pursuit,
    // weather, a march home. False hands both the velocity and the heading to
    // the idle machines.
    bool driven = false;

    // Ahead of everything else, exactly where the reference tests it: a child
    // dragged too far from the nest that made it abandons what it was chasing,
    // and a tick spent walking home is spent on nothing else.
    if (walkHome(world, self, transform, ai, chaseSpeed, nowMillis, desired, commands)) {
        motion.velocity = drive.gardnMotion ? gardnStep(motion.velocity, desired, dt) : desired;
        transform.angle =
            steerFacing(transform.angle, desired, drive.hideRotation, drive.reversed, kPi);
        return;
    }

    switch (ai.kind) {
    case AiKind::Stationary:
        // Never moves, and the velocity is CLEARED rather than merely left
        // untargeted: easing toward zero would let a nest slide for half a
        // second after a knockback, and a hole that drifts is a hole that ends
        // up inside a wall.
        motion.velocity = Vec2{0, 0};
        ai.target = NULL_ENTITY;
        transform.angle = steerFacing(transform.angle, Vec2{0, 0}, drive.hideRotation,
                                      drive.reversed, kPi);
        return;

    case AiKind::Sandstorm:
        desired = steerSandstorm(world, terrain, grid, self, type, transform, ai, speed, nowMillis, dt);
        driven = true;
        break;

    case AiKind::Passive: {
        if (content().mob(type.configIndex).id == "square" && speed > 0.0) {
            ai.target = NULL_ENTITY;
            desired = {speed, 0.0};
            driven = true;
            break;
        }
        // Baby ants follow a flower carrying an active aggro lure. They stay
        // passive, so losing the lure returns them to their normal idle path.
        if (isBabyAnt(content().mob(type.configIndex)) &&
            realmAggro_[realmIndex(transform.realm)].raised &&
            nowMillis >= ai.aggroSuppressedUntilMillis) {
            const double range = (ai.aggroRange > 0.0 ? ai.aggroRange : kEnemyChaseRange) * 1.30;
            const auto* mods = world.tryGet<PlayerModifiers>(ai.target);
            if (!mods || !aggroRaised(*mods) || !canSenseFlower(world, self, ai.target) ||
                !holdTarget(world, terrain, self, transform.position, transform.realm, ai, range, nowMillis)) {
                ++stats_.targetScans;
                ai.target = acquireTarget(world, terrain, grid, self, transform.position, transform.realm,
                                          range, true, targetScratch_);
                ai.unseenTarget = NULL_ENTITY;
            }
            if (const auto* target = world.tryGet<Transform>(ai.target)) {
                const Vec2 toward = target->position - transform.position;
                desired = toward.normalized() * (chaseSpeed > 0.0 ? chaseSpeed : speed);
                driven = true;
                break;
            }
        }
        ai.target = NULL_ENTITY;
        ai.unseenTarget = NULL_ENTITY;
        break;
    }

    case AiKind::Neutral:
    case AiKind::Hostile:
        driven = steerAggressive(world, terrain, grid, self, type, transform, body, ai, drive,
                                 chaseSpeed, nowMillis, dt, desired, facing, commands, plan);
        break;
    }

    // A digger that loses its target picks a fresh heading to roam on, as
    // gardn's drops to kIdle, rather than finishing the old one.
    if (driven && drive.diggerAi) ai.nextHeadingMillis = 0.0;
    if (ai.blinkLandingMillis > 0.0 && nowMillis >= ai.blinkLandingMillis) {
        ai.blinkLandingMillis = 0.0;
        if (transform.realm == ai.blinkRealm && !world.has<Pet>(self) &&
            !terrain.resolveWall(ai.blinkLanding, body.radius, transform.realm).collided &&
            !terrain.segmentBlocked(transform.position, ai.blinkLanding, transform.realm)) {
            transform.position = ai.blinkLanding;
        }
    } else if (ai.blinkLandingMillis == 0.0 && driven &&
               drive.blinkMillis > 0.0 && !world.has<Pet>(self)) {
        if (ai.nextBlinkMillis == 0.0) ai.nextBlinkMillis = nowMillis + drive.blinkMillis;
        if (nowMillis >= ai.nextBlinkMillis) {
            constexpr double kBlinkWarningMillis = 600.0;
            ai.nextBlinkMillis = nowMillis + drive.blinkMillis;
            const auto* target = world.tryGet<Transform>(ai.target);
            const auto* targetBody = world.tryGet<Body>(ai.target);
            if (target && targetBody && target->realm == transform.realm) {
                const Vec2 approach = (target->position - transform.position).normalized();
                const Vec2 goal = target->position - approach * (body.radius + targetBody->radius + 18.0);
                if (!terrain.resolveWall(goal, body.radius, transform.realm).collided &&
                    !terrain.segmentBlocked(transform.position, goal, transform.realm)) {
                    ai.blinkLanding = goal;
                    ai.blinkRealm = transform.realm;
                    ai.blinkLandingMillis = nowMillis + kBlinkWarningMillis;
                    const Realm realm = transform.realm;
                    const double radius = body.radius;
                    const bool identified = static_cast<bool>(allocateNetId);
                    const std::uint32_t netId = identified ? allocateNetId() : 0;
                    commands.defer([self, goal, realm, radius, identified, netId](World& deferred) {
                        if (!isStanding(deferred, self)) return;
                        const Entity warning = deferred.create();
                        deferred.add<GroundEffectTag>(warning);
                        deferred.add<Transform>(warning, Transform{goal, 0.0, realm});
                        GroundEffect effect;
                        effect.kind = GroundEffectKind::BlinkLanding;
                        effect.owner = self;
                        effect.radius = radius;
                        deferred.add<GroundEffect>(warning, effect);
                        deferred.add<Replicated>(warning, Replicated{net::EntityKind::Effect, 0,
                            static_cast<std::uint16_t>(GroundEffectKind::BlinkLanding), Rarity::Common, 0});
                        if (identified) deferred.add<NetId>(warning, NetId{netId});
                    });
                }
            }
        }
    }

    if (driven && drive.gardnMotion) {
        // `desired` is what gardn's acceleration settles at; the velocity
        // builds into it and keeps its momentum through a turn, so a pursuit
        // arcs round a dodging flower rather than pivoting on the spot.
        motion.velocity = gardnStep(motion.velocity, desired, dt);
        // gardn drops a mob that loses its target to a standing start of the
        // idle clock, so it drifts to a stop and pauses before it hops rather
        // than lurching into whatever phase the clock reached mid-chase.
        if (PassiveMotion* passive = world.tryGet<PassiveMotion>(self)) {
            passive->state = PassiveState::Idle;
            passive->stateStartMillis = nowMillis;
        }
    } else if (driven) {
        motion.velocity = desired;
    } else {
        desired = steerIdle(world, terrain, self, transform, motion, ai, drive, factor * 1.20, nowMillis,
                            dt);
    }

    // Facing follows what the mob is TRYING to do, falling back to what it is
    // actually doing: a mob pinned against a wall or mid-knockback keeps facing
    // its target rather than spinning to face the shove.
    //
    // Adopted outright, with no turn limit: the reference assigns the angle
    // from this tick's movement vector, so a mob that picks a new heading is
    // already pointing along it. Easing there instead leaves the sprite aimed
    // at where the mob used to be going for a third of a second, which is most
    // of a hop and the whole of a turn onto a target that came up behind it.
    // A pursuit's aim outranks both, for the one mob family whose weapon is
    // not at the front. Adopted outright like every other heading -- a stinger
    // shooter's swing is rate-limited where it is computed, a step at a time,
    // rather than by clamping the turn here.
    const bool aimed = facing.lengthSq() > kDirectionEpsilonSq;
    const Vec2 heading = desired.lengthSq() > kDirectionEpsilonSq ? desired : motion.velocity;
    const Vec2 travel = aimed ? facing : heading;
    transform.angle = steerFacing(transform.angle, travel, drive.hideRotation, drive.reversed, kPi);
}

// ---------------------------------------------------------------------------
// Pets
// ---------------------------------------------------------------------------

MobAiSystem::PetPreyTarget MobAiSystem::readPetPrey(const World& world, Entity candidate) {
    const auto* station = world.tryGet<Npc>(candidate);
    const bool dummy = station && station->configIndex < content().mobCount() &&
                       content().mob(station->configIndex).id == "target_dummy";
    if ((!world.has<MobTag>(candidate) && !dummy) || world.has<Pet>(candidate) ||
        !isStanding(world, candidate)) return {};
    const auto* at = world.tryGet<Transform>(candidate);
    if (!at) return {};
    int tier = 0;
    if (const auto* type = world.tryGet<MobType>(candidate)) tier = rarityIndex(type->rarity);
    else if (const auto* replicated = world.tryGet<Replicated>(candidate))
        tier = rarityIndex(replicated->rarity);
    return {candidate, at->position, at->realm, tier, world.has<GhostTag>(candidate)};
}

static double summonRangeBonus(const World& world, const Pet* pet) {
    const auto* mods = pet ? world.tryGet<PlayerModifiers>(pet->owner) : nullptr;
    return mods ? mods->summonRangeBonus : 0.0;
}

MobAiSystem::PetPrey MobAiSystem::acquirePetPrey(const World& world, const Terrain& terrain,
                                                const SpatialGrid& grid, Entity self, Vec2 from,
                                                Realm realm, Entity previous, bool hasOwner,
                                                double range, double nowMillis, TargetScratch& scratch,
                                                bool frozenTargets) const {
    // Every direction around the PET. The owner's screen is a rectangle pinned
    // to the flower, and a summon running ahead of it sat outside the reach it
    // was being measured by; an owned pet therefore scans as far as that screen
    // reaches, from where it actually stands. An ownerless one has only its own
    // range.
    const auto* pet = world.tryGet<Pet>(self);
    const auto* ownerAt = hasOwner && pet ? world.tryGet<Transform>(pet->owner) : nullptr;
    const auto* ownerVisuals = hasOwner && pet ? world.tryGet<PlayerVisuals>(pet->owner) : nullptr;
    const auto* modifiers = ownerAt ? world.tryGet<PlayerModifiers>(pet->owner) : nullptr;
    const double targetScale = modifiers ? modifiers->petTargetRangeScale : 1.0;
    const double rangeBonus = modifiers ? modifiers->summonRangeBonus : 0.0;
    const double ownerReach = kPetOwnerTargetRadius * targetScale + rangeBonus;
    const double ownerReachSq = ownerReach * ownerReach;
    const double searchReach = hasOwner
        ? std::max({range, kPetOwnerTargetRadius, std::hypot(kPetViewHalfWidth, kPetViewHalfHeight)}) * targetScale + rangeBonus
        : range;
    // Stationary holes cannot close a gap beyond their ray reach.
    const double boundedReach = std::min(searchReach, holeTargetLimit(world, self));
    const double reachSq = boundedReach * boundedReach;
    const auto withinLeash = [&](Vec2 position) {
        return !ownerAt || distanceSq(position, ownerAt->position) <= ownerReachSq;
    };

    if (const auto* input = ownerAt ? world.tryGet<PlayerInput>(pet->owner) : nullptr;
        input && nowMillis < input->summonFocusUntilMillis) {
        const auto target = readPetPrey(world, input->summonFocus);
        if (target.entity != NULL_ENTITY && target.realm == realm &&
            (!target.ghost || (ownerVisuals && ownerVisuals->ghostSightTier >= target.tier)) &&
            withinLeash(target.position) && distanceSq(from, target.position) < reachSq &&
            !terrain.segmentBlocked(from, target.position, realm))
            return {target.entity, false};
    }

    // Map training posts are NPCs, not MobTag entities. Keep an established
    // training target while it remains in reach and in the pet's sight.
    if (const auto* npc = world.tryGet<Npc>(previous)) {
        const auto* at = world.tryGet<Transform>(previous);
        if (npc->configIndex < content().mobCount() &&
            content().mob(npc->configIndex).id == "target_dummy" && at && at->realm == realm &&
            isStanding(world, previous) && withinLeash(at->position) && distanceSq(from, at->position) < reachSq &&
            !terrain.segmentBlocked(from, at->position, realm))
            return {previous, false};
    }

    // Scanned every tick rather than held: a pet that keeps a mob only until a
    // better one appears still has to see the field, and the scan is what says
    // whether a rarer one has come into reach.
    // Intersect the pet's reach with the owner's circle before reading candidates.
    const double queryReach = ownerAt
        ? std::min(boundedReach, distance(from, ownerAt->position) + ownerReach)
        : boundedReach;
    grid.query(realm, from, queryReach, scratch.entities, scratch.query);
    auto& candidates = scratch.candidates;
    candidates.clear();
    for (const Entity candidate : scratch.entities) {
        if (candidate == self) continue;
        const auto slot = entityIndex(candidate);
        const auto target = frozenTargets ?
            (slot < petPreyTargets_.size() ? petPreyTargets_[slot] : PetPreyTarget{}) :
            readPetPrey(world, candidate);
        if (target.entity != candidate || target.realm != realm) continue;
        if (target.ghost && (!ownerVisuals || ownerVisuals->ghostSightTier < target.tier)) continue;
        const double gapSq = distanceSq(from, target.position);
        if (!(gapSq < reachSq)) continue;
        const double ownerGapSq = ownerAt ? distanceSq(target.position, ownerAt->position) : gapSq;
        if (ownerAt && !(ownerGapSq <= ownerReachSq)) continue;
        // The highest TIER in reach is the fight; distance decides only between
        // mobs of one tier. A Super across the clearing outranks a common at the
        // pet's feet, and a tier is worth more than any range a pet can have,
        // so one ascending key carries both rules.
        // Guard the flower's nearby fight first, then prefer rarity inside
        // that area. A remote boss cannot pull the pet away from its owner.
        const double ownerGap = std::sqrt(ownerGapSq);
        const double priorityRange = kPetOwnerPriorityRadius +
            (candidate == previous ? kPetRetargetMargin : 0.0);
        const bool nearOwner = ownerAt && ownerGap <= priorityRange;
        double score = ownerGap - target.tier * kPetTargetTierStride;
        if (nearOwner) score -= kPetTargetTierStride * kRarityCount;
        if (candidate == previous) score -= kPetRetargetMargin;
        candidates.push_back(Candidate{candidate, target.position, score});
    }

    // Sight is the PET's: it goes for what it can reach, and a mob behind a
    // wall from it falls to the next in the order.
    const std::size_t rays = std::min<std::size_t>(candidates.size(),
                                                   static_cast<std::size_t>(kTargetLosRayCap));
    // Only this prefix is ever read. Crowded fights shouldn't pay to sort
    // every mob around every pet on each tick.
    std::partial_sort(candidates.begin(), candidates.begin() + rays, candidates.end(),
                      [](const Candidate& a, const Candidate& b) {
                          return a.score != b.score ? a.score < b.score : a.entity < b.entity;
                      });
    for (std::size_t i = 0; i < rays; ++i) {
        if (!terrain.segmentBlocked(from, candidates[i].position, realm)) return {candidates[i].entity, true};
    }
    return {NULL_ENTITY, true};
}

bool MobAiSystem::teleportPetToOwner(const Terrain& terrain, Transform& transform,
                                     Vec2 ownerPosition) {
    // Eight positions around the owner, taken in order, so a pet recovered from
    // behind a wall lands in a predictable place rather than wherever a roll
    // put it.
    for (int i = 0; i < 8; ++i) {
        const Vec2 at = ownerPosition + Vec2::fromAngle(kPi * 0.25 * i, kPetTeleportDistance);
        if (terrain.blocked(at, transform.realm)) continue;
        if (terrain.segmentBlocked(at, ownerPosition, transform.realm)) continue;
        transform.position = at;
        return true;
    }
    // Nothing on the ring was clear: the owner's own tile will do, and if even
    // that is blocked the pet stays where it is and tries again next tick.
    if (!terrain.blocked(ownerPosition, transform.realm)) {
        transform.position = ownerPosition;
        return true;
    }
    return false;
}

// Keep normal sprint catch-up and earned speed bonuses. Do not turn a
// transient launch (stacked bubbles, knockback) into a pet attack dash.
static Vec2 petOwnerVelocity(const World& world, Entity owner, const Motion* motion) {
    if (!motion) return {};
    const auto* mods = world.tryGet<PlayerModifiers>(owner);
    const double cap = kPlayerMaxSpeed * std::max(2.0, mods ? mods->speedScale : 1.0);
    const Vec2 velocity = motion->velocity;
    return velocity.lengthSq() > cap * cap ? velocity.normalized() * cap : velocity;
}

Vec2 MobAiSystem::steerSandstormPet(World& world, const Terrain& terrain, Transform& transform,
                                    MobAi& ai, Entity owner, Vec2 ownerPosition, double speed,
                                    double slow) {
    const Motion* ownerMotion = world.tryGet<Motion>(owner);
    const double ownerSpeed = petOwnerVelocity(world, owner, ownerMotion).length();
    const Vec2 toOwner = ownerPosition - transform.position;
    const double gap = toOwner.length();
    if (gap > kSandstormPetLeash) {
        ai.petReturning = true;
    } else if (gap < kSandstormPetHomeDistance) {
        ai.petReturning = false;
    }

    if (ai.petReturning) {
        // Leashed rather than retired: past the leash it heads straight home,
        // and a wall in the way puts it back on the ring around its owner.
        if (terrain.segmentBlocked(transform.position, ownerPosition, transform.realm)) {
            if (teleportPetToOwner(terrain, transform, ownerPosition)) ai.petReturning = false;
        } else if (speed > 0.0 && gap > 0.0) {
            const double homing =
                std::max(ownerSpeed, kPlayerMaxSpeed) * kSandstormPetReturnSpeedFactor * slow;
            return toOwner * (homing / gap);
        }
        return {};
    }
    if (speed <= 0.0) return {};

    // Restore the moving owner's original escort pace. When the owner
    // stops, let the storm close the remaining gap instead of freezing.
    if (ownerSpeed > kSandstormOwnerMovingSpeed) {
        if (gap > kSandstormPetHomeDistance)
            return toOwner * (std::max(ownerSpeed, kPlayerMaxSpeed) *
                kSandstormPetReturnSpeedFactor * slow / gap);
        return petOwnerVelocity(world, owner, ownerMotion) * kSandstormPetSpeedFactor;
    }
    Vec2 desired{};
    if (gap > kSandstormPetHomeDistance) {
        constexpr double kFollowCorrectionPerSecond = 5.0;
        desired += toOwner * ((gap - kSandstormPetHomeDistance) / gap *
                              kFollowCorrectionPerSecond * slow);
    }
    const double followCap = std::max(ownerSpeed, kPlayerMaxSpeed) * kSandstormPetSpeedFactor;
    const double followSpeed = desired.length();
    if (followSpeed > followCap) desired *= followCap / followSpeed;
    return desired;
}

Vec2 MobAiSystem::volleyInPlace(World& world, Entity self, const MobType& type, MobAi& ai,
                                const Drive& drive, const Transform& transform, Vec2 travel,
                                double nowMillis, double dt, CommandBuffer& commands) {
    if (ai.target == NULL_ENTITY) return Vec2{0, 0};
    const Transform* prey = world.tryGet<Transform>(ai.target);
    if (prey == nullptr) return Vec2{0, 0};
    const Vec2 toPrey = prey->position - transform.position;
    const Body* preyBody = world.tryGet<Body>(ai.target);
    const double preyRadius = preyBody != nullptr ? preyBody->radius : 0.0;
    if (!shotCanReach(toPrey.length(), drive.shotReach, preyRadius)) return Vec2{0, 0};
    if (!drive.stingerShooter) {
        fireVolley(world, self, type, ai, drive, transform.position, toPrey.angle(), travel,
                   nowMillis, commands);
        return Vec2{0, 0};
    }
    if (toPrey.lengthSq() <= kDirectionEpsilonSq) return Vec2{0, 0};
    return stingerVolley(world, self, type, ai, drive, transform, toPrey.angle(), travel,
                         nowMillis, dt, commands);
}

static double petFollowLimit(const World& world, Entity self, const MobAi& ai) {
    return ai.target == NULL_ENTITY ? kPetFollowDistance :
        kPetCombatFollowDistance + summonRangeBonus(world, world.tryGet<Pet>(self));
}

bool MobAiSystem::walkToOwner(World& world, const Terrain& terrain, Entity self,
                              const Transform& transform, MobAi& ai, Vec2 ownerPosition,
                              double returnSpeed, double nowMillis, Vec2& desired) {
    const Vec2 toOwner = ownerPosition - transform.position;
    const double gap = toOwner.length();
    if (!ai.petReturning) {
        if (gap <= petFollowLimit(world, self, ai)) {
            return false;
        }
        // Off the owner's screen. The fight is DROPPED, not paused: a pet that
        // kept it would turn round the moment it got home and walk straight
        // back off the screen after it.
        ai.petReturning = true;
        ai.target = NULL_ENTITY;
        ai.crabPhase = CrabPhase::None;
        ai.petBestGap = gap;
        ai.petProgressMillis = nowMillis;
    }

    if (gap < kPetHomeDistance) {
        ai.petReturning = false;
        // Home, and idling from a standing start, as a nest's escort is.
        if (PassiveMotion* passive = world.tryGet<PassiveMotion>(self)) {
            passive->state = PassiveState::Idle;
            passive->stateStartMillis = nowMillis;
        }
        return false;
    }

    if (gap < ai.petBestGap - kPetProgressStep) {
        ai.petBestGap = gap;
        ai.petProgressMillis = nowMillis;
    } else if (nowMillis - ai.petProgressMillis >= kPetTrappedMillis) {
        // Walls must not reset this clock forever. The petal pass recovers
        // the SAME pet on safe ground, preserving health and its lifetime.
        ai.petRecall = true;
    }

    desired = gap > 0.0 && returnSpeed > 0.0 ? toOwner * (returnSpeed / gap) : Vec2{0, 0};
    return true;
}

void MobAiSystem::steerPet(World& world, const Terrain& terrain, const SpatialGrid& grid,
                           Entity self, Transform& transform, Motion& motion, const Body& body,
                           const MobType& type, MobAi& ai, Entity owner, bool ownerAlive,
                           const Drive& drive, double nowMillis, double dt,
                           CommandBuffer& commands, const PetTargetPlan* plan, Vec2 stormSlot) {
    const double slow = slowFactorOf(world, self, nowMillis);
    const auto* modifiers = ownerAlive ? world.tryGet<PlayerModifiers>(owner) : nullptr;
    const double paceScale = slow * (modifiers ? modifiers->petMoveSpeedScale : 1.0) * world.get<Pet>(self).variantSpeed;
    const double speed = drive.speed * paceScale;
    const double chaseSpeed = drive.chaseSpeed * paceScale;

    // A tamed neutral has nothing left to be neutral ABOUT -- it fights for its
    // owner -- so neutral and hostile run the same pet AI. Passive stays
    // passive, and a sandstorm keeps drifting.
    const bool attacks = drive.ai == AiKind::Hostile || drive.ai == AiKind::Neutral;
    // From the centre, as the wild mob's range is: a pet meets the world with
    // the same point, and its range rides the same ladder as its body.
    const double range = ai.aggroRange > 0.0 ? ai.aggroRange : kEnemyChaseRange;
    const auto acquire = [&](bool hasOwner) {
        const bool planned = hasOwner && plan && plan->prepared && ai.target == plan->previous &&
            transform.position == plan->from && transform.realm == plan->realm;
        const PetPrey prey = planned ? plan->prey :
            acquirePetPrey(world, terrain, grid, self, transform.position, transform.realm,
                           ai.target, hasOwner, range, nowMillis, targetScratch_);
        stats_.targetScans += prey.searched;
        return prey.target;
    };

    Vec2 desired{0, 0};
    Vec2 facing{0, 0};
    // Only the fight below runs; every other branch is doing something else.

    if (!ownerAlive) {
        // Owner dead or gone: wander, straight at the destination.
        ai.target = NULL_ENTITY;
        if (attacks && drive.shoots && speed > 0.0) {
            ai.target = acquire(false);
        }
        if (WanderTarget* wander = world.tryGet<WanderTarget>(self)) {
            desired = wanderToPoint(*wander, transform.position, speed, nowMillis);
        }
        motion.velocity = desired;
        if (desired.lengthSq() > kDirectionEpsilonSq) facing = desired;
        // It still shoots what wanders into range, the way a wild one does.
        const Vec2 aim = volleyInPlace(world, self, type, ai, drive, transform, motion.velocity,
                                       nowMillis, dt, commands);
        if (aim.lengthSq() > kDirectionEpsilonSq) facing = aim;
        transform.angle =
            steerFacing(transform.angle, facing, drive.hideRotation, drive.reversed, kPi);
        return;
    }

    const Transform* ownerTransform = world.tryGet<Transform>(owner);
    if (ownerTransform == nullptr) {
        // An owner with no position is nothing to follow, and a pet left
        // holding last tick's velocity would sail off on its own.
        motion.velocity = Vec2{0, 0};
        return;
    }
    const Vec2 ownerPosition = ownerTransform->position;

    // A cursor that can command this pet takes it out of its own hands: it
    // walks to the owner's pointer and stays there, ahead of the leash, the
    // walk home and its own choice of fight -- all of which are about where
    // the pet should be, and the pointer has answered that. A melee pet hurts
    // what it is walked into, as any pet does on contact; a shooter still
    // fires at what is in reach of where it stands, as an ownerless one does.
    Vec2 pointer;
    if (petPointer(world, owner, type.rarity, ownerPosition, transform.position, pointer)) {
        ai.petReturning = false;
        ai.crabPhase = CrabPhase::None;
        ai.target = NULL_ENTITY;
        if (attacks && drive.shoots) {
            ai.target = acquire(true);
        }
        const Vec2 toPointer = pointer - transform.position;
        const double gap = toPointer.length();
        double pace = std::max(chaseSpeed, speed);
        if (drive.ai == AiKind::Sandstorm && speed > 0.0) {
            const auto* ownerMotion = world.tryGet<Motion>(owner);
            const double ownerSpeed = petOwnerVelocity(world, owner, ownerMotion).length();
            pace = std::max(pace, std::max(ownerSpeed, kPlayerMaxSpeed) * kSandstormPetSpeedFactor * slow);
        }
        // Full pace until it is close, then in proportion, so it settles on
        // the pointer rather than orbiting it.
        desired = gap > 1e-6 && pace > 0.0
                      ? toPointer * (pace * std::min(1.0, gap / kPetPointerSlowDistance) / gap)
                      : Vec2{0, 0};
        motion.velocity = drive.gardnMotion ? gardnStep(motion.velocity, desired, dt) : desired;
        // Released from a standing start, as a pet that walked home is.
        if (PassiveMotion* passive = world.tryGet<PassiveMotion>(self)) {
            passive->state = PassiveState::Idle;
            passive->stateStartMillis = nowMillis;
        }
        facing = volleyInPlace(world, self, type, ai, drive, transform, motion.velocity,
                               nowMillis, dt, commands);
        const bool aimed = facing.lengthSq() > kDirectionEpsilonSq;
        const Vec2 heading = desired.lengthSq() > kDirectionEpsilonSq ? desired : motion.velocity;
        transform.angle = steerFacing(transform.angle, aimed ? facing : heading,
                                      drive.hideRotation, drive.reversed, kPi);
        return;
    }

    if (drive.ai == AiKind::Sandstorm) {
        const Entity previous = ai.target;
        ai.target = NULL_ENTITY;
        desired = steerSandstormPet(world, terrain, transform, ai, owner, ownerPosition, speed,
                                    slow);
        const auto* ownerMotion = world.tryGet<Motion>(owner);
        const bool ownerStill = !ownerMotion || ownerMotion->velocity.lengthSq() <=
            kSandstormOwnerMovingSpeed * kSandstormOwnerMovingSpeed;
        // Start a hunt beside a stationary owner. Finish it even after
        // crossing the escort circle, provided the prey remains in range.
        constexpr double huntRange = 2.0 * kSandstormPetHomeDistance;
        const bool inFormation = stormSlot.lengthSq() > 0.0 &&
            distanceSq(ownerPosition, transform.position) <= huntRange * huntRange;
        const bool readyToHunt = previous != NULL_ENTITY || inFormation ||
                                 desired.lengthSq() <= kDirectionEpsilonSq;
        if (!ai.petReturning && speed > 0.0 && ownerStill && readyToHunt) {
            const auto prey = acquirePetPrey(world, terrain, grid, self, ownerPosition, transform.realm,
                                             previous, false, huntRange,
                                             nowMillis, targetScratch_);
            stats_.targetScans += prey.searched;
            if (const auto* target = world.tryGet<Transform>(prey.target)) {
                const Vec2 toTarget = target->position - transform.position;
                if (!terrain.segmentBlocked(transform.position, target->position, transform.realm)) {
                    ai.target = prey.target;
                    const double stormChaseSpeed = std::max(chaseSpeed,
                        std::max(petOwnerVelocity(world, owner, ownerMotion).length(), kPlayerMaxSpeed) *
                        kSandstormPetSpeedFactor * slow);
                    desired = toTarget.normalized() * stormChaseSpeed;
                }
            }
        }
        // Follow the owner's translation without rotating the slots on every turn.
        // A wall leaves the normal escort steering in charge until the slot is clear.
        if (stormSlot.lengthSq() > 0.0 && !ai.petReturning && ai.target == NULL_ENTITY && speed > 0.0) {
            Vec2 goal = ownerPosition + stormSlot;
            bool blocked = terrain.segmentBlocked(ownerPosition, goal, transform.realm);
            if (blocked) {
                goal = ownerPosition + stormSlot * 0.5;
                blocked = terrain.segmentBlocked(ownerPosition, goal, transform.realm);
            }
            if (!blocked && !terrain.segmentBlocked(transform.position, goal, transform.realm)) {
                const Vec2 delta = goal - transform.position;
                desired = ownerStill ? Vec2{} : petOwnerVelocity(world, owner, ownerMotion);
                if (delta.lengthSq() > 0.01) desired += delta * (5.0 * slow);
                const double cap = std::max(petOwnerVelocity(world, owner, ownerMotion).length(),
                                            kPlayerMaxSpeed) * kSandstormPetSpeedFactor * slow;
                if (desired.lengthSq() > cap * cap) desired = desired.normalized() * cap;
            }
        } else if (ownerStill && !ai.petReturning && ai.target == NULL_ENTITY && speed > 0.0 &&
                   desired.lengthSq() <= kDirectionEpsilonSq &&
                   content().mob(type.configIndex).id != "sandstorm") {
            // Other species sharing this AI retain their original idle spacing.
            constexpr double spacing = 48.0;
            Vec2 push{};
            grid.query(transform.realm, transform.position, spacing, gridScratch_);
            for (const Entity other : gridScratch_) {
                if (self == other || world.has<Dead>(other)) continue;
                const auto* sibling = world.tryGet<Pet>(other);
                const auto* kind = world.tryGet<MobType>(other);
                const auto* at = world.tryGet<Transform>(other);
                if (!sibling || sibling->owner != owner || !kind || !at ||
                    kind->configIndex != world.get<MobType>(self).configIndex) continue;
                const Vec2 away = transform.position - at->position;
                const double distance = away.length();
                if (distance >= spacing) continue;
                // Coincident centres have no normal. Give each a stable bearing.
                const Vec2 direction = distance > 1e-6 ? away * (1.0 / distance)
                    : Vec2::fromAngle(entityIndex(self) * 2.399963229728653, 1.0);
                push += direction * (spacing - distance);
            }
            if (push.lengthSq() > 0.01) {
                Vec2 goal = transform.position + push;
                const Vec2 offset = goal - ownerPosition;
                if (offset.length() > kSandstormPetHomeDistance)
                    goal = ownerPosition + offset.normalized() * kSandstormPetHomeDistance;
                if (!terrain.segmentBlocked(transform.position, goal, transform.realm)) {
                    desired = (goal - transform.position) * 4.0;
                    if (desired.length() > speed) desired = desired.normalized() * speed;
                }
            }
        }
        motion.velocity = desired;
        transform.angle =
            steerFacing(transform.angle, desired, drive.hideRotation, drive.reversed, kPi);
        return;
    }

    // Off the owner's screen, it walks back before anything else: at the pace
    // it would chase at, as a nest's escort marches home.
    const auto* ownerMotion = world.tryGet<Motion>(owner);
    const double followSpeed = std::max(kPlayerMaxSpeed,
        petOwnerVelocity(world, owner, ownerMotion).length()) * kPetFollowSpeedFactor * slow;
    // A pet that cannot move -- a black or a white hole -- holds its ground
    // as the wild one does. Left behind, it makes no progress home, so the
    // trapped clock hands it to the petal pass to set down by its owner.
    const double homeSpeed = anchoredAgainstKnockback(world, content(), self)
                                 ? 0.0
                                 : std::max({chaseSpeed, speed, followSpeed});
    bool driven = walkToOwner(world, terrain, self, transform, ai, ownerPosition,
                              homeSpeed, nowMillis, desired);
    if (!driven) {
        if (attacks) {
            ai.target = acquire(true);
            if (ai.target != NULL_ENTITY) {
                driven = pursueTarget(world, self, type, transform, body, ai, drive, chaseSpeed,
                                      nowMillis, dt, desired, facing, commands);
            } else {
                ai.crabPhase = CrabPhase::None;
            }
        } else {
            ai.target = NULL_ENTITY;
        }
    }

    // And with nothing to do it idles exactly as the wild one does, where it
    // stands, until its owner walks far enough to take it off their screen.
    // The rest is steerMob's tail, for the same reasons.
    if (driven && drive.gardnMotion) {
        motion.velocity = gardnStep(motion.velocity, desired, dt);
        if (PassiveMotion* passive = world.tryGet<PassiveMotion>(self)) {
            passive->state = PassiveState::Idle;
            passive->stateStartMillis = nowMillis;
        }
    } else if (driven) {
        motion.velocity = desired;
    } else {
        desired = steerIdle(world, terrain, self, transform, motion, ai, drive, slow, nowMillis,
                            dt);
    }

    const bool aimed = facing.lengthSq() > kDirectionEpsilonSq;
    const Vec2 heading = desired.lengthSq() > kDirectionEpsilonSq ? desired : motion.velocity;
    transform.angle = steerFacing(transform.angle, aimed ? facing : heading, drive.hideRotation,
                                  drive.reversed, kPi);
}

void MobAiSystem::preparePetTargets(World& world, const Terrain& terrain,
                                    const SpatialGrid& grid, double nowMillis) {
    petTargetPlans_.clear();
    const unsigned limit = workers ? std::min(workerLimit, workers->count()) : 0;
    if (!limit || stepList_.size() < 64) return;
    // This pass follows wild intent. Player owners and wild targets stay
    // still throughout pet intent; volleys and webs are deferred.
    std::fill(petPreyTargets_.begin(), petPreyTargets_.end(), PetPreyTarget{});
    const auto remember = [&](Entity e) {
        const auto target = readPetPrey(world, e);
        if (target.entity == NULL_ENTITY) return;
        const auto slot = entityIndex(e);
        if (slot >= petPreyTargets_.size()) petPreyTargets_.resize(slot + 1);
        petPreyTargets_[slot] = target;
    };
    Query<MobTag, Transform>{world}.each([&](Entity e, MobTag&, Transform&) { remember(e); });
    Query<Npc, Transform>{world}.each([&](Entity e, Npc&, Transform&) { remember(e); });
    constexpr std::size_t batchSize = 8;
    petTargetPlans_.resize(stepList_.size());
    workerTargetScratch_.resize(limit + 1);
    workers->run((stepList_.size() + batchSize - 1) / batchSize, limit,
                 [&](std::size_t batch, unsigned lane) {
        auto& scratch = workerTargetScratch_[lane];
        const auto end = std::min((batch + 1) * batchSize, stepList_.size());
        for (auto index = batch * batchSize; index < end; ++index) {
            const Entity self = stepList_[index];
            const auto* pet = world.tryGet<Pet>(self);
            if (!pet || !world.has<PlayerTag>(pet->owner) || !isStanding(world, pet->owner) ||
                world.has<Dead>(self)) continue;
            const auto* segment = world.tryGet<BodySegment>(self);
            if (segment && !segment->head) continue;
            const auto* owner = world.tryGet<Transform>(pet->owner);
            if (!owner) continue;
            const auto& type = *world.tryGet<MobType>(self);
            if (type.configIndex >= content().mobCount()) continue;
            const auto kind = content().mob(type.configIndex).ai;
            if (kind != AiKind::Hostile && kind != AiKind::Neutral) continue;
            const auto& at = *world.tryGet<Transform>(self);
            const auto& ai = *world.tryGet<MobAi>(self);
            const double leash = ai.petReturning ? kPetHomeDistance : petFollowLimit(world, self, ai);
            if (distanceSq(owner->position, at.position) > leash * leash) continue;
            const double range = ai.aggroRange > 0.0 ? ai.aggroRange : kEnemyChaseRange;
            auto& plan = petTargetPlans_[index];
            plan = {ai.target, at.position, at.realm,
                acquirePetPrey(world, terrain, grid, self, at.position, at.realm, ai.target, true,
                               range, nowMillis, scratch, true), true};
        }
    });
}

// Assign stable bearings once per tick, independently of query order or proximity.
static std::vector<Vec2> sandstormSlots(const World& world, const std::vector<Entity>& pets,
                                        std::uint16_t config) {
    struct Member {
        std::size_t index;
        Entity owner;
        Realm realm;
    };
    std::vector<Member> members;
    for (std::size_t i = 0; i < pets.size(); ++i) {
        const Entity e = pets[i];
        const auto* type = world.tryGet<MobType>(e);
        if (!type || type->configIndex != config || world.has<Dead>(e)) continue;
        const auto* pet = world.tryGet<Pet>(e);
        const auto* at = world.tryGet<Transform>(e);
        if (pet && at) members.push_back({i, pet->owner, at->realm});
    }
    if (members.size() < 2) return {};
    std::sort(members.begin(), members.end(), [&](const Member& a, const Member& b) {
        if (a.owner != b.owner) return entityIndex(a.owner) < entityIndex(b.owner);
        if (a.realm != b.realm) return a.realm < b.realm;
        return entityIndex(pets[a.index]) < entityIndex(pets[b.index]);
    });
    std::vector<Vec2> slots(pets.size());
    for (std::size_t first = 0, end; first < members.size(); first = end) {
        end = first + 1;
        while (end < members.size() && members[end].owner == members[first].owner &&
               members[end].realm == members[first].realm) ++end;
        const auto count = end - first;
        if (count < 2) continue;
        const double radius = count <= 5 ? 160.0 : 190.0;
        for (auto i = first; i < end; ++i)
            slots[members[i].index] = Vec2::fromAngle(2.0 * kPi * (i - first) / count, radius);
    }
    return slots;
}

void MobAiSystem::steerPets(World& world, const Terrain& terrain, const SpatialGrid& grid,
                            double nowMillis, double dt, CommandBuffer& commands) {
    // Deliberately not LOD-gated: a pet belongs to a player, and a player is by
    // definition somewhere someone is looking.
    pets_.collect(stepList_);
    bool assignedStorms = false;
    std::vector<Vec2> stormSlots;
    preparePetTargets(world, terrain, grid, nowMillis);
    for (std::size_t index = 0; index < stepList_.size(); ++index) {
        const Entity self = stepList_[index];
        if (!world.isAlive(self) || world.tryGet<Dead>(self) != nullptr) continue;

        // A summoned centipede's body is carried by the chain pass, exactly as
        // a wild one's is; only the head steers.
        const BodySegment* segment = world.tryGet<BodySegment>(self);
        if (segment != nullptr && !segment->head) continue;

        const MobType* type = world.tryGet<MobType>(self);
        const Pet* pet = world.tryGet<Pet>(self);
        if (type == nullptr || pet == nullptr) continue;
        Drive drive = driveFor(type->configIndex, type->rarity);
        if (drive.shoots) {
            const auto& config = content().mob(type->configIndex);
            if (config.id == "void_black_hole" || config.id == "void_white_hole" ||
                config.id == "void_zatan") {
                // Use the authored reach for both targeting and flight. Zatan
                // volleys otherwise linger for over a minute at high tiers.
                drive.shotReach = std::min(drive.shotReach, config.projectile.distance);
            }
        }
        const Entity owner = pet->owner;
        const bool ownerAlive = isStanding(world, owner);

        // Structural, so it happens before any component pointer is taken: only
        // an ownerless pet needs somewhere to walk to.
        if (!ownerAlive && !world.has<WanderTarget>(self)) world.add<WanderTarget>(self);
        // The same kit a wild one is handed: the idle machine it hops on, and
        // a spider's webs or a bumble bee's pollen, laid on its owner's side.
        equipBehaviour(world, self, drive, nowMillis);

        Transform* transform = world.tryGet<Transform>(self);
        Motion* motion = world.tryGet<Motion>(self);
        const Body* body = world.tryGet<Body>(self);
        const MobType* kind = world.tryGet<MobType>(self);
        MobAi* ai = world.tryGet<MobAi>(self);
        if (transform == nullptr || motion == nullptr || body == nullptr || kind == nullptr ||
            ai == nullptr) {
            continue;
        }

        if (!assignedStorms && drive.ai == AiKind::Sandstorm &&
            content().mob(kind->configIndex).id == "sandstorm") {
            stormSlots = sandstormSlots(world, stepList_, kind->configIndex);
            assignedStorms = true;
        }
        const auto* plan = petTargetPlans_.empty() ? nullptr : &petTargetPlans_[index];
        steerPet(world, terrain, grid, self, *transform, *motion, *body, *kind, *ai, owner,
                 ownerAlive, drive, nowMillis, dt, commands, plan,
                 stormSlots.empty() ? Vec2{} : stormSlots[index]);
        if (drive.laysWeb) layWeb(world, self, nowMillis, commands);
        if (drive.dropsProjectile) dropProjectile(world, self, nowMillis, commands);
    }
}

// ---------------------------------------------------------------------------
// Segmented bodies
// ---------------------------------------------------------------------------

void MobAiSystem::repairChains(World& world) {
    followerOf_.clear();
    chainHeads_.clear();

    severedPets_.clear();
    segments_.each([&](Entity self, BodySegment& segment, Transform&) {
        if (segment.ahead != NULL_ENTITY &&
            (!world.isAlive(segment.ahead) || world.tryGet<Dead>(segment.ahead) != nullptr)) {
            // A summoned chain is one pet: a piece cut off it -- or left behind
            // by a head that was recalled -- goes with the cut rather than
            // running off as a stray pet no egg owns. Destroyed, not killed,
            // after the walk; the piece behind it follows next tick.
            if (world.has<Pet>(self)) {
                severedPets_.push_back(self);
                return;
            }
            // Cut in half: the piece behind the wound becomes its own animal.
            // Entity handles carry a generation, so a recycled slot reads as
            // dead here rather than splicing an unrelated mob into the chain.
            segment.ahead = NULL_ENTITY;
            ++stats_.promotions;
        }
        // `head` is derived, never trusted: the link is the truth and the flag
        // is a cache of it for everyone downstream.
        segment.head = segment.ahead == NULL_ENTITY;
        if (segment.head) {
            chainHeads_.push_back(self);
            return;
        }
        if (!followerOf_.emplace(segment.ahead, self).second) {
            // Two segments claiming the same leader would make the chain a
            // tree. The first keeps the link; this one starts a chain of its own.
            segment.ahead = NULL_ENTITY;
            segment.head = true;
            chainHeads_.push_back(self);
            ++stats_.promotions;
        }
    });
    // The rest of a severed piece goes with it in the same tick. Left for the
    // next, the segments behind it would reach followChains' cycle sweep with
    // no walked head ahead of them and be promoted instead.
    for (bool grew = !severedPets_.empty(); grew;) {
        grew = false;
        segments_.each([&](Entity self, BodySegment& segment, Transform&) {
            if (segment.ahead == NULL_ENTITY) return;
            const auto has = [&](Entity e) {
                return std::find(severedPets_.begin(), severedPets_.end(), e) != severedPets_.end();
            };
            if (has(segment.ahead) && !has(self)) {
                severedPets_.push_back(self);
                grew = true;
            }
        });
    }
    for (const Entity severed : severedPets_) world.destroy(severed);
}

void MobAiSystem::followChains(World& world, const Terrain& terrain,
                               const std::vector<RealmPoint>& activePlayers) {
    visited_.clear();

    for (const Entity head : chainHeads_) {
        const Transform* headTransform = world.tryGet<Transform>(head);
        // The chain is still WALKED when nobody is near -- only the placement
        // is skipped. Walking is what marks the segments visited, and a segment
        // the walk never reached is indistinguishable from one in a cycle.
        //
        // Placement rides the HEAD's stride, so the body moves on exactly the
        // ticks the head did. The reference places every segment every tick and
        // gets the same positions out of it, because a follower re-placed
        // against a head that has not moved lands where it already was.
        const MobType* headType = world.tryGet<MobType>(head);
        const bool active =
            headTransform != nullptr && headType != nullptr &&
            stepsThisTick(world, head, headTransform->position, headTransform->realm, headType->rarity);

        visited_.insert(head);
        Entity ahead = head;
        for (;;) {
            const auto link = followerOf_.find(ahead);
            if (link == followerOf_.end()) {
                if (BodySegment* tail = world.tryGet<BodySegment>(ahead)) tail->behind = NULL_ENTITY;
                break;
            }
            const Entity self = link->second;
            if (!visited_.insert(self).second) {
                // A cycle in the follower graph. Walking it spins the tick at
                // 100% CPU, which stops the server logging as well as serving,
                // so the link is cut instead of followed.
                if (BodySegment* looped = world.tryGet<BodySegment>(self)) {
                    looped->ahead = NULL_ENTITY;
                    looped->head = true;
                    ++stats_.promotions;
                }
                break;
            }
            if (BodySegment* leader = world.tryGet<BodySegment>(ahead)) leader->behind = self;
            if (active) placeFollower(world, terrain, self, ahead);
            ahead = self;
        }
    }

    // Anything still naming a live leader that no walk reached sits in a cycle
    // with no head at all, so there is no root to have started from. Promote it
    // and next tick has one.
    segments_.each([&](Entity self, BodySegment& segment, Transform&) {
        if (segment.ahead == NULL_ENTITY) return;
        if (visited_.count(self) != 0) return;
        segment.ahead = NULL_ENTITY;
        segment.head = true;
        ++stats_.promotions;
    });
}

void MobAiSystem::placeFollower(World& world, const Terrain& terrain, Entity self, Entity ahead) {
    const Transform* leader = world.tryGet<Transform>(ahead);
    Transform* transform = world.tryGet<Transform>(self);
    const BodySegment* segment = world.tryGet<BodySegment>(self);
    if (leader == nullptr || transform == nullptr || segment == nullptr) return;

    const Body* body = world.tryGet<Body>(self);
    const double radius = body != nullptr ? body->radius : 0.0;
    const double spacing = segment->spacing > 0.0 ? segment->spacing : radius * kSegmentSpacingPerRadius;

    const Vec2 back = transform->position - leader->position;
    // Exactly coincident with its leader there is no trailing direction left to
    // keep, so the chain unfolds behind the leader's facing rather than
    // dividing by zero and placing the segment at NaN.
    const Vec2 direction = back.lengthSq() > kDirectionEpsilonSq
                               ? back.normalized()
                               : Vec2::fromAngle(leader->angle + kPi);

    // A segment lives in its leader's space, whatever it was born into.
    transform->realm = leader->realm;
    const Vec2 placed = terrain.resolveLinkedCircle(leader->position, direction * spacing,
                                                   kMobWallRadius, leader->realm);
    transform->position = placed;
    // The follower is carried, not driven. Leaving a velocity on it would have
    // the movement phase integrate it a second time this tick.
    if (Motion* motion = world.tryGet<Motion>(self)) motion->velocity = Vec2{0, 0};

    Drive drive;
    if (const MobType* type = world.tryGet<MobType>(self)) drive = driveFor(type->configIndex, type->rarity);

    // A segment points ALONG its joint, with no turn limit: there is no inertia
    // here to justify a lag, and a segment lagging its own link is exactly what
    // makes a centipede look broken.
    const Vec2 forward = leader->position - placed;
    transform->angle = steerFacing(transform->angle, forward, drive.hideRotation, drive.reversed, kPi);
}

// ---------------------------------------------------------------------------
// Nests
// ---------------------------------------------------------------------------

void MobAiSystem::pruneBroods(World& world) {
    // Deliberately not LOD-gated: SpawnSystem::runNests, which is what spawns
    // escorts, counts this list against maxAlive wherever the nest stands.
    nests_.each([&](Entity self, Spawner& nest, Transform&, MobType&) {
        // Pruned unconditionally, and of corpses as well as of the gone: a
        // nest that went on counting corpses would hold a slot for every
        // escort that died this tick. runNests' own pass, later in the tick,
        // drops only children that no longer exist, and a corpse still does
        // until the reaper has run.
        std::size_t kept = 0;
        for (const Entity child : nest.children) {
            if (world.isAlive(child) && world.tryGet<Dead>(child) == nullptr) {
                nest.children[kept++] = child;
            }
        }
        nest.children.resize(kept);

        if (world.tryGet<Dead>(self) != nullptr) {
            // The nest is dying; its escorts are not. They were spawned into
            // the world and go on living without it, so the list is RELEASED
            // rather than destroyed.
            nest.children.clear();
        }
    });
}

// ---------------------------------------------------------------------------
// Ammunition rings
// ---------------------------------------------------------------------------

void MobAiSystem::fireRingPetal(World& world, Entity self, const PetalRingSpec& spec,
                                const MobType& type, Vec2 from, double orbit, double seedRadius,
                                Realm realm, double aim, CommandBuffer& commands) {
    const ContentRegistry& registry = content();

    // Graded at the SHOOTER's tier, not at the tier the ring's config names,
    // for the reason fireVolley states: an apex dandelion sheds apex seeds.
    const PetalStats ammo = registry.petalStats(spec.petalIndex, type.rarity);

    VolleyShot shot;
    // The seed leaves at THE SIZE IT WAS ON THE RING, which is the whole point
    // of a ring that is ammunition: the player watches a particular seed go,
    // and a shot that were half the size of the thing that vanished would read
    // as a different object entirely.
    //
    // So NOT fireVolley's calibre ladder (the ammunition petal's `size` over
    // kProjectileSizeDivisor). That ladder answers "how big is a missile this
    // mob throws"; here the answer is already on the mob, drawn and collided
    // with, and it is `hitScale`. The two disagreed by a factor of two.
    shot.radius = std::max(1.0, seedRadius);
    // `shotSpeed` is what a seed sheds at, at every tier -- the same rule
    // fireVolley now follows: the file is the only authority on how fast
    // anything travels, and a seed that is bigger because its dandelion is
    // bigger is not thereby a faster seed.
    //
    // Other ring weapons retain their authored tier scaling. Dandelion seeds
    // keep the stated range at every tier, so large plants do not shed shots
    // across the map for many times the configured lifetime.
    const std::size_t tier =
        static_cast<std::size_t>(ladderIndex(clampRarity(rarityIndex(type.rarity))));
    const double tierScale = kMobSizeScale[tier] / kProjectileReachReferenceScale;
    const double speed = spec.shotSpeed > 0.0 ? spec.shotSpeed : kDefaultProjectileSpeed;
    shot.speed = speed;
    const double reach = spec.shotDistance > 0.0 ? spec.shotDistance : kDefaultRingShotDistance;
    shot.distance = registry.mob(type.configIndex).id == "dandelion" ? reach : reach * tierScale;
    shot.angle = wrapAngle(aim);
    // Off the RING, not off the centre: the seed is a petal that was orbiting
    // out there, and a shot born in the middle of the body reads as the mob
    // spitting rather than as the ring losing one.
    shot.from = from + Vec2::fromAngle(shot.angle, orbit);
    shot.realm = realm;
    shot.damage = ammo.damage;
    if (const auto* summoned = world.tryGet<Pet>(self)) shot.damage *= summoned->damageTalentScale;
    shot.health = ammo.breakable && ammo.health > 0.0 ? ammo.health : kProjectileDefaultHealth;
    shot.owner = self;
    // A wild mob answers for its own shot. A dandelion summoned as somebody's
    // pet credits its owner, exactly as fireVolley does.
    const Pet* pet = world.tryGet<Pet>(self);
    shot.creditTo = pet != nullptr ? pet->owner : self;
    const Faction* own = world.tryGet<Faction>(self);
    shot.faction = own != nullptr ? *own : Faction{Team::Hostiles, false};
    // The seed carries the petal's own riders -- which for a dandelion is the
    // healing lockout -- because combat resolves them from this index and the
    // tier it was fired at. Nothing has to be stamped on the shot for that.
    shot.petalIndex = spec.petalIndex;
    shot.rarity = type.rarity;
    shot.identified = static_cast<bool>(allocateNetId);
    shot.netId = shot.identified ? allocateNetId() : 0;
    commands.defer([shot](World& deferred) { spawnShot(deferred, shot); });
}

void MobAiSystem::tickPetalRings(World& world, CommandBuffer& commands) {
    // Orphans first, and from the SEED's side.
    //
    // A seed is a piece of an animal and goes when the animal does -- but the
    // animal cannot be relied on to say so. It leaves by two roads: it DIES,
    // which tags it Dead and excludes it from every query below (including the
    // ring walk that would have torn its seats down), and it DESPAWNS, which
    // destroys it outright with no tag at all and no chance to run anything.
    // A ring cleaned up by its owner leaks on both, and a leaked seat is a
    // hitbox standing in an empty field, damaging and being drawn, for the
    // rest of the server's life.
    //
    // Asking the seed to watch its owner is the only arrangement that survives
    // a teardown path nobody remembered to hook -- including one added later.
    seeds_.collect(seedList_);
    for (const Entity seed : seedList_) {
        const MobRingPetal* petal = world.tryGet<MobRingPetal>(seed);
        if (petal == nullptr) continue;
        const bool ownerExists = world.isAlive(petal->mob);
        if (ownerExists && world.tryGet<Dead>(petal->mob) == nullptr) continue;
        // The seed leaves the way its mob left. A mob that DIED is marked and
        // reaped, and the reaper announces it, so the ring pops with the body
        // it was part of. A mob that DESPAWNED was destroyed with nothing said
        // about it -- it is scenery being recycled, not a kill -- so its seeds
        // go just as quietly rather than throwing ten death puffs across an
        // empty field.
        if (ownerExists) world.add<Dead>(seed);
        else commands.destroy(seed);
    }

    // Collected rather than walked in place: marking a seed Dead and queueing
    // a shot both change the world under an each().
    rings_.collect(stepList_);
    for (const Entity self : stepList_) {
        MobPetalRing* ring = world.tryGet<MobPetalRing>(self);
        if (ring == nullptr || ring->seats.empty()) continue;

        // `rings_` excludes Dead, so anything here is a live animal.
        const Transform* transform = world.tryGet<Transform>(self);
        const MobType* type = world.tryGet<MobType>(self);
        if (transform == nullptr || type == nullptr) continue;

        // Sweep first, and unconditionally. A seed is an entity like any
        // other: a flower's petals can break it, and the reaper destroys it
        // without telling this system. A seat still naming a corpse would be
        // placed, shot and counted forever.
        for (std::size_t i = 0; i < ring->seats.size(); ++i) {
            const Entity seed = ring->seats[i];
            if (seed == NULL_ENTITY) continue;
            if (!world.isAlive(seed) || world.tryGet<Dead>(seed) != nullptr) {
                ring->seats[i] = NULL_ENTITY;
                continue;
            }
            // Carried, not eased: the seat is a rigid offset from the mob, so
            // the ring follows the body exactly rather than trailing it.
            if (Transform* at = world.tryGet<Transform>(seed)) {
                at->position = transform->position + ring->seat(i);
                at->angle = ring->bearing(i);
                at->realm = transform->realm;
            }
        }

        if (ring->pending <= 0) continue;

        // ONE seed per tick however many hits landed. A ring meeting a flower
        // is thirty contacts a second, and paying every one of them off in the
        // tick it arrived would empty a ten-petal dandelion in a third of a
        // second and put ten shots on the same pixel.
        //
        // The outermost live seat goes first, so a ring empties in a readable
        // order instead of at random.
        std::size_t seat = ring->seats.size();
        for (std::size_t i = ring->seats.size(); i-- > 0;) {
            if (ring->seats[i] != NULL_ENTITY) { seat = i; break; }
        }
        if (seat == ring->seats.size()) {
            // A bald dandelion owes nothing, and nothing grows back, so the
            // debt is dropped rather than carried for a magazine that will
            // never be refilled.
            ring->pending = 0;
            continue;
        }
        --ring->pending;

        // The seed leaves along the bearing it was SITTING on, which is also
        // the way it was drawn facing: a dandelion sprays outward rather than
        // aiming, and the seat the player watched empty is the one that flew.
        const Entity seed = ring->seats[seat];
        const double aim = wrapAngle(ring->bearing(seat));
        ring->seats[seat] = NULL_ENTITY;
        // The seat's own entity is retired and a projectile takes its place.
        // Not the same object promoted: a seed on the ring is a body that
        // collides and breaks, and a shot is a body that flies, penetrates and
        // expires. One set of components cannot be both without a flag on
        // every pass that walks either.
        if (world.isAlive(seed)) world.add<Dead>(seed);

        const PetalRingSpec& spec = content().mob(type->configIndex).petalRing;
        fireRingPetal(world, self, spec, *type, transform->position, ring->orbit,
                      ring->seedRadius, transform->realm, aim, commands);
    }
}

// ---------------------------------------------------------------------------
// The tick
// ---------------------------------------------------------------------------

void MobAiSystem::prepareTargets(const World& world, const Terrain& terrain, const SpatialGrid& grid,
                                 double nowMillis) {
    targetPlans_.clear();
    const unsigned limit = workers ? std::min(workerLimit, workers->count()) : 0;
    if (!limit || stepList_.size() < 128) return;

    // Sandstorms can change a flower's position during the ordered wild-mob
    // pass. Those realms must keep using the live target checks.
    std::array<bool, kMaxRealms> movingTargets{};
    for (Entity self : stepList_) {
        const auto* ai = world.tryGet<MobAi>(self);
        if (ai && ai->kind == AiKind::Sandstorm && !world.has<Dead>(self))
            movingTargets[realmIndex(world.tryGet<Transform>(self)->realm)] = true;
    }

    constexpr std::size_t batchSize = 32;
    targetPlans_.resize(stepList_.size());
    workerTargetScratch_.resize(limit + 1);
    workers->run((stepList_.size() + batchSize - 1) / batchSize, limit,
                 [&](std::size_t batch, unsigned lane) {
        auto& scratch = workerTargetScratch_[lane];
        const auto end = std::min((batch + 1) * batchSize, stepList_.size());
        for (auto index = batch * batchSize; index < end; ++index) {
            const Entity self = stepList_[index];
            const auto* ai = world.tryGet<MobAi>(self);
            if (!ai || ai->sleeping || (ai->kind != AiKind::Hostile && ai->kind != AiKind::Neutral) ||
                world.has<Dead>(self) || world.has<HoleTether>(self)) continue;
            const auto* segment = world.tryGet<BodySegment>(self);
            if (segment && !segment->head) continue;
            const auto& at = *world.tryGet<Transform>(self);
            const auto realm = realmIndex(at.realm);
            if (movingTargets[realm] || (ai->kind == AiKind::Neutral && !realmAggro_[realm].raised))
                continue;
            if (!fullSimulation_ && ai->target == NULL_ENTITY &&
                !alwaysSimulatesAsBoss(world, self, world.tryGet<MobType>(self)->rarity) &&
                !activePlayersIndex_.near(at.position, at.realm, scratch.proximity) &&
                (tick_ + entityIndex(self)) % static_cast<std::uint64_t>(kMobFarStride) != 0) continue;

            auto& plan = targetPlans_[index];
            const double range = (ai->aggroRange > 0.0 ? ai->aggroRange : kEnemyChaseRange) * 1.30;
            const bool petTarget = world.has<Pet>(ai->target);
            if (world.has<PlayerTag>(ai->target) || petTarget) {
                MobAi copy = *ai;
                plan.checked = ai->target;
                plan.retained = canSenseFlower(world, self, ai->target) &&
                    holdTarget(world, terrain, self, at.position, at.realm, copy, range, nowMillis);
                plan.unseen = copy.unseenTarget;
                plan.unseenSince = copy.unseenSinceMillis;
            }
            if (ai->target == NULL_ENTITY || (plan.checked != NULL_ENTITY && !plan.retained) ||
                (ai->kind == AiKind::Hostile && petTarget)) {
                plan.acquired = acquireTarget(world, terrain, grid, self, at.position, at.realm,
                                              range, ai->kind == AiKind::Neutral, scratch);
                plan.scanned = true;
                if (ai->kind == AiKind::Hostile && plan.acquired == NULL_ENTITY &&
                    (ai->target == NULL_ENTITY || (plan.checked != NULL_ENTITY && !plan.retained))) {
                    plan.acquiredPet = acquirePetTarget(world, terrain, self, at.position, at.realm, range,
                                                        scratch);
                    plan.petScanned = true;
                }
            }
        }
    });
}

bool MobAiSystem::validSilverfishLoad(World& world, Entity fish,
                                          const SilverfishLoad& load) const {
    const auto valid = [&](Entity e, const char* id, Rarity rarity) {
        const auto* type = world.tryGet<MobType>(e);
        const auto* at = world.tryGet<Transform>(e);
        const auto* hp = world.tryGet<Health>(e);
        const auto* ai = world.tryGet<MobAi>(e);
        return world.isAlive(e) && type && at && hp && hp->alive() && ai &&
            !ai->sleeping && !world.has<Dead>(e) && !world.has<Pet>(e) &&
            type->configIndex < content().mobCount() && content().mob(type->configIndex).id == id &&
            type->rarity == rarity && at->realm == load.realm && world.has<Body>(e);
    };
    if (!valid(fish, "silverfish", load.fishRarity) || !valid(load.bag, "garbage", load.bagRarity)) return false;
    const auto* stableId = world.tryGet<NetId>(load.bag);
    if (!stableId || !stableId->value) return false;
    const auto& at = world.get<Transform>(fish);
    const double reach = world.get<Body>(fish).radius + world.get<Body>(load.bag).radius + 96.0;
    return distanceSq(at.position, load.lastCarrierAt) <= 600.0 * 600.0 &&
        distanceSq(at.position, world.get<Transform>(load.bag).position) <= reach * reach;
}

void MobAiSystem::steerSilverfish(World& world, const Terrain& terrain,
                                  const SpatialGrid& grid, const SpatialGrid& playerTargets,
                                  double nowMillis, double dt) {
    // A bag can be pursued or carried by one fish at a time.
    for (auto it = silverfishLoads_.begin(); it != silverfishLoads_.end();) {
        if (!validSilverfishLoad(world, it->first, it->second)) it = silverfishLoads_.erase(it);
        else ++it;
    }
    std::unordered_set<Entity> claimed;
    for (const auto& row : silverfishLoads_) claimed.insert(row.second.bag);
    constexpr double kBagReach = 900.0;
    constexpr double kHomeArrival = 64.0;
    const auto silverfish = content().mobIndex("silverfish");
    if (silverfish == kInvalidIndex) return;
    for (const Entity fish : stepList_) {
        const auto* type = world.tryGet<MobType>(fish);
        if (!type || type->configIndex != silverfish) continue;
        auto* at = world.tryGet<Transform>(fish);
        auto* motion = world.tryGet<Motion>(fish);
        auto* brain = world.tryGet<MobAi>(fish);
        const auto* hp = world.tryGet<Health>(fish);
        if (!at || !motion || !brain || !hp || !hp->alive() || brain->sleeping ||
            world.has<Dead>(fish) || world.has<Pet>(fish)) continue;
        const double speed = wildDriveFor(type->configIndex, type->rarity).chaseSpeed *
                             slowFactorOf(world, fish, nowMillis);
        auto load = silverfishLoads_.find(fish);
        Entity bag = load == silverfishLoads_.end() ? NULL_ENTITY : load->second.bag;
        const auto* home = world.tryGet<SilverfishHome>(fish);
        const Vec2 homeward = home ? home->position - at->position : Vec2{};
        const double homeDistanceSq = homeward.lengthSq();
        const double radius = world.get<Body>(fish).radius;
        const auto* map = worldMaps ? worldMaps->forRealm(at->realm) : nullptr;
        const bool sewers = world.has<WaveEnemy>(fish) || (map && map->templateId() == "sewers");
        const double bagReach = sewers ? 500.0 : kBagReach;
        const bool mustReturn = !sewers && home && bag == NULL_ENTITY && homeDistanceSq > kBagReach * kBagReach &&
            !terrain.segmentBlocked(at->position, home->position, at->realm) &&
            !trainingSegmentBlocked(trainingZones_, at->realm, at->position, home->position, radius);
        if (bag == NULL_ENTITY && !mustReturn) {
            grid.query(at->realm, at->position, bagReach, gridScratch_);
            double best = bagReach * bagReach;
            for (Entity e : gridScratch_) {
                // The shared body grid also contains rings and other
                // non-targets. Keep the same eligibility as the prey list.
                if (!world.has<MobTag>(e) && !world.has<Npc>(e) && !world.has<PlayerTag>(e)) continue;
                const auto* other = world.tryGet<MobType>(e);
                const auto* pos = world.tryGet<Transform>(e);
                const auto* health = world.tryGet<Health>(e);
                const auto* stableId = world.tryGet<NetId>(e);
                const auto* bagAi = world.tryGet<MobAi>(e);
                if (!stableId || !stableId->value || !other || !pos || !health || !health->alive() ||
                    !bagAi || bagAi->sleeping || world.has<Dead>(e) ||
                    world.has<Pet>(e) || claimed.count(e) || !world.has<Body>(e) ||
                    pos->realm != at->realm || (!sewers && other->rarity != type->rarity) ||
                    other->configIndex >= content().mobCount() || content().mob(other->configIndex).id != "garbage") continue;
                const double gap = distanceSq(at->position, pos->position);
                if ((gap < best || (gap == best && bag == NULL_ENTITY)) &&
                    !trainingSegmentBlocked(trainingZones_, at->realm, at->position, pos->position, radius) &&
                    !terrain.segmentBlocked(at->position, pos->position, at->realm)) {
                    bag = e; best = gap;
                }
            }
            if (bag != NULL_ENTITY) {
                const double touch = world.get<Body>(fish).radius + world.get<Body>(bag).radius + 12.0;
                if (best <= touch * touch) {
                    silverfishLoads_[fish] = {bag, type->rarity, world.get<MobType>(bag).rarity,
                                             at->realm, at->position};
                    claimed.insert(bag);
                    load = silverfishLoads_.find(fish);
                }
            }
        }
        const bool carrying = load != silverfishLoads_.end();
        Vec2 desired{};
        brain->target = NULL_ENTITY;
        if (carrying || (sewers ? bag == NULL_ENTITY : realmAggro_[realmIndex(at->realm)].raised)) {
            ++stats_.targetScans;
            brain->target = acquireTarget(world, terrain, playerTargets, fish, at->position, at->realm,
                                          900.0, !carrying && !sewers, targetScratch_, radius);
        }
        if (brain->target != NULL_ENTITY) {
            desired = world.get<Transform>(brain->target).position - at->position;
        } else if (mustReturn) {
            desired = homeward;
        } else if (!carrying && bag != NULL_ENTITY) {
            claimed.insert(bag);
            desired = world.get<Transform>(bag).position - at->position;
        } else if (!carrying && !sewers) {
            Entity player = NULL_ENTITY; double best = 900.0 * 900.0;
            playerTargets.query(at->realm, at->position, 900.0, gridScratch_);
            for (Entity e : gridScratch_) {
                const auto* pos = world.tryGet<Transform>(e);
                const auto* health = world.tryGet<Health>(e);
                if (!world.has<PlayerTag>(e) || isTrainingProtected(world,e) || !pos || !health || !health->alive() ||
                    world.has<Dead>(e) || pos->realm != at->realm) continue;
                const double gap = distanceSq(at->position, pos->position);
                if (gap < best && !trainingSegmentBlocked(trainingZones_,at->realm,at->position,pos->position,world.get<Body>(fish).radius) && !terrain.segmentBlocked(at->position, pos->position, at->realm)) {
                    best = gap; player = e;
                }
            }
            // The unladen insect only retreats from nearby players.
            if (player != NULL_ENTITY && best < 450.0 * 450.0) {
                desired = at->position - world.get<Transform>(player).position;
            } else if (home && homeDistanceSq > kHomeArrival * kHomeArrival &&
                       !terrain.segmentBlocked(at->position, home->position, at->realm) &&
                       !trainingSegmentBlocked(trainingZones_, at->realm, at->position, home->position, radius)) {
                desired = homeward;
            }
        }
        bool exiting=false;
        for(const auto& zone:trainingZones_) {
            const double radius=zone.radius+world.get<Body>(fish).radius;
            if(zone.realm==at->realm && distanceSq(zone.position,at->position)<radius*radius) {
                desired=at->position-zone.position;if(desired.lengthSq()<1e-9)desired={1,0};exiting=true;break;
            }
        }
        if(exiting) { motion->velocity=desired.normalized()*std::max(60.0,speed);brain->target=NULL_ENTITY;continue; }
        if (desired.lengthSq() > 1.0) {
            const double turn = (carrying ? 1.6 : 4.0) * dt;
            at->angle = wrapAngle(at->angle + clamp(angleDelta(at->angle, desired.angle()), -turn, turn));
            motion->velocity = Vec2::fromAngle(at->angle, speed * (carrying ? 0.65 : 1.0));
        } else motion->velocity = {};
        if(trainingSegmentBlocked(trainingZones_,at->realm,at->position,at->position+motion->velocity*dt,world.get<Body>(fish).radius))motion->velocity={};
    }
}

void MobAiSystem::placeSilverfishLoads(World& world, const Terrain& terrain) {
    // Movement roots garbage; this constraint runs after movement like centipede links.
    // Release on death, variant/realm changes, sleep or teleports; never drag across a wall.
    if (silverfishLoads_.empty()) return;
    Query<PlantedMeteor, Transform, Body> meteors{world};
    meteors.without<Dead>();
    for (auto it = silverfishLoads_.begin(); it != silverfishLoads_.end();) {
        if (!validSilverfishLoad(world, it->first, it->second)) { it = silverfishLoads_.erase(it); continue; }
        const auto& fish = world.get<Transform>(it->first);
        auto& bag = world.get<Transform>(it->second.bag);
        const double radius = world.get<Body>(it->second.bag).radius;
        const double reach = world.get<Body>(it->first).radius + radius + 2.0;
        const Vec2 wanted = fish.position + Vec2::fromAngle(fish.angle, reach);
        const auto placed = terrain.resolveWall(wanted, radius, fish.realm);
        if (placed.unresolved || trainingSegmentBlocked(trainingZones_,fish.realm,bag.position,placed.position,radius) || terrain.segmentBlocked(bag.position, placed.position, fish.realm) ||
            distanceSq(placed.position, wanted) > 16.0 * 16.0) {
            it = silverfishLoads_.erase(it); continue;
        }
        // A stationary bag bypasses the mob movement pass. Sweep its full
        // carried body here so the offset ahead of the fish cannot cross a meteor.
        const Vec2 travel = placed.position - bag.position;
        const double travelSq = travel.lengthSq();
        bool hitsMeteor = false;
        if (travelSq > 0.0) {
            meteors.each([&](Entity, PlantedMeteor&, Transform& at, Body& body) {
                if (hitsMeteor || at.realm != bag.realm) return;
                const double reach = radius + sanitizeCollisionRadius(body.radius);
                const Vec2 offset = at.position - bag.position;
                const double toward = offset.x * travel.x + offset.y * travel.y;
                // If a meteor is planted on the bag, allow it to move away.
                if (toward <= 0.0) return;
                const double fraction = std::min(1.0, toward / travelSq);
                hitsMeteor = (offset - travel * fraction).lengthSq() < reach * reach;
            });
        }
        if (hitsMeteor) {
            it = silverfishLoads_.erase(it);
            continue;
        }
        bag.position = placed.position;
        if (auto* motion = world.tryGet<Motion>(it->second.bag)) motion->velocity = {};
        it->second.lastCarrierAt = fish.position;
        ++it;
    }
}

void MobAiSystem::run(World& world, const Terrain& terrain, const SpatialGrid& grid,
                      const std::vector<RealmPoint>& activePlayers,
                      double nowMillis, double dt, CommandBuffer& commands,
                      const SpatialGrid* playerGrid, double excessVolleyMillis) {
    // Wild scans only read flowers. Use a view with the same positions,
    // footprints and bucket order but without the pets' prey candidates.
    trainingZones_ = refreshTrainingProtection(world, content());
    const SpatialGrid& playerTargets = playerGrid ? *playerGrid : grid;
    activePlayersIndex_.rebuild(activePlayers);
    sleepObservers_.rebuild(activePlayers);
    wideObservers_.clear();
    Query<PlayerTag, Transform, PlayerLocation>{world}.each(
        [&](Entity, PlayerTag&, Transform& at, PlayerLocation& location) {
            // The viewport diagonal covers its corners. Leave enough room to
            // wake the body before its art enters even a large antenna view.
            const double reach = location.viewport.length() * 0.5 + 2000.0;
            if (reach > kPassiveSleepReach)
                wideObservers_.push_back({{at.position, at.realm}, reach * reach});
        });
    stats_ = Stats{};
    // Written as a failed > so a NaN step takes this branch too. A zero step
    // has nothing to integrate and would hand every mob an infinite turn.
    if (!(dt > 0.0) || !std::isfinite(dt)) return;
    ++tick_;

    realmAggro_.fill(AggroLimits{});
    playerModifiers_.each([&](Entity, PlayerTag&, Transform& at, PlayerModifiers& mods) {
        auto& limits = realmAggro_[realmIndex(at.realm)];
        limits.bonus = std::max(limits.bonus, mods.aggroRadiusBonus);
        limits.scale = std::max(limits.scale, mods.aggroRangeScale);
        limits.raised = limits.raised || aggroRaised(mods);
        limits.litBulb = limits.litBulb || mods.litAggroBulb;
    });

    // Watermarks belong to mobs, and mobs are reaped without telling this
    // system, so the table is swept rather than pruned on death.
    if (tick_ % kLedgerSweepTicks == 0) {
        for (auto it = ledgerSeen_.begin(); it != ledgerSeen_.end();) {
            if (world.isAlive(it->first)) ++it;
            else it = ledgerSeen_.erase(it);
        }
    }

    repairChains(world);

    // Snapshotted before anything moves, which is where the reference builds
    // it: a wild mob hunts a pet from where it stood at the top of the tick,
    // not from wherever the pet pass below has since carried it.
    for (auto& pets : petsByRealm_) pets.clear();
    pets_.each([&](Entity self, Pet&, Transform& transform, Motion&, Body&, MobType&, MobAi&) {
        if (!isStanding(world, self)) return;
        petsByRealm_[realmIndex(transform.realm)].push_back(Candidate{self, transform.position});
    });

    // Collected rather than walked in place: a mob is handed the behaviour
    // components its type calls for on the first tick it thinks, and that --
    // like a volley -- is a structural change, which relocates the very
    // columns an in-place walk would be holding.
    baitGrid_.clear();
    Query<HoneyBait, Transform, Health> baitQuery{world};
    baitQuery.each([&](Entity e, HoneyBait&, Transform& at, Health& health) {
        if (health.current > 0 && !world.has<Dead>(e))
            baitGrid_.insert(e, at.realm, at.position);
    });
    const bool hasBaits = !baitGrid_.empty();
    mobs_.collect(stepList_);
    prepareTargets(world, terrain, playerTargets, nowMillis);
    for (std::size_t index = 0; index < stepList_.size(); ++index) {
        const Entity self = stepList_[index];
        if (!world.isAlive(self) || world.tryGet<Dead>(self) != nullptr) continue;
        ++stats_.considered;

        // A trailing segment is carried by the chain pass; only the head steers.
        const BodySegment* segment = world.tryGet<BodySegment>(self);
        if (segment != nullptr && !segment->head) continue;

        const Transform* at = world.tryGet<Transform>(self);
        const MobType* type = world.tryGet<MobType>(self);
        if (at == nullptr || type == nullptr) continue;
        const Drive drive = wildDriveFor(type->configIndex, type->rarity);
        auto& brain = world.get<MobAi>(self);
        if (excessVolleyMillis > 0.0 && drive.shoots && brain.lastProjectileMillis != 0.0) {
            brain.lastProjectileMillis += excessVolleyMillis;
            // Replication compares this deadline against world time to draw
            // the unloaded stinger. Only extend a reload that was pending.
            if (brain.stingLoadedAtMillis > nowMillis - excessVolleyMillis - dt * 1000.0)
                brain.stingLoadedAtMillis += excessVolleyMillis;
        }
        const bool wasSleeping = brain.sleeping;
        brain.sleeping = false;
        const bool active = fullSimulation_ || alwaysSimulatesAsBoss(world, self, type->rarity) ||
            activePlayersIndex_.near(at->position, at->realm);
        // An unprovoked neutral without a local glow has no aggro search.
        // If it has been damaged, preserve the full provocation range.
        double sleepReach = kSleepReach;
        if (brain.kind == AiKind::Passive) {
            sleepReach = kPassiveSleepReach;
        } else if (!active && brain.kind == AiKind::Neutral &&
                   !realmAggro_[realmIndex(at->realm)].raised) {
            const auto* bounty = world.tryGet<Bounty>(self);
            if (!bounty || bounty->contributors.empty()) sleepReach = kPassiveSleepReach;
        }
        // Only idle ordinary movers. Keep encounters, long-range weapons,
        // scripted bodies and clocks on the normal simulation path.
        if (!active && drive.valid &&
            brain.kind != AiKind::Stationary && brain.kind != AiKind::Sandstorm &&
            !drive.recovers && !drive.shoots && !drive.laysWeb && !drive.dropsProjectile &&
            !segment && !world.has<Pet>(self) && !world.has<MobPetalRing>(self) &&
            !world.has<HoleTether>(self) && !world.has<AmbushNest>(self) &&
            brain.target == NULL_ENTITY && brain.jumpRemaining <= 0 &&
            brain.fleeUntilMillis <= nowMillis && world.get<Body>(self).radius <= 512 &&
            !sleepObservers_.nearWithin(at->position, at->realm, sleepReach)) {
            const auto* health = world.tryGet<Health>(self);
            const auto* effects = world.tryGet<Afflictions>(self);
            const auto* knockback = world.tryGet<Knockback>(self);
            const bool resting = health && health->alive() && health->current >= health->max &&
                health->flashUntilMillis <= nowMillis &&
                (!effects || (!effects->poisoned(nowMillis) && effects->poisonStacks.empty())) &&
                (!knockback || (knockback->impulse.lengthSq() == 0 && knockback->carry.lengthSq() == 0));
            if (resting && std::none_of(wideObservers_.begin(), wideObservers_.end(),
                [&](const auto& observer) {
                    return observer.first.realm == at->realm &&
                        distanceSq(observer.first.position, at->position) <= observer.second;
                })) {
                brain.sleeping = true;
                world.get<Motion>(self).velocity = {};
                if (auto* drift = world.tryGet<PassiveMotion>(self)) drift->velocity = {};
                ++stats_.skipped;
                continue;
            }
        }
        // Ahead of the stride, which it is not subject to; see recover().
        if (drive.recovers) recover(world, self, drive, nowMillis, dt);
        if (!wasSleeping && !active && brain.target == NULL_ENTITY &&
            (tick_ + entityIndex(self)) % static_cast<std::uint64_t>(kMobFarStride) != 0) {
            ++stats_.skipped;
            driftUnwatched(world, terrain, self, nowMillis, dt);
            continue;
        }

        equipBehaviour(world, self, drive, nowMillis);

        // Re-fetched: equipBehaviour may have moved the mob to another
        // archetype, and every pointer taken before it with the old rows.
        Transform* transform = world.tryGet<Transform>(self);
        Motion* motion = world.tryGet<Motion>(self);
        const Body* body = world.tryGet<Body>(self);
        const MobType* kind = world.tryGet<MobType>(self);
        MobAi* ai = world.tryGet<MobAi>(self);
        if (transform == nullptr || motion == nullptr || body == nullptr || kind == nullptr ||
            ai == nullptr) {
            continue;
        }
        // Honey is a local, visible decoy; never scan every player's bait for every mob.
        const bool prefersHoney = ai->kind == AiKind::Passive || ai->kind == AiKind::Neutral;
        const double baitChaseSpeed = prefersHoney && drive.chaseSpeed <= 0.0
            ? drive.speed : drive.chaseSpeed;
        // Large baby ants can be standing beside the bait with their centre
        // outside its radius. Measure their reach from the edge of the body.
        const double baitReach = 600.0 + (hasBaits && ai->kind == AiKind::Passive &&
            isBabyAnt(content().mob(kind->configIndex)) ? body->radius : 0.0);
        nearbyBaits_.clear();
        if (hasBaits && ai->kind != AiKind::Stationary && ai->kind != AiKind::Sandstorm &&
            !world.has<Pet>(self) && baitChaseSpeed > 0.0)
            baitGrid_.query(transform->realm, transform->position, baitReach, nearbyBaits_);
        Entity lure = NULL_ENTITY; double nearest = baitReach * baitReach;
        for (Entity candidate : nearbyBaits_) {
            const auto& baitAt = world.get<Transform>(candidate);
            const double d = distanceSq(transform->position, baitAt.position);
            if (d < nearest && !terrain.segmentBlocked(transform->position, baitAt.position, transform->realm)) {
                lure = candidate; nearest = d;
            }
        }
        // Existing wildlife must leave the test area as well as stop acquiring its users.
        bool trainingExit=false;
        if (!world.has<Pet>(self) && !world.has<Npc>(self)) for(const auto& zone:trainingZones_) {
            const double radius=zone.radius+body->radius;
            if(zone.realm!=transform->realm || distanceSq(zone.position,transform->position)>=radius*radius)continue;
            Vec2 away=transform->position-zone.position;
            if(away.lengthSq()<1e-9)away={1,0};
            motion->velocity=away.normalized()*std::max(60.0,baitChaseSpeed);
            ai->target=NULL_ENTITY;ai->unseenTarget=NULL_ENTITY;
            transform->angle=away.angle();trainingExit=true;break;
        }
        if(trainingExit)continue;
        const auto* previousTarget = lure != NULL_ENTITY ? world.tryGet<Transform>(ai->target) : nullptr;
        if (lure != NULL_ENTITY && (prefersHoney ||
            !previousTarget || world.has<HoneyBait>(ai->target) ||
            previousTarget->realm != transform->realm ||
            nearest * (.28 * .28) < distanceSq(transform->position, previousTarget->position))) {
            const Vec2 delta = world.get<Transform>(lure).position - transform->position;
            ai->target = lure;
            motion->velocity = delta.normalized() * baitChaseSpeed *
                slowFactorOf(world, self, nowMillis) * 1.08;
            if (delta.lengthSq() > 1.0) transform->angle = delta.angle();
            continue;
        }
        if (content().mob(kind->configIndex).id == "silverfish") continue;
        const auto* plan = targetPlans_.empty() ? nullptr : &targetPlans_[index];
        steerMob(world, terrain, playerTargets, self, *transform, *motion, *body, *kind, *ai, drive,
                 nowMillis, dt, commands, plan);
        if (drive.laysWeb) layWeb(world, self, nowMillis, commands);
        if (drive.dropsProjectile) dropProjectile(world, self, nowMillis, commands);
    }

    steerSilverfish(world, terrain, grid, playerTargets, nowMillis, dt);
    steerPets(world, terrain, grid, nowMillis, dt, commands);
    pruneBroods(world);
    stepFlowerMobs(world,content(),nowMillis,dt,allocateNetId);
}

void MobAiSystem::placeChains(World& world, const Terrain& terrain,
                              const std::vector<RealmPoint>& activePlayers) {
    activePlayersIndex_.rebuild(activePlayers);
    followChains(world, terrain, activePlayers);
    placeSilverfishLoads(world, terrain);
}

} // namespace flix

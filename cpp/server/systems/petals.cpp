#include "shared/game/computer_set.h"
#include "server/systems/petals.h"
#include "shared/game/wave_rules.h"
#include "server/training_safety.h"
#include "shared/game/difficulty.h"

#include "shared/game/berry_projectile.h"
#include "shared/game/veil_mana.h"
#include "shared/game/chromosome.h"
#include "shared/game/monstera.h"

#include <utility>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <string>

#include "server/replication.h"
#include "server/squads.h"
#include "server/systems/combat.h"
#include "server/combat_talents.h"
#include "shared/game/map_elements.h"
#include "server/systems/movement.h"
#include "server/systems/spawning.h"
#include "shared/game/summon_combat_stats.h"
#include "shared/game/unique_petal_techniques.h"
#include "shared/game/terrain.h"
#include "shared/game/dark_mark.h"
#include "shared/game/domino.h"
#include "server/hyper_petal_loadout.h"

#include "server/split_burrow.h"

namespace flix {

int activeMagicEmeraldTier(const World& world, const ContentRegistry& registry, Entity player) {
    const auto* loadout = world.tryGet<Loadout>(player);
    if (!loadout) return -1;
    const auto emerald = registry.petalIndex("magic_arctic_emerald");
    int tier = -1;
    for (Entity e : loadout->spawned) {
        const auto* instance = world.tryGet<PetalInstance>(e);
        if (instance && instance->owner == player && instance->configIndex == emerald &&
            isStanding(world, e)) {
            tier = std::max(tier, petalTier(instance->rarity));
        }
    }
    return tier;
}

namespace {

/// A pollen puff is stated as 12 x the petal's size across, and the field takes
/// half of that. Stated against `size` rather than against the petal's radius:
/// dividing the radius back out is what hid the halved petal scale.
constexpr double kPollenRadiusPerSize = 6.0;

constexpr double kWebThrowDistance = 620.0;
constexpr double kWebLifetimeSeconds = 10.0;
constexpr double kPollenLifetimeSeconds = 6.0;
constexpr double kPollenHitIntervalMillis = 750.0;

/// How long the ring takes to fly across when what it is laid out around
/// changes -- a moon coming out, or breaking and handing the ring back to the
/// flower. The centre jumps by the whole distance between the two in one
/// tick, and the ring step across a gap that wide flings the ring past it; the
/// glide carries it over without the overshoot.
constexpr double kRingAnchorSwitchGlideMillis = 300.0;

/// The flower petal cracks on the mob it touches: nineteen breaks in twenty
/// open onto a squad of glitch flowers, and the twentieth takes the flower
/// that was carrying it.

// -- scripted behaviours -----------------------------------------------------
//
// A handful of petals do something beyond orbiting and hurting what they touch:
// they strike, detonate, heal on a threshold or hand out a shield. The
// reference keeps them in one table rather than in the stat block, because what
// they do is code and not a number, and because each of them fires at a
// different moment in a petal's life.

/// A strike reaches this far and, when the petal declares no damage of its own,
/// lands this much AT COMMON.
///
/// The fallback is a base, not a figure: it goes up the same 3x-per-tier petal
/// ladder `stats.damage` does (see petalStatScale). A flat one is how an apex
/// battery ended up striking for a common battery's number -- `damage: 0` in
/// petals.json means "this petal does not hit things with its body", not "this
/// petal's shock ignores what tier it is".
constexpr double kLightningRadius = 1000.0;
constexpr double kLightningFallbackDamage = 25.0;

/// The battery ships with three discharges and spends one per body slam, no
/// faster than twice a second. It has no health pool -- petals.json gives it a
/// null `health`, which is a petal nothing can break -- so running the charges
/// out is the ONLY thing that ever takes it off the ring, and the slot's
/// ordinary cooldown is what hands a full one back.
constexpr std::uint8_t kBatteryCharges = 3;
constexpr double kBatteryStrikeIntervalMillis = 500.0;

/// How far apart a worn lightning cutter's strikes are: 500 ms, so at most
/// twice a second. The limiter is per PLAYER rather than per petal, so a second
/// blade shares the first one's cadence instead of doubling the strike rate.
constexpr double kLightningCutterIntervalMillis = 500.0;

/// The capacitor banks one point of shock per millisecond it spends against a
/// mob, holds no more than 60, and throws all of it as one strike the moment
/// the contact ends. A full second of unbroken contact discharges it too:
/// without that, a capacitor that never LEAVES -- one latched onto a mob by
/// attraction, one parked inside a boss -- would bank forever and never fire.
///
/// Common figures. The strike goes up the same 3x petal ladder a lightning
/// petal's does, so an apex capacitor charges at 3^n points a millisecond.
constexpr double kCapacitorChargePerMillis = 1.0;
constexpr double kCapacitorWindowMillis = 1000.0;

/// An explosion reaches three times the petal's DRAWN size, and the reference
/// arrives at that by multiplying by 40 twice -- once turning the size stat
/// into pixels and once again inside the blast -- so the radius really is this
/// large. It is why the throttle below exists.
constexpr double kExplosionRadiusPerSize = 4800.0;
/// A flat positional shove, undivided by the victim's mass: the reference
/// writes it straight onto the mob rather than routing it through the
/// mass-scaled push a petal's own knockback stat takes.
constexpr double kExplosionKnockback = 20.0;
/// Simultaneous explosions from the same flower share a single blast.
constexpr double kExplosionThrottleMillis = 20.0;

/// The shield petal grants a flat amount at spawn, on break and on its own
/// interval. Not rarity-scaled.
constexpr double kBehaviourShieldAmount = 50.0;
constexpr double kBehaviourShieldIntervalMillis = 10000.0;
constexpr double kBehaviourHealIntervalMillis = 2000.0;
constexpr double kBehaviourExplodeIntervalMillis = 3000.0;

/// Starfish compares ABSOLUTE health, not a fraction: it is an emergency heal
/// for a low-level flower and stops mattering once the bar outgrows it.
constexpr double kStarfishHealthThreshold = 75.0;

/// A scripted heal is a steeper curve than a burst petal's. `stats.heal`
/// already carries its rarity; a script's literal does not, so the reference
/// multiplies it by sqrt(3) per tier. The flat player heal 脳3 lives in
/// `CombatSystem::landHeal` (kPlayerHealMultiplier), so it is not repeated here.
constexpr double kBehaviourHealScale = 1.0;

/// How close a yggdrasil has to pass to a corpse to raise it.
constexpr double kYggdrasilRevivalRange = 80.0;

/// A compass's needle wobble, florr's: +-0.1 rad, at 0.01 rad of phase a
/// millisecond.
constexpr double kCompassWobble = 0.1;
constexpr double kCompassWobbleRate = 0.01;
/// How often a compass looks again for the best mob in its realm.
constexpr double kCompassScanIntervalMillis = 500.0;

enum class PetalBehaviourKind : std::uint8_t {
    None,
    BloodLeaf,
    Starfish,
    Bomb,
    CryoBomb,
    GasBomb,
    Fractal,
    Spikeball,
    MagicBubbleBomb,
    Nuke,
    FireBomb,
    Shield,
    Healing,
    TestExplosive,
};

struct PetalBehaviour {
    PetalBehaviourKind kind = PetalBehaviourKind::None;
    /// The instance runs nothing at spawn and parks until it touches a mob.
    bool waitsForCollision = false;
    /// That contact also destroys it, which is what stops the break effect
    /// from running a second time on the way out.
    bool breaksSelfOnCollision = false;
    /// Period of the repeating effect, or 0 for a petal that has none.
    double intervalMillis = 0;
};

/// Petal id -> what it does. `explosive` is `bomb` under an admin-only name and
/// `test_explosive` is the repeating version of the same blast.
PetalBehaviour behaviourOf(const std::string& id) {
    if (id == "blood_leaf") return {PetalBehaviourKind::BloodLeaf, false, false, 0.0};
    if (id == "starfish") return {PetalBehaviourKind::Starfish, false, false, 0.0};
    if (id == "bomb" || id == "explosive" || id == "void_pipe_bomb" ||
        id == "magic_bomb" || id == "magic_void_pipe_bomb")
        return {PetalBehaviourKind::Bomb, true, true, 0.0};
    if (id == "spikeball" || id == "arctic_pinecone") return {PetalBehaviourKind::Spikeball,false,false,0.0};
    if (id == "fractal") return {PetalBehaviourKind::Fractal,true,true,0.0};
    if (id == "gas_bomb" || id == "magic_gas_bomb") return {PetalBehaviourKind::GasBomb, true, true, 0.0};
    if (id == "magic_bubble_bomb" || id == "bubble_bomb") return {PetalBehaviourKind::MagicBubbleBomb, true, true, 0.0};
    if (id == "arctic_cryo_bomb" || id == "void_cryo_bomb" || id == "magic_void_cryo_bomb") return {PetalBehaviourKind::CryoBomb, true, true, 0.0};
    if (id == "arctic_nuke") return {PetalBehaviourKind::Nuke, true, true, 0.0};
    if (id == "fire_bomb" || id == "void_fire_bomb" || id == "magic_void_fire_bomb") return {PetalBehaviourKind::FireBomb, true, true, 0.0};
    if (id == "shield") {
        return {PetalBehaviourKind::Shield, false, false, kBehaviourShieldIntervalMillis};
    }
    if (id == "healing") {
        return {PetalBehaviourKind::Healing, false, false, kBehaviourHealIntervalMillis};
    }
    if (id == "test_explosive") {
        return {PetalBehaviourKind::TestExplosive, false, false, kBehaviourExplodeIntervalMillis};
    }
    return {};
}

/// How many discharges a petal arrives holding. Only the battery has any, and
/// it is asked by id, as the lightning cutter is, rather than given a
/// petals.json key: one petal's quirk is not worth a schema field.
std::uint8_t chargesFor(const PetalConfig& config) {
    return config.id == "battery" ? kBatteryCharges : 0;
}

/// A cooldown of zero is a config that forgot to say how long, not a petal that
/// returns the instant it breaks.
///
/// `scale` is the Reload talent, which only ever shortens: 29% of the petal's
/// own reload at unique, the top of the branch. Floored at one tick, because a cooldown shorter
/// than the tick that measures it is no cooldown at all -- the slot would be
/// ready again on the same frame it broke.
bool fissionSplits(const ContentRegistry& registry, const Loadout& loadout, int slot,
                   const EquippedPetal& equipped, const PetalStats& stats) {
    if (slot == 0) return false;
    // Resolve mimics: a Mimic copying Fission must still split the petal on its right.
    const EquippedPetal left = equippedPetal(registry, loadout, slot - 1);
    return !left.empty() && registry.petal(left.configIndex).id == "fission" &&
           fissionCanAffect(registry, left, equipped, stats);
}

double reloadMillisFor(const PetalStats& stats, double scale) {
    const double base = stats.reloadMillis > 0.0 ? stats.reloadMillis : kDefaultPetalReloadMillis;
    return std::max(base * scale, net::kTickMillis);
}

/// What the golden leaves on `loadout`'s active row take off a reload.
double barReloadCutOf(const ContentRegistry& registry, const Loadout& loadout, const SkillSet* skills) {
    return barReloadCut(registry, [&](int i) { return equippedPetal(registry, loadout, i); }, skills);
}

/// What every reload on `player`'s ring is multiplied by: the Reload talent
/// and the golden leaves on its bar. A flower with no tree at all reads as
/// neutral rather than as an error: the ring runs on entities, and not every
/// entity carrying a loadout came from an account.
bool talentCorrupted(const World& world, Entity player) {
    const auto* visuals = world.tryGet<PlayerVisuals>(player);
    return visuals != nullptr && visuals->corrupted;
}

double reloadScaleOf(World& world, const ContentRegistry& registry, Entity player) {
    const PlayerSkillTree* tree = world.tryGet<PlayerSkillTree>(player);
    const Loadout* loadout = world.tryGet<Loadout>(player);
    double zodiacPenalty=1.0;
    if(loadout)for(int i=0;i<std::min(loadout->activeSlots,kLoadoutActiveSlots);++i) {
        const auto item=equippedPetal(registry,*loadout,i);
        if(!item.empty() && registry.petal(item.configIndex).id=="void_zodiac")
            zodiacPenalty /= voidZodiacReloadSpeedFactor(item.rarity);
    }
    double deadLeafPenalty = 1.0;
    if (loadout) {
        for (int i = 0; i < std::min(loadout->activeSlots, kLoadoutActiveSlots); ++i) {
            const auto item = equippedPetal(registry, *loadout, i);
            if (!item.empty() && registry.petal(item.configIndex).id == "dead_leaf") {
                deadLeafPenalty = 1.05;  // Veil: +5% reload time while worn
                break;
            }
        }
    }
    const double corruptRate = tree && talentCorrupted(world, player)
        ? tree->skills.effectScale(SkillId::CorruptReload) : 1.0;
    return zodiacPenalty * (tree ? tree->skills.reloadScale() : 1.0) / corruptRate *
           (1.0 - (loadout ? barReloadCutOf(registry, *loadout, tree ? &tree->skills : nullptr) : 0.0)) *
           deadLeafPenalty *
           kPetalReloadFeelScale;
}

/// Starts the reload a petal owes for leaving the ring without breaking: its
/// grain's own timer in an independent clump, the whole slot otherwise. The
/// ring's fold only charges an absent petal that could have broken, so one that
/// cannot -- no health pool, or invulnerable -- is stamped here, or it is back
/// on the next tick with no reload at all.
void stampSpentReload(World& world, const ContentRegistry& registry, Entity player,
                      std::uint8_t slotId, std::uint8_t subIndex, const PetalStats& stats,
                      double nowMillis) {
    Loadout* loadout = world.tryGet<Loadout>(player);
    PetalSlotState* state = world.tryGet<PetalSlotState>(player);
    if (loadout == nullptr || state == nullptr || slotId >= kLoadoutActiveSlots) return;
    PetalSlotState::Slot& slotState = state->slots[slotId];
    const double reload = reloadMillisFor(stats, reloadScaleOf(world, registry, player));
    if (slotState.independent) {
        // One grain at a time, on the same array the break path stamps.
        if (subIndex < slotState.instanceReadyAtMillis.size()) {
            slotState.instanceReadyAtMillis[subIndex] = nowMillis + reload;
        }
        return;
    }
    LoadoutSlot& slot = loadout->slots[slotId];
    slotState.splitOnNextTick = slotState.splitBudget > 0;
    slot.broken = true;
    slot.reloadReadyAtMillis = nowMillis + reload;
}

double magicGoldenLeafManaScale(World& world, const ContentRegistry& registry, Entity player) {
    const auto* loadout = world.tryGet<Loadout>(player);
    if (!loadout) return 1.0;
    const auto* tree = world.tryGet<PlayerSkillTree>(player);
    return barManaCostScale(registry, [&](int slot) {
        return equippedPetal(registry, *loadout, slot);
    }, loadout->activeSlots, tree ? &tree->skills : nullptr);
}

double hyperBreakReloadScale(const World& world, Entity owner, const HyperTechniqueInfo* technique) {
    if (!technique) return 1.0;
    switch (technique->technique) {
        case HyperTechnique::LightRecovery: return technique->amount;
        case HyperTechnique::GoldenRecovery: return hyperDefending(world, owner) ? technique->amount : 1.0;
        case HyperTechnique::RamRecovery: {
            const auto* mods = world.tryGet<PlayerModifiers>(owner);
            return mods && computerPartCount(mods->computerParts[rarityIndex(Rarity::Apex)]) >= 3
                ? technique->amount : 1.0;
        }
        default: return 1.0;
    }
}

const ProjectileSpec* hyperShotSpec(const World& world, Entity owner, HyperTechnique technique) {
    const auto makeShot = [](double distance, double speed) {
        ProjectileSpec spec;
        spec.present = true;
        spec.distance = distance;
        spec.speed = speed;
        return spec;
    };
    static const ProjectileSpec clay = makeShot(250.0, 210.0);
    static const ProjectileSpec hornet = makeShot(425.0, 560.0);
    static const ProjectileSpec script = makeShot(330.0, 470.0);
    static const ProjectileSpec laser = makeShot(390.0, 2200.0);
    static const ProjectileSpec wasp = makeShot(350.0, 400.0);
    switch (technique) {
        case HyperTechnique::ClayThrow: return &clay;
        case HyperTechnique::HornetShot: return &hornet;
        case HyperTechnique::LaserPulse: return &laser;
        case HyperTechnique::WaspWeave: return &wasp;
        case HyperTechnique::ScriptCast: {
            const auto* mods = world.tryGet<PlayerModifiers>(owner);
            return mods && computerPartCount(mods->computerParts[rarityIndex(Rarity::Apex)]) >= 3
                ? &script : nullptr;
        }
        default: return nullptr;
    }
}

/// `range` is a multiple of the ring radius. The JSON leaves it out for every
/// ordinary petal and writes 0 for the ones that sit on the flower -- and those
/// are all noPhysics, which is what placement actually keys off.
double rangeMultiplier(const PetalConfig& config) {
    return config.range > 0.0 ? config.range : 1.0;
}

/// How far a petal is thrown OUTSIDE the ring by its own lunge, `ageMillis`
/// after it spawned. The wing is the only petal with one, and it lunges only
/// while the flower is attacking -- exactly as gardn does it, and exactly what
/// "It comes and goes" describes.
///
/// Asked by id rather than read out of petals.json for the reason `chargesFor`
/// is: one petal's quirk is not worth a schema field. gardn spells the same
/// thing as `petal.petal_id == PetalID::kWing`.
double lungeReach(const PetalConfig& config, const PetalInstance& instance, double ageMillis) {
    if (config.id != "wing" && config.id != "magic_wing") return 0.0;
    const double wave = std::sin(std::max(0.0, ageMillis) * 0.001 * kWingOrbitLungeRate);
    if (config.id == "magic_wing") {
        return kWingOrbitLungeReach * 0.25 * wave * wave;
    }
    const auto* technique = hyperTechniqueInfo(config.id, instance.rarity, instance.mimicked);
    const double reach = hyperAmount(technique, HyperTechnique::WingReach);
    return kWingOrbitLungeReach * reach * wave * wave;
}

/// Whether this petal leaves the ring while its flower attacks. The pearl, and
/// nothing else -- asked by id for the reason lungeReach is.
bool throwsFromOrbit(const PetalConfig& config) { return config.id == "pearl" || config.id == "magic_pearl"; }

/// The normal combat pass lands each bounce; this only steers the real petal.
/// A bounded chain and return window keep an escaping target or owner from
/// stranding the slot. Queries never create entities, so these references stay valid.
bool flyRicochetPetal(World& world, Entity petal, PetalInstance& instance,
                      Transform& transform, Vec2 orbit, Vec2 flower,
                      double reloadMillis, double nowMillis, double dt) {
    auto& flight = instance.ricochet;
    if (!flight.enabled || !flight.active) return false;
    if (nowMillis >= flight.deadlineMillis ||
        distanceSq(transform.position, flower) > 450.0 * 450.0) {
        if (!flight.returning) {
            flight.returning = true;
            flight.deadlineMillis = nowMillis + 1000.0;
        }
    }

    if (!flight.returning) {
        flight.target = CombatSystem::ricochetTarget(world, petal, nowMillis);
        if (flight.target == NULL_ENTITY) {
            flight.returning = true;
            flight.deadlineMillis = nowMillis + 1000.0;
        }
    }
    if (flight.returning) flight.protectSecondHit = false;
    const Vec2 destination = flight.returning
                                 ? orbit : world.get<Transform>(flight.target).position;
    const Vec2 offset = destination - transform.position;
    const double distance = offset.length();
    const double step = 900.0 * std::max(0.0, dt);
    // Stop on the target rather than tunnelling past it at low tick rates.
    transform.position += distance > step && distance > 1e-9
                              ? offset * (step / distance) : offset;
    if (distance > 1e-9) instance.facingAngle = transform.angle = offset.angle();
    instance.ringVelocity = Vec2{};
    instance.attractedTo = NULL_ENTITY;
    if (flight.returning && (distance <= step || nowMillis >= flight.deadlineMillis)) {
        transform.position = orbit;
        flight.active = false;
        flight.returning = false;
        flight.target = NULL_ENTITY;
        flight.hits = 0;
        flight.protectSecondHit = false;
        flight.readyAtMillis = nowMillis + std::max(2500.0, reloadMillis);
        flight.returnedAtMillis = nowMillis;
    }
    return true;
}

/// Whether hits aimed at the flower land on this petal first. Cotton's, by id
/// for the same reason; combat reads the answer off PetalInstance.
bool soaksOwnerDamage(const PetalConfig& config) { return config.id == "cotton"; }

/// Below this a sliding pearl has come to rest. Exponential friction never
/// reaches zero on its own, and a pearl creeping a hundredth of a unit a tick
/// is one the snapshot keeps re-sending for nothing.
constexpr double kPearlRestSpeed = 1.0;

/// Fly a pearl for one tick: shoot it off the ring when its place on the ring
/// extends, let it slide to rest on the ground and keep it inside its leash
/// while the ring stays extended, and hand it back to the ring the moment the
/// ring draws back in.
///
/// True when the petal has been placed here and the ring step must leave it
/// alone. False when it is on the ring -- including the tick it is recalled,
/// which arms the glide the ring pass then flies it home on.
///
/// `flower` is where the flower is NOW, which is what the throw leaves from and
/// what the leash is measured to; `bearing` is the pearl's place on the ring,
/// used when it is too close to the flower to have a bearing of its own.
bool flyThrownPetal(PetalInstance& instance, Transform& transform, Vec2 flower, double bearing,
                    double leash, bool extending, double nowMillis, double dt) {
    if (!extending) {
        if (!instance.thrown) return false;
        // Back to the ring. The glide rather than the ring step, because the
        // pearl may be a leash away and the step across that gap is a jump.
        instance.thrown = false;
        instance.flightVelocity = Vec2{};
        const auto* recall = hyperTechniqueInfo("pearl", instance.rarity, instance.mimicked);
        instance.glideUntilMillis = nowMillis + kPearlRecallGlideMillis * hyperAmount(recall, HyperTechnique::QuickRecall);
        return false;
    }

    if (!instance.thrown) {
        // Straight out along its bearing from the flower. Nothing sideways:
        // the ring's sweep is what the pearl is leaving behind.
        const Vec2 offset = transform.position - flower;
        const double outward = offset.lengthSq() > 1e-12 ? offset.angle() : bearing;
        instance.flightVelocity = Vec2::fromAngle(outward, kPearlLaunchSpeed);
        instance.thrown = true;
        // Whatever the ring was doing with it is over: it is not drawn to a
        // mob, and it is not gliding anywhere.
        instance.attractedTo = NULL_ENTITY;
        instance.glideUntilMillis = 0.0;
    }

    // The slide, integrated exactly rather than stepped: the distance a pearl
    // covers comes out the same at any tick length, so a catch-up frame does
    // not throw it further than three ordinary ones would.
    const double step = std::max(0.0, dt);
    const double decay = std::exp(-kPearlGroundFriction * step);
    transform.position += instance.flightVelocity * ((1.0 - decay) / kPearlGroundFriction);
    instance.flightVelocity *= decay;
    if (instance.flightVelocity.lengthSq() < kPearlRestSpeed * kPearlRestSpeed) {
        instance.flightVelocity = Vec2{};
    }

    // The leash. Only ever a pull: a pearl inside it is on the ground and is
    // not touched, and one the flower has walked away from is dragged back to
    // it, losing whatever of its slide was carrying it further out.
    const Vec2 fromFlower = transform.position - flower;
    const double distance = fromFlower.length();
    if (distance > leash && distance > 1e-9) {
        const Vec2 out = fromFlower / distance;
        transform.position = flower + out * leash;
        const double away = instance.flightVelocity.x * out.x + instance.flightVelocity.y * out.y;
        if (away > 0.0) instance.flightVelocity -= out * away;
    }

    // A pearl stranded at NaN is invisible and unkillable. Hand it back to the
    // ring rather than leave it there.
    if (!std::isfinite(transform.position.x) || !std::isfinite(transform.position.y)) {
        transform.position = flower;
        instance.thrown = false;
        instance.flightVelocity = Vec2{};
        return false;
    }

    // Facing outward from the flower, as a petal on the ring does.
    const Vec2 facing = transform.position - flower;
    if (facing.lengthSq() > 1e-12) {
        transform.angle = wrapAngle(facing.angle());
        instance.facingAngle = transform.angle;
    }
    // The ring step has nothing to pick up from a pearl it did not fly.
    instance.ringVelocity = Vec2{};
    return true;
}

bool hasNonProjectileAction(const PetalConfig& config, const PetalStats& stats) {
    if (config.id == "chromosome" || config.id == "magic_chromosome" ||
        config.id == "iodine" || config.id == "magic_iodine") return true;
    return config.burrowDurationMillis>0 || stats.heal > 0.0 || stats.shield > 0.0 || config.radiation.present ||
           config.petMobIndex != kInvalidIndex || behaviourOf(config.id).intervalMillis > 0.0 ||
           (config.spill.kind != SpillKind::None && !config.spill.onHit) ||
           config.passivePetHeal > 0.0 || config.passivePetalHeal > 0.0 ||
           config.id == "coffee" || config.id == "chilly" || config.id == "magic_chromosome" ||
           config.id == "magic_fire" || config.id == "torch" || config.id == "magic_torch";
}

bool hasTimedAction(const PetalConfig& config, const PetalStats& stats) {
    return config.projectile.present || hasNonProjectileAction(config, stats);
}

double secondaryActionRate(const World& world, Entity player, const PetalConfig& config) {
    const auto* tree = world.tryGet<PlayerSkillTree>(player);
    const auto* mods = world.tryGet<PlayerModifiers>(player);
    const auto* motion = world.tryGet<Motion>(player);
    const double movementRate = 1.0 + (mods && motion ? mods->secondaryMotionBonus * std::clamp(motion->velocity.length() / (5.0 * kPlayerMaxSpeed), 0.0, 1.0) : 0.0);
    if (!tree) return movementRate;
    const bool liquid = config.id == "blood" ||
        (config.spill.kind != SpillKind::None && !config.spill.onHit);
    if (liquid)
        return movementRate * tree->skills.effectScale(SkillId::SpillRate) *
               tree->skills.effectScale(SkillId::SecondaryReload);
    if ((config.petMobIndex != kInvalidIndex && petalIsEgg(config)) ||
        config.id == "coffee" || config.id == "chilly" || config.id == "fire" ||
        config.id == "pill" || config.id == "cancer" || config.id == "peas" ||
        config.id == "electron_missile")
        return movementRate * tree->skills.effectScale(SkillId::SecondaryReload);
    return movementRate;
}

double secondaryActionWait(double interval, double rate) {
    return std::max(net::kTickMillis, interval / rate);
}

/// The gap between two of a petal's actions. A petal may declare more than one
/// kind (dahlia both heals and clumps); the slowest wins, so a petal never acts
/// more often than its longest declared gap. The tick floor keeps a config with
/// a one-millisecond cooldown from becoming a per-tick emitter.
double actionIntervalMillis(const PetalConfig& config, const PetalStats& stats,
                            World& world, Entity player) {
    if (config.id == "iodine" || config.id == "magic_iodine") return kIodineHealIntervalMillis;
    if (config.id == "chromosome" || config.id == "magic_chromosome") return 1000.0;
    double interval = 0;
    if(config.burrowDurationMillis>0)interval=config.burrowChargeMillis;
    if (config.spill.kind != SpillKind::None && !config.spill.onHit)
        interval = std::max(interval, config.spill.chargeMillis);
    if (config.passivePetHeal > 0.0) interval = std::max(interval, kPassivePetHealIntervalMillis);
    if (config.passivePetalHeal > 0.0 || config.id == "magic_chromosome")
        interval = std::max(interval, 1000.0);
    if (config.id == "magic_fire") interval = std::max(interval, 200.0);
    if (config.id == "torch" || config.id == "magic_torch")
        interval = std::max(interval, 200.0);
    if (config.id == "coffee" || config.id == "chilly")
        interval = std::max(interval, 1000.0);
    if (stats.heal > 0.0 || stats.shield > 0.0) {
        interval = std::max(interval, stats.healChargeMillis);
    }
    if (config.radiation.present) interval = std::max(interval, config.radiation.intervalMillis);
    if (config.petMobIndex != kInvalidIndex) {
        double summonInterval = (config.id == "egg" || config.id == "beetle_egg")
            ? 1000.0 : stats.reloadMillis;
        // Authored incubation is separate from shell recovery. Apply the
        // Reload talent without the general gameplay scale for broken petals.
        if (config.petSummonIntervalMillis > 0.0) summonInterval = config.petSummonIntervalMillis;
        if (config.petSummonTiers) {
            if (const auto* tree = world.tryGet<PlayerSkillTree>(player))
                summonInterval *= tree->skills.reloadScale();
        }
        interval = std::max(interval, summonInterval);
    }
    interval = std::max(interval, behaviourOf(config.id).intervalMillis);
    return std::max(interval, net::kTickMillis);
}

/// A petal the reaper has not got to yet is already gone as far as the ring is
/// concerned, so its remaining health reads as none.
double instanceHealth(World& world, Entity petal) {
    if (world.has<Dead>(petal)) return 0.0;
    const Health* health = world.tryGet<Health>(petal);
    return health ? health->current : 0.0;
}

/// How much of a slot is still standing, for the loadout bar's tile fill.
///
/// Two different quantities wear the same name here. A shared pool is ONE
/// health bar the whole cluster mirrors, so it is read straight off the pool; a
/// clump is `count` separate ones, and a grain that is off the field counts as
/// zero rather than as absent -- three grains of four is a tile three quarters
/// full, which is also what makes a partly broken clump legible at a glance.
double slotHealthFraction(World& world, const PetalSlotState::Slot& state,
                          const PetalStats& stats, int count,
                          const std::vector<Entity>& live) {
    if (!stats.breakable || count <= 0) return 1.0;
    if (!state.independent) {
        if (state.poolMax <= 0.0) return 1.0;
        return clamp(state.poolHealth / state.poolMax, 0.0, 1.0);
    }
    if (stats.health <= 0.0) return 1.0;
    double standing = 0;
    for (const Entity petal : live) {
        double remaining = std::max(0.0, instanceHealth(world, petal));
        if (const auto* instance = world.tryGet<PetalInstance>(petal); instance && instance->cardSuit)
            remaining /= cardHealthScale(instance->cardSuit);
        standing += remaining;
    }
    return clamp(standing / (stats.health * count), 0.0, 1.0);
}

void repairChromosomePetals(World& world, Entity owner, Realm realm,
                            const std::vector<Entity>& deployed, Rarity rarity, double nowMillis) {
    struct SlotRepair {
        double maxHealth = 0.0;
        double missingHealth = 0.0;
        double amount = 0.0;
        int pools = 0;
        bool blocked = false;
    };
    const double maxRepair = chromosomeRepairPerPulse(rarity);
    const double baseRepair = 1.5 * petalHealScale(rarity);
    std::array<SlotRepair, kLoadoutActiveSlots> repairs{};
    auto& slots = world.get<PetalSlotState>(owner).slots;
    const auto eligible = [&](Entity target) -> const PetalInstance* {
        const auto* active = world.tryGet<PetalInstance>(target);
        const auto* location = world.tryGet<Transform>(target);
        const auto* health = world.tryGet<Health>(target);
        return active && active->slot < kLoadoutActiveSlots && location &&
                   location->realm == realm && health &&
                   isStanding(world, target) ? active : nullptr;
    };

    for (Entity target : deployed) {
        const auto* active = eligible(target);
        if (!active) continue;
        const auto& slot = slots[active->slot];
        auto& repair = repairs[active->slot];
        const bool blocked = CombatSystem::healingBlocked(world, target, nowMillis);
        if (slot.independent) {
            if (blocked) continue;
            const auto& health = world.get<Health>(target);
            repair.maxHealth += health.max;
            repair.missingHealth += std::max(0.0, health.max - health.current);
            ++repair.pools;
        } else {
            // The instances in a shared pool all represent the same durability.
            repair.maxHealth = slot.poolMax;
            repair.missingHealth = slot.poolMax - slot.poolHealth;
            repair.pools = 1;
            repair.blocked |= blocked;
        }
    }

    for (std::size_t i = 0; i < repairs.size(); ++i) {
        auto& repair = repairs[i];
        if (repair.blocked || repair.missingHealth <= 0.0) continue;
        auto& slot = slots[i];
        const double fusionCount = std::max(1.0, slot.combinationStrength);
        // The percentage cap already uses the fused petal's enlarged health.
        const double healthLimit = std::max(baseRepair * repair.pools * fusionCount,
                                            kChromosomeRepairHealthCap * repair.maxHealth);
        repair.amount = std::min({maxRepair * fusionCount, healthLimit, repair.missingHealth});
        if (!slot.independent) {
            slot.poolHealth += repair.amount;
            // Preserve any damage dealt since the pool last synchronized.
            slot.syncedHealth += repair.amount;
        }
    }

    for (Entity target : deployed) {
        const auto* active = eligible(target);
        if (!active) continue;
        const auto& repair = repairs[active->slot];
        if (repair.amount <= 0.0 || CombatSystem::healingBlocked(world, target, nowMillis)) continue;
        auto& health = world.get<Health>(target);
        if (slots[active->slot].independent) {
            const double missing = std::max(0.0, health.max - health.current);
            health.current += repair.amount * (missing / repair.missingHealth);
        } else {
            health.current += repair.amount;
        }
    }
}

/// Pays `cost` out of the flower's pool, all of it or none of it.
///
/// All-or-none because a spawn is: a petal that took what mana there was and
/// came back anyway is a petal with no cost, and one that took the mana and did
/// not come back is a petal that eats the pool. The caller acts only on true.
bool payPetalMana(World& world, Entity player, const SquadEntityIndex* squads, double cost, bool pay) {
    if (!(cost > 0.0)) return true;
    auto upfront = [&](Entity flower, double share) {
        const auto* pool = world.tryGet<ManaPool>(flower);
        const auto* mod = world.tryGet<PlayerModifiers>(flower);
        const double room = pool && mod && mod->magicSponge
            ? std::max(0.0, pool->max * (mod->uniqueManaDeferral ? kUniqueManaDeferral : 0.25) - pool->deferred) : 0.0;
        return share - std::min(share * .5, room);
    };
    auto affordable = [&](Entity flower, double share) {
        const auto* pool = world.tryGet<ManaPool>(flower);
        return pool && pool->has() && pool->current >= upfront(flower, share);
    };
    auto debit = [&](Entity flower, double share) {
        auto& pool = world.get<ManaPool>(flower);
        const double immediate = upfront(flower, share);
        pool.current -= immediate;
        pool.deferred += share - immediate;
        pool.repaymentPerSecond += (share - immediate) * .25;
        const auto* mods = world.tryGet<PlayerModifiers>(flower);
        const auto* hp = world.tryGet<Health>(flower);
        if (mods && mods->manaShieldFraction > 0 && hp) {
            if (auto* shield = world.tryGet<ShieldState>(flower))
                shield->amount = std::min(hp->max, shield->amount + share * mods->manaShieldFraction);
        }
    };
    const auto* mod = world.tryGet<PlayerModifiers>(player);
    const auto* members = mod && mod->sharesMana && squads ? squads->membersOf(player) : nullptr;
    if (!members) {
        if (!affordable(player, cost)) return false;
        if (pay) debit(player, cost);
        return true;
    }
    std::vector<Entity> others;
    const auto* origin = world.tryGet<Transform>(player);
    for (const auto& member : *members) {
        const auto* at = world.tryGet<Transform>(member.body);
        const auto* peer = world.tryGet<PlayerModifiers>(member.body);
        if (member.body != player && peer && peer->sharesMana && at && origin &&
            at->realm == origin->realm && isStanding(world, member.body)) others.push_back(member.body);
    }
    // Recompute after removing an insolvent ally. A lone caster pays full cost.
    const auto perMember = [&] {
        const double scale = mod->uniqueManaSharing && !others.empty() ? 1 - kUniqueManaShareDiscount : 1.0;
        return cost * scale / (others.size() + 1);
    };
    double share = perMember();
    for (;;) {
        const auto end = std::remove_if(others.begin(), others.end(), [&](Entity e){ return !affordable(e, share); });
        if (end == others.end()) break;
        others.erase(end, others.end());
        share = perMember();
    }
    if (!affordable(player, share)) return false;
    if (pay) {
        debit(player, share);
        for (Entity e : others) debit(e, share);
    }
    return true;
}

bool canAffordMana(World& world, Entity player, const SquadEntityIndex* squads, double cost) {
    return payPetalMana(world, player, squads, cost, false);
}

/// A magic stick's storm rather than a member of its type's squad. See
/// Pet::expiresAtMillis.
bool isTimedPet(World& world, Entity pet) {
    const Pet* tag = world.tryGet<Pet>(pet);
    return tag != nullptr && tag->expiresAtMillis > 0.0;
}

/// Puts `amount` back, up to the pool's ceiling. Silently does nothing on a
/// flower with no pool -- an orb worn without anything granting one restores
/// mana into a bar that cannot hold it.
void restoreMana(World& world, Entity player, double amount) {
    if (!(amount > 0.0)) return;
    ManaPool* pool = world.tryGet<ManaPool>(player);
    if (pool == nullptr || pool->max <= 0.0) return;
    if (const auto* tree = world.tryGet<PlayerSkillTree>(player))
        amount *= tree->skills.effectScale(SkillId::ManaRegen);
    const auto* mods = world.tryGet<PlayerModifiers>(player);
    pool->current = std::min(pool->max, pool->current + amount * (mods ? mods->magicRegenScale : 1.0));
}

void healPlayer(World& world, Entity player, double amount, double nowMillis,
                double naturalAmount = 0.0) {
    if (amount <= 0.0) return;
    // A dandelion's lockout. Asked here rather than at each caller -- the
    // flower's passive regeneration and a rose coming home -- for the reason
    // CombatSystem::healingBlocked exists: a heal that forgot to ask would be
    // the one hole the petal has.
    if (CombatSystem::healingBlocked(world, player, nowMillis)) return;
    Health* health = world.tryGet<Health>(player);
    // Healing a corpse is a respawn, and that decision is not a petal's.
    if (!health || !health->alive()) return;
    CombatSystem::landHeal(world, player, *health, amount, amount - naturalAmount);
}

/// The velocity a bubble drops into the flower to carry it `distance`.
///
/// gardn's bubble is an IMPULSE, not a displacement: it adds to the flower's
/// velocity (`player.velocity += v`) and lets the same friction that governs
/// walking spend it over the next half second. That is the whole difference
/// between a pop that reads as a launch and one that reads as a jump cut --
/// this used to walk the flower to the far end of the pop inside a single
/// tick, which arrives on the client as a teleport however smoothly the ease
/// then chases it.
///
/// Delivering the same reach as momentum means inverting the decay. An impulse
/// `v` left alone travels `v * dt * (d + d^2 + ...)` = `v * dt * d / (1 - d)`
/// before it dies, where `d` is `integrateVelocity`'s per-tick decay -- the
/// first power rather than the zeroth because the ring is stepped AFTER
/// movement, so the tick that spends the impulse has already decayed it once.
/// Walls need no special care any more: the impulse is spent through
/// stepCollide like every other velocity, which substeps and refuses a wall
/// crossing, and it was tunnelling out of sealed rooms that made the old
/// teleport walk itself out by hand in the first place.
double popImpulse(double distance, double dt) {
    if (!(dt > 0.0) || !(distance > 0.0)) return 0.0;
    const double decay = std::pow(1.0 - kMoveFriction, dt * kFrictionReferenceRate);
    const double travelPerUnitSpeed = dt * decay / (1.0 - decay);
    // A decay of exactly 1 (dt of zero) or of zero (a step long enough to kill
    // the impulse outright) leaves nothing to invert.
    if (!(travelPerUnitSpeed > 1e-9)) return 0.0;
    return distance / travelPerUnitSpeed;
}

/// A flower that is no longer standing (isStanding). Every caller has
/// already asked isAlive, so for them this is exactly "marked Dead, or out of
/// health".
bool playerIsDown(World& world, Entity player) { return !isStanding(world, player); }

/// Two bodies of one person: a splitter's halves share a connection. Combat's
/// oneConnection, for the one question this system asks of it -- whether a
/// crown's wearer is lending to itself. A bot's connection is 0 and two bots
/// are two people.
bool oneConnection(World& world, Entity a, Entity b) {
    const PlayerAccount* first = world.tryGet<PlayerAccount>(a);
    const PlayerAccount* second = world.tryGet<PlayerAccount>(b);
    return first != nullptr && second != nullptr && first->connection != 0 &&
           first->connection == second->connection;
}

void scaleCombination(PetalStats& stats, double strength) {
    stats.health *= strength;
    stats.damage *= strength;
    stats.petalArmor *= strength;
    stats.critDamage *= strength;
    stats.poisonPerSecond *= strength;
    stats.lightningDamagePerHit *= strength;
}

/// A live petal's stats, with the reload a mimic's copy pays in place of its
/// own tier's.
PetalStats instanceStats(World& world, const ContentRegistry& registry, const PetalInstance& instance) {
    auto stats = equippedPetalStats(
        registry, EquippedPetal{instance.configIndex, instance.rarity,
                                instance.mimicked ? instance.reloadRarity : instance.rarity});
    stats = computerSetStats(registry,world,instance.owner,instance.configIndex,instance.rarity,stats);
    scaleCombination(stats, instance.combinationStrength);
    return stats;
}

} // namespace

bool spendPetalMana(World& world, Entity player, const SquadEntityIndex* squads, double cost) {
    return payPetalMana(world, player, squads, cost, true);
}

int liveMoonSlotOf(const ContentRegistry& registry, const Loadout& loadout) {
    const auto modern = registry.petalIndex("moon_rock");
    return bestCopySlot(modern == kInvalidIndex ? registry.petalIndex(kMoonPetalId) : modern,
                        [&](int i) { return equippedPetal(registry, loadout, i); });
}

bool championCrownTier(const ContentRegistry& registry, const Loadout& loadout, Rarity& tier) {
    bool worn = false;
    for (int i = 0; i < kLoadoutActiveSlots; ++i) {
        // Resolved, so a mimic beside a crown is a crown at the mimic's tier.
        const EquippedPetal slot = equippedPetal(registry, loadout, i);
        if (slot.empty() || !petalLendsBasic(registry.petal(slot.configIndex))) continue;
        if (!worn || petalRank(slot.rarity) > petalRank(tier)) tier = slot.rarity;
        worn = true;
    }
    return worn;
}

// ---------------------------------------------------------------------------
// Tick
// ---------------------------------------------------------------------------

namespace {
void advanceHoneyBait(HoneyBait& bait, Transform& at, double radius, const Terrain* terrain, double dt) {
    const double step = std::min(bait.travel, bait.velocity.length() * std::max(0.0, dt));
    if (step <= 0.0) return;
    const Vec2 desired = at.position + bait.velocity.normalized() * step;
    if (terrain) {
        const auto wall = terrain->resolveWall(desired, radius, at.realm);
        if (wall.collided || wall.unresolved || terrain->segmentBlocked(at.position, desired, at.realm)) {
            bait.travel = 0.0;
            return;
        }
    }
    at.position = desired;
    at.angle += dt * 0.85;
    bait.travel -= step;
}
} // namespace

double PetalSystem::secondaryActionReadyAt(const World& world, Entity player,
                                          const PetalConfig& config, const PetalInstance& petal) {
    const double interval = petal.nextActionIntervalMillis;
    const double rate = secondaryActionRate(world, player, config);
    const double speedup = rate > 1.0 && interval > net::kTickMillis
        ? interval - secondaryActionWait(interval, rate) : 0.0;
    return petal.nextActionMillis - speedup;
}

void PetalSystem::advanceMarbleReloadsInSlowTick(World& world, const ContentRegistry& registry,
                                              double previousMillis, double excessMillis) {
    const auto marble = registry.petalIndex("marble");
    const auto magicMarble = registry.petalIndex("magic_marble");
    const auto isMarble = [&](std::uint16_t index) {
        return index != kNoPetal && (index == marble || index == magicMarble);
    };
    // Keep the interval that actually advances the shot in flight. Shifting
    // only pending deadlines leaves ready slots ready when cadence recovers.
    const auto delayPending = [&](double& deadline) {
        if (deadline > previousMillis) deadline += excessMillis;
    };
    Query<Loadout, PetalSlotState>{world}.each([&](Entity, Loadout& loadout, PetalSlotState& history) {
        for (std::size_t i = 0; i < history.slots.size(); ++i) {
            auto& slot = history.slots[i];
            auto& worn = loadout.slots[i];
            if (!isMarble(slot.configIndex) || worn.configIndex != slot.equippedIndex) continue;
            delayPending(worn.reloadReadyAtMillis);
            for (double& deadline : slot.instanceReadyAtMillis) delayPending(deadline);
        }
    });
    Query<PetalInstance>{world}.each([&](Entity, PetalInstance& petal) {
        if (isMarble(petal.configIndex)) delayPending(petal.nextProjectileMillis);
    });
}

void PetalSystem::run(World& world, const ContentRegistry& registry, double nowMillis, double dt,
                      CommandBuffer& commands, const Terrain* terrain, EventQueue* events) {
    activeRegistry_ = &registry;
    struct RegistryGuard { PetalSystem* self; ~RegistryGuard() { self->activeRegistry_ = nullptr; } } guard{this};
    bindTo(world);
    events_ = events;
    terrain_ = terrain;
    Query<BurrowState> burrows{world};burrows.each([&](Entity e,BurrowState& burrow){if(nowMillis>=burrow.untilMillis||world.has<Dead>(e))burrow.active=false;});
    Query<HoneyBait, Transform, Body, Lifetime> baits{world};
    baits.each([&](Entity e, HoneyBait& bait, Transform& at, Body& body, Lifetime& life) {
        life.remainingSeconds -= dt;
        if (life.remainingSeconds <= 0 || world.has<Dead>(e)) { commands.destroy(e); return; }
        advanceHoneyBait(bait, at, body.radius, terrain, dt);
        if (auto* field = world.tryGet<GroundEffect>(e)) {
            double fire = 0.0, poison = 0.0;
            if (const auto* loadout = world.tryGet<Loadout>(bait.owner)) {
                for (int i = 0; i < std::min(loadout->activeSlots, kLoadoutActiveSlots); ++i) {
                    if (loadout->slots[i].broken) continue;
                    const auto item = equippedPetal(registry, *loadout, i);
                    if (item.empty()) continue;
                    const auto& id = registry.petal(item.configIndex).id;
                    if (id == "hel_honey") fire = std::max(fire, hellHoneyBurnPerSecond(item.rarity));
                    if (id == "irey") poison = std::max(poison, poisonHoneyDamagePerSecond(item.rarity));
                }
            }
            field->kind = GroundEffectKind::Poison;
            field->radius = fire > 0.0 || poison > 0.0 ? body.radius * 2.0 : 0.0;
            field->burnPerSecond = fire;
            field->damagePerSecond = poison;
            field->poisonDurationMillis = 3000.0;
        }
    });
    Query<AttachedSilk,Transform> silk{world};
    silk.each([&](Entity e,AttachedSilk& attached,Transform& at){
        const auto* target=world.tryGet<Transform>(attached.target);
        const auto* owner=world.tryGet<Transform>(attached.owner);
        if(!isStanding(world,attached.owner) || !isStanding(world,attached.target) ||
           !target || !owner || owner->realm!=target->realm || world.has<Dead>(e)) {
            commands.destroy(e);return;
        }
        at.position=target->position;at.realm=target->realm;
    });
    Query<PlantedMeteor, Lifetime> meteors{world};
    meteors.each([&](Entity e, PlantedMeteor&, Lifetime& life) {
        life.remainingSeconds -= dt;
        if (life.remainingSeconds <= 0 || world.has<Dead>(e)) commands.destroy(e);
    });
    std::vector<Entity> landedWebs;
    Query<WebFlight, Transform, GroundEffect, Body> flyingWebs{world};
    flyingWebs.each([&](Entity e, WebFlight& flight, Transform& at, GroundEffect& field, Body& body) {
        flight.elapsed += dt;
        const double t = clamp(flight.elapsed / flight.duration, 0.0, 1.0);
        at.position = flight.from + (flight.to - flight.from) * t;
        at.angle += dt * kTau;
        body.radius = flight.radius * (0.2 + 0.8 * t);
        if (t >= 1.0) { field.radius = flight.radius; landedWebs.push_back(e); }
    });
    for (Entity e : landedWebs) world.remove<WebFlight>(e);
    // A ring can only advance petals whose owner still has a loadout. Reap
    // orphans even if the owner's removal bypassed the normal body teardown.
    // Released shots and planted effects have their own lifetime components.
    const bool limitVolleys = volleyEntityLimit > 0;
    if (limitVolleys) {
        for (auto owner = volleyEntitiesByOwner_.begin(); owner != volleyEntitiesByOwner_.end();) {
            if (!world.isAlive(owner->first)) {
                owner = volleyEntitiesByOwner_.erase(owner);
            } else {
                owner->second = 0;
                ++owner;
            }
        }
        projectiles_->each([&](Entity, ProjectileTag&, Projectile& shot) {
            if (shot.owner != NULL_ENTITY) ++volleyEntitiesByOwner_[shot.owner];
        });
    }
    // Count the ring here, before the action loop. Queued destruction above
    // has not removed any bodies yet, so it still counts against the cap.
    attachedPetals_->each([&](Entity e, PetalInstance& petal) {
        if (limitVolleys && petal.owner != NULL_ENTITY) ++volleyEntitiesByOwner_[petal.owner];
        if (!world.has<Loadout>(petal.owner)) commands.destroy(e);
    });
    // A snapshot of handles, not a live query: everything this system does --
    // spawning a petal, breaking one, firing a volley -- is structural, and
    // none of it may happen while a query holds column pointers. Taking the
    // snapshot first is what makes the direct create/destroy calls below legal,
    // and is why the phase's CommandBuffer goes unused here.
    (void)commands;
    players_->collect(playerList_);
    gatherUniqueAuras(world, registry);
    // A ring-wearing NPC goes through every step below as a flower does. Its
    // Health never moves (an NPC's pool is fixed), so it is never "down".
    ringNpcs_->collect(ringNpcList_);
    playerList_.insert(playerList_.end(), ringNpcList_.begin(), ringNpcList_.end());
    // Once for the tick, before any petal is placed: every player's ring reads
    // the same set of mob positions, as the reference's does.
    rebuildAttractionGrid(world);
    gatherCrownLenders(world, registry);
    std::vector<Entity> mines;
    Query<PlantedMine, Transform>{world}.collect(mines);
    for (const Entity mine : mines) {
        if (world.has<Dead>(mine)) continue;
        const auto state = world.get<PlantedMine>(mine);
        const auto at = world.get<Transform>(mine);
        if (!isStanding(world, state.owner) ||
            world.get<Transform>(state.owner).realm != at.realm ||
            nowMillis >= state.expiresAtMillis) {
            world.add<Dead>(mine);
            continue;
        }
        if (nowMillis < state.armedAtMillis ||
            !touchesGridMob(world, at.realm, at.position, 20.0, true, true)) continue;
        const double radius = explosionTalentRadius(world,state.owner,voidLandmineBlastRadius(state.rarity));
        emitDamageBurst(world, state.owner, at.position, radius,
                        kVoidLandmineBaseDamage * referenceOffenseScale(registry.petal(registry.petalIndex("void_landmine")),state.rarity)*state.combinationStrength, false, nowMillis, true);
        attractionGrid_.query(at.realm, at.position, radius, attractionCandidates_);
        for (const Entity target : attractionCandidates_) {
            if (!isStanding(world, target) || !world.has<Motion>(target) ||
                world.has<Pet>(target) || world.has<NpcTag>(target)) continue;
            const Vec2 offset = world.get<Transform>(target).position - at.position;
            if (offset.lengthSq() > radius * radius) continue;
            const Vec2 direction = offset.lengthSq() > 1e-12 ? offset.normalized() : Vec2{1,0};
            const double push = voidLandmineBaseImpulse(state.rarity) /
                                bodyMass(world.tryGet<Body>(target));
            world.ensure<Knockback>(target).impulse += direction * push;
        }
        world.get<PlantedMine>(mine).detonated=true;
        world.add<Dead>(mine);
    }


    const auto meteorMob = registry.mobIndex("jurassic_meteor");
    for (const Entity player : playerList_) {
        if (!world.isAlive(player)) continue;
        // Per-player, and never carried between two of them: a scripted effect
        // queued for one flower must not fire out of the next one's ring.
        pendingSpawns_.clear();
        pendingBreaks_.clear();
        if (playerIsDown(world, player)) {
            clearRing(world, player);
            // The bank dies with the flower. It is armour a standing flower
            // accumulated, not a possession like the loadout, and carrying it
            // through the death card would hand a respawn ten free hits'
            // worth of it at the moment it is most protected anyway.
            if (ArmorStackState* armor = world.tryGet<ArmorStackState>(player)) {
                *armor = ArmorStackState{};
            }
            if (auto* mods = world.tryGet<PlayerModifiers>(player)) {
                mods->jurassicAmuletBonus = 0.0;
                mods->jurassicAmuletFlatDamage = 0.0;
            }
            continue;
        }
        // Before the slot pass, because retiring a pet puts the petal that
        // hatched it back on cooldown and the slot pass is what serves that.
        if (fundWornMagic(world, registry, player, nowMillis, dt))
            recomputeModifiers(world, registry, player, nowMillis);
        recoverDistantPets(world, player, meteorMob);
        expireTimedPets(world, player, nowMillis);
        runPetBroods(world, registry, player, nowMillis);
        carryLoosePetalsAcrossRealms(world, player);
        reconcileSlots(world, registry, player, nowMillis);
        serveLentPetal(world, registry, player, nowMillis);
        const Aggregate aggregate = recomputeModifiers(world, registry, player, nowMillis);
        if (aggregate.modifiers.magicOpalTier >= 0) {
            auto& roll = world.ensure<MagicOpalRoll>(player);
            if (nowMillis >= roll.nextMillis) {
                roll.multiplier = rng_.chance(.25) ? 3.0 : 1.0;
                roll.nextMillis = nowMillis + 5000.0;
            }
        }
        if (auto* status = world.tryGet<Afflictions>(player); status && status->blindUntilMillis > nowMillis)
            status->blindUntilMillis = std::max(nowMillis, status->blindUntilMillis - aggregate.modifiers.blindRecovery * dt * 1000.0);
        tickArmorStacks(world, registry, player, aggregate, dt);
        applyPassiveHeal(world, registry, player, aggregate, nowMillis, dt);
        updateManaPool(world, player, aggregate, dt);
        applyRaindropAura(world, registry, player, world.get<PetalSlotState>(player), aggregate,
                          nowMillis);
        strikeWornLightning(world, registry, player, nowMillis);
        updateRing(world, player, aggregate, dt);
        placePetals(world, registry, player, aggregate, nowMillis, dt, terrain);
        runActions(world, registry, player, nowMillis, dt);
        dischargeCapacitors(world, registry, player, nowMillis, dt);
        // Last, so a battery that goes flat is taken off the ring AFTER this
        // tick's placement rather than being flown to an orbit point it is
        // about to be reaped from.
        strikeBatteries(world, registry, player, nowMillis);
    }

    std::vector<Entity> radiatingShots;
    const auto stardust = registry.petalIndex("void_stardust");
    const auto magicStardust = registry.petalIndex("magic_void_stardust");
    Query<Projectile,Transform>{world}.without<Dead>().each(
        [&](Entity entity, Projectile& shot, Transform&) {
            if (shot.petalConfigIndex != kNoPetal && nowMillis >= shot.nextRadiationMillis &&
                (shot.petalConfigIndex == stardust || shot.petalConfigIndex == magicStardust))
                radiatingShots.push_back(entity);
        });
    // Creating clouds can relocate ECS rows; only retain entity handles.
    for(Entity e:radiatingShots) {
        auto* shot=world.tryGet<Projectile>(e);
        if(!shot || shot->petalConfigIndex==kNoPetal || nowMillis<shot->nextRadiationMillis)continue;
        const auto& config=registry.petal(shot->petalConfigIndex);
        if((config.id!="void_stardust" && config.id!="magic_void_stardust") || !config.radiation.present)continue;
        const auto* ownerAt=world.tryGet<Transform>(shot->owner);
        const auto at=world.get<Transform>(e);
        if(!ownerAt || ownerAt->realm!=at.realm || !isStanding(world,shot->owner))continue;
        const double interval=std::max(config.radiation.intervalMillis,net::kTickMillis);
        shot->nextRadiationMillis=nowMillis+interval;
        const auto owner=shot->owner;const auto rarity=shot->rarity;
        const auto* mods=world.tryGet<PlayerModifiers>(owner);
        const double damage=config.radiation.poisonPerSecond*referenceOffenseScale(config,rarity)*
            shot->effectStrength*kRadiationDamageScale*(mods ? mods->petalDamageScale * mods->radiationDamageScale : 1.0);
        const Entity cloud=emitGroundEffect(world,owner,at.position,GroundEffectKind::Radiation,
            baseRadiationRadius(config,rarity) * (mods ? mods->radiationRadiusScale : 1.0),
            damage,1.0,rarity,interval/1000.0+net::kTickSeconds);
        if(auto* field=world.tryGet<GroundEffect>(cloud)) {
            field->poisonDurationMillis = config.radiation.poisonDurationMillis;
            if (config.id == "magic_void_stardust") {
                field->burnPerSecond = damage * .25;
                field->stackedDamageEmitter = e;
            }
        }
    }
    for(Entity owner:playerList_) {
        if(!isStanding(world,owner))continue;
        const auto* worn=world.tryGet<Loadout>(owner);
        const auto* origin=world.tryGet<Transform>(owner);if(!worn||!origin)continue;
        double rate=0, manaRate=0;
        for(int slot=0;slot<std::min(worn->activeSlots,kLoadoutActiveSlots);++slot) {
            const auto item=equippedPetal(registry,*worn,slot);
            if (!item.empty() && registry.petal(item.configIndex).id == "magic_void_halo")
                manaRate = std::max(manaRate, 2.0 * petalManaScale(item.rarity));
            if(!item.empty() && registry.petal(item.configIndex).id=="void_halo")
                rate=std::max(rate,registry.petal(item.configIndex).passiveHeal*(8.0/3.0)*petalHealScale(item.rarity));
        }
        if(rate<=0 && manaRate<=0)continue;
        const auto from=*origin;
        const auto* location=world.tryGet<PlayerLocation>(owner);
        const Vec2 viewport=location?location->viewport:Vec2{kViewportWidth,kViewportHeight};
        const Vec2 centre=terrain?boundedViewportCentre(from.position,viewport,terrain->cameraExtent(from.realm)):from.position;
        for(Entity target:playerList_) {
            if(target==owner || !isStanding(world,target) || CombatSystem::canDamage(world,owner,target))continue;
            const auto* at=world.tryGet<Transform>(target);if(!at||at->realm!=from.realm)continue;
            if(std::abs(at->position.x-centre.x)<=viewport.x*.5 && std::abs(at->position.y-centre.y)<=viewport.y*.5) {
                healPlayer(world,target,rate*dt,nowMillis);
                restoreMana(world,target,manaRate*dt);
            }
        }
    }
    // First let recoverDistantPets relocate the active slots and broods.
    // Only then reap strays still separated from their owner. A distant
    // pet in the same realm can still be following a valid command.
    // Finish the query before removing bodies, ahead of combat and pet AI.
    mobScratch_.clear();
    Query<Pet, Transform>{world}.each([&](Entity e, Pet& pet, Transform& at) {
        const auto* owner = world.tryGet<Transform>(pet.owner);
        if (!owner || owner->realm != at.realm || !isStanding(world, pet.owner))
            mobScratch_.push_back(e);
    });
    for (Entity e : mobScratch_) world.destroy(e);
    mobScratch_.clear();

    // Rebuild from living Apex wearers each tick. Aura recipients never relay it.
    struct CorruptionSource { Vec2 position; Realm realm; bool zenith = false; };
    std::vector<CorruptionSource> sources;
    Query<PlayerTag, PlayerVisuals, Transform, PlayerProgress> flowers{world};
    bool corruptionPvpActive = false;
    flowers.each([&](Entity, PlayerTag&, PlayerVisuals& visuals, Transform&, PlayerProgress&) {
        visuals.nearbyCorruption = false;
        visuals.inApexHuntTruce = false;
        corruptionPvpActive |= visuals.optedIntoCorruptionPvp() || visuals.hyperCorruptionExposed;
    });
    // Both stop corruption attacks in either direction, but only the ward reaches 1200.
    constexpr double kUniqueWardRadius = 1200.0;
    struct TruceCenter { Vec2 position; Realm realm; double radius; };
    // Only living primary-slot wearers project it. Recipients never relay it.
    std::vector<TruceCenter> truceCenters;
    if (corruptionPvpActive) {
        flowers.each([&](Entity e, PlayerTag&, PlayerVisuals& visuals, Transform& at, PlayerProgress&) {
            if (visuals.zenithWard && !playerIsDown(world, e))
                truceCenters.push_back({at.position, at.realm, kUniqueWardRadius});
        });
        Query<MobTag, MobType, Transform>{world}.without<Pet, Dead, WaveEnemy>().each(
            [&](Entity, MobTag&, MobType& mob, Transform& at) {
                if (mob.rarity == Rarity::Ascendant) truceCenters.push_back({at.position, at.realm, kApexCorruptionAuraRadius});
            });
    }
    flowers.each([&](Entity e, PlayerTag&, PlayerVisuals& visuals, Transform& at, PlayerProgress& progress) {
        visuals.inApexHuntTruce = std::any_of(truceCenters.begin(), truceCenters.end(), [&](const auto& center) {
            return center.realm == at.realm && distanceSq(center.position, at.position) <= center.radius * center.radius;
        });
        if (!visuals.inApexHuntTruce && visuals.apexCorruption && progress.level >= 20 && !playerIsDown(world, e))
            sources.push_back({at.position, at.realm, visuals.zenithCorruption});
    });
    if (!sources.empty()) flowers.each([&](Entity e, PlayerTag&, PlayerVisuals& visuals, Transform& at, PlayerProgress& progress) {
        if (visuals.zenithWard || visuals.inApexHuntTruce || visuals.optedIntoCorruptionPvp() ||
            progress.level < 20 || playerIsDown(world, e)) return;
        visuals.nearbyCorruption = std::any_of(sources.begin(), sources.end(), [&](const CorruptionSource& source) {
            return !visuals.blocksCorruption(source.zenith) && at.realm == source.realm &&
                (at.position - source.position).lengthSq() <= kApexCorruptionAuraRadius * kApexCorruptionAuraRadius;
        });
    });

    // Not left dangling between ticks, for the reason CombatSystem states: the
    // queue is cleared once the snapshot has carried it, and a stray strike
    // from a later system or a test must not write into it afterwards.
    events_ = nullptr;
    terrain_ = nullptr;
}

void PetalSystem::foldModifiers(World& world, const ContentRegistry& registry, double nowMillis,
                               double dt) {
    bindTo(world);
    players_->collect(playerList_);
    for (const Entity player : playerList_) {
        // A corpse keeps the modifiers it died with: run() clears its ring
        // rather than recomputing, and respawn re-folds from the live loadout.
        if (!world.isAlive(player) || playerIsDown(world, player)) continue;
        fundWornMagic(world, registry, player, nowMillis, dt);
        const Aggregate aggregate = recomputeModifiers(world, registry, player, nowMillis);
        // Movement consumes this drift before run() rebuilds the modifiers.
        auto* modifiers = world.tryGet<PlayerModifiers>(player);
        if (modifiers && dt > 0 && aggregate.nitroManaPerSecond > 0 &&
            spendPetalMana(world, player, squads, aggregate.nitroManaPerSecond * dt)) {
            modifiers->petalDriftVelocity += aggregate.nitroBoost;
        }
        renewShovelBeforeMovement(world, registry, player, nowMillis);
    }
}

void PetalSystem::renewShovelBeforeMovement(World& world, const ContentRegistry& registry,
                                           Entity player, double nowMillis) {
    const auto* burrow = world.tryGet<BurrowState>(player);
    if (!burrow || !burrow->active || nowMillis < burrow->untilMillis) return;
    const auto* input = world.tryGet<PlayerInput>(player);
    const auto* loadout = world.tryGet<Loadout>(player);
    if (!input || !input->current.defending() || !loadout) return;

    // Movement comes before petal actions. Renew an already-formed shovel
    // here so a continuously burrowed player never collides as a surface body.
    for (const Entity petal : loadout->spawned) {
        const auto* instance = world.tryGet<PetalInstance>(petal);
        if (!instance || instance->slot >= std::min(loadout->activeSlots, kLoadoutActiveSlots) ||
            nowMillis < instance->nextActionMillis || !world.has<Transform>(petal) ||
            !isStanding(world, petal)) continue;
        const auto item = equippedPetal(registry, *loadout, instance->slot);
        if (item.configIndex != instance->configIndex || item.rarity != instance->rarity) continue;
        const auto& config = registry.petal(instance->configIndex);
        if (config.burrowDurationMillis <= 0) continue;
        // A newly created ring starts empty. Share only the renewal actually
        // paid by the original ordinary shovel, never a fresh dive or mana.
        if (auto* link = world.tryGet<SplitBurrowRenewal>(player);
            link && link->remaining > 0 && link->deadline == burrow->untilMillis && config.id == "shovel" &&
            world.isAlive(link->other) && !playerIsDown(world, link->other)) {
            auto* twin = world.tryGet<BurrowState>(link->other);
            const auto* ring = world.tryGet<Loadout>(link->other);
            const auto* control = world.tryGet<PlayerInput>(link->other);
            if (twin && twin->active && twin->untilMillis == link->deadline &&
                control && control->current.defending() && ring && instance->slot < ring->activeSlots) {
                const auto copy = equippedPetal(registry, *ring, instance->slot);
                if (copy.configIndex == item.configIndex && copy.rarity == item.rarity) {
                    twin->untilMillis = nowMillis + config.burrowDurationMillis;
                    link->deadline = twin->untilMillis;
                    --link->remaining;
                }
            }
        }
        startShovelBurrow(world, registry, player, petal, *instance, config.burrowDurationMillis,
                          instanceStats(world, registry, *instance), nowMillis);
        return;
    }
}

void PetalSystem::startShovelBurrow(World& world, const ContentRegistry& registry, Entity player,
                                  Entity petal, const PetalInstance& instance, double duration,
                                  const PetalStats& stats, double nowMillis) {
    const auto slot = instance.slot;
    const auto sub = instance.subIndex;
    auto& burrow = world.ensure<BurrowState>(player);
    // Both movement renewal and normal use come through here. One surface
    // window per flower, even when several slots are ready simultaneously.
    constexpr double riftSurfaceMillis = 1000.0;
    if (world.has<RiftPlayer>(player) && burrow.untilMillis > 0 &&
        nowMillis < burrow.untilMillis + riftSurfaceMillis) return;
    burrow.active = true;
    burrow.untilMillis = nowMillis + duration;
    burrow.predatorIndices.fill(kInvalidIndex);
    spendPetal(world, registry, player, petal, slot, sub, stats, nowMillis);
}

void PetalSystem::bindTo(World& world) {
    // A Query caches archetype indices, and those belong to one world. A test
    // that reuses the system across worlds must not inherit the old cache.
    if (bound_ == &world && players_) return;
    bound_ = &world;
    volleyEntitiesByOwner_.clear();
    sleepingCompassSites_.clear();
    attachedPetals_ = std::make_unique<Query<PetalInstance>>(world);
    projectiles_ = std::make_unique<Query<ProjectileTag, Projectile>>(world);
    players_ = std::make_unique<Query<PlayerTag, Transform, Loadout, PetalRing>>(world);
    ringNpcs_ = std::make_unique<Query<NpcTag, Transform, Loadout, PetalRing>>(world);
    mobs_ = std::make_unique<Query<MobTag, Transform, Body>>(world);
    // Pets are excluded at the source rather than at each call site: no strike,
    // blast or contact trigger in the reference ever sees a summon, because the
    // grid it queries does not file them. Nor an intangible mob, which
    // nothing may touch: a petal bending toward one would chase a ghost.
    mobs_->without<Dead, Pet, Intangible>();
    npcs_ = std::make_unique<Query<NpcTag, Transform, Body, Faction>>(world);
}

void PetalSystem::rebuildAttractionGrid(World& world) {
    bindTo(world);
    attractionGrid_.clear();
    // Filed under the mob's own radius, so a boss whose edge reaches a petal
    // is a candidate for it even though its centre is cells away.
    mobs_->each([&](Entity mob, MobTag&, Transform& transform, Body& body) {
        attractionGrid_.insert(mob, transform.realm, transform.position, body.radius);
    });
    // A hostile NPC reaches for petals like the mob it is built from. The
    // players' own NPCs stay out: a petal bending toward the oracle would be
    // reaching for something it can never hit.
    npcs_->each([&](Entity npc, NpcTag&, Transform& transform, Body& body, Faction& faction) {
        if (faction.team == Team::Players) return;
        attractionGrid_.insert(npc, transform.realm, transform.position, body.radius);
    });
}

Entity PetalSystem::attractor(World& world, Vec2 orbit, Realm realm, double radius,
                              Entity holding, Entity owner) {
    if (!(radius > 0.0)) return NULL_ENTITY;
    attractionGrid_.query(realm, orbit, radius, attractionCandidates_);

    Entity nearest = NULL_ENTITY;
    double nearestClear = radius;
    const auto* visuals = world.tryGet<PlayerVisuals>(owner);
    for (const Entity mob : attractionCandidates_) {
        if (world.has<GhostTag>(mob) && (!visuals || !visuals->canSeeGhost(world.get<MobType>(mob).rarity))) continue;
        // The grid is last tick's; a mob an earlier petal killed is still in it.
        if (!world.isAlive(mob) || world.has<Dead>(mob)) continue;
        const Transform* transform = world.tryGet<Transform>(mob);
        const Body* body = world.tryGet<Body>(mob);
        if (transform == nullptr || body == nullptr) continue;
        // Off the BODY's edge -- the circle the hit test uses, per-spawn size
        // jitter and all.
        const double edge = body->radius > 0.0 ? body->radius : kMobBaseRadius;
        const double clear = (transform->position - orbit).length() - edge;
        if (clear >= radius) continue;
        if (mob == holding) return mob;
        if (clear < nearestClear) {
            nearest = mob;
            nearestClear = clear;
        }
    }
    return nearest;
}

// ---------------------------------------------------------------------------
// Slots: spawning, breaking, reloading
// ---------------------------------------------------------------------------

void PetalSystem::clearRing(World& world, Entity player) {
    // The field only. A corpse's LOADOUT is left exactly as it was -- which
    // petal is in which slot, what health it had, how much of its reload is
    // still to run -- because that is all a downed flower is in the reference:
    // a player the ring pass steps over, not one whose slots are reset. It
    // matters because a corpse can be raised: a yggdrasil hands the flower back
    // the ring it went down with, rather than eight slots' worth of fresh
    // reload. A respawn pays those reloads regardless, because it arrives on a
    // brand new entity whose slot state has never seen a petal.
    if (Loadout* loadout = world.tryGet<Loadout>(player)) {
        for (const Entity petal : loadout->spawned) removePetal(world, petal);
        loadout->spawned.clear();
    }
    if (PetalSlotState* state = world.tryGet<PetalSlotState>(player)) {
        for (PetalSlotState::Slot& slot : state->slots) {
            recallPets(world, slot);
            // Not "these petals were just destroyed": an empty ring on the tick
            // after a revive would otherwise charge every missing instance to
            // the shared pool and break the whole loadout at once.
            slot.populated = false;
            // The bar's number goes with the ring. A corpse is stepped over by
            // reconcileSlots, so whatever it was holding would otherwise FREEZE
            // on the death card -- and a sponge's stored damage on a body that
            // will never repay it is a number about nothing. A revive
            // republishes it on the next tick from the state it kept.
            slot.counter = -1;
        }
        // The flower may come back somewhere else entirely, and the ring is
        // laid out from where it was LAST tick: keeping the corpse's centre
        // would fly the ring in from the place it went down.
        state->ringCentreValid = false;
        // A loan is a standing flower's. Its petal went with the ring above;
        // one made to the flower once it is up again starts from scratch,
        // reload and all.
        state->lent = PetalSlotState::Lent{};
    }
}

void PetalSystem::carryPresetShovels(
    World& world, const ContentRegistry& registry, Entity player,
    const std::array<LoadoutSlot, kLoadoutSlots>& previousSlots, int previousActiveSlots) {
    auto* loadout = world.tryGet<Loadout>(player);
    auto* state = world.tryGet<PetalSlotState>(player);
    const auto shovel = registry.petalIndex("shovel");
    if (!loadout || !state || shovel == kInvalidIndex) return;

    std::array<double, kLoadoutActiveSlots> readyAt{};
    std::array<bool, kLoadoutActiveSlots> available{};
    for (int from = 0; from < previousActiveSlots; ++from) {
        const auto& old = previousSlots[from];
        const auto& runtime = state->slots[from];
        const auto& current = loadout->slots[from];
        const bool unchanged = from < loadout->activeSlots &&
            current.configIndex == shovel && current.rarity == old.rarity;
        if (unchanged || old.configIndex != shovel || runtime.equippedIndex != shovel ||
            runtime.configIndex != shovel || runtime.rarity != old.rarity) continue;
        available[from] = true;
        readyAt[from] = old.reloadReadyAtMillis;
    }
    for (const Entity petal : loadout->spawned) {
        const auto* instance = world.tryGet<PetalInstance>(petal);
        if (instance && instance->slot < previousActiveSlots && available[instance->slot])
            readyAt[instance->slot] = std::max(readyAt[instance->slot], instance->nextActionMillis);
    }

    // Same-slot shovels keep their own state. Match each remaining shovel only
    // once, starting with the longest outstanding timer when copies are interchangeable.
    std::array<int, kLoadoutActiveSlots> destination;
    destination.fill(-1);
    std::array<bool, kLoadoutActiveSlots> receives{};
    for (int to = 0; to < loadout->activeSlots; ++to) {
        const auto& current = loadout->slots[to];
        const auto& old = previousSlots[to];
        if (current.configIndex != shovel ||
            (to < previousActiveSlots && old.configIndex == shovel && old.rarity == current.rarity))
            continue;
        int source = -1;
        for (int from = 0; from < previousActiveSlots; ++from) {
            if (available[from] && previousSlots[from].rarity == current.rarity &&
                (source < 0 || readyAt[from] > readyAt[source])) source = from;
        }
        if (source < 0) continue;
        available[source] = false;
        destination[source] = to;
        receives[to] = true;
    }

    std::array<PetalSlotState::Slot, kLoadoutActiveSlots> transferred;
    for (int slot = 0; slot < kLoadoutActiveSlots; ++slot) {
        if (destination[slot] >= 0) {
            transferred[slot] = std::exchange(state->slots[slot], PetalSlotState::Slot{});
            loadout->slots[slot].broken = false;
            loadout->slots[slot].reloadReadyAtMillis = 0;
        } else if (receives[slot]) {
            destroySlotPetals(world, *loadout, static_cast<std::uint8_t>(slot));
            recallPets(world, state->slots[slot]);
        }
    }
    for (const Entity petal : loadout->spawned) {
        auto* instance = world.tryGet<PetalInstance>(petal);
        if (instance && instance->slot < previousActiveSlots && destination[instance->slot] >= 0)
            instance->slot = static_cast<std::uint8_t>(destination[instance->slot]);
    }
    for (int from = 0; from < previousActiveSlots; ++from) {
        const int to = destination[from];
        if (to < 0) continue;
        state->slots[to] = std::move(transferred[from]);
        loadout->slots[to].broken = previousSlots[from].broken;
        loadout->slots[to].reloadReadyAtMillis = previousSlots[from].reloadReadyAtMillis;
    }
}

void PetalSystem::reconcileSlots(World& world, const ContentRegistry& registry, Entity player,
                                 double nowMillis) {
    if (!world.has<Loadout>(player)) return;
    // ensure() can relocate the player, so it happens before any pointer into
    // its columns is taken. After this line nothing moves the player between
    // archetypes: a petal carries PetalTag and a player carries PlayerTag, so
    // no petal can ever land in the player's archetype and spawning or
    // destroying one cannot touch the columns held below.
    world.ensure<Afflictions>(player);
    PetalSlotState& state = world.ensure<PetalSlotState>(player);
    Loadout& loadout = world.get<Loadout>(player);
    const PlayerSkillTree* tree = world.tryGet<PlayerSkillTree>(player);
    const double petalHealthScale =
        tree ? tree->skills.healthScale(SkillId::PetalHealth) : 1.0;
    const double reloadScale = reloadScaleOf(world, registry, player);
    const SkillSet* skills = tree ? &tree->skills : nullptr;
    const int activeSlots=world.has<PlayerTag>(player) && skills ? slotCountForPlayer(world, player, *skills) : kLoadoutActiveSlots;
    const auto combinations = arcticCombinations(registry, activeSlots, [&](int slot) {
        return equippedPetal(registry, loadout, slot);
    });
    double relativity=1.0;
    for(int slot=0;slot<activeSlots;++slot) {
        const auto item=equippedPetal(registry,loadout,slot);
        if(!item.empty() && registry.petal(item.configIndex).id=="void_relativity") {
            relativity = std::max(relativity, voidRelativityMaxReloadScale(item.rarity));
        }
    }
    const auto* motion=world.tryGet<Motion>(player);
    const double speed=motion?motion->velocity.length():0;
    const double progress=std::clamp(speed/(kPlayerMaxSpeed*5.0),0.0,1.0);
    const double elapsed=std::max(0.0,nowMillis-state.referenceReloadTickMillis);
    state.referenceReloadTickMillis=nowMillis;
    const double bonus=elapsed*(relativity-1.0)*progress;
    if(bonus>0) for(int slot=0;slot<activeSlots;++slot) {
        auto& worn=loadout.slots[slot];
        if(worn.empty())continue;
        const auto& id=registry.petal(worn.configIndex).id;
        if(id=="arctic_sapphire" || id=="bloom" || id=="void_scythe" ||
           id=="arctic_emerald" || id=="sacrifice" || id=="ticket" || id=="golden_nazar")continue;
        if(worn.reloadReadyAtMillis>nowMillis)worn.reloadReadyAtMillis=std::max(nowMillis,worn.reloadReadyAtMillis-bonus);
        for(auto& due:state.slots[slot].instanceReadyAtMillis)
            if(due>nowMillis)due=std::max(nowMillis,due-bonus);
    }

    // What every sponge on the bar is still holding. One figure for the whole
    // flower, because the stored hits are the FLOWER's -- combat defers a hit
    // against the player, not against the petal that earned the deferral --
    // so two sponges print the same number rather than a share each.
    double storedSpongeDamage = 0.0;
    if (const SpongeDamageState* sponge = world.tryGet<SpongeDamageState>(player)) {
        for (const SpongeDamageEffect& effect : sponge->effects) {
            storedSpongeDamage += std::max(0.0, effect.remainingDamage);
        }
    }

    // And what a root has banked, on the same footing and for the same reason:
    // the stacks are the flower's, so two roots print one figure rather than
    // half of it each.
    double bankedArmorStacks = 0.0;
    if (const ArmorStackState* armor = world.tryGet<ArmorStackState>(player)) {
        bankedArmorStacks = armor->stacks;
    }

    // The moon does not stack: one slot's comes out, and every other moon on
    // the bar is built holding nothing.
    const int moonSlot = liveMoonSlotOf(registry, loadout);

    // Bucket the live petals by slot, dropping the handles the world has
    // already reaped and the ones combat killed this tick. Both count as
    // instances lost, which the health fold below charges to the pool.
    for (auto& bucket : bySlot_) bucket.clear();
    std::size_t kept = 0;
    for (const Entity petal : loadout.spawned) {
        const PetalInstance* instance = world.tryGet<PetalInstance>(petal);
        if (!instance) continue;
        // Keep a just-killed independent instance in its slot bucket for one
        // fold so its sub-index can start the correct per-instance reload.
        // It is omitted from spawned immediately, because the ring/combat must
        // already treat it as gone.
        if (instance->slot < kLoadoutSlots) bySlot_[instance->slot].push_back(petal);
        if (world.has<Dead>(petal)) continue;
        loadout.spawned[kept++] = petal;
    }
    loadout.spawned.resize(kept);

    // Only the primary row is equipped. Slots 10..19 are the storage the bar's
    // second row shows: they hold a petal, they never spawn one.
    for (int i = 0; i < kLoadoutActiveSlots; ++i) {
        const auto index = static_cast<std::size_t>(i);
        const auto slotId = static_cast<std::uint8_t>(i);
        LoadoutSlot& slot = loadout.slots[index];
        PetalSlotState::Slot& slotState = state.slots[index];
        std::vector<Entity>& live = bySlot_[index];

        if (slot.empty() || i>=activeSlots) {
            if (slotState.configIndex != kNoPetal) {
                destroySlotPetals(world, loadout, slotId);
                recallPets(world, slotState);
                slotState = PetalSlotState::Slot{};
                slot.broken = false;
                slot.reloadReadyAtMillis = 0;
                live.clear();
            }
            continue;
        }

        // What the slot really fields: itself, or for a mimic the petal to its
        // left at the mimic's tier and the left slot's reload. Everything below
        // -- the pool, the count, the reload, the spawned instances -- is sized
        // from this rather than from what the bar shows.
        const EquippedPetal equipped = equippedPetal(registry, loadout, i);
        const PetalConfig& config = registry.petal(equipped.configIndex);
        PetalStats stats = computerSetStats(registry,world,player,equipped.configIndex,equipped.rarity,equippedPetalStats(registry, equipped));
        // The Petal Health talent is folded in HERE, before the pool is sized,
        // rather than at each of the four places a pool figure is written. A
        // petal's health reaches the field through poolMax, poolHealth,
        // syncedHealth and spawnHealth; scaling one of them and not the rest is
        // how a talent turns into a petal that reloads to more than its own max.
        //
        // Rounded, as the reference rounds it at every one of the three places
        // it recomputes a petal's max. Left fractional, a pool that lands just
        // above an integer survives the exact run of hits that empties it: a
        // rare stinger under the epic talent would hold 24.3 rather than 24,
        // and survive the fourth 6-damage hit that ought to break it.
        if (stats.health > 1.0) stats.health = std::round(stats.health * petalHealthScale);
        // A moon that is not the live one is a slot of zero copies: it serves
        // its equip reload like any other, then holds nothing. Counted rather
        // than skipped, so that the count changing -- the live moon taken off,
        // a better one put on -- rebuilds the slot through the one path that
        // already knows how, full reload included.
        if(config.id=="void_trident" || config.id=="magic_void_trident")for(Entity other:playerList_) {
            if(other==player || !isStanding(world,other) || oneConnection(world,other,player))continue;
            const auto* bar=world.tryGet<Loadout>(other);if(!bar)continue;
            for(int seat=0;seat<std::min(bar->activeSlots,kLoadoutActiveSlots);++seat) {
                const auto rival=equippedPetal(registry,*bar,seat);
                if(!rival.empty() && registry.petal(rival.configIndex).id==config.id &&
                   petalRank(rival.rarity)>petalRank(equipped.rarity))stats.count=0;
            }
        }
        // Nut requires three equipped slots of its own kind and gameplay rarity.
        // Copies supplied by Duplicator/Fission are not equipped slots.
        if (config.id == "void_nut" || config.id == "magic_void_nut") {
            int matching = 0;
            for (int other = 0; other < activeSlots; ++other) {
                const auto candidate = equippedPetal(registry, loadout, other);
                if (!candidate.empty() && candidate.configIndex == equipped.configIndex &&
                    samePetalTier(candidate.rarity, equipped.rarity)) ++matching;
            }
            if (matching < 3) stats.count = 0;
        }
        const auto combination = combinations[i];
        if (config.id == "fission" || config.id == "arctic_fission" || config.id == "arctic_fusion" ||
            (config.id == "arctic_splitter" || config.id == "magic_arctic_splitter")) stats.count = 0;
        scaleCombination(stats, combination.strength);
        const bool split = fissionSplits(registry, loadout, i, equipped, stats);
        // Fission sits in the slot to the left, so the target is never loadout
        // seat 0 — but Duplicator's single-petal bonus is seat-0 only. Treat a
        // fission target as seat 0 for copy math, then triple.
        const int copySlot = split ? 0 : i;
        const int copies = orbitPetalCopies(std::max(0, stats.count), skills, copySlot,
                                       petalTier(equipped.rarity), config.stackable) *
                           (split ? 3 : 1);
        int splitBudget = 0;
        if (i > 0) {
            const auto left = equippedPetal(registry, loadout, i - 1);
            if (!left.empty() && registry.petal(left.configIndex).id == "magic_arctic_fission" &&
                !loadout.slots[i - 1].broken && magicFissionCanAffect(registry, left, equipped)) {
                splitBudget = magicFissionFragmentBudget(left.rarity);
            }
        }
        const bool sameSource = slotState.equippedIndex == slot.configIndex &&
            slotState.configIndex == equipped.configIndex && slotState.rarity == equipped.rarity &&
            slotState.reloadRarity == equipped.reloadRarity && slotState.splitBudget == splitBudget;
        const bool advanceSplit = sameSource && splitBudget && slotState.splitOnNextTick;
        const int splitStage = sameSource ? (slotState.splitStage + int(advanceSplit)) % 3 : 0;
        const int generationSize = splitStage == 1 ? 2 : splitStage == 2 ? splitBudget - 2 : 1;
        const int count = petalAnchorsRing(config) && i != moonSlot ? 0
            : std::clamp(generationSize * combination.copies * copies, 0, 64);
        const bool elemental = config.id == "void_elemental";
        double elementalShare = 1.0;
        if (elemental && count > 0) {
            // Keep the old one-body slot's Duplicator and Fission budget,
            // then divide it across the planned bodies, even if some break.
            const int singleCopies = petalCopies(1, skills, copySlot,
                                                 petalTier(equipped.rarity), config.stackable);
            const int budget = std::clamp(combination.copies * singleCopies * (split ? 3 : 1), 0, 64);
            elementalShare = static_cast<double>(budget) / count;
        }
        const double reload = reloadMillisFor(stats, reloadScale);

        if (slotState.equippedIndex != slot.configIndex ||
            slotState.configIndex != equipped.configIndex || slotState.rarity != equipped.rarity ||
            slotState.reloadRarity != equipped.reloadRarity || slotState.count != count ||
            slotState.combinationStrength != combination.strength || splitStage != slotState.splitStage) {
            destroySlotPetals(world, loadout, slotId);
            recallPets(world, slotState);
            live.clear();
            slotState = PetalSlotState::Slot{};
            slotState.configIndex = equipped.configIndex;
            slotState.equippedIndex = slot.configIndex;
            slotState.rarity = equipped.rarity;
            slotState.reloadRarity = equipped.reloadRarity;
            slotState.count = count;
            slotState.splitStage = splitStage;
            slotState.combinationStrength = combination.strength;
            // `clumped` alone is enough: a four-grain clump of sand is four
            // petals that break and reload one at a time, not one health bar
            // shared four ways. `independentHealth` is the second, rarer way
            // the same thing is declared (light, whose grains orbit apart).
            // The left-slot Duplicator creates a second complete body from
            // a single petal. Give those bodies separate health and reloads
            // without changing the health model of native multi-petal slots.
            const bool duplicatedSingle = stats.breakable && stats.count == 1 && count > 1;
            // A card draws its own durability even when it is the only body in the slot.
            slotState.independent = config.id == "card" || (splitStage ? stats.breakable :
                (count > 1 && (config.independentHealth || config.clumped || duplicatedSingle) &&
                 !(split && stats.requiredMana > 0)));
            slotState.poolMax = stats.health;
            slotState.poolHealth = stats.health;
            slotState.syncedHealth = stats.health;
            // A petal serves its full reload BEFORE it appears, every time the
            // slot's contents change. The reference puts a newly equipped petal
            // on cooldown at the moment it is equipped, and rebuilds a saved
            // loadout the same way -- so a ring is never handed back whole: it
            // fills in one slot at a time, on login as well as on a swap. The
            // free reload this used to grant was also a way to dodge one, by
            // dragging a spare into the slot of a petal that had just broken.
            //
            // A clump too, each grain on its own timer. The reference builds a
            // clump's per-instance cooldowns EMPTY, so sand and light came back
            // the instant they were swapped onto the bar; the user asked for
            // swaps to reload (2026-10-04), so this deliberately departs from
            // it. The slot-level flag stays down: for a clump it is derived
            // from the grains further on.
            const double naturalEquipReload = config.petMobIndex != kInvalidIndex && config.petLifetimeMillis <= 0.0
                                                  ? std::min(reload, 1000.0) : reload;
            const double equipReload = std::max(naturalEquipReload, tree ? tree->skills.equipReloadFloorMillis() : 2500.0);
            slotState.instanceReadyAtMillis.assign(
                static_cast<std::size_t>(count), slotState.independent && !splitStage ? nowMillis + (advanceSplit ? reload : equipReload) : 0.0);
            slot.broken = !splitStage && !slotState.independent;
            slot.reloadReadyAtMillis = slot.broken ? nowMillis + (advanceSplit ? reload : equipReload) : 0.0;
        }

        slotState.splitBudget = splitBudget;
        slotState.splitOnNextTick = false;
        const auto* technique = hyperTechniqueInfo(config.id, equipped.rarity,
                                                   !samePetalTier(equipped.reloadRarity, equipped.rarity));
        double manaCost = stats.requiredMana / std::max(1, combination.copies);
        if (splitStage) manaCost = 0.0; // Children form as part of the paid parent cycle.
        if (manaCost > 0.0) manaCost *= magicGoldenLeafManaScale(world, registry, player);
        if (technique && technique->technique == HyperTechnique::MagicNeedleReserve) {
            const auto* mana = world.tryGet<ManaPool>(player);
            if (mana && mana->current < mana->max * 0.5) manaCost *= technique->amount;
        }

        // Pure modifiers and emitters have no health pool at all, so neither
        // break path below applies to them. An equip reload still has to run
        // out, though -- the reference puts the slot on cooldown whether or not
        // the petal has health -- so the flag is left for the expiry to clear.
        if (combination.copies == 0) {
            slot.broken = false;
            slot.reloadReadyAtMillis = 0.0;
            continue;
        }
        const bool hasPool = stats.breakable && count > 0;
        if (hasPool && slotState.independent) {
            // Each instance owns its health: the ones at zero go, alone, and
            // start their own timer. The slot as a whole only reads as broken
            // when nothing of it is left on the field.
            std::size_t survivors = 0;
            for (const Entity petal : live) {
                if (instanceHealth(world, petal) > 0.0) {
                    live[survivors++] = petal;
                    continue;
                }
                const PetalInstance* instance = world.tryGet<PetalInstance>(petal);
                if (instance && instance->subIndex < slotState.instanceReadyAtMillis.size()) {
                    slotState.instanceReadyAtMillis[instance->subIndex] =
                        nowMillis + reload * hyperBreakReloadScale(world, player, technique) -
                        instance->lightningReloadCarryMillis;
                }
                queueBreakBehaviour(world, registry, petal);
                removePetal(world, petal);
            }
            if (splitBudget && slotState.populated && survivors == 0) slotState.splitOnNextTick = true;
            live.resize(survivors);
        } else if (hasPool && !slot.broken && slotState.populated) {
            // Fold the cluster's damage back into the shared pool. Every
            // instance was left holding syncedHealth at the end of the last
            // tick, so whatever is missing from one now is damage combat dealt.
            double taken = 0;
            for (const Entity petal : live) {
                taken += std::max(0.0, slotState.syncedHealth - instanceHealth(world, petal));
            }
            const int missing = count - static_cast<int>(live.size());
            if (missing > 0) taken += slotState.syncedHealth * missing;
            slotState.poolHealth -= taken;

            if (slotState.poolHealth <= 0.0) {
                slotState.poolHealth = 0;
                // Once for the SLOT, not once per grain: the reference puts the
                // whole slot on cooldown the moment its first instance breaks,
                // and every later instance in the same pass reads as already
                // reloading and runs nothing.
                const auto* first = live.empty() ? nullptr : world.tryGet<PetalInstance>(live.front());
                const double reloadCarry = first ? first->lightningReloadCarryMillis : 0.0;
                // `live` skips Dead bodies, so a petal combat (or a test) marked
                // Dead this tick can empty the list while the pool still drains
                // via `missing`. Fall back to any spawned body of this slot so
                // Spikeball/bomb break scripts still fire.
                Entity breakSource = live.empty() ? NULL_ENTITY : live.front();
                if (breakSource == NULL_ENTITY) {
                    for (const Entity petal : loadout.spawned) {
                        const PetalInstance* inst = world.tryGet<PetalInstance>(petal);
                        if (inst && inst->slot == slotId) { breakSource = petal; break; }
                    }
                }
                if (breakSource != NULL_ENTITY) queueBreakBehaviour(world, registry, breakSource);
                for (const Entity petal : live) {
                    if (world.isAlive(petal) && world.has<Dead>(petal)) removePetal(world, petal);
                }
                destroySlotPetals(world, loadout, slotId);
                live.clear();
                // The summons stay. An egg can break in combat while its pet is
                // still fighting, and the reference recalls a squad only when
                // the slot's petal actually CHANGES -- its reload then finds
                // the pet still out and hatches nothing. Recalling here deleted
                // a player's pet the instant something killed the egg.
                slotState.splitOnNextTick = splitBudget > 0;
                slotState.populated = false;
                slot.broken = true;
                slot.reloadReadyAtMillis =
                    nowMillis + reload * hyperBreakReloadScale(world, player, technique) - reloadCarry;
            }
        }

        // Talent changes must reach an already equipped ring too. Fold combat
        // damage above using the OLD pool first, then retain its health fraction.
        // Do not rebuild the slot: that would erase damage and reload deadlines.
        if (hasPool && slotState.poolMax != stats.health) {
            const double fraction = slotState.poolMax > 0.0
                ? clamp(slotState.poolHealth / slotState.poolMax, 0.0, 1.0) : 0.0;
            slotState.poolMax = stats.health;
            slotState.poolHealth = stats.health * fraction;
            slotState.syncedHealth = slotState.poolHealth;
            if (slotState.independent) {
                for (const Entity petal : live) {
                    if (Health* health = world.tryGet<Health>(petal)) {
                        const double remaining = health->max > 0.0
                            ? clamp(health->current / health->max, 0.0, 1.0) : 0.0;
                        const auto* instance = world.tryGet<PetalInstance>(petal);
                        const double suitScale = instance ? cardHealthScale(instance->cardSuit) : 1.0;
                        health->max = stats.health * suitScale;
                        health->current = health->max * remaining;
                    }
                }
            }
        }

        // A petal with a mana price comes back only once it is paid, and
        // the slot waits broken until then rather than coming back empty:
        // the fold above would charge an absent instance as a full loss and
        // break it again on the next tick.
        const double sharedReadyAt = slot.broken ? slot.reloadReadyAtMillis : 0.0;
        if (slot.broken && !slotState.independent && nowMillis >= slot.reloadReadyAtMillis &&
            spendPetalMana(world, player, squads, manaCost)) {
            slot.broken = false;
            slot.reloadReadyAtMillis = 0;
            slotState.poolHealth = slotState.poolMax;
            slotState.syncedHealth = slotState.poolMax;
        }

        // Which cluster members are on the field. count is capped at 64 by the
        // config loader, so one word is enough and the loop below stays linear.
        std::uint64_t present = 0;
        for (const Entity petal : live) {
            const PetalInstance* instance = world.tryGet<PetalInstance>(petal);
            if (instance && instance->subIndex < 64) present |= 1ull << instance->subIndex;
        }

        // A grain can leave the field without the fold above ever seeing it
        // go. Combat marks the petal it kills Dead, as do the actions that
        // spend one -- a heal delivered, a web laid, a bomb gone off -- and the
        // reaper destroys it at the end of that same tick, so by this pass its
        // handle names nothing and the grain is simply absent. The shared pool
        // already charges an absent instance as a full loss (`missing`,
        // above); an independent slot has to as well, or the grain reads as
        // never having broken and is respawned just below with no reload at
        // all -- a clump that came back faster than one petal of the same kind.
        //
        // A grain on the field holds a ready time of zero. One that broke in
        // view of the fold already holds its deadline and is left alone.
        if (slotState.independent && slotState.populated) {
            for (int k = 0; k < count && k < 64; ++k) {
                if ((present & (1ull << k)) != 0) continue;
                double& ready = slotState.instanceReadyAtMillis[static_cast<std::size_t>(k)];
                if (ready <= 0.0) ready = nowMillis + reload;
            }
        }

        const double spawnHealth = stats.breakable
                                       ? (slotState.independent ? stats.health : slotState.poolHealth)
                                       : 0.0;
        bool spawnedThisTick = false;
        // Copies of a single projectile formed together must launch together.
        // Keep independent rolls for native clusters and later reloads.
        const bool sharedPreparation = count > 1 && stats.count == 1 && config.projectile.present;
        bool preparationRolled = false;
        bool skipPreparation = false;
        for (int k = 0; k < count && k < 64; ++k) {
            if ((present & (1ull << k)) != 0) continue;
            if (splitStage && slotState.populated && slotState.independent) continue;
            // Gated on the cooldown, not on whether the petal can break: an
            // unbreakable petal cannot have been destroyed, but it can have
            // been equipped a moment ago and still owe its reload.
            const double ready = slotState.independent
                ? slotState.instanceReadyAtMillis[static_cast<std::size_t>(k)] : sharedReadyAt;
            if (slotState.independent) {
                // Read before the slot has ever populated as well: that is
                // exactly when an equip reload is owed.
                if (nowMillis < ready) continue;
                // Each grain is its own reload and its own payment. One that
                // is due and cannot be paid for keeps its lapsed deadline, so
                // it returns the moment the pool can cover it.
                if (!canAffordMana(world, player, squads, manaCost)) continue;
            } else if (slot.broken) {
                continue;
            }
            const Entity petal = spawnPetal(world, player, loadout, slotId,
                                            static_cast<std::uint8_t>(k),
                                            static_cast<std::uint8_t>(count), config, stats,
                                            equipped, spawnHealth, nowMillis);
            if (petal == NULL_ENTITY) continue;
            spawnedThisTick = true;
            world.get<PetalInstance>(petal).combinationStrength = combination.strength;
            world.get<PetalInstance>(petal).formationMana = slotState.independent ? manaCost : manaCost / count;
            auto& newborn = world.get<PetalInstance>(petal);
            if (config.id == "magic_void_scythe") {
                if (auto* pool = world.tryGet<ManaPool>(player); pool && pool->has()) {
                    constexpr double conversionRate = 4.0;
                    const double manaScale = petalManaScale(equipped.rarity);
                    const double cost = std::min({pool->current, pool->max * 0.25,
                                                  kMagicScytheBaseManaDamageCap * manaScale / conversionRate});
                    if (spendPetalMana(world, player, squads, cost)) {
                        newborn.scytheManaDamage = conversionRate * cost / manaScale *
                                                   referenceOffenseScale(config, equipped.rarity);
                    }
                }
            }
            if (config.id == "magic_void_blood_scythe") {
                if (const auto* health = world.tryGet<Health>(player)) {
                    constexpr double duration = kMagicBloodScytheMillis;
                    constexpr double baseBurn = kMagicBloodScytheRawBurn;
                    constexpr double basePoison = kMagicBloodScytheRawPoison;
                    constexpr double rawTotal = (baseBurn + basePoison) * duration / 1000.0;
                    // Use the same health budget as the blood stinger. The backlash
                    // is environmental so the owner's own ring cannot nullify it.
                    const double scale = std::min(referenceOffenseScale(config, equipped.rarity),
                                                  health->max * kMagicBloodScytheMaxHealthFraction / rawTotal);
                    CombatSystem::ignite(world, player, petal, NULL_ENTITY, baseBurn * scale, duration, nowMillis);
                    CombatSystem::applyPoison(world, player, NULL_ENTITY, basePoison * scale, duration, nowMillis);
                }
            }
            if (!sharedPreparation || !preparationRolled) {
                const auto* mods = world.tryGet<PlayerModifiers>(player);
                skipPreparation = mods && petalTier(equipped.rarity) <= mods->quartzTier &&
                                  rng_.chance(mods->quartzChance);
                preparationRolled = true;
            }
            if (skipPreparation) {
                newborn.skipPreparation = true;
                newborn.nextProjectileMillis = nowMillis;
                newborn.nextActionMillis = nowMillis;
            }
            if (elemental) world.add<ElementalOffenseShare>(petal, {elementalShare});
            if (config.id == "lightning" && ready > 0.0 && nowMillis >= ready &&
                nowMillis - ready < net::kTickMillis) {
                world.get<PetalInstance>(petal).lightningReloadCarryMillis = nowMillis - ready;
            }
            // Paid once the grain exists, never before it.
            if (slotState.independent) spendPetalMana(world, player, squads, manaCost);
            live.push_back(petal);
            present |= 1ull << k;
            if (slotState.independent) {
                slotState.instanceReadyAtMillis[static_cast<std::size_t>(k)] = 0.0;
            }
        }
        if (spawnedThisTick && (config.id == "blood_stinger" || config.id == "magic_blood_stinger") &&
            world.has<PlayerTag>(player)) {
            // Pay once per replenished slot. The reference cost is 5% of a
            // stinger's damage. Cap each payment at the local Chilly cost,
            // since upper-tier damage outgrows a player's health pool.
            if (auto* health = world.tryGet<Health>(player); health && health->current > 1.0) {
                const double cost = std::min(stats.damage * .05, health->max * .025);
                health->current = std::max(1.0, health->current - cost);
            }
        }
        // Sticky: once a slot has actually put petals on the field, an empty
        // ring means "they are all down", never "they have not spawned yet".
        // Only a rebuild or a shared-pool break clears it.
        if (!live.empty()) slotState.populated = true;

        if (stats.breakable && count > 0 && slotState.independent) {
            // Derived, not stored: the slot is on cooldown exactly while none
            // of its instances are out, and it comes back with the first one.
            int alive = 0;
            double earliest = 0;
            for (int k = 0; k < count && k < 64; ++k) {
                if ((present & (1ull << k)) != 0) {
                    ++alive;
                    continue;
                }
                const double ready = slotState.instanceReadyAtMillis[static_cast<std::size_t>(k)];
                if (earliest == 0 || ready < earliest) earliest = ready;
            }
            slot.broken = alive == 0;
            slot.reloadReadyAtMillis = slot.broken ? earliest : 0;
        }

        // Mirror the pool onto every instance so combat can damage whichever
        // grain it reaches and the fold above still adds up to one health bar.
        if (stats.breakable && !slotState.independent && !slot.broken) {
            slotState.syncedHealth = slotState.poolHealth;
            for (const Entity petal : live) {
                if (Health* health = world.tryGet<Health>(petal)) {
                    health->max = slotState.poolMax;
                    health->current = slotState.poolHealth;
                }
            }
        }

        // Last, so it reads the pool this tick's damage has already been folded
        // into and the instances this tick's respawns have already put back.
        slotState.healthFraction = slotHealthFraction(world, slotState, stats, count, live);

        // The bar's number for this slot. Three petals have one: a sponge
        // prints what it absorbed and has yet to pay back, a root how many
        // armour stacks are in hand, a crown how many of its Basics are out.
        // The first two are asked of the STATS rather than of the petal's id,
        // so a petal that grows either behaviour in petals.json grows the
        // number with it.
        //
        // Reported even while the body is broken: a sponge's stored hits go on
        // draining whether or not the sponge survived taking them, and a root
        // banks on the flower's timer rather than on its petal being out. A
        // number that vanished at the moment it mattered most would read as
        // the effect having been cancelled.
        if(config.id=="dice"){
            const auto* input=world.tryGet<PlayerInput>(player);
            const bool attacking=input&&input->current.attacking()&&!live.empty();
            // The equipped die rolls even at rest, matching its 1.6s icon cycle.
            if(slotState.diceFace==0 || nowMillis>=slotState.nextDiceRollMillis){
                slotState.diceFace=1+static_cast<int>(rng_.below(6));
                slotState.nextDiceRollMillis=nowMillis+1600;
            }
            slotState.diceAttacking=attacking;
            slotState.counter=slotState.diceFace;
            for (const Entity petal : live) {
                if (auto* instance = world.tryGet<PetalInstance>(petal))
                    instance->diceFace = static_cast<std::uint8_t>(slotState.diceFace);
            }
        }
        else if (config.id == "battery") {
            slotState.counter = 0.0;
            for (const Entity petal : live) slotState.counter += world.get<PetalInstance>(petal).charges;
            if (count > 0) slotState.healthFraction = slotState.counter / (kBatteryCharges * count);
        }
        else if (stats.spongeDamageDurationMillis > 0.0) slotState.counter = storedSpongeDamage;
        else if (stats.armorPerStack > 0.0) slotState.counter = bankedArmorStacks;
        else if (stats.totemHealPerSecond > 0.0) {
            slotState.counter = 0.0;
            if (const auto* regen = world.tryGet<TotemRegeneration>(player)) {
                for (const auto& stack : regen->stacks)
                    if (stack.expiresAtMillis > nowMillis) ++slotState.counter;
            }
        }
        else if (petalLendsBasic(config)) slotState.counter = 0;
        else slotState.counter = -1.0;
    }

    // Instances destroyed above are still named by the loadout's list. Dropping
    // them here keeps the invariant that everything in `spawned` is a live
    // petal, which placement and the action pass both rely on this same tick.
    kept = 0;
    for (const Entity petal : loadout.spawned) {
        if (!world.isAlive(petal)) continue;
        loadout.spawned[kept++] = petal;
    }
    loadout.spawned.resize(kept);
}

void PetalSystem::gatherUniqueAuras(World& world, const ContentRegistry& registry) {
    uniqueAuras_.clear();
    constexpr double radius = 600.0;
    for (Entity owner : playerList_) {
        const auto* bar = world.tryGet<Loadout>(owner);
        if (!bar || !isStanding(world, owner)) continue;
        const auto* tree = world.tryGet<PlayerSkillTree>(owner);
        const int slots = tree ? slotCountForPlayer(world, owner, tree->skills) : kLoadoutActiveSlots;
        UniqueAura source;
        for (int i = 0; i < slots; ++i) {
            const auto& slot = bar->slots[i];
            if (slot.empty() || slot.rarity != Rarity::Zenith) continue;
            const auto& def = registry.petal(slot.configIndex);
            if (def.id != "air" && !petalSharesFlowerDamage(def)) continue;
            const auto& stats = registry.petalStats(slot.configIndex, slot.rarity);
            if (def.id == "air") {
                const auto guard = hyperDefending(world, owner)
                    ? hyperAmount(hyperTechniqueInfo(def.id, slot.rarity), HyperTechnique::GuardAir) : 1.0;
                source.size = std::max(source.size, 1.0 + (stats.modifiers.playerRadius - 1.0) * guard);
            } else {
                source.sharesDamage = true;
                source.relicHealth = std::max(source.relicHealth, stats.modifiers.maxHealth);
            }
        }
        if (source.size <= 1.0 && !source.sharesDamage) continue;
        const auto& origin = world.get<Transform>(owner);
        for (Entity target : playerList_) {
            if (target == owner || !isStanding(world, target)) continue;
            const auto& at = world.get<Transform>(target);
            if (at.realm != origin.realm || distanceSq(at.position, origin.position) > radius * radius) continue;
            auto& received = uniqueAuras_[target];
            received.size = std::max(received.size, source.size);
            received.relicHealth = std::max(received.relicHealth, source.relicHealth);
            received.sharesDamage |= source.sharesDamage;
        }
    }
}

void PetalSystem::gatherCrownLenders(World& world, const ContentRegistry& registry) {
    // Flowers on both ends. A ring-wearing NPC lends nothing and is lent
    // nothing: florr's crown gives to "flowers around you".
    crownWearers_.clear();
    int people = 0;
    for (const Entity player : playerList_) {
        if (!world.isAlive(player) || !world.has<PlayerTag>(player)) continue;
        if (playerIsDown(world, player)) continue;
        const Loadout* loadout = world.tryGet<Loadout>(player);
        Rarity tier = Rarity::Common;
        if (loadout == nullptr || !championCrownTier(registry, *loadout, tier)) continue;
        // A splitter's halves are one person, with one allowance between them.
        int person = people;
        for (const CrownWearer& earlier : crownWearers_) {
            if (oneConnection(world, earlier.entity, player)) {
                person = earlier.person;
                break;
            }
        }
        if (person == people) ++people;
        crownWearers_.push_back({player, tier, person});
    }
    crownLoansMade_.assign(static_cast<std::size_t>(people), 0);
    crownOffers_.clear();
    std::vector<double> reachSquared;
    reachSquared.reserve(crownWearers_.size());
    for (const auto& wearer : crownWearers_) {
        const auto* technique = isHyperPetal(wearer.tier)
            ? wornHyperTechnique(world, registry, wearer.entity, "champion_crown") : nullptr;
        const double radius = kCrownLendRadius * hyperAmount(technique, HyperTechnique::CrownReach);
        reachSquared.push_back(radius * radius);
    }
    for (const Entity player : playerList_) {
        if (!world.isAlive(player) || !world.has<PlayerTag>(player)) continue;
        // Last tick's loan, read before it is wiped for this tick's.
        Entity holding = NULL_ENTITY;
        if (PetalSlotState* state = world.tryGet<PetalSlotState>(player)) {
            const PetalSlotState::Lent& lent = state->lent;
            if (lent.active) holding = lent.lender;
            state->lent.lender = NULL_ENTITY;
        }
        if (crownWearers_.empty() || playerIsDown(world, player)) continue;

        const Transform& at = world.get<Transform>(player);
        const std::size_t first = crownOffers_.size();
        for (std::size_t w = 0; w < crownWearers_.size(); ++w) {
            const Entity wearer = crownWearers_[w].entity;
            const bool self = wearer == player;
            if (!self && oneConnection(world, wearer, player)) continue;
            const Transform& from = world.get<Transform>(wearer);
            if (from.realm != at.realm) continue;
            const double gapSq = self ? 0.0 : distanceSq(from.position, at.position);
            // The edge of the reach counts.
            if (gapSq > reachSquared[w]) continue;
            // A wearer's own crown lends to it before anyone else.
            crownOffers_.push_back({player, w, self ? 0 : 2, gapSq});
        }
        // The nearest crown, the first found of equals, already lending to
        // this flower: it keeps the loan ahead of every newcomer, so a full
        // crown never trades a lent Basic back and forth between two flowers
        // at the edge of its count, each loan restarting the reload.
        std::size_t nearest = first;
        for (std::size_t o = first; o < crownOffers_.size(); ++o) {
            if (crownOffers_[o].gapSq < crownOffers_[nearest].gapSq) nearest = o;
        }
        if (nearest < crownOffers_.size() && crownOffers_[nearest].rank == 2 &&
            crownWearers_[crownOffers_[nearest].wearer].entity == holding) {
            crownOffers_[nearest].rank = 1;
        }
    }

    // Allotted in rank order, then nearest first. Stable, so of two pairings
    // equally near, the first found keeps the loan.
    std::stable_sort(crownOffers_.begin(), crownOffers_.end(),
                     [](const CrownOffer& a, const CrownOffer& b) {
                         if (a.rank != b.rank) return a.rank < b.rank;
                         return a.gapSq < b.gapSq;
                     });
    for (const CrownOffer& offer : crownOffers_) {
        const CrownWearer& wearer = crownWearers_[offer.wearer];
        int& made = crownLoansMade_[static_cast<std::size_t>(wearer.person)];
        if (made >= kCrownMaxLoans) continue;
        if (const PetalSlotState* state = world.tryGet<PetalSlotState>(offer.flower);
            state != nullptr && state->lent.lender != NULL_ENTITY) {
            continue;
        }
        ++made;
        // ensure() only where there is a loan to write: it can move the
        // flower to another archetype, and a flower the slot pass has not yet
        // given a state has no loan to end either.
        PetalSlotState::Lent& lent = world.ensure<PetalSlotState>(offer.flower).lent;
        lent.lender = wearer.entity;
        lent.lenderRarity = wearer.tier;
    }
}

void PetalSystem::refreshCrownLoanCounters(World& world, const ContentRegistry& registry) {
    if (crownWearers_.empty()) return;
    crownLoansOut_.assign(crownLoansMade_.size(), 0);
    for (const Entity flower : playerList_) {
        const auto* state = world.tryGet<PetalSlotState>(flower);
        if (!state || !state->lent.active || playerIsDown(world, flower)) continue;
        const auto& lent = state->lent;
        const auto wearer = std::find_if(crownWearers_.begin(), crownWearers_.end(),
            [&](const CrownWearer& candidate) { return candidate.entity == lent.lender; });
        if (wearer == crownWearers_.end() || !world.isAlive(wearer->entity) ||
            playerIsDown(world, wearer->entity)) continue;
        auto& total = crownLoansOut_[static_cast<std::size_t>(wearer->person)];
        for (const auto& piece : lent.pieces) {
            if (!world.isAlive(piece.petal) || world.has<Dead>(piece.petal)) continue;
            const auto* health = world.tryGet<Health>(piece.petal);
            if (!health || health->current > 0.0) ++total;
        }
    }
    for (const auto& wearer : crownWearers_) {
        auto* state = world.tryGet<PetalSlotState>(wearer.entity);
        if (!state) continue;
        const int total = crownLoansOut_[static_cast<std::size_t>(wearer.person)];
        for (auto& slot : state->slots) {
            if (slot.configIndex != kInvalidIndex && petalLendsBasic(registry.petal(slot.configIndex)))
                slot.counter = total;
        }
    }
}

void PetalSystem::serveLentPetal(World& world, const ContentRegistry& registry, Entity player,
                                 double nowMillis) {
    PetalSlotState* state = world.tryGet<PetalSlotState>(player);
    Loadout* loadout = world.tryGet<Loadout>(player);
    if (state == nullptr || loadout == nullptr) return;
    PetalSlotState::Lent& lent = state->lent;
    const std::uint16_t lentIndex = registry.petalIndex(kCrownLentPetalId);
    if (lent.lender == NULL_ENTITY || lentIndex == kInvalidIndex) {
        // The loan is over: the flower walked out of reach, the crown came
        // off, went down or left the realm, or a full crown kept its place
        // for a flower it already lends to. Its petal goes at once and
        // unbroken, and the next loan serves a full reload of its own.
        if (lent.active) destroySlotPetals(world, *loadout, kLentPetalSlot);
        lent = PetalSlotState::Lent{};
        return;
    }

    // The borrower carries the Basics on its own ring, so
    // this flower's talents shape it as they shape every other one there:
    // Petal Health, rounded as reconcileSlots rounds it, and Reload -- which
    // takes its golden leaf too.
    const Rarity rarity = crownBasicRarity(lent.lenderRarity);
    const int count = crownBasicCount(lent.lenderRarity);
    PetalStats stats = registry.petalStats(lentIndex, rarity);
    if (const PlayerSkillTree* tree = world.tryGet<PlayerSkillTree>(player)) {
        if (stats.health > 1.0) stats.health = std::round(stats.health * tree->skills.healthScale(SkillId::PetalHealth));
    }
    const double reload = reloadMillisFor(stats, reloadScaleOf(world, registry, player));

    if (!lent.active || lent.rarity != rarity || lent.count != count) {
        if (lent.active) destroySlotPetals(world, *loadout, kLentPetalSlot);
        lent.active = true;
        lent.rarity = rarity;
        lent.count = count;
        for (auto& piece : lent.pieces) piece = {NULL_ENTITY, nowMillis + reload};
    }
    for (int index = 0; index < count; ++index) {
        auto& piece = lent.pieces[index];
        if (piece.petal != NULL_ENTITY &&
            (!world.isAlive(piece.petal) || world.has<Dead>(piece.petal) ||
             (stats.breakable && instanceHealth(world, piece.petal) <= 0.0))) {
            if (world.isAlive(piece.petal) && !world.has<Dead>(piece.petal)) {
                loadout->spawned.erase(
                    std::remove(loadout->spawned.begin(), loadout->spawned.end(), piece.petal),
                    loadout->spawned.end());
                removePetal(world, piece.petal);
            }
            piece = {NULL_ENTITY, nowMillis + reload};
        }
        if (piece.petal == NULL_ENTITY && nowMillis >= piece.readyAtMillis) {
            const EquippedPetal equipped{lentIndex, rarity, rarity};
            piece.petal = spawnPetal(world, player, *loadout, kLentPetalSlot, index, count,
                                     registry.petal(lentIndex), stats, equipped,
                                     stats.breakable ? stats.health : 0.0, nowMillis);
        }
        // The nearest crown can change while the petal is out.
        if (auto* instance = world.tryGet<PetalInstance>(piece.petal)) {
            instance->creditTo = lent.lender;
        }
    }
}

Entity PetalSystem::spawnPetal(World& world, Entity player, Loadout& loadout, std::uint8_t slot,
                               std::uint8_t subIndex, std::uint8_t subCount,
                               const PetalConfig& config, const PetalStats& stats,
                               const EquippedPetal& equipped, double health,
                               double nowMillis) {
    const std::uint16_t configIndex = equipped.configIndex;
    const Rarity rarity = equipped.rarity;
    const Transform* ownerTransform = world.tryGet<Transform>(player);
    if (!ownerTransform) return NULL_ENTITY;
    // The ring's centre, not the flower's live position: placement this same
    // tick steps from the previous committed centre, and starting the petal
    // anywhere else would give it a tick of velocity it never earned.
    const PetalSlotState* ringState = world.tryGet<PetalSlotState>(player);
    const Vec2 origin = ringState != nullptr && ringState->ringCentreValid
                            ? ringState->ringCentre
                            : ownerTransform->position;
    const Faction* ownerFaction = world.tryGet<Faction>(player);
    const Faction faction = ownerFaction ? *ownerFaction : Faction{Team::Players, false};

    // A loose petal is not flown out to anywhere: it is put down where it will
    // stay, behind the flower and clear of it, so that it neither lands on the
    // flower -- which it would then shove -- nor in the path it is walking.
    const bool loose = petalIsLooseBody(config);
    const auto* technique = slot == kLentPetalSlot ? nullptr :
        hyperTechniqueInfo(config.id, rarity, !samePetalTier(equipped.reloadRarity, rarity));
    const Vec2 position = loose
        ? loosePetalRestPoint(world, player, *ownerTransform, stats.radius,
                              hyperAmount(technique, HyperTechnique::LongWax))
        : origin;
    // And it lands at a random rotation, which it keeps: nothing turns a
    // slab once it is down, so every wax on the ground sits at its own angle.
    // Rolled only for a loose petal, so no other petal's spawn draws from the
    // stream.
    const double restAngle = loose ? rng_.angle() : 0.0;
    const std::uint8_t cardSuit = config.id == "card"
        ? static_cast<std::uint8_t>(1 + rng_.below(4)) : 0;

    const Entity petal = world.create();
    world.add<PetalTag>(petal);
    // Born ON the flower and carried out by the ring step, which is
    // what makes a reload read as the petal coming back out rather than
    // reappearing on the ring -- except a loose petal, born where it was put
    // down above. In the flower's own space, of course.
    world.add<Transform>(petal, Transform{position, restAngle, ownerTransform->realm});
    // Deliberately no Motion and no Knockback: the ring dictates a petal's
    // position every tick, so integrating or pushing it would be overwritten,
    // and the movement system would be doing work it cannot keep. A loose
    // petal has none either: it moves only when something shoves it, and the
    // movement pass resolves that as a displacement (see LoosePetal).
    if (!config.noPhysics) {
        const double mass = !loose ? 1.0
            : config.id == kWaxPetalId ? kLoosePetalMass : moonMassForRadius(stats.radius);
        world.add<Body>(petal, Body{stats.radius, mass});
        world.add<ContactDamage>(petal,
                                 ContactDamage{petalContactDamage(config, stats, rarity) * cardDamageScale(cardSuit),
                                               std::max(0.0, stats.damageIntervalMillis)});
        world.add<HitCooldowns>(petal);
    }
    if (health > 0.0) world.add<Health>(petal, Health{health * cardHealthScale(cardSuit),
        stats.health * cardHealthScale(cardSuit), 0.0,
        config.id=="egg"||config.id=="beetle_egg"?nowMillis+1000.0:0.0});
    world.add<Faction>(petal, faction);
    // Bone's armour is the same component a mob's is, so every hit the damage
    // path lands on the petal is blunted by the one rule that blunts a mob's.
    // Only on a petal that has some, so every other petal keeps its archetype.
    if (stats.petalArmor > 0.0) world.add<Armor>(petal, Armor{stats.petalArmor, config.id == "bone"});
    if (stats.petalEvasion > 0.0) world.add<Evasion>(petal, Evasion{stats.petalEvasion});
    if (stats.petalPoisonImmune) world.add<PoisonImmune>(petal);

    PetalInstance instance;
    instance.owner = player;
    instance.configIndex = configIndex;
    instance.rarity = rarity;
    instance.cardSuit = cardSuit;
    if (config.id == "domino") {
        instance.dominoPips = rollDominoPips(rng_, rarity);
        if (auto* contact = world.tryGet<ContactDamage>(petal))
            contact->amount *= dominoDamageMultiplier(instance.dominoPips, rarity);
    }
    instance.mimicked = !samePetalTier(equipped.reloadRarity, equipped.rarity);
    instance.reloadRarity = equipped.reloadRarity;
    instance.slot = slot;
    instance.subIndex = subIndex;
    instance.subCount = std::max<std::uint8_t>(1, subCount);
    // TypeScript's absent `lastShotTime` reads as zero against an epoch clock,
    // so a newly equipped projectile is ready immediately when attack extends
    // the ring. Its cooldown begins only after an actual shot.
    instance.nextProjectileMillis = config.projectile.present ? nowMillis : 0.0;
    // A reloaded berry must reach the client before being spent on a held attack.
    if (hasBerryLoadAnimation(config.id) && config.id != "peas") {
        instance.nextProjectileMillis = nowMillis + kBerryLoadMillis;
    }
    if (config.id == "marble") instance.nextProjectileMillis = nowMillis + kMarblePreparationMillis;
    if (config.id == "hel_missile" || config.id == "viper" ||
        config.id == "arctic_electron_missile") instance.nextProjectileMillis = nowMillis + 500.0;
    if (config.id == "magic_hel_missile" || config.id == "magic_viper")
        instance.nextProjectileMillis = nowMillis + 50.0;
    if (config.id == "magic_marble") instance.nextProjectileMillis = nowMillis + kMagicMarblePreparationMillis;
    if(config.id=="void_gamma_ray")instance.nextProjectileMillis=nowMillis+100.0;
    if(config.id=="void_stardust")instance.nextProjectileMillis=nowMillis+500.0;
    instance.spawnedAtMillis = nowMillis;
    // What the client is sent to draw it at (replicatedAngle), and for a loose
    // petal nothing ever rewrites it: placePetals skips one.
    instance.facingAngle = restAngle;
    // No fly-out of its own: it starts at rest on the ring's centre and the
    // ring step carries it out, overshooting its place a little as gardn's
    // petals do.
    // A non-projectile action waits out a full interval after the petal
    // arrives.
    if (hasNonProjectileAction(config, stats)) {
        instance.nextActionIntervalMillis = actionIntervalMillis(config, stats, world, player);
        instance.nextActionMillis = nowMillis + instance.nextActionIntervalMillis;
    }
    // A freshly equipped or reloaded summoner has already served its reload.
    // Long-lived summons such as Square must not wait a second full cooldown.
    if (config.petMobIndex != kInvalidIndex && config.petLifetimeMillis <= 0.0 && !config.petSummonTiers) {
        instance.nextActionIntervalMillis = 1000.0 * hyperAmount(technique, HyperTechnique::EarlySummon);
        instance.nextActionMillis = nowMillis + instance.nextActionIntervalMillis;
    }
    if (config.burrowDurationMillis > 0.0)
        instance.nextActionMillis = nowMillis +
            instance.nextActionIntervalMillis * hyperAmount(technique, HyperTechnique::QuickDig);
    // A reload hands back a FULL battery: the charges ride the instance, and
    // the instance is new. Ready at once, unlike the action gate above -- the
    // petal has just served its whole cooldown to get here, and a slam it is
    // already standing in should discharge.
    instance.charges = chargesFor(config);
    if (instance.charges > 0) {
        const auto* ownerHealth = world.tryGet<Health>(player);
        if (ownerHealth) instance.batteryDischargedFor = ownerHealth->directHurtSerial;
    }
    instance.soaksOwnerDamage = soaksOwnerDamage(config);
    instance.soaksOwnerLightning = petalSoaksLightning(config);
    instance.increasesMobExperience = config.id == "arctic_emerald";
    instance.ignoresMobs = config.ignoresMobs;
    instance.ricochet.enabled = config.id == "icosahedron";
    world.add<PetalInstance>(petal, instance);
    if (loose) world.add<LoosePetal>(petal);
    // The moon: the ring's centre while it is out, and the only petal with
    // momentum -- a bubble popped on its ring throws it, and the movement pass
    // spends that the way it spends a flower's.
    if (petalAnchorsRing(config)) {
        world.add<RingAnchor>(petal);
        world.add<Motion>(petal);
    }

    Replicated replicated;
    replicated.kind = net::EntityKind::Petal;
    replicated.typeIndex = configIndex;
    replicated.rarity = rarity;
    if (loose) replicated.spawnFlags = net::SpawnLoosePetal;
    world.add<Replicated>(petal, replicated);
    assignNetId(world, petal);

    // Deferred rather than run here: a scripted spawn effect may add a
    // component to the FLOWER, and the slot pass that called this is holding
    // the flower's columns open. The action pass drains it, from the flower's
    // own position -- which is where the reference builds the spawn context.
    if (behaviourOf(config.id).kind != PetalBehaviourKind::None) pendingSpawns_.push_back(petal);

    loadout.spawned.push_back(petal);
    return petal;
}

void PetalSystem::destroySlotPetals(World& world, Loadout& loadout, std::uint8_t slot) {
    std::size_t kept = 0;
    for (const Entity petal : loadout.spawned) {
        const PetalInstance* instance = world.tryGet<PetalInstance>(petal);
        if (instance && instance->slot == slot) {
            removePetal(world, petal);
            continue;
        }
        loadout.spawned[kept++] = petal;
    }
    loadout.spawned.resize(kept);
}

void PetalSystem::removePetal(World& world, Entity petal) {
    if (!world.isAlive(petal)) return;
    // Outside a tick there is no queue to cue it on, and it simply goes.
    const NetId* id = world.tryGet<NetId>(petal);
    const Transform* transform = world.tryGet<Transform>(petal);
    if (events_ != nullptr && id != nullptr && transform != nullptr) {
        events_->killed(id->value, transform->position, transform->realm);
    }
    world.destroy(petal);
}

bool PetalSystem::spendSlot(World& world, const ContentRegistry& registry, Entity player,
                            std::uint8_t slot, double nowMillis, bool recallSummons,
                            bool restartReload) {
    if (slot >= kLoadoutActiveSlots) return false;
    Loadout* loadout = world.tryGet<Loadout>(player);
    PetalSlotState* state = world.tryGet<PetalSlotState>(player);
    if (loadout == nullptr || state == nullptr) return false;
    LoadoutSlot& entry = loadout->slots[slot];
    if (entry.empty() || (entry.broken && !restartReload)) return false;

    PetalSlotState::Slot& slotState = state->slots[slot];
    // An independent slot has no single `broken` flag to read, so "already
    // spent" is asked of its grains: one still out means the slot can act.
    if (slotState.independent && !restartReload) {
        const bool anyOut = std::any_of(slotState.instanceReadyAtMillis.begin(),
                                        slotState.instanceReadyAtMillis.end(),
                                        [](double ready) { return ready <= 0.0; });
        if (!anyOut) return false;
    }

    const auto worn=equippedPetal(registry,*loadout,slot);
    const PetalStats stats=computerSetStats(registry,world,player,worn.configIndex,worn.rarity,equippedPetalStats(registry,worn));
    const double reload = reloadMillisFor(stats, reloadScaleOf(world, registry, player));
    destroySlotPetals(world, *loadout, slot);
    if (recallSummons) recallPets(world, slotState);
    // Not "the cluster was just destroyed": left set, the fold at the top of
    // the next tick charges every missing instance to the shared pool and
    // breaks a slot that is already serving this reload.
    slotState.populated = false;
    for (double& ready : slotState.instanceReadyAtMillis) ready = nowMillis + reload;
    entry.broken = true;
    entry.reloadReadyAtMillis = nowMillis + reload;
    return true;
}

void PetalSystem::recallPets(World& world, PetalSlotState::Slot& state) {
    // Destroyed, not marked Dead: a recalled summon has not been killed, so it
    // must not raise a death event, award XP or drop anything.
    for (const Entity pet : state.pets) {
        if (world.isAlive(pet)) world.destroy(pet);
    }
    state.pets.clear();
}

void PetalSystem::assignNetId(World& world, Entity e) {
    if (allocateNetId) world.add<NetId>(e, NetId{allocateNetId()});
}

// ---------------------------------------------------------------------------
// Modifiers and ring geometry
// ---------------------------------------------------------------------------

PetalSystem::Aggregate PetalSystem::recomputeModifiers(World& world,
                                                       const ContentRegistry& registry,
                                                       Entity player, double nowMillis) {
    world.ensure<Afflictions>(player);
    Aggregate aggregate;
    std::uint32_t canopyPieces = 0;
    aggregate.modifiers.magnetism = kBaseMagnetism;
    aggregate.modifiers.luck = 1.0;
    // Every living flower regenerates one health per second even with an empty
    // loadout. Petal healing is added below and talent-scaled separately.
    aggregate.modifiers.passiveHealPerSecond = 1.0;
    std::uint16_t equipFlags = EquipNone;
    std::array<bool, static_cast<std::size_t>(UniqueRole::Count)> uniqueRoles{};
    bool hasToiletPaper = false;
    bool pureWard = false, zenithWard = false, zenithCorruption = false;
    bool equippedCorruption = false;
    bool hyperCorruption = false;
    bool apexCorruption = false;
    int ghostSightTier = -1;
    // Whether the ring is physically pulled in, by updateRing's rule rather
    // than runActions': with both keys held the ring LUNGES, so a flower doing
    // that is not blocking. This is rysteria's `kDefending && !kAttacking`.
    const PlayerInput* input = world.tryGet<PlayerInput>(player);
    const bool blocking =
        input != nullptr && input->current.defending() && !input->current.attacking();
    double magicSizeReduction = 0.0;
    double flowerHealthBonus = 0.0;
    double flowerRadiusBonus = 0.0;
    double ownAir = 1.0, ownRelic = 1.0;
    double powderBonus = 0.0;
    double woundBonus = 0.0;
    double dizzyBonus = 0.0;
    double elementalDamageBonus = 0.0;
    double palmShield = 0.0;
    double featherSpeed = 0.0;
    std::array<double, kLoadoutActiveSlots> soapCoverage{};
    int soapCount = 0;
    std::array<int, kLadderRarityCount> magicBones{};
    const auto* at = world.tryGet<Transform>(player);
    const auto* map = at && worldMaps ? worldMaps->forRealm(at->realm) : nullptr;
    const bool inJurassic = map && map->biome() == "jurassic";
    double cloverLuck = 0.0;
    double aggroCut = 1.0;
    double aggroBoost = 1.0;
    double strongestBulb = 0.0;
    bool hasApexBulb = false;
    double totalBulb = 0.0;
    double magnetBonus = 0.0;
    const bool attacking = input && input->current.attacking() && !input->current.defending();
    const bool neutral = !input || (!input->current.attacking() && !input->current.defending());
    const auto* wearerHealth = world.tryGet<Health>(player);
    const auto* wearerMana = world.tryGet<ManaPool>(player);
    const bool stationary = !input || input->current.moveStrength == 0.0;
    bool cogwheelPause = false;
    // Every worn basil's bonus, folded harmonically after the loop.
    std::array<double, kLoadoutActiveSlots> healBonuses{};
    std::size_t healBonusCount = 0;

    if (const Loadout* loadout = world.tryGet<Loadout>(player)) {
        // Storage grants nothing: the browser breaks out of this same sum at
        // PRIMARY_LOADOUT_SLOTS, so a stashed clover is not a worn one.
        const auto* activeTree=world.tryGet<PlayerSkillTree>(player);
        const int activeSlots=world.has<PlayerTag>(player)&&activeTree?slotCountForPlayer(world, player, activeTree->skills):kLoadoutActiveSlots;
        for (int i = 0; i < activeSlots; ++i) {
            const LoadoutSlot& slot = loadout->slots[static_cast<std::size_t>(i)];
            if(!slot.empty()) {
                if (petalGameplayRarity(slot.rarity) == Rarity::Ascendant &&
                    registry.petal(slot.configIndex).id == "pure_ward") {
                    pureWard = true;
                    zenithWard |= slot.rarity == Rarity::Zenith;
                }
                const unsigned part=computerPart(registry.petal(slot.configIndex).id);
                for(int tier=0;tier<=petalTier(slot.rarity);++tier)
                    aggregate.modifiers.computerParts[tier]|=part;
            }
            // A mimic grants what the petal it copies grants, at its own tier.
            const EquippedPetal equipped = equippedPetal(registry, *loadout, i);
            if (!equipped.empty()) {
                // Equipment is worn for the whole loadout, including while a
                // petal is reloading; this is the same rule as tickBroadcast.
                const auto& worn = registry.petal(equipped.configIndex);
                if (worn.id=="disguise")
                    aggregate.modifiers.disguiseTier=std::max(aggregate.modifiers.disguiseTier,petalTier(equipped.rarity)+1);
                canopyPieces |= worn.canopyBit;
                aggregate.modifiers.grovePass |= worn.grovePass;
                const int magicTier = petalEffectTier(equipped.rarity);
                auto& magic = aggregate.modifiers;
                const double upkeep = wornMagicManaPerSecond(worn.id, equipped.rarity);
                if (upkeep > 0.0) {
                    if (worn.id == "magic_arctic_sapphire" && !attacking) continue;
                    const bool funded = wearerMana && wearerMana->wornMagicPaidAtMillis == nowMillis &&
                        (wearerMana->fundedWornSlots & (std::uint64_t{1} << i)) != 0;
                    if (!funded) continue;
                }
                equipFlags |= worn.equipFlags;
                if (!slot.broken || worn.noPhysics) {
                    if (worn.id == "magic_antennae") {
                        magic.magicAntennae = true;
                        magic.uniqueAimVision |= equipped.rarity == Rarity::Zenith;
                    }
                    if (worn.id == "magic_sponge") {
                        magic.magicSponge = true;
                        magic.uniqueManaDeferral |= equipped.rarity == Rarity::Zenith;
                    }
                    if (worn.id == "magic_mysterious_relic") {
                        magic.sharesMana = true;
                        magic.uniqueManaSharing |= equipped.rarity == Rarity::Zenith;
                    }
                    if (worn.id == "magic_salt") magic.wideReflection = true;
                    if (worn.id == "magic_agarbatti")
                        magic.manaShieldFraction += (.5 - magic.manaShieldFraction) * .4;
                    if (worn.id == "magic_dna") magic.arcaneHatchTier = std::max(magic.arcaneHatchTier, petalTier(equipped.rarity));
                    if (worn.id == "magic_rna") magic.magicalHatchTier = std::max(magic.magicalHatchTier, petalTier(equipped.rarity));
                    if (worn.id == "magic_cancer") magic.twinHatchTier = std::max(magic.twinHatchTier, petalTier(equipped.rarity));
                }
                if (worn.id == "magic_ruby") magic.concentratesBlasts = true;
                if (worn.id == "magic_void_antimatter")
                    magic.retaliationBlast = std::max(magic.retaliationBlast, magicAntimatterBlastDamage(equipped.rarity));
                if (worn.id == "magic_cutter")
                    aggregate.cutterDamage = std::max(aggregate.cutterDamage, magicCutterBodyDamage(equipped.rarity));
                if (worn.id == "magic_arctic_sapphire")
                    aggregate.magicSapphireTier = std::max(aggregate.magicSapphireTier, petalTier(equipped.rarity));
                if (worn.id == "magic_arctic_emerald" && !slot.broken)
                    aggregate.modifiers.autoAbsorbTier = std::max(aggregate.modifiers.autoAbsorbTier,
                                                                petalTier(equipped.rarity));
                if (worn.id == "magic_topaz") aggregate.modifiers.summonedArmor = std::max(aggregate.modifiers.summonedArmor, magicTopazSummonArmor(equipped.rarity));
                if (worn.id == "magic_citron") aggregate.modifiers.petalSizeFactor = std::min(aggregate.modifiers.petalSizeFactor, 1.0 - magicPetalAndFlowerSizeReduction(equipped.rarity));
                if (worn.id == "magic_void_mask") aggregate.modifiers.blindRecovery = std::max(aggregate.modifiers.blindRecovery, .2 + .08 * magicTier);
                if (worn.id == "magic_void_relativity") aggregate.modifiers.secondaryMotionBonus = std::max(aggregate.modifiers.secondaryMotionBonus, .10 + .07 * magicTier);
                if (worn.id == "magic_void_opal") aggregate.modifiers.magicOpalTier = std::max(aggregate.modifiers.magicOpalTier, petalTier(equipped.rarity));
                if (worn.id == "magic_quartz") {
                    aggregate.modifiers.quartzTier = std::max(aggregate.modifiers.quartzTier, petalTier(equipped.rarity));
                    aggregate.modifiers.quartzChance = std::max(aggregate.modifiers.quartzChance, magicQuartzSkipChance(equipped.rarity));
                }
                if (worn.id == "magic_hemoglobin") {
                    aggregate.modifiers.magicRegenScale = std::max(
                        aggregate.modifiers.magicRegenScale, magicHemoglobinManaRegenScale(equipped.rarity));
                    aggregate.modifiers.healBonus += magicHemoglobinHealBonus(equipped.rarity);
                }
                if (worn.id == "magic_lily_pad" && squads) {
                    int fallen = 0;
                    if (const auto* members = squads->membersOf(player)) for (const auto& member : *members) {
                        if (member.body != player && world.isAlive(member.body) && playerIsDown(world, member.body))
                            aggregate.modifiers.passiveManaPerSecond += magicLilyPadFirstAllyMana(equipped.rarity) / ++fallen;
                    }
                }
                if (worn.id == "magic_void_singularity")
                    magicSizeReduction = std::min(.5, magicSizeReduction + magicPetalAndFlowerSizeReduction(equipped.rarity));
                if (worn.id == "magic_rubber")
                    aggregate.modifiers.knockbackTakenScale = std::max(.2, aggregate.modifiers.knockbackTakenScale - magicRubberKnockbackReduction(equipped.rarity));
                if (worn.id == "magic_void_gunpowder")
                    aggregate.modifiers.magicExplosionRadiusScale = std::max(aggregate.modifiers.magicExplosionRadiusScale, magicGunpowderBlastScale(equipped.rarity));
                if (worn.id == "magic_honey")
                    aggregate.modifiers.honeySizeScale = std::min(aggregate.modifiers.honeySizeScale, 1.0 - .04 * (1 + magicTier));
                if (worn.id == "magic_vampire_fang") {
                    aggregate.modifiers.bodyHitHeal += .5 * petalHealScale(equipped.rarity);
                    aggregate.modifiers.bodyHitMana += magicVampireFangBodyHitMana(equipped.rarity);
                }
                if(worn.id=="void_copper_rod")aggregate.modifiers.lightningReduction=
                    std::max(aggregate.modifiers.lightningReduction, voidCopperLightningReduction(equipped.rarity));
                if(worn.id=="bugatti") {
                    const int tier=ladderIndex(equipped.rarity);
                    aggregate.modifiers.speedScale += bugattiSpeedBonus(equipped.rarity) / kPlayerMaxSpeed;
                    aggregate.modifiers.accelerationScale=std::min(aggregate.modifiers.accelerationScale,.65-.0375*tier);
                }
                if(worn.id=="vampire_fang")aggregate.modifiers.bodyHitHeal+=1.2*petalHealScale(equipped.rarity);
                if (i < loadout->activeSlots) {
                    hasToiletPaper |= worn.id == "toilet_paper";
                }
                if (worn.id == "void_elemental") {
                    elementalDamageBonus += voidElementalDamageBonus(equipped.rarity);
                    aggregate.modifiers.speedScale += voidElementalSpeedBonus(equipped.rarity);
                    aggregate.elementalShieldPerSecond += voidElementalShieldPerSecond(equipped.rarity);
                }
                if (worn.id == "avocado" && !slot.broken)
                    aggregate.modifiers.avocadoTier =
                        std::max(aggregate.modifiers.avocadoTier, petalTier(equipped.rarity));
                if (worn.id == "cucumber" && !slot.broken) {
                    const int tier = ladderIndex(petalGameplayRarity(equipped.rarity));
                    const double radiusScale = petalGameplayRarity(equipped.rarity) == Rarity::Ascendant ? 0.76 : 0.97 - 0.021 * tier;
                    aggregate.modifiers.summonRadiusScale *= radiusScale;
                }
                if (worn.id == "void_horn") {
                    const double bonus = voidHornBonusPercent(equipped.rarity) / 100.0;
                    aggregate.modifiers.summonDamageScale =
                        std::max(aggregate.modifiers.summonDamageScale, 1.0 + bonus);
                }
                if (worn.id == "golden_cactus") {
                    aggregate.modifiers.petalHealthBonus = std::max(
                        aggregate.modifiers.petalHealthBonus, goldenCactusDurabilityBonus(equipped.rarity));
                }
                if (worn.id == "dead_leaf") {
                    // Durability up for other petals; reload slowed 5% (description).
                    constexpr std::array<double, kLadderRarityCount> durability{
                        .04, .05, .06, .08, .10, .13, .17, .22, .28, .35};
                    aggregate.modifiers.petalHealthBonus = std::max(
                        aggregate.modifiers.petalHealthBonus, durability[ladderIndex(equipped.rarity)]);
                }
                if (worn.id == "void_powder")
                    aggregate.modifiers.speedScale += voidPowderFlatSpeed(equipped.rarity) / kPlayerMaxSpeed;
                if (worn.id == "void_fan") {
                    const double tier = ladderIndex(equipped.rarity);
                    const double resistance = std::min(.45, .01 + .006 * tier * tier);
                    aggregate.modifiers.fireResistance =
                        std::max(aggregate.modifiers.fireResistance, resistance);
                }
                if (worn.id == "void_eyeball") {
                    aggregate.modifiers.homingMissileMaxTier = std::max(
                        aggregate.modifiers.homingMissileMaxTier, petalTier(equipped.rarity));
                }
                if (worn.id == "void_gunpowder") {
                    aggregate.modifiers.missileSpeedScale = std::max(
                        aggregate.modifiers.missileSpeedScale,
                        1.0 + voidGunpowderMissileSpeedBonus(equipped.rarity) / 100.0);
                }
                if (worn.id == "void_soap") {
                    aggregate.modifiers.spillGrowthScale += soapSpillRateBonus(equipped.rarity);
                    soapCoverage[soapCount++] = soapCoverageBonus(equipped.rarity);
                }
                if (worn.id == "rna") {
                    aggregate.modifiers.petMoveSpeedScale += rnaPetSpeedBonus(equipped.rarity);
                }
                if (worn.id == "chloroplast") {
                    aggregate.modifiers.chloroplastShieldScale = std::max(
                        aggregate.modifiers.chloroplastShieldScale, 1.0 + chloroplastShieldBonus(equipped.rarity));
                }
                if (worn.id == "stem_cell") {
                    const int tier = petalTier(equipped.rarity);
                    const double chance = stemCellHealChance(equipped.rarity);
                    for (int petTier = 0; petTier <= tier; ++petTier) {
                        auto& combined = aggregate.modifiers.stemCellHealChance[petTier];
                        combined = 1.0 - (1.0 - combined) * (1.0 - chance);
                    }
                }
                if (worn.id == "opal" || worn.id == "void_opal") {
                    const int tier = petalTier(equipped.rarity);
                    std::fill_n(aggregate.modifiers.opalTiers.begin(), tier + 1, true);
                }
                if (worn.id == "dna" || (!slot.broken && worn.id == "magic_dna")) {
                    const int tier = petalTier(equipped.rarity);
                    for (int hatch = 0; hatch <= tier; ++hatch)
                        ++aggregate.modifiers.eggMutationSources[hatch];
                }
                const int tier = ladderIndex(equipped.rarity);
                if (!slot.broken && worn.id == "magic_bone") ++magicBones[tier];
                if (!slot.broken && worn.id == "amber") {
                    aggregate.modifiers.amberPetalReduction = std::max(
                        aggregate.modifiers.amberPetalReduction, amberDamageReduction(equipped.rarity));
                }
                if (!slot.broken && worn.id == "scales") {
                    aggregate.modifiers.scalesBodyReduction = std::max(
                        aggregate.modifiers.scalesBodyReduction, scalesContactDamageReduction(equipped.rarity));
                }
                if (!slot.broken && worn.id == "amulet" && inJurassic) {
                    aggregate.modifiers.jurassicAmuletBonus = std::max(
                        aggregate.modifiers.jurassicAmuletBonus, .01 + .007 * tier);
                    aggregate.modifiers.jurassicAmuletFlatDamage = std::max(
                        aggregate.modifiers.jurassicAmuletFlatDamage, .35 * petalDamageScale(equipped.rarity));
                }
                if (!slot.broken && worn.id == "feather" && !stationary) {
                    featherSpeed = std::max(featherSpeed, featherMoveSpeedBonus(equipped.rarity));
                    aggregate.featherCostPerSecond = std::max(
                        aggregate.featherCostPerSecond, featherHealthCostPerSecond(equipped.rarity));
                }
                if (worn.id == "void_dizzy") {
                    dizzyBonus = std::max(dizzyBonus, voidDizzyDamageBonus(equipped.rarity));
                }
                if (!slot.broken && worn.id == "wound") {
                    woundBonus = std::max(woundBonus, woundDirectDamageBonus(equipped.rarity));
                }
                if (!slot.broken && worn.id == "compass") aggregate.compassSteer = true;
                if (!slot.broken && (worn.id == "palm_leaf" || worn.id == "magic_palm_leaf"))
                    palmShield += palmLeafShieldPerSecond(equipped.rarity);
                if (worn.id == "triangle")
                    ++aggregate.modifiers.triangleCounts[petalTier(equipped.rarity)];
                if (worn.id == "pharaoh_s_crown") {
                    equipFlags |= EquipPharaohCrown;
                    if (equipped.rarity == Rarity::Apex)
                        equipFlags |= EquipApexPharaohCrown;
                }
                if (worn.id == "corruption") {
                    equippedCorruption = true;
                    hyperCorruption |= ladderRarity(equipped.rarity) == Rarity::Apex;
                    apexCorruption |= petalGameplayRarity(equipped.rarity) == Rarity::Ascendant;
                    zenithCorruption |= equipped.rarity == Rarity::Zenith;
                }
                if (worn.id == "paranormal_goggles") {
                    equipFlags |= EquipParanormalGoggles;
                    ghostSightTier = std::max(ghostSightTier, petalTier(equipped.rarity));
                }
            }
            // TypeScript derives modifiers from equipped loadout entries, not
            // from their onCooldown flag. A broken body leaves a ring gap but
            // its equipment modifier and passive heal remain equipped -- all
            // but the aggro pair, which is gated below.
            if (equipped.empty()) continue;
            const PetalStats stats = equippedPetalStats(registry, equipped);
            if (equipped.rarity == Rarity::Zenith && world.has<PlayerTag>(player)) {
                const auto role = uniqueRole(registry.petal(equipped.configIndex), stats);
                uniqueRoles[static_cast<std::size_t>(role)] = true;
            }
            const PetalModifiers& mods = stats.modifiers;
            const auto* technique = world.has<PlayerTag>(player) ?
                hyperTechniqueInfo(registry.petal(equipped.configIndex).id, equipped.rarity,
                                   !samePetalTier(equipped.reloadRarity, equipped.rarity)) : nullptr;

            // ONE contribution per SLOT. A four-grain clump of sand is one
            // equipped petal, not four; summing per instance would make `count`
            // the strongest stat in the game.
            if (stats.summonRangeBonus > aggregate.summonRangeBonus) {
                aggregate.summonRangeBonus = stats.summonRangeBonus;
                aggregate.summonRangeManaDrain = stats.passiveManaDrain;
            }
            flowerHealthBonus += stats.flowerHealthBonus;
            flowerRadiusBonus += stats.flowerRadiusBonus *
                (blocking && stationary ? hyperAmount(technique, HyperTechnique::SoilSettle) : 1.0);
            aggregate.modifiers.maxHealthScale *= mods.maxHealth;
            const auto& id = registry.petal(equipped.configIndex).id;
            if (id == "mysterious_powder")
                powderBonus += mods.speed - 1.0;
            else aggregate.modifiers.speedScale *= mods.speed;
            aggregate.modifiers.damageScale *= mods.damage;
            double size = mods.playerRadius;
            if (blocking && size > 1.0) {
                const double scale = hyperAmount(technique, HyperTechnique::GuardAir);
                size = 1.0 + (size - 1.0) * scale;
            }
            if (blocking && technique && technique->technique == HyperTechnique::CogwheelLock &&
                nowMillis >= 0.0 && std::fmod(nowMillis, 2000.0) < technique->amount) {
                cogwheelPause = true;
            }
            if (id == "air") ownAir = std::max(ownAir, size);
            if (petalSharesFlowerDamage(registry.petal(equipped.configIndex)))
                ownRelic = std::max(ownRelic, mods.maxHealth);
            aggregate.modifiers.sizeScale *= size;
            // Not summed: gardn sets its third eye's reach rather than
            // adding to it, so the best one on the bar is the one that counts.
            aggregate.modifiers.attackRange =
                std::max(aggregate.modifiers.attackRange,
                         mods.attackRange * (attacking ? hyperAmount(technique, HyperTechnique::OpenEye) : 1.0));
            // Camera zoom is deliberately not summed. It is the CLIENT's
            // (loadoutCameraZoom): the smallest cameraZoom over the active bar
            // wins and two of them never stack, and nothing puts it on the
            // wire. The server works out the same figure only to bound the
            // viewport a client may report, which is not a modifier either.

            // Rotation is the one additive multiplier in the reference:
            // `rotationSpeed += modifier - 1`.
            double spinDelta = mods.rotationSpeed - 1.0;
            if (attacking) spinDelta *= hyperAmount(technique, HyperTechnique::FastOrbit);
            if (blocking) spinDelta *= hyperAmount(technique, HyperTechnique::TameOrbit);
            aggregate.spinScale += spinDelta;

            if (registry.petal(equipped.configIndex).id == "clover") cloverLuck = std::max(cloverLuck, mods.luck);
            else aggregate.modifiers.luck += mods.luck;
            if (registry.petal(equipped.configIndex).id == "ring_magnet") {
                if (!slot.broken) aggregate.modifiers.ringMagnetism = std::max(
                    aggregate.modifiers.ringMagnetism, mods.magnetism);
            } else aggregate.modifiers.magnetism += mods.magnetism;
            if (blocking) magnetBonus = std::max(magnetBonus,
                mods.magnetism * hyperAmount(technique, HyperTechnique::GuardMagnet, 0.0));
            // Aggro is the exception to the rule above: a bulb glows and a poo
            // smells only while it is out on the ring. A broken one, or one
            // still serving the reload an equip starts, does nothing -- the
            // same test the sponge below is held to.
            if (!slot.broken) {
                aggregate.modifiers.aggroRadiusBonus += mods.aggroRadius;
                // Keep the strongest cut and boost. Additional working bulbs
                // contribute a small, capped share of their extra range.
                const double aggro = blocking && technique && technique->technique == HyperTechnique::GuardAggro
                    ? std::max(0.01, 1.0 + (mods.aggroRange - 1.0) * technique->amount)
                    : mods.aggroRange;
                aggroCut = std::min(aggroCut, aggro);
                if (registry.petal(equipped.configIndex).id == "bulb") {
                    const double bonus = std::max(0.0, aggro - 1.0);
                    strongestBulb = std::max(strongestBulb, bonus);
                    totalBulb += bonus;
                    hasApexBulb |= bonus > 0.0 && petalGameplayRarity(equipped.rarity) == Rarity::Ascendant;
                } else {
                    aggroBoost = std::max(aggroBoost, aggro);
                }
            }
            aggregate.modifiers.petalAttractionRadius += mods.petalAttractionRadius *
                (blocking ? hyperAmount(technique, HyperTechnique::GuardLentil) : 1.0);
            // A yucca pays only while the flower blocks. Gated on the stance
            // alone, not on the body: a broken one heals like a broken leaf
            // does, per the rule at the top of this loop.
            if (!registry.petal(equipped.configIndex).passiveHealDefendOnly || blocking) {
                aggregate.modifiers.passiveHealPerSecond += stats.passiveHealPerSecond;
            } else if (neutral && wearerHealth && wearerHealth->fraction() < 0.30) {
                aggregate.modifiers.passiveHealPerSecond += stats.passiveHealPerSecond *
                    hyperAmount(technique, HyperTechnique::YuccaEmergency, 0.0);
            }
            if (stats.conditionalHealPerSecond > 0 && wearerHealth &&
                wearerHealth->fraction() < hyperAmount(technique, HyperTechnique::StarfishWindow, 0.75)) {
                aggregate.modifiers.passiveHealPerSecond += stats.conditionalHealPerSecond;
            }
            if (registry.petal(equipped.configIndex).id == "magic_starfish" &&
                wearerMana && wearerMana->has() && wearerMana->current < wearerMana->max * .5) {
                aggregate.modifiers.passiveManaPerSecond += magicStarfishManaPerSecond(equipped.rarity);
                aggregate.modifiers.passiveHealPerSecond += magicStarfishHealPerSecond(equipped.rarity);
            }
            // Summed, not maximised: an orb and a magic flower are two
            // grants of pool, and two orbs are two of them. Mana is the one
            // thing a magic build spends, so stacking the supply is the
            // decision the bar is there to make -- unlike lotus's poison
            // armour just below, which is a threshold a second copy cannot
            // raise.
            // Capacity follows talent-created equipment copies, as reload-cut
            // equipment does. Do not count transient live entities: breaking or
            // reloading a copy must not repeatedly shrink and refill the pool.
            const auto& manaConfig = registry.petal(equipped.configIndex);
            const int manaCopies = petalCopies(1, activeTree ? &activeTree->skills : nullptr,
                i, petalTier(equipped.rarity), manaConfig.stackable);
            aggregate.modifiers.maxMana += stats.maxMana * manaCopies;
            double lowManaRecovery = wearerMana && wearerMana->current < wearerMana->max * 0.5
                ? hyperAmount(technique, HyperTechnique::ManaLeafRecovery) : 1.0;
            if (manaConfig.id == "magic_basil" && wearerMana && wearerMana->has() &&
                wearerMana->current < wearerMana->max * kBasilLowManaFraction) {
                lowManaRecovery = 2.0;
            }
            aggregate.modifiers.passiveManaPerSecond += stats.passiveManaPerSecond * lowManaRecovery;
            if (blocking && wearerMana && wearerMana->current < wearerMana->max * 0.25) {
                aggregate.modifiers.passiveManaPerSecond += stats.maxMana *
                    hyperAmount(technique, HyperTechnique::MagicCactusReserve, 0.0);
            }
            aggregate.modifiers.poisonArmor =
                std::max(aggregate.modifiers.poisonArmor, mods.poisonArmor);
            // Neither summed nor maximised: each talisman is its own roll, and
            // a hit has to get past all of them. Summed, a bar of apex
            // talismans would be a flower no attack can land on.
            aggregate.modifiers.evasion =
                1.0 - (1.0 - aggregate.modifiers.evasion) * (1.0 - mods.evasion);
            // Root, maximised for the reason lotus is: the stacks are the
            // FLOWER's one bank, so a second root makes the bank stronger
            // rather than giving the flower a second one to spend.
            //
            // Counted whether or not the body is standing, unlike the sponge
            // two lines down. A sponge has to be out to catch a hit, but root
            // banks on a timer the flower runs -- and a petal that stopped
            // earning the moment it broke would stop precisely while the
            // flower is being hit, which is when the armour is for.
            aggregate.modifiers.armorPerStack =
                std::max(aggregate.modifiers.armorPerStack, stats.armorPerStack);
            // A cutter is worn, not swung: it deals no contact damage of its
            // own and instead adds to the flower's body slam, as gardn's
            // `BASE_BODY_DAMAGE + 20` does. Maximised rather than summed --
            // two blades are still one bonus, and the better one wins.
            aggregate.modifiers.bodyDamageBonus =
                std::max(aggregate.modifiers.bodyDamageBonus, stats.bodyDamage);
            // Rubber, summed: its knockback is the price of the lightning it
            // soaks, and a second rubber soaks more, so it pays again. Worn
            // rather than out, like the cutter above -- the flower is light
            // because of what it is wearing, not because the petal is up.
            aggregate.modifiers.knockbackTakenScale += stats.flowerKnockback;
            aggregate.modifiers.lightningRepeatChance=std::max(aggregate.modifiers.lightningRepeatChance,stats.lightningRepeatChance);
            aggregate.modifiers.maxLightningRepeats=std::max(aggregate.modifiers.maxLightningRepeats,stats.maxLightningRepeats);
            // Amulet, worn like the rubber and maximised like the lotus: a
            // second amulet is a spare, not a second share of the same heal.
            aggregate.modifiers.overhealShield =
                std::max(aggregate.modifiers.overhealShield, stats.overhealShield +
                    (blocking ? hyperAmount(technique, HyperTechnique::GuardOverheal, 0.0) : 0.0));
            // Basil, worn like the amulet, but it stacks: see the fold below.
            if (registry.petal(equipped.configIndex).id == "hemoglobin" && stats.healBonus > 0.0) {
                aggregate.modifiers.hemoglobinHealBonus =
                    std::max(aggregate.modifiers.hemoglobinHealBonus, stats.healBonus);
            } else if (stats.healBonus > 0.0) {
                double bonus = stats.healBonus;
                if (blocking && wearerHealth && wearerHealth->fraction() < 0.35 &&
                    technique && technique->technique == HyperTechnique::GuardBasil) {
                    const auto& eternal = registry.petalStats(equipped.configIndex, Rarity::Unique);
                    bonus = std::min(bonus * technique->amount, eternal.healBonus * 1.5);
                }
                healBonuses[healBonusCount++] = bonus;
            }
            // Disc, worn like the rubber and maximised like the amulet: it does
            // not stack (user's rule), so a second disc is a spare and the
            // best one alone sets the cut.
            aggregate.modifiers.collisionDamageTakenScale =
                std::min(aggregate.modifiers.collisionDamageTakenScale,
                         1.0 - stats.collisionResist);
            // Use the longest Undead window. At equal duration, prefer the
            // higher tier so a spare cannot lower resistance to Void Scar.
            const int bandageTier = petalTier(equipped.rarity);
            if (stats.undeadMillis > 0.0 &&
                (stats.undeadMillis > aggregate.modifiers.undeadMillis ||
                 (stats.undeadMillis == aggregate.modifiers.undeadMillis &&
                  bandageTier > aggregate.modifiers.undeadBandageTier))) {
                aggregate.modifiers.undeadMillis = stats.undeadMillis;
                aggregate.modifiers.undeadBandageTier = bandageTier;
                aggregate.modifiers.unrevivableMillis = stats.unrevivableMillis;
                aggregate.modifiers.undeadBodyDamageScale = 1.0 - stats.undeadBodyDamageCut;
            }
            // A relic is worn, never out: it has no body to break.
            if (petalSharesFlowerDamage(registry.petal(equipped.configIndex))) {
                aggregate.modifiers.sharesDamage = true;
            }
            // Keep the strongest cursor. petPointer applies its tier boundary.
            if (petalControlsPets(registry.petal(equipped.configIndex))) {
                PlayerModifiers& out = aggregate.modifiers;
                const auto commandTier = technique && technique->technique == HyperTechnique::CommandApex &&
                                         petalTier(equipped.rarity) < petalTier(Rarity::Universal)
                    ? Rarity::Universal : equipped.rarity;
                if (registry.petal(equipped.configIndex).id == "coordinate") {
                    out.coordinateControlTier = std::max(out.coordinateControlTier, petalTier(equipped.rarity));
                } else {
                    if (petalRank(commandTier) > petalRank(out.petControlRarity))
                        out.petControlRarity = commandTier;
                }
                out.controlsPets = true;
            }
            if (!slot.broken) {
                aggregate.modifiers.spongeDamageDurationMillis =
                    std::max(aggregate.modifiers.spongeDamageDurationMillis,
                             stats.spongeDamageDurationMillis *
                                 (blocking ? hyperAmount(technique, HyperTechnique::LongSponge) : 1.0));
                // Salt, held to the sponge's test: gardn only reflects for a
                // salt that is out on the ring (`already_spawned`). The best
                // one alone, because gardn's "does not stack with itself" -- a
                // second salt is a spare, not another share of every hit.
                //
                // Best is measured against one attacker for both, which puts
                // the tier ladder in: a higher-rarity salt repays more from
                // every mob there is, whatever mob that turns out to be.
                PlayerModifiers& out = aggregate.modifiers;
                if (mods.damageReflection * reflectionScale(slot.rarity, Rarity::Common) >
                    out.damageReflection * reflectionScale(out.damageReflectionRarity,
                                                           Rarity::Common)) {
                    out.damageReflection = mods.damageReflection;
                    out.damageReflectionRarity = slot.rarity;
                }
            }
        }
    }
    // Board #3858: each extra equipped Magic Bone adds +50% wild damage to
    // every equipped Magic Bone (additive). One bone is baseline; two are
    // +50%, three +100%, and so on -- no diminishing returns, no per-tier cap.
    int matchingBones = 0;
    for (int count : magicBones) matchingBones += count;
    const double boneBonus = matchingBones > 1 ? 0.5 * static_cast<double>(matchingBones - 1) : 0.0;
    if (boneBonus > 0.0) {
        for (int tier = 0; tier < kLadderRarityCount; ++tier) {
            if (magicBones[tier] > 0)
                aggregate.modifiers.magicBoneDamageBonus[tier] = boneBonus;
        }
    }
    auto& toilet = world.get<Afflictions>(player);
    if (!hasToiletPaper) {
        toilet.toiletArmed = false;
    } else if (wearerHealth && wearerHealth->fraction() >= 0.9) {
        toilet.toiletArmed = true;
    }
    std::sort(soapCoverage.begin(), soapCoverage.begin() + soapCount, std::greater<double>{});
    for (int i = 0; i < soapCount; ++i)
        aggregate.modifiers.soapCoverageBonus += soapCoverage[i] * soapCoverageWeight(i);
    aggregate.modifiers.speedScale *= (1.0 + powderBonus) * (1.0 + featherSpeed);
    const double directBonus = std::max(woundBonus, dizzyBonus);
    aggregate.woundDrainsHealth = woundBonus > 0.0;
    aggregate.jurassicShieldPerSecond = palmShield;
    aggregate.modifiers.jurassicDirectDamageScale = 1.0 + directBonus;
    aggregate.modifiers.petalDamageScale += elementalDamageBonus;
    // Count each species once across active slots (including copies and reloading
    // bodies). The six nibbles are ordered grove, fen, ridge, reef, hollow, crown.
    if (canopyPieces) {
        int biomes = 0;
        for (int i = 0; i < 6; ++i) {
            const unsigned bits = (canopyPieces >> (4 * i)) & 15u;
            if (!bits) continue;
            ++biomes;
            if (!(bits & (bits - 1))) continue;
            const bool full = bits == 15u;
            auto& out = aggregate.modifiers;
            switch (i) {
                case 0: out.maxHealthScale *= full ? 1.12 : 1.05; break;
                case 1: out.speedScale *= full ? 1.08 : 1.03; break;
                case 2: aggregate.spinScale += full ? 0.22 : 0.09; break;
                case 3: out.magnetism += full ? 100.0 : 40.0; break;
                case 4: out.magicRegenScale *= full ? 1.25 : 1.10; break;
                case 5: out.petalDamageScale *= full ? 1.10 : 1.04; break;
            }
        }
        if (biomes >= 3) aggregate.modifiers.petalDamageScale *= 1.04;
        if (biomes == 6) aggregate.modifiers.maxHealthScale *= 1.08;
    }
    aggregate.modifiers.spillDamageScale =
        (1.0 + elementalDamageBonus) * (1.0 + dizzyBonus) * aggregate.modifiers.summonDamageScale;
    if (const auto* boost = world.tryGet<JurassicSpeedBoost>(player)) {
        if (nowMillis < boost->coffeeUntilMillis) aggregate.modifiers.speedScale *= boost->coffeeScale;
        if (nowMillis < boost->chillyUntilMillis) aggregate.modifiers.speedScale *= boost->chillyScale;
    }
    if (const auto* tree = world.tryGet<PlayerSkillTree>(player))
        aggregate.modifiers.speedScale *= scaleAt(kMovementSpeedTalentScale,
                                                  tree->skills.level(SkillId::MovementSpeed));
    const double stackedBulbs = std::min(kAdditionalBulbAggroCap,
        (totalBulb - strongestBulb) * kAdditionalBulbAggroScale);
    const double bulbBoost = 1.0 + strongestBulb + stackedBulbs;
    aggregate.modifiers.litAggroBulb = strongestBulb > 0.0;
    aggregate.modifiers.petTargetRangeScale = bulbSummonTargetRangeScale(strongestBulb + stackedBulbs, hasApexBulb);
    aggregate.modifiers.aggroRangeScale = aggroCut * std::max(aggroBoost, bulbBoost);
    aggregate.modifiers.magnetism += magnetBonus;
    if (const auto* timers = world.tryGet<HyperPetalTimers>(player);
        timers && nowMillis >= 0.0 && nowMillis < timers->coinPickupUntilMillis) {
        aggregate.modifiers.magnetism += timers->coinPickupBonus;
    }
    // Apply after the slot fold, so a later slot cannot overwrite a bonus.
    const auto hasRole = [&](UniqueRole role) { return uniqueRoles[static_cast<std::size_t>(role)]; };
    auto& equippedMods = aggregate.modifiers;
    if (attacking) {
        if (hasRole(UniqueRole::Vision)) equippedMods.attackRange += kUniqueReach;
        if (hasRole(UniqueRole::Escort)) equippedMods.petMoveSpeedScale *= 1 + kUniquePetPace;
        if (hasRole(UniqueRole::Ranged)) equippedMods.speedScale *= 1 + kUniqueRangedStride;
        if (hasRole(UniqueRole::Orbit)) aggregate.spinScale *= 1 + kUniqueSpin;
        if (hasRole(UniqueRole::Blast)) equippedMods.magicExplosionRadiusScale *= 1 + kUniqueBlastRadius;
        if (hasRole(UniqueRole::Field)) {
            equippedMods.spillRadiusScale *= 1 + kUniqueFieldRadius;
            equippedMods.radiationRadiusScale *= 1 + kUniqueFieldRadius;
        }
    }
    if (blocking) {
        if (hasRole(UniqueRole::Purge)) equippedMods.statusDamageTakenScale *= 1 - kUniqueStatusReduction;
        if (stationary && hasRole(UniqueRole::Anchor))
            equippedMods.knockbackTakenScale *= 1 - kUniqueKnockbackReduction;
        if (hasRole(UniqueRole::Guard)) equippedMods.collisionDamageTakenScale *= 1 - kUniqueGuard;
        if (hasRole(UniqueRole::Mobility)) equippedMods.speedScale *= 1 + kUniqueMobility;
    }
    if (neutral && hasRole(UniqueRole::Harvest)) equippedMods.magnetism += kUniquePickupReach;
    if (hasRole(UniqueRole::Recovery) && wearerHealth && wearerHealth->fraction() < 0.5)
        equippedMods.healBonus += kUniqueHealing;
    if (hasRole(UniqueRole::Mana) && wearerMana && wearerMana->current < wearerMana->max * 0.5)
        equippedMods.magicRegenScale *= 1 + kUniqueMana;
    if (cogwheelPause) aggregate.spinScale = 0.0;
    // Basils stack harmonically (user's rule): best first, and the n-th best
    // adds 1/n of its bonus -- so each one more is worth having, and a bar
    // full of them still grows by less every time.
    const auto healEnd = healBonuses.begin() + static_cast<std::ptrdiff_t>(healBonusCount);
    std::sort(healBonuses.begin(), healEnd, [](double a, double b) { return a > b; });
    for (std::size_t i = 0; i < healBonusCount; ++i) {
        aggregate.modifiers.healBonus += healBonuses[i] / static_cast<double>(i + 1);
    }

    // Talents multiply what the loadout already produces, so they are applied
    // to the finished aggregate: a tree bonus is one factor over the whole
    // build, never a per-slot bonus that a five-petal loadout collects five
    // times over.
    if (const PlayerSkillTree* tree = world.tryGet<PlayerSkillTree>(player)) {
        // Sharp Edges is body damage only (florrclone); petal damage untalented.
        // The SAME talent, on a different curve. The reference scales a body
        // slam on the stat table and everything a petal does -- ring contact,
        // a shot, a pollen puff, a radiation pulse -- on the steeper effect
        // table, and it folds no petal `playerModifiers.damage` into the petal
        // side at all. Collapsing the two costs an apex-talented ring 2.5x its
        // damage, so the two factors are published separately.
        aggregate.modifiers.spillRadiusScale *= tree->skills.effectScale(SkillId::FluidReach);
        aggregate.modifiers.radiationRadiusScale *= tree->skills.effectScale(SkillId::RadiationReach);
        aggregate.modifiers.radiationDamageScale = tree->skills.effectScale(SkillId::RadiationPower);
        aggregate.modifiers.petalDamageScale *= tree->skills.effectScale(SkillId::Damage);
        aggregate.modifiers.maxHealthScale *= tree->skills.statScale(SkillId::Health);
        aggregate.modifiers.damageScale *= tree->skills.bodyDamageScale() *
                                           tree->skills.statScale(SkillId::Damage);
        aggregate.modifiers.luck += tree->skills.luck();
        aggregate.modifiers.attackRange += tree->skills.reachBonus();
        if (talentCorrupted(world, player)) {
            aggregate.modifiers.petalDamageScale *= tree->skills.effectScale(SkillId::CorruptDamage);
            aggregate.modifiers.attackRange += tree->skills.corruptReachBonus();
        }
        aggregate.spinScale *= tree->skills.rotationSpeed() / kPetalSpinRate;
        const double petalHealing = aggregate.modifiers.passiveHealPerSecond - 1.0;
        aggregate.modifiers.passiveHealPerSecond =
            1.0 + petalHealing * tree->skills.effectScale(SkillId::Medic);
        // Reach is added, not multiplied: a flower with no magnet petal has
        // nothing for a factor to scale.
        aggregate.modifiers.magnetism += tree->skills.magnetismBonus();
    }

    if (auto aura = uniqueAuras_.find(player); aura != uniqueAuras_.end()) {
        aggregate.modifiers.sizeScale *= std::max(1.0, aura->second.size / ownAir);
        aggregate.modifiers.maxHealthScale *= std::max(1.0, aura->second.relicHealth / ownRelic);
        aggregate.modifiers.sharesDamage |= aura->second.sharesDamage;
    }
    aggregate.modifiers.sizeScale *= 1.0 - magicSizeReduction;
    if (input) aggregate.spinScale *= input->current.rotationScale();
    if (const auto* status = world.tryGet<Afflictions>(player))
        aggregate.spinScale *= status->frostSpeed(nowMillis);
    // Only a live booster contributes, once per equipped slot. Duplicated
    // bodies cannot turn a utility stat into an unbounded speed multiplier.
    std::array<bool,kLoadoutSlots> boostedSlots{};
    if(const auto* boosters=world.tryGet<Loadout>(player)) for(Entity e:boosters->spawned) {
        const auto* petal=world.tryGet<PetalInstance>(e);
        if(!petal || petal->slot>=kLoadoutSlots || boostedSlots[petal->slot] ||
           !isStanding(world,e))continue;
        const auto& id=registry.petal(petal->configIndex).id;
        if (id == "magic_void_balloon") {
            aggregate.modifiers.petalDriftVelocity.x += balloonDriftSpeed(petal->rarity);
            boostedSlots[petal->slot] = true;
        } else if (id == "magic_arctic_nitro") {
            const auto* motion = world.tryGet<Motion>(player);
            if (motion && motion->velocity.lengthSq() > 1.0) {
                aggregate.nitroManaPerSecond += 2.0 * petalManaScale(petal->rarity);
                aggregate.nitroBoost += motion->velocity.normalized() * nitroDriftSpeed(petal->rarity);
            }
            boostedSlots[petal->slot] = true;
        } else if(id=="void_balloon") {
            aggregate.modifiers.petalDriftVelocity.y-=balloonDriftSpeed(petal->rarity);
            boostedSlots[petal->slot]=true;
        } else if(id=="arctic_nitro" && nowMillis<petal->spawnedAtMillis+nitroUseMillis(petal->rarity)) {
            aggregate.modifiers.petalDriftVelocity+=Vec2::fromAngle(petal->facingAngle,nitroDriftSpeed(petal->rarity));
            boostedSlots[petal->slot]=true;
        }
    }
    aggregate.modifiers.luck += cloverLuck;
    // Written wholesale. The component is never edited in place on equip: an
    // incremental version has to unwind exactly what it applied, and one missed
    // unwind is a stat the player keeps for the rest of the session.
    if (auto* visual = world.tryGet<PlayerVisuals>(player)) {
        if (!aggregate.modifiers.disguiseTier || !map) {
            visual->disguise=0;
        } else if (nowMillis>=0 && (visual->disguiseRealm!=at->realm || nowMillis>=visual->disguiseUntil)) {
            visual->disguiseRealm=at->realm;
            visual->disguiseUntil=nowMillis+20000;
            visual->disguise=0;
            auto group=registry.mobGroupIndex(map->defaultMobGroup());
            if (group!=kInvalidIndex) {
                const auto& list=registry.mobGroup(group).members;
                if (!list.empty()) {
                    const auto start=rng_.below(list.size());
                    for (std::size_t j=0;j<list.size();++j) {
                        const auto& choice=list[(start+j)%list.size()];
                        const auto& config=registry.mob(choice.mob);
                        if (choice.weight<=0 || config.neverAmbient || config.dungeon.present) continue;
                        visual->disguise=choice.mob+1;
                        break;
                    }
                }
            }
        }
        aggregate.modifiers.disguise=visual->disguise;
    }
    if (PlayerModifiers* out = world.tryGet<PlayerModifiers>(player)) *out = aggregate.modifiers;
    // Everything below is a FLOWER's body -- its size, pool and bite by level
    // -- and an NPC wearing a ring keeps its mob's, at its own tier.
    if (!world.has<PlayerTag>(player)) return aggregate;
    const PlayerProgress* progress = world.tryGet<PlayerProgress>(player);
    const int level = progress ? progress->level : 1;
    double sizeScale = aggregate.modifiers.sizeScale;
    if (!(sizeScale > 0.0) || !std::isfinite(sizeScale)) sizeScale = 1.0;
    sizeScale = std::min(sizeScale, kMaxPlayerSizeScale);
    if (Body* body = world.tryGet<Body>(player)) {
        body->radius = playerRadiusForLevel(level) * sizeScale + flowerRadiusBonus;
        double extraMass = 0.0;
        if (const auto* bar = world.tryGet<Loadout>(player)) {
            const auto* tree = world.tryGet<PlayerSkillTree>(player);
            const int active = tree ? slotCountForPlayer(world, player, tree->skills) : kLoadoutActiveSlots;
            constexpr std::array<double, kLadderRarityCount> mass{
                .4, 1.2, 2.0, 2.8, 3.6, 4.4, 5.2, 6.0, 11.8, 17.6};
            for (int slot = 0; slot < active; ++slot) {
                const auto worn = equippedPetal(registry, *bar, slot);
                if (!worn.empty() && registry.petal(worn.configIndex).id == "void_singularity")
                    extraMass += mass[ladderIndex(worn.rarity)];
            }
        }
        body->mass = 1.0 + extraMass;
    }
    if (Health* health = world.tryGet<Health>(player)) {
        // In the ring the pool is flat and no petal or talent moves it
        // (src/server/playerManager.ts:823); everywhere else the level's pool
        // takes the petal scale.
        const Transform* at = world.tryGet<Transform>(player);
        const bool arena = world.has<RiftPlayer>(player) || (at != nullptr && at->realm == Realm::Arena);
        const auto* afflictions = world.tryGet<Afflictions>(player);
        const double cancerScale = afflictions ? 1.0 - afflictions->cancer / 100.0 : 1.0;
        const double newMax = arena ? kArenaMaxHealth
                                    : std::round((maxHealthForLevel(level) *
                                                  aggregate.modifiers.maxHealthScale + flowerHealthBonus) *
                                                 cancerScale);
        if (newMax > 0.0 && newMax != health->max) {
            const double fraction = health->max > 0.0 ? health->current / health->max : 1.0;
            health->max = newMax;
            health->current = std::round(newMax * clamp(fraction, 0.0, 1.0));
            // An Undead flower holds at 1 HP, which a shrinking pool would
            // otherwise round down to the corpse it is not yet.
            if (health->current < 1.0 && world.has<Undead>(player)) health->current = 1.0;
        }
    }
    if (ContactDamage* contact = world.tryGet<ContactDamage>(player)) {
        contact->amount = bodyDamageForLevel(level) + aggregate.modifiers.bodyDamageBonus;
        contact->intervalMillis = 0.0;
    }
    auto* visuals = world.tryGet<PlayerVisuals>(player);
    if (visuals) {
        visuals->equipFlags = equipFlags;
        visuals->pureWard = pureWard;
        visuals->zenithWard = zenithWard;
        visuals->zenithCorruption = !pureWard && zenithCorruption;
        if (pureWard) {
            visuals->nearbyCorruption = false;
            visuals->corrupted = visuals->activatedMagicCorruption = false;
            equippedCorruption = hyperCorruption = apexCorruption = false;
        }
        visuals->equippedCorruption = equippedCorruption;
        if (nowMillis >= 0.0) {
            if (visuals->hyperCorruption && !hyperCorruption)
                visuals->hyperCorruptionExposureUntilMillis = nowMillis + kHyperCorruptionExposureMillis;
            visuals->hyperCorruptionExposed = !pureWard && !hyperCorruption &&
                nowMillis < visuals->hyperCorruptionExposureUntilMillis;
        }
        visuals->hyperCorruption = hyperCorruption;
        visuals->apexCorruption = apexCorruption;
        visuals->ghostSightTier = ghostSightTier;
    }
    return aggregate;
}

void PetalSystem::tickArmorStacks(World& world, const ContentRegistry& registry, Entity player,
                                  const Aggregate& aggregate,
                                  double dt) {
    const double perStack = aggregate.modifiers.armorPerStack;
    if (perStack <= 0.0) {
        // Zeroed rather than left alone: taking the root off spends nothing,
        // and a bank that survived the swap would let a player carry ten
        // stacks into a fight on a loadout with no root in it at all. The
        // component is left on the flower -- it is three numbers, and adding
        // and removing it would relocate the entity every time a root goes on
        // or comes off.
        if (ArmorStackState* state = world.tryGet<ArmorStackState>(player)) {
            *state = ArmorStackState{};
        }
        return;
    }

    ArmorStackState& state = world.ensure<ArmorStackState>(player);
    // Republished every tick, so upgrading the petal upgrades the stacks
    // already banked. They are the FLOWER's armour rather than an inventory of
    // the individual hits the old petal would have blunted.
    state.perStack = perStack;
    const auto* technique = state.stacks == 0 && hyperDefending(world, player)
        ? wornHyperTechnique(world, registry, player, "root") : nullptr;
    state.chargeMillis += dt * 1000.0 * hyperAmount(technique, HyperTechnique::RootRecovery);
    // Served on the NEAREST tick rather than the first one past the deadline.
    // Two seconds is sixty ticks of 33.333..., which sums to a hair under
    // 2000 -- so an exact comparison would make every stack take sixty-one
    // ticks and put the petal permanently 1.7% slower than the figure it is
    // authored with.
    if (state.chargeMillis + net::kTickMillis * 0.5 < kArmorStackIntervalMillis) return;
    // Reset rather than subtract, and the timer runs at the cap too: gardn
    // cycles the counter whether or not a stack is owed, so a stack spent
    // while full comes back on the next crossing rather than a full interval
    // after the hit.
    state.chargeMillis = 0.0;
    if (state.stacks < kMaxArmorStacks) ++state.stacks;
}

void PetalSystem::onKill(World& world, const ContentRegistry& registry, Entity player, double nowMillis) {
    const auto* loadout = world.tryGet<Loadout>(player);
    if (!loadout) return;
    std::vector<TotemRegeneration::Stack> rates;
    for (int i = 0; i < kLoadoutActiveSlots; ++i) {
        if (loadout->slots[i].broken) continue;
        const auto slot = equippedPetal(registry, *loadout, i);
        if (slot.empty()) continue;
        const auto stats = equippedPetalStats(registry, slot);
        if (stats.totemHealPerSecond > 0) {
            const auto* technique = hyperTechniqueInfo(registry.petal(slot.configIndex).id, slot.rarity,
                                                      !samePetalTier(slot.reloadRarity, slot.rarity));
            rates.push_back({nowMillis + hyperAmount(technique, HyperTechnique::LongTotem, 10000.0),
                             stats.totemHealPerSecond});
        }
    }
    if (rates.empty()) return;
    auto& regen = world.ensure<TotemRegeneration>(player);
    const auto* tree = world.tryGet<PlayerSkillTree>(player);
    const double medic = tree ? tree->skills.effectScale(SkillId::Medic) : 1.0;
    for (auto stack : rates) {
        stack.perSecond *= medic;
        regen.stacks.push_back(stack);
    }
}

void PetalSystem::applyPassiveHeal(World& world, const ContentRegistry& registry, Entity player,
                                   const Aggregate& aggregate, double nowMillis, double dt) {
    // Check Leaf's low-health condition before passive healing can cross the threshold.
    auto* poison = world.tryGet<Afflictions>(player);
    if (poison && poison->poisoned(nowMillis) && world.has<MobTag>(poison->poisonSource) &&
        !world.has<Pet>(poison->poisonSource)) {
        const auto* health = world.tryGet<Health>(player);
        const auto* input = world.tryGet<PlayerInput>(player);
        const auto* timers = world.tryGet<HyperPetalTimers>(player);
        if (health && health->fraction() < 0.5 && input && !input->current.attacking() &&
            !input->current.defending() && input->current.moveStrength == 0.0 &&
            (!timers || nowMillis >= timers->leafRegrowthReadyAtMillis)) {
            if (const auto* leaf = wornHyperTechnique(world, registry, player, "leaf")) {
                poison->poisonUntilMillis = std::max(nowMillis, poison->poisonUntilMillis - leaf->amount);
                world.ensure<HyperPetalTimers>(player).leafRegrowthReadyAtMillis = nowMillis + 8000.0;
            }
        }
    }
    // Applied here, once per player, rather than per petal: the aggregate has
    // already summed every slot's contribution, and healing again per instance
    // would pay a clump its bonus `count` times.
    double healing = aggregate.modifiers.passiveHealPerSecond;
    if (auto* regen = world.tryGet<TotemRegeneration>(player)) {
        auto& stacks = regen->stacks;
        stacks.erase(std::remove_if(stacks.begin(), stacks.end(),
            [&](const auto& s) { return nowMillis >= s.expiresAtMillis; }), stacks.end());
        for (const auto& stack : stacks) healing += stack.perSecond;
    }
    healPlayer(world, player, healing * dt, nowMillis, dt);
    if (aggregate.elementalShieldPerSecond > 0.0 &&
        !CombatSystem::healingBlocked(world, player, nowMillis)) {
        if (const auto* health = world.tryGet<Health>(player)) {
            auto& shield = world.ensure<ShieldState>(player);
            if (shield.amount < health->max)
                shield.amount = std::min(health->max,
                    shield.amount + aggregate.elementalShieldPerSecond * dt);
        }
    }
    if (auto* health = world.tryGet<Health>(player)) {
        const double cost = aggregate.featherCostPerSecond +
            (aggregate.woundDrainsHealth ? .018 : 0.0);
        if (cost > 0.0 && health->current > 1.0)
            health->current = std::max(1.0, health->current - health->max * cost * dt);
        if (aggregate.jurassicShieldPerSecond > 0.0 &&
            !CombatSystem::healingBlocked(world, player, nowMillis)) {
            if (auto* shield = world.tryGet<ShieldState>(player)) {
                const double cap = health->max * kPalmLeafShieldCapFraction;
                if (shield->amount < cap && dt > 0.0) {
                    shield->amount = std::min(cap, shield->amount + aggregate.jurassicShieldPerSecond * dt);
                    shield->gainedPassiveShieldThisTick = true;
                }
            }
        }
    }

    const auto* timers = world.tryGet<HyperPetalTimers>(player);
    if (timers && nowMillis < timers->monsteraAuraReadyAtMillis) return;
    const auto* loadout = world.tryGet<Loadout>(player);
    const auto* owner = world.tryGet<Transform>(player);
    if (!loadout || !owner) return;
    double amount = 0.0;
    double radius = 0.0;
    for (int i = 0; i < kLoadoutActiveSlots; ++i) {
        if (loadout->slots[i].broken) continue;
        const auto worn = equippedPetal(registry, *loadout, i);
        if (worn.empty() || registry.petal(worn.configIndex).id != "monstera") continue;
        amount = std::max(amount, monsteraHealPerSecond(worn.rarity));
        radius = std::max(radius, monsteraHealRadius(worn.rarity));
    }
    if (amount <= 0.0) return;
    const Vec2 centre = owner->position;
    const Realm realm = owner->realm;
    const auto* skills = world.tryGet<PlayerSkillTree>(player);
    if (skills) amount *= skills->skills.effectScale(SkillId::Medic);
    world.ensure<HyperPetalTimers>(player).monsteraAuraReadyAtMillis = nowMillis + 1000.0;
    for (const Entity target : playerList_) {
        const auto* at = world.tryGet<Transform>(target);
        if (!at || at->realm != realm || playerIsDown(world, target) ||
            (target != player && CombatSystem::canDamage(world, player, target)) ||
            distanceSq(centre, at->position) > radius * radius) continue;
        healPlayer(world, target, amount, nowMillis);
    }
}

bool PetalSystem::fundWornMagic(World& world, const ContentRegistry& registry, Entity player,
                               double nowMillis, double dt) {
    auto* mana = world.tryGet<ManaPool>(player);
    const auto* loadout = world.tryGet<Loadout>(player);
    if (dt <= 0.0 || !mana || !loadout || mana->wornMagicPaidAtMillis == nowMillis) return false;
    const auto* input = world.tryGet<PlayerInput>(player);
    const bool attacking = input && input->current.attacking() && !input->current.defending();
    const auto* tree = world.tryGet<PlayerSkillTree>(player);
    const int slots = world.has<PlayerTag>(player) && tree ? slotCountForPlayer(world, player, tree->skills) : kLoadoutActiveSlots;
    static_assert(kLoadoutActiveSlots <= 64);
    const auto previous = mana->fundedWornSlots;
    mana->wornMagicPaidAtMillis = nowMillis;
    mana->fundedWornSlots = 0;
    for (int i = 0; i < slots; ++i) {
        const auto item = equippedPetal(registry, *loadout, i);
        if (item.empty()) continue;
        const auto& config = registry.petal(item.configIndex);
        const double upkeep = wornMagicManaPerSecond(config.id, item.rarity);
        if (upkeep <= 0.0 || (config.id == "magic_arctic_sapphire" && !attacking)) continue;
        if (spendPetalMana(world, player, squads, upkeep * dt))
            mana->fundedWornSlots |= std::uint64_t{1} << i;
    }
    return previous != 0 || mana->fundedWornSlots != 0;
}

void PetalSystem::updateManaPool(World& world, Entity player, const Aggregate& aggregate,
                                 double dt) {
    const auto* manaSkills = world.tryGet<PlayerSkillTree>(player);
    const double capScale = manaSkills ? manaSkills->skills.effectScale(SkillId::ManaCap) : 1.0;
    const double baseMana = world.has<PlayerTag>(player) ? kFlowerBaseMana : 0.0;
    const double max = (baseMana + aggregate.modifiers.maxMana) * capScale;
    ManaPool* pool = world.tryGet<ManaPool>(player);
    // Nothing on the bar grants a pool and the flower has never carried one:
    // the overwhelmingly common case, and it must not put a component on every
    // flower in the world just to write a zero into it.
    if (pool == nullptr && max <= 0.0) return;
    if (pool == nullptr) {
        // A new flower's first pool starts at 40%. Respawn and revival seed
        // an empty pool. Keep it on unequip so swapping cannot refill it.
        pool = &world.ensure<ManaPool>(player);
        pool->current = max * 0.4;
    }

    pool->max = max;
    const double manaScale = manaSkills ? manaSkills->skills.effectScale(SkillId::ManaRegen) : 1.0;
    pool->current += aggregate.modifiers.passiveManaPerSecond * manaScale * aggregate.modifiers.magicRegenScale * dt;
    // Clamped DOWN as well as up: taking a magic flower off shrinks the pool,
    // and mana it can no longer hold is spilled rather than banked against the
    // next time one goes on.
    pool->current = clamp(pool->current, 0.0, pool->max);
    if (pool->deferred > 0 && dt > 0) {
        const double paid = std::min({pool->deferred, pool->repaymentPerSecond * dt, pool->current});
        pool->current -= paid;
        pool->deferred -= paid;
        if (pool->deferred <= 1e-9) pool->deferred = pool->repaymentPerSecond = 0;
    }
    if (dt > 0 && aggregate.modifiers.magicAntennae)
        spendPetalMana(world, player, squads, dt * (aggregate.modifiers.uniqueAimVision ? kUniqueAimUpkeep : 1.0));
    if (aggregate.cutterDamage > 0) {
        if (auto* bite = world.tryGet<ContactDamage>(player)) bite->amount += aggregate.cutterDamage;
    }
    if (aggregate.summonRangeBonus > 0.0 && dt > 0.0) {
        auto* modifiers = world.tryGet<PlayerModifiers>(player);
        if (modifiers && spendPetalMana(world, player, squads, aggregate.summonRangeManaDrain * dt)) {
            modifiers->summonRangeBonus = aggregate.summonRangeBonus;
        }
    }
}

void PetalSystem::updateRing(World& world, Entity player, const Aggregate& aggregate, double dt) {
    PetalRing* ring = world.tryGet<PetalRing>(player);
    if (!ring) return;
    // A ring laid out around a moon sits the distance off ITS edge that it
    // would sit off a flower's, so it grows with the moon's tier the way it
    // grows with a flower's size.
    const Entity anchor = ringAnchorOf(world, player);
    const Body* body = world.tryGet<Body>(anchor != NULL_ENTITY ? anchor : player);
    const PlayerInput* input = world.tryGet<PlayerInput>(player);
    const double playerRadius = body ? body->radius : kPlayerBaseRadius;

    // Attack wins over defend: gardn tests the attack button first and
    // reaches the defend branch only when it is up, so a player holding both
    // lunges rather than blocks.
    double gap = kPetalOrbitRestGap;
    if (input) {
        if (input->current.attacking()) gap = kPetalOrbitAttackGap;
        else if (input->current.defending()) gap = kPetalOrbitDefendGap;
    }

    // At once, as gardn sets its range: nothing eases the ring itself, and the
    // petals' own step is the only thing carrying them out to it or back in.
    ring->gap = gap;

    // Both are published: the gap is what a defendOnly petal clamps, and the
    // radius is what every other petal's orbit point is measured from. The
    // third eye's reach goes on the attacking ring only, as gardn adds its
    // `extra_range` there and nowhere else.
    const double attackRange =
        gap == kPetalOrbitAttackGap ? std::max(0.0, aggregate.modifiers.attackRange) : 0.0;
    ring->radius = playerRadius + ring->gap + attackRange;
    if (aggregate.compassSteer && input) {
        // Compass locks the ring facing opposite the pointer so the bar
        // itself is steered by aim, rather than free-spinning.
        ring->spin = wrapAngle(input->current.aimAngle + kPi);
        ring->clumpSpin = wrapAngle(ring->spin * kPetalClumpSpinShare);
    } else {
        const double turn = kPetalSpinRate * aggregate.spinScale * dt;
        ring->spin = wrapAngle(ring->spin + turn);
        ring->clumpSpin = wrapAngle(ring->clumpSpin + turn * kPetalClumpSpinShare);
    }
}

Entity PetalSystem::ringAnchorOf(World& world, Entity player) const {
    const Loadout* loadout = world.tryGet<Loadout>(player);
    const Transform* owner = world.tryGet<Transform>(player);
    if (loadout == nullptr || owner == nullptr) return NULL_ENTITY;
    for (const Entity petal : loadout->spawned) {
        // A moon combat broke this tick is gone already, as it is to the
        // movement pass; the ring goes back to the flower on the same tick.
        if (!world.has<RingAnchor>(petal) || world.has<Dead>(petal)) continue;
        const Transform* transform = world.tryGet<Transform>(petal);
        if (transform == nullptr || transform->realm != owner->realm) continue;
        if (!std::isfinite(transform->position.x) || !std::isfinite(transform->position.y)) continue;
        return petal;
    }
    return NULL_ENTITY;
}

void PetalSystem::placePetals(World& world, const ContentRegistry& registry, Entity player,
                              const Aggregate& aggregate, double nowMillis, double dt,
                              const Terrain* terrain) {
    const Transform* ownerTransform = world.tryGet<Transform>(player);
    const PetalRing* ring = world.tryGet<PetalRing>(player);
    const Loadout* loadout = world.tryGet<Loadout>(player);
    if (!ownerTransform || !ring || !loadout) return;

    // The ring orbits where the flower WAS at the end of the last tick, not
    // where movement has just put it. That one tick of lag is what makes the
    // ring trail a sprinting flower instead of being welded to it, and the
    // reference is emphatic that it is deliberate. Nothing here may be
    // "fixed" to the live centre.
    //
    // With a moon out, every word of that is about the MOON: the ring is laid
    // out around where it stood at the end of the last tick. Worn petals stay
    // on the flower's own lagged centre, which is what they rode before.
    PetalSlotState* ringState = world.tryGet<PetalSlotState>(player);
    const Entity anchor = ringAnchorOf(world, player);
    const Vec2 committedFlower = ownerTransform->position;
    const Vec2 committed =
        anchor != NULL_ENTITY ? world.get<Transform>(anchor).position : committedFlower;
    const bool hadCentre = ringState != nullptr && ringState->ringCentreValid;
    // The ring changing hands -- a moon coming out, or breaking -- moves its
    // centre the whole way at once: the ring is laid out around the new one
    // straight away and flown over to it on a glide.
    const bool anchorSwitched = hadCentre && ringState->ringAnchor != anchor;
    const Vec2 centre = hadCentre && !anchorSwitched ? ringState->ringCentre : committed;
    const Vec2 wornCentre = hadCentre ? ringState->wornCentre : committedFlower;
    if (ringState != nullptr) {
        ringState->ringCentre = committed;
        ringState->wornCentre = committedFlower;
        ringState->ringAnchor = anchor;
        ringState->ringCentreValid = true;
    }

    const double facing = ownerTransform->angle;
    const double ringRadius = ring->radius;
    const double spin = ring->spin;
    // The body the ring is laid out around: the moon's, while one is out.
    const Body* ownerBody = world.tryGet<Body>(anchor != NULL_ENTITY ? anchor : player);
    const double playerRadius = ownerBody ? ownerBody->radius : kPlayerBaseRadius;
    // A defendOnly petal never flies out on attack but still pulls in on
    // defend: gardn leaves it on the resting range when the attack branch
    // skips it, which is the gap clamped at rest -- and no third eye.
    const double defendOnlyGap = std::min(ring->gap, kPetalOrbitRestGap);
    const double defendOnlyRadius = playerRadius + defendOnlyGap;
    const Body* flowerBody = world.tryGet<Body>(player);
    const double flowerRadius = flowerBody ? flowerBody->radius : kPlayerBaseRadius;
    // Whether the wing lunges: read off the buttons, as gardn gates it.
    const PlayerInput* input = world.tryGet<PlayerInput>(player);
    const bool attacking = input != nullptr && input->current.attacking();
    const bool defending = input && input->current.defending() && !attacking;
    const bool aimedAttack = attacking && !input->current.defending() && input->current.aimDistance > 0;
    const double aimAngle = aimedAttack ? input->current.aimAngle : 0.0;
    // Grown with the body the way the ring's rest radius is, so the leash
    // leaves the same reach past the flower's edge at any size.
    const double pearlLeash = kPearlMaxDistance + playerRadius - kPlayerBaseRadius;
    bool quantum=false;Rarity quantumRarity=Rarity::Common;
    for(int slot=0;slot<std::min(loadout->activeSlots,kLoadoutActiveSlots);++slot) {
        const auto item=equippedPetal(registry,*loadout,slot);
        if(item.empty() || registry.petal(item.configIndex).id!="void_quantum")continue;
        if(!quantum || petalTier(item.rarity)>petalTier(quantumRarity))quantumRarity=item.rarity;
        quantum=true;
    }
    const double attractionRadius = std::max(0.0, aggregate.modifiers.petalAttractionRadius);

    // The ring is shared out among INSTANCES, not among slots. A clump counts
    // once because its grains share one point on the circle; every other
    // multi-count petal -- light, pollen -- takes a ring place per instance, so
    // a five-count pollen next to a basic is six petals evenly spread rather
    // than a fan of five and a lone sixth opposite it. The walk over the
    // loadout is what fixes both the divisor and each instance's place in it.
    //
    // Counted from the LOADOUT rather than from the live petals: a broken slot
    // keeps its share of the circle, so its gap stays open instead of making
    // the rest of the ring lurch round to close it.
    // Duplicator's extra copies take their ring places like any other copy.
    const PlayerSkillTree* tree = world.tryGet<PlayerSkillTree>(player);
    const SkillSet* skills = tree ? &tree->skills : nullptr;
    const double spinRate = kPetalSpinRate * aggregate.spinScale;
    const double talentSpinRate = skills ? skills->rotationSpeed() : kPetalSpinRate;
    // Carry the excess turn with the free orbit. The usual spring still
    // follows the player's movement and changes in reach, but does not chase
    // an arbitrarily fast angular target (which makes its effective radius
    // depend on speed, especially far out on a splitter orbit).
    const double carryTurn = (spinRate - clamp(spinRate, -talentSpinRate, talentSpinRate)) * dt;
    const Vec2 carryRotation = Vec2::fromAngle(carryTurn, 1.0);
    const auto rotateWithOrbit = [carryRotation](Vec2 v) {
        return Vec2{v.x * carryRotation.x - v.y * carryRotation.y,
                    v.x * carryRotation.y + v.y * carryRotation.x};
    };
    std::array<int, kLoadoutActiveSlots> ordinal{};
    std::array<int, kLoadoutActiveSlots> orbitForSlot{};
    std::array<int, kLoadoutActiveSlots + 1> occupied{};
    std::array<double, kLoadoutActiveSlots + 1> orbitOffset{};
    int orbitIndex = 0;
    double earReach = 0.0;
    const int activeSlots = world.has<PlayerTag>(player) && skills ? slotCountForPlayer(world, player, *skills) : kLoadoutActiveSlots;
    const auto combinations = arcticCombinations(registry, activeSlots, [&](int slot) {
        return equippedPetal(registry, *loadout, slot);
    });
    for (int i = 0; i < activeSlots; ++i) {
        orbitForSlot[i] = orbitIndex;
        ordinal[i] = occupied[orbitIndex];
        const EquippedPetal slot = equippedPetal(registry, *loadout, i);
        if (slot.empty()) continue;
        const PetalConfig& config = registry.petal(slot.configIndex);
        if (config.id == "arctic_ears")
            earReach = std::max(earReach, arcticEarsAttackReach(slot.rarity));
        if(config.id=="void_dark_matter") {
            occupied[orbitIndex] += voidDarkMatterEmptySlots(slot.rarity);
            continue;
        }
        // A noPhysics petal -- the cutters, third eye, antennae, observer -- is
        // worn on the flower, not carried on the ring, so it leaves no gap in
        // it. Any other count of zero still occupies one place, as the
        // reference's `stats.count || 1` does. A loose petal is not on the
        // ring at all, so it leaves no gap in it either.
        if (config.id == "arctic_splitter" || config.id == "magic_arctic_splitter") {
            const double sign = config.id == "arctic_splitter" ? 1.0 : -1.0;
            orbitOffset[orbitIndex + 1] = orbitOffset[orbitIndex] +
                sign * arcticOrbitSeparation(slot.rarity);
            ++orbitIndex;
            continue;
        }
        if (config.noPhysics || petalIsLooseBody(config) || combinations[i].copies == 0) continue;
        const auto stats = equippedPetalStats(registry, slot);
        const bool splitOrbit = fissionSplits(registry, *loadout, i, slot, stats);
        const int copies = orbitPetalCopies(stats.count, skills, splitOrbit ? 0 : i, petalTier(slot.rarity),
                                       config.stackable) * (splitOrbit ? 3 : 1);
        const int count = ringState && ringState->slots[i].splitStage ? ringState->slots[i].count :
            std::clamp(combinations[i].copies * copies, 1, 64);
        occupied[orbitIndex] += config.clumped ? 1 : count;
    }
    const int lentOrdinal = occupied[orbitIndex];
    if (ringState != nullptr && ringState->lent.active) occupied[orbitIndex] += ringState->lent.count;

    // Grounding depends on live sapphire instances, including borrowed or
    // copied ones. Keep handles so a sapphire marked dead during placement
    // stops grounding petals later in this same ring.
    std::vector<std::pair<Entity, Rarity>> sapphires;
    for (const Entity source : loadout->spawned) {
        const auto* instance = world.tryGet<PetalInstance>(source);
        if (instance && !world.has<Dead>(source) && registry.petal(instance->configIndex).id == "arctic_sapphire")
            sapphires.emplace_back(source, instance->rarity);
    }

    for (const Entity petal : loadout->spawned) {
        PetalInstance* instance = world.tryGet<PetalInstance>(petal);
        Transform* transform = world.tryGet<Transform>(petal);
        if (!instance || !transform) continue;
        const bool lent = instance->slot == kLentPetalSlot;
        // Bounded by the ACTIVE row, not the loadout: `ordinal` is only that
        // wide, and nothing outside it was ever spawned -- but a lent petal.
        if (!lent && instance->slot >= kLoadoutActiveSlots) continue;
        const PetalConfig& config = registry.petal(instance->configIndex);
        if (config.id == "spikeball" || config.id == "arctic_pinecone")
            world.ensure<ThornFlightStep>(petal) = {transform->position, transform->realm};
        if (instance->plantedUntilMillis > 0) continue;
        // Loose: its place is wherever it was last shoved to, which is the
        // movement pass's to decide. No orbit, no ring step, no attraction.
        if (petalIsLooseBody(config)) continue;
        if (!instance->sapphireGrounded && !config.noPhysics) {
            for (const auto& [source, rarity] : sapphires) {
                if (samePetalTier(instance->rarity, rarity) && !world.has<Dead>(source)) {
                    instance->sapphireGrounded=true;
                    instance->ringVelocity={};
                    break;
                }
            }
        }
        if (attacking && !config.noPhysics && config.id != "magic_arctic_sapphire" &&
            petalTier(instance->rarity) <= aggregate.magicSapphireTier &&
            transform->realm == ownerTransform->realm) {
            instance->ringVelocity = {};
            continue;
        }
        if(world.has<AttachedSilk>(petal)) continue;
        if(config.id=="arctic_pinecone" && nowMillis>=instance->spawnedAtMillis+500) {
            instance->sapphireGrounded=true;instance->ringVelocity={};
        }
        if (!petalIsLooseBody(config)) {
            const auto* mods = world.tryGet<PlayerModifiers>(player);
            if (auto* body = world.tryGet<Body>(petal); body && (instance->citronScale != (mods ? mods->petalSizeFactor : 1.0))) {
                const double scale = mods ? mods->petalSizeFactor : 1.0;
                body->radius *= scale / instance->citronScale;
                instance->citronScale = scale;
            }
        }
        if (instance->sapphireGrounded) {
            if (transform->realm != ownerTransform->realm) world.add<Dead>(petal);
            continue;
        }
        const bool copiedSawblade = !lent && config.id == "sawblade" &&
            loadout->slots[instance->slot].configIndex != instance->configIndex;
        const auto* technique = lent || copiedSawblade ? nullptr :
            hyperTechniqueInfo(config.id, instance->rarity, instance->mimicked);
        const int subCount = std::max<int>(1, instance->subCount);
        // Worn on the flower rather than carried on the ring, and so never
        // laid out around a moon.
        const bool worn = config.noPhysics || config.hasFixedDirection;
        if (anchorSwitched && !worn) {
            instance->glideUntilMillis =
                std::max(instance->glideUntilMillis, nowMillis + kRingAnchorSwitchGlideMillis);
        }

        // A clumped slot's grains all sit on its one ring place and fan out
        // around it below; every other instance owns the next place along.
        const int ringSlot =
            lent ? lentOrdinal + instance->subIndex : ordinal[instance->slot] + (config.clumped ? 0 : instance->subIndex);
        const int ringIndex = lent ? orbitIndex : orbitForSlot[instance->slot];
        const double offset = occupied[ringIndex] > 0 ? kTau * ringSlot / occupied[ringIndex] : 0.0;

        // A fixed-direction petal is pinned to the flower's facing and does not
        // travel with the ring.
        const double angle = config.hasFixedDirection ? wrapAngle(facing + config.fixedDirection)
                                                      : wrapAngle(spin + offset);
        // noPhysics petals are pure modifiers and emitters: they ride on the
        // flower instead of taking a place on the ring.
        // Mana orbs hug the flower in every stance, even when a moon anchors the attack ring.
        const bool manaOrb = config.burstMana > 0.0;
        const double base = config.defendOnly ? defendOnlyRadius : ringRadius;
        double reach = config.noPhysics ? 0.0 : base * rangeMultiplier(config) + orbitOffset[ringIndex];
        if (!worn && !manaOrb) reach+=earReach;
        if (manaOrb) reach = flowerRadius + kPetalOrbitDefendGap;
        // The lunge rides ON TOP of the extended ring and only while the
        // button is down, which is where gardn puts it: a wing held at rest
        // sits in the ring with everything else, and only a swing makes it
        // come and go. Added rather than multiplied so it stays the same
        // distance for a giant flower as for a new one.
        // Wiki Laser: unextendable -- holding attack does not push it out.
        // Keep the rest-orbit radius so the beam origin stays predictable.
        if (petalIsLaser(config)) {
            reach = (playerRadius + kPetalOrbitRestGap) * rangeMultiplier(config);
            if (!worn && !manaOrb) reach += earReach;
        }
        if (attacking && reach > 0.0 && !manaOrb && !petalIsLaser(config)) {
            reach += lungeReach(config, *instance, nowMillis - instance->spawnedAtMillis);
        }

        if(quantum && !worn && !manaOrb)reach*=quantumOrbitRadiusScale(quantumRarity,angle);
        const Vec2 orbitCentre = worn || manaOrb ? wornCentre : centre;
        Vec2 orbit = orbitCentre + Vec2::fromAngle(angle, reach);
        Vec2 clumpCarry{};
        double facingAngle = angle;
        if (config.clumped && subCount > 1) {
            // Cluster spacing is a multiple of the petal's own radius, 1 unless
            // petals.json says otherwise. The reference states it as
            // `size * 20 * 0.5`, which is exactly the 10 x size a petal's body
            // already is, so by default the grains sit one radius out from the
            // slot centre -- and gardn authors the same figure as a flat
            // `clump_radius` of 10.
            const Body* body = world.tryGet<Body>(petal);
            double spread = defending ? hyperAmount(technique, HyperTechnique::GuardSpread)
                : attacking ? hyperAmount(technique, HyperTechnique::AttackSpread) : 1.0;
            if (aimedAttack && std::abs(angleDelta(angle, aimAngle)) <= kPi / 4.0) {
                spread *= hyperAmount(technique, HyperTechnique::StingerFocus);
            }
            const double spacing = (body ? body->radius : 0.0) * config.clumpSpacing * spread;
            // gardn's grains: their first one points along the ring's clump
            // heading, the same bearing for every clump on the ring, which
            // turns at a fifth of the ring's own rate (kPetalClumpSpinShare).
            //
            // A clump that hangs off the ring is ours, not gardn's: it moves
            // its centre one spacing out and turns its first grain back toward
            // the flower, which lands that grain on the orbit and fans the
            // rest out past it.
            double first = ring->clumpSpin;
            if (config.clumpOutsideRing) {
                orbit += Vec2::fromAngle(angle, spacing);
                first = angle + kPi;
            }
            // The grain sits out along this bearing from the clump centre, so
            // this is the way it faces -- and the way its volley goes.
            const double sub = first + kTau * instance->subIndex / subCount;
            orbit += Vec2::fromAngle(sub, spacing);
            if (carryTurn != 0.0 && !config.clumpOutsideRing) {
                // The grains turn more slowly than their shared slot. Carry
                // their excess turn separately from the turn of the slot.
                const double carriedSub = sub - (spinRate * dt - carryTurn) * kPetalClumpSpinShare;
                clumpCarry = Vec2::fromAngle(carriedSub, spacing) -
                    Vec2::fromAngle(carriedSub + carryTurn * (1.0 - kPetalClumpSpinShare), spacing);
            }
            facingAngle = wrapAngle(sub);
        }
        transform->angle = angle;
        instance->facingAngle = facingAngle;

        // Three position modes, as the reference has them. A petal with no
        // physics -- and every fixed-direction petal is one -- is snapped onto
        // its point and keeps no state: giving it the step would let it lag
        // behind the flower it is supposed to be painted on.
        //
        // A pearl is a fourth while its place on the ring is extended: off the
        // ring entirely, on the ground where it was shot to, and handed back to
        // the ring the tick it is recalled. "Extended" is the ring's actual
        // state as THIS petal rides it -- its gap, clamped for a defendOnly
        // petal as its radius is above -- rather than which buttons are down,
        // so the pearl goes out and comes in with the ring: attack and defend
        // held together is an extended ring, and so an extended pearl.
        const bool extended = (config.defendOnly ? defendOnlyGap : ring->gap) > kPetalOrbitRestGap;
        // Utility petals stay close; Sawblade is an offensive exception even
        // though its attack orbit also uses defendOnly. Mimics inherit the
        // effective copied config, so a copied Sawblade follows the same rule.
        const double petalAttraction =
            !manaOrb && !petalIsEgg(config) && petalCanBeAttracted(config) ? attractionRadius : 0.0;
        if (instance->ricochet.active &&
            flyRicochetPetal(world, petal, *instance, *transform, orbit, committedFlower,
                             instanceStats(world, registry, *instance).reloadMillis, nowMillis, dt)) {
            // Flight placement is complete; the usual wall resolution below still applies.
        } else if (config.noPhysics || config.hasFixedDirection) {
            transform->position = orbit;
        } else if (!(throwsFromOrbit(config) &&
                     flyThrownPetal(*instance, *transform, committed, angle, pearlLeash,
                                    extended, nowMillis, dt))) {
            const Vec2 orbitCarry = carryTurn == 0.0 ? Vec2{} :
                rotateWithOrbit(transform->position - orbitCentre) -
                    (transform->position - orbitCentre) + clumpCarry;
            stepPetalPhysics(world, registry, *instance, *transform, wornCentre, orbit,
                             orbitCarry, carryRotation, petalAttraction,
                             spinRate * ring->radius, nowMillis, dt);
        }

        // A petal that collides with the world is pushed back out of it, in
        // every one of the three modes: the reference resolves the finished
        // position rather than the orbit point, so a bulb dragged into a rock
        // slides along its face instead of orbiting through it. The velocity
        // into the wall goes with it, or the step drives the petal straight
        // back inside on the next tick.
        if (config.wallCollide && terrain != nullptr) {
            const double radius =
                registry.petalStats(instance->configIndex, instance->rarity).radius;
            const Vec2 resolved =
                terrain->resolveCircle(transform->position, radius, transform->realm);
            if (!(resolved == transform->position)) {
                transform->position = resolved;
                instance->ringVelocity = Vec2{};
            }
        }
        if (petalIsCompass(config)) {
            instance->facingAngle = compassBearing(world, registry, *instance, transform->position,
                                                   player, transform->realm, facingAngle, nowMillis);
        }
    }
}

void PetalSystem::stepPetalPhysics(World& world, const ContentRegistry& registry,
                                   PetalInstance& instance, Transform& transform, Vec2 home,
                                   Vec2 orbit, Vec2 orbitCarry, Vec2 carryRotation,
                                   double attractionRadius, double spinSpeed, double nowMillis, double dt) {
    if (instance.markTarget != NULL_ENTITY) {
        instance.ringVelocity = Vec2{};
        return;
    }
    Vec2 target = orbit;

    if (instance.homing) {
        // Rose, shell and orb fly home to deliver their burst, as gardn's burst
        // heal and shield do: aimed at the flower instead of the ring, and
        // pushed there flat-out rather than pulled (kPetalHomingPush), fast
        // enough to catch a running flower. The landing window in runActions
        // still pays out a dive that a wall holds off.
        target = home;
    }

    // The scripted flights: a recalled pearl, the ring changing hands. Nothing
    // pulls a petal on one.
    if (instance.glideUntilMillis != 0.0 && nowMillis < instance.glideUntilMillis) {
        instance.attractedTo = NULL_ENTITY;
        const double approach = 1.0 - std::exp(-kPetalGlideRate * std::max(0.0, dt));
        const Vec2 glided = transform.position + (target - transform.position) * approach;
        // The glide still writes a velocity, so the step picks up the motion
        // already under way when the window closes instead of starting cold.
        instance.ringVelocity = dt > 0.0 ? (glided - transform.position) / dt : Vec2{};
        transform.position = glided;
        return;
    }
    instance.glideUntilMillis = 0.0;

    // Attraction -- ours; gardn has none. A mob in reach of the petal's place
    // on the ring takes it: the target becomes a point on the mob's edge,
    // circling it against the ring's turn and as fast as the ring carries the
    // petal, so the step brings the petal in on a spiral and round the mob
    // until its place is out of reach or the mob dies. A new mob's point
    // starts at the petal's own bearing from it, so the petal is drawn
    // straight in, not across.
    const Entity mob = instance.homing
                           ? NULL_ENTITY
                           : attractor(world, orbit, transform.realm, attractionRadius,
                                       instance.attractedTo, instance.owner);
    if (mob != NULL_ENTITY) {
        const Vec2 centre = world.get<Transform>(mob).position;
        const double radius = world.get<Body>(mob).radius;
        const double edge = radius > 0.0 ? radius : kMobBaseRadius;
        if (mob != instance.attractedTo) {
            const Vec2 from = transform.position - centre;
            instance.attractedBearing = std::atan2(from.y, from.x);
        } else {
            instance.attractedBearing = wrapAngle(
                instance.attractedBearing - spinSpeed / edge * std::max(0.0, dt));
        }
        target = centre + Vec2::fromAngle(instance.attractedBearing, edge);
    }
    if ((carryRotation.x != 1.0 || carryRotation.y != 0.0) &&
        mob == NULL_ENTITY && instance.attractedTo == NULL_ENTITY && !instance.homing) {
        transform.position += orbitCarry;
        const Vec2 v = instance.ringVelocity;
        instance.ringVelocity = {v.x * carryRotation.x - v.y * carryRotation.y,
                                 v.x * carryRotation.y + v.y * carryRotation.x};
    }
    instance.attractedTo = mob;

    // gardn's step, once per tick that has passed: keep a share of the
    // velocity, add a share of the gap -- or, homing, the flat push -- and move
    // by the velocity. In gardn's units, distance per tick, and run as whole
    // ticks rather than stretched to a long one, because stretching it is not
    // stable: a 0.1 s catch-up tick scaled up in one go flings the petal off.
    // The ordinary tick is one step.
    const double elapsedTicks = std::max(0.0, dt) / net::kTickSeconds;
    const int steps =
        dt > 0.0 ? std::clamp(static_cast<int>(std::lround(elapsedTicks)), 1, 4) : 0;
    // Preserve the 30 Hz reference spring, including its phase, by taking
    // a fractional power of its position/velocity transition matrix.
    constexpr double referenceStep = 1.0 / 30.0;
    constexpr double fraction = net::kTickSeconds / referenceStep;
    static const double rho = std::sqrt(kPetalFriction);
    static const double cosine = (1.0 - kPetalPull + kPetalFriction) / (2.0 * rho);
    static const double theta = std::acos(cosine);
    static const double scale = std::pow(rho, fraction);
    static const double sineRatio = std::sin(theta * fraction) / std::sin(theta);
    static const double diagonal = std::cos(theta * fraction) - sineRatio * cosine;
    static const double m00 = scale * (diagonal + sineRatio * (1.0 - kPetalPull) / rho);
    static const double m01 = scale * sineRatio * kPetalFriction / rho;
    static const double m10 = -scale * sineRatio * kPetalPull / rho;
    static const double m11 = scale * (diagonal + sineRatio * kPetalFriction / rho);
    static const double decay = std::pow(kPetalFriction, fraction);
    static const double velocitySum = kPetalFriction * (1.0 - decay) / (1.0 - kPetalFriction);
    Vec2 perTick = instance.ringVelocity * referenceStep;
    for (int step = 0; step < steps; ++step) {
        const Vec2 gap = target - transform.position;
        if (instance.homing) {
            const double distance = gap.length();
            const auto* technique = hyperTechniqueInfo(registry.petal(instance.configIndex).id,
                                                  instance.rarity, instance.mimicked);
            const double push = kPetalHomingPush * hyperAmount(technique, HyperTechnique::SwiftHeal);
            const Vec2 acceleration = distance > 0.0 ? gap * (push / distance) : Vec2{};
            transform.position += perTick * velocitySum +
                acceleration * ((fraction - velocitySum) / (1.0 - kPetalFriction));
            perTick = perTick * decay + acceleration * ((1.0 - decay) / (1.0 - kPetalFriction));
        } else {
            const Vec2 offset = -gap;
            transform.position = target + offset * m00 + perTick * m01;
            perTick = offset * m10 + perTick * m11;
        }
    }
    instance.ringVelocity = perTick / referenceStep;

    // Defence in depth. If the integrator ever does go non-finite, a petal
    // stranded at NaN is invisible and unkillable forever; snapping it back on
    // its target costs one frame of motion.
    if (!std::isfinite(transform.position.x) || !std::isfinite(transform.position.y)) {
        transform.position = target;
        instance.ringVelocity = Vec2{};
    }
}

// ---------------------------------------------------------------------------
// Per-petal actions
// ---------------------------------------------------------------------------

void PetalSystem::runActions(World& world, const ContentRegistry& registry, Entity player,
                             double nowMillis, double dt) {
    if (const auto* swallowed = world.tryGet<WormSwallow>(player);
        swallowed && swallowed->worm != NULL_ENTITY && nowMillis < swallowed->releaseAtMillis)
        return;
    world.ensure<ShieldState>(player);
    // Ahead of every pointer into the flower's columns, because a scripted
    // effect is allowed to write to the flower and the queues were filled while
    // the slot pass held those columns open.
    drainBehaviourQueues(world, registry, player, nowMillis);

    const Loadout* loadout = world.tryGet<Loadout>(player);
    if (!loadout || !world.has<PetalSlotState>(player)) return;
    const PlayerInput* input = world.tryGet<PlayerInput>(player);
    const bool defending = input && input->current.defending();
    const bool attackHeld = input && input->current.attacking();
    const bool attacking = attackHeld && !defending;

    // Snapshotted because an action creates entities, and a petal's slot state
    // is reached through the player's columns while that happens.
    actionList_ = loadout->spawned;
    auto& state = world.get<PetalSlotState>(player);
    const auto recruits = std::move(state.scarRecruits);
    state.scarRecruits.clear();
    for (const auto& recruit : recruits) {
        const auto* origin = world.tryGet<Transform>(player);
        if (!origin || recruit.slot >= kLoadoutActiveSlots || recruit.origin.realm != origin->realm) continue;
        const auto item = equippedPetal(registry, *loadout, recruit.slot);
        if (!item.empty() && registry.petal(item.configIndex).id == "magic_void_scar")
            summonPets(world,registry,player,recruit.slot,recruit.species,recruit.rarity,1,
                       recruit.origin.position,state,1.0,nowMillis+15000);
    }
    if (attackHeld) castMagicEye(world, registry, player, *loadout, nowMillis);

    // Where this tick's bubble pops have already thrown the flower.
    //
    // A ring of bubbles all pop on the same tick, and each one shoves the
    // flower clear of ITSELF -- so read every bearing off the same standing
    // centre and a symmetric ring cancels to nothing. It did not cancel while
    // the pop was a teleport: each dash moved the flower before the next petal
    // was looked at, so the second bubble found itself behind a flower already
    // on its way out and pushed it further along. That chain is the stacking
    // players have, and it survives the move to momentum by carrying the
    // displacement the pops have BOUGHT rather than the ground they have
    // covered -- the flower itself does not move until movement spends the
    // impulse next tick.
    Vec2 popDisplacement{0, 0};
    // What a pop throws: the moon, while the ring is laid out around one.
    // Looked up once -- nothing in this loop puts a moon out or takes one in --
    // and every pop reads its bearing off it, as it would off the flower.
    const Entity thrownBody = [&] {
        const Entity anchor = ringAnchorOf(world, player);
        return anchor != NULL_ENTITY ? anchor : player;
    }();

    if (defending && !input->current.attacking() && thrownBody != player) {
        const auto* moon = world.tryGet<PetalInstance>(thrownBody);
        const auto* owner = world.tryGet<Transform>(player);
        const auto* at = world.tryGet<Transform>(thrownBody);
        const auto* moonBody = world.tryGet<Body>(thrownBody);
        const auto* body = world.tryGet<Body>(player);
        auto* motion = world.tryGet<Motion>(thrownBody);
        const auto* technique = moon ? hyperTechniqueInfo("moon_rock", moon->rarity, moon->mimicked) : nullptr;
        if (technique && owner && at && moonBody && body && motion) {
            const Vec2 pull = owner->position - at->position;
            const double spare = pull.length() - moonBody->radius - body->radius - 30.0;
            if (spare > 0.0) {
                const Vec2 toward = pull.normalized();
                const double already = motion->velocity.x * toward.x + motion->velocity.y * toward.y;
                const double wanted = std::min(technique->amount, spare * 2.0);
                if (already < wanted) motion->velocity += toward * std::min(wanted - already, 450.0 * dt);
            }
        }
    }

    // Only the strongest live magic crystal leaf funds the pet shield.
    // Copies from talents don't buy extra shields.
    Entity shieldLeaf = NULL_ENTITY;
    int shieldLeafTier = -1;
    for (const Entity petal : actionList_) {
        const auto* active = world.tryGet<PetalInstance>(petal);
        if (!active || registry.petal(active->configIndex).id != "magic_crystal_leaf" ||
            !isStanding(world, petal)) continue;
        const int tier = ladderIndex(active->rarity);
        if (tier > shieldLeafTier) {
            shieldLeaf = petal;
            shieldLeafTier = tier;
        }
    }
    // Share one escort and its recovery across copies and slot swaps.
    if (state.corruptionGambler != NULL_ENTITY && !isStanding(world, state.corruptionGambler)) {
        state.corruptionGambler = NULL_ENTITY;
        state.nextGamblerMillis = nowMillis + kCorruptionGamblerRecoveryMillis;
    }
    bool pharaohSummoned = false;
    for (const Entity petal : actionList_) {
        PetalInstance* instance = world.tryGet<PetalInstance>(petal);
        const Transform* transform = world.tryGet<Transform>(petal);
        if (!instance || !transform || instance->slot >= kLoadoutSlots) continue;

        const PetalConfig& config = registry.petal(instance->configIndex);
        const PetalStats stats = instanceStats(world, registry, *instance);
        const auto* profile = hyperTechniqueInfo(config.id, instance->rarity, instance->mimicked);
        const auto technique = profile ? profile->technique : HyperTechnique::None;
        if (config.id == "corruption" && instance->rarity == Rarity::Zenith &&
            !instance->mimicked && instance->slot < kLoadoutActiveSlots && isStanding(world, petal)) {
            auto& escorts = world.get<PetalSlotState>(player);
            if (escorts.corruptionGambler != NULL_ENTITY || nowMillis < escorts.nextGamblerMillis ||
                nowMillis < instance->spawnedAtMillis + kCorruptionGamblerDelayMillis) continue;
            const auto gambler = registry.mobIndex("gambler");
            const auto slot = instance->slot;
            const auto origin = world.get<Transform>(player).position;
            if (gambler != kInvalidIndex && summonPets(world, registry, player, slot, gambler,
                    Rarity::Ascendant, 1, origin, escorts, 1.0) == 1) {
                escorts.corruptionGambler = escorts.slots[slot].pets.back();
            } else {
                escorts.nextGamblerMillis = nowMillis + 1000.0;
            }
            continue;
        }
        if (config.id == "magic_sunflower" && isStanding(world, petal)) {
            if (attackHeld && instance->plantedUntilMillis == 0)
                instance->plantedUntilMillis = nowMillis + 15000;
            if (instance->plantedUntilMillis > 0) {
                const auto* owner = world.tryGet<Transform>(player);
                if (nowMillis >= instance->plantedUntilMillis || !owner || owner->realm != transform->realm)
                    spendPetal(world, registry, player, petal, instance->slot, instance->subIndex, stats, nowMillis);
                else if (distanceSq(owner->position, transform->position) <= 240.0 * 240.0)
                    restoreMana(world, player, magicSunflowerPlantedMana(instance->rarity) * dt);
            }
            continue;
        }
        if (config.id == "magic_blood_sacrifice") {
            if (!attackHeld || !spawning || !isStanding(world, petal) ||
                nowMillis < instance->spawnedAtMillis + 3500.0) continue;
            const auto owner = world.get<Transform>(player);
            const auto slot = instance->slot, sub = instance->subIndex;
            const auto rarity = configuredSummonStatsRarity(config, instance->rarity);
            const double strength = instance->combinationStrength *
                configuredSummonStrength(config, instance->rarity, nullptr, slot);
            auto& state = world.get<PetalSlotState>(player);
            int summoned = 0;
            for (int count = 0; count < 2 && countOwnedPets(world, state) < kMaxPetEntitiesPerPlayer; ++count) {
                const auto animal = spawning->rollSacrificePet(registry, rarity, owner.position, owner.realm, rng_);
                if (animal == kInvalidIndex) break;
                summoned += summonPets(world, registry, player, slot, animal, rarity, 1,
                                       owner.position, state, strength, nowMillis + 15000.0);
            }
            if (summoned > 0)
                spendPetal(world, registry, player, petal, slot, sub, stats, nowMillis);
            continue;
        }
        if (config.id == "magic_tomato" && !instance->magicTomatoRipe && isStanding(world, petal)) {
            instance->magicTomatoRipe = spendPetalMana(world, player, squads, magicTomatoRipeningMana(instance->rarity));
        }
        if(config.id=="arctic_nitro" && nowMillis>=instance->spawnedAtMillis+nitroUseMillis(instance->rarity)) {
            const auto slot=instance->slot,sub=instance->subIndex;
            spendPetal(world,registry,player,petal,slot,sub,stats,nowMillis);
            continue;
        }
        if (config.id == "fire" && (attacking || defending) &&
            nowMillis >= instance->spawnedAtMillis +
                secondaryActionWait(2000.0, secondaryActionRate(world, player, config))) {
            const auto slot = instance->slot;
            const auto sub = instance->subIndex;
            const auto tier = instance->rarity;
            const Vec2 at = transform->position;
            const auto* owner = world.tryGet<Transform>(player);
            if (!terrain_ || (owner && !terrain_->segmentBlocked(owner->position, at, owner->realm))) {
                const Entity field = emitGroundEffect(world, player, at, GroundEffectKind::Fire,
                    50.0 + 25.0 * ladderIndex(tier), 0.0, 1.0, tier, 0.20);
                if (field != NULL_ENTITY)
                    world.get<GroundEffect>(field).burnPerSecond = 4.0 * petalDamageScale(tier);
            }
            spendPetal(world, registry, player, petal, slot, sub, stats, nowMillis);
            continue;
        }
        if (config.id == "cancer" && isStanding(world, petal) &&
            nowMillis >= instance->spawnedAtMillis +
                secondaryActionWait(10000.0, secondaryActionRate(world, player, config))) {
            const auto* owner = world.tryGet<Transform>(player);
            if (owner && owner->realm != Realm::Arena) {
                const int tier = petalTier(instance->rarity);
                const auto slot = instance->slot;
                const auto sub = instance->subIndex;
                auto& cancer = world.ensure<Afflictions>(player).cancer;
                cancer = std::min(30.0, cancer + 3.0 + 4.0 * tier);
                spendPetal(world, registry, player, petal, slot, sub, stats, nowMillis);
                continue;
            }
        }
        if (technique == HyperTechnique::CleanseBerry && defending) {
            auto* poison = world.tryGet<Afflictions>(player);
            if (poison && poison->poisoned(nowMillis) && poison->poisonUntilMillis - nowMillis >= 1000.0 &&
                isStanding(world, petal)) {
                poison->poisonUntilMillis = std::max(nowMillis, poison->poisonUntilMillis - profile->amount);
                for (auto& stack : poison->poisonStacks)
                    stack.untilMillis = std::max(nowMillis, stack.untilMillis - profile->amount);
                spendPetal(world, registry, player, petal, instance->slot, instance->subIndex, stats, nowMillis);
                continue;
            }
        }
        if (technique == HyperTechnique::WideMonstera &&
            hyperDefending(world, player) && isStanding(world, petal)) {
            const auto* timers = world.tryGet<HyperPetalTimers>(player);
            if (timers && nowMillis < timers->monsteraReadyAtMillis) continue;

            const auto* owner = world.tryGet<Transform>(player);
            if (!owner) continue;
            Entity ally = NULL_ENTITY;
            double lowest = 1.0;
            for (const Entity other : playerList_) {
                if (other == player || !world.has<PlayerTag>(other) || playerIsDown(world, other) ||
                    oneConnection(world, player, other) || CombatSystem::canDamage(world, player, other))
                    continue;
                const auto* where = world.tryGet<Transform>(other);
                if (!where || where->realm != owner->realm ||
                    distanceSq(owner->position, where->position) > 220.0 * 220.0)
                    continue;
                const auto* hp = world.tryGet<Health>(other);
                if (!hp || CombatSystem::healingBlocked(world, other, nowMillis)) continue;
                const double fraction = hp->fraction();
                if (fraction >= lowest) continue;
                lowest = fraction;
                ally = other;
            }
            if (ally == NULL_ENTITY) continue;
            world.ensure<HyperPetalTimers>(player).monsteraReadyAtMillis = nowMillis + 1000.0;
            healPlayer(world, ally, world.get<Health>(ally).max * profile->amount, nowMillis);
            continue;
        }
        const bool frozenMark = config.id == "arctic_frozen_mark";
        if (config.id == "dark_mark" || config.id == "void_mark" || config.id == "void_void_mark" || frozenMark) {
            if (!canMarkPlayer || !onPlayerMarked || !isStanding(world, petal)) continue;
            if (instance->markTarget != NULL_ENTITY) {
                const Entity target = instance->markTarget;
                const Rarity rarity = instance->rarity;
                const auto* corpse = world.tryGet<Transform>(target);
                const bool valid = corpse && corpse->realm == transform->realm &&
                    distanceSq(corpse->position, transform->position) <= kDarkMarkRange * kDarkMarkRange &&
                    canMarkPlayer(target, player, rarity);
                if (!valid || nowMillis >= instance->markReadyAtMillis) {
                    // Spend the placed petal even if a revive/disconnect cancels it.
                    // Do not carry ECS references across the session callback.
                    world.get<Health>(petal).current = 0;
                    if (valid) onPlayerMarked(target, player, rarity, config.id == "void_void_mark", frozenMark);
                }
            } else if (attackHeld) {
                const auto* owner = world.tryGet<Transform>(player);
                // Capture from either anchor, keeping the tighter charge leash.
                constexpr double capture = 90.0;
                double best = capture * capture;
                Entity nearest = NULL_ENTITY;
                for (const Entity target : playerList_) {
                    if (!world.has<Dead>(target)) continue;
                    const auto* corpse = world.tryGet<Transform>(target);
                    if (!corpse || corpse->realm != transform->realm) continue;
                    const auto gap = [&](const Transform& anchor) {
                        const double d = distanceSq(corpse->position, anchor.position);
                        if (d > best || anchor.realm != corpse->realm) return best + 1.0;
                        // Do not extend the original reach through walls.
                        if (d > kDarkMarkRange * kDarkMarkRange && terrain_ &&
                            terrain_->segmentBlocked(anchor.position, corpse->position, anchor.realm))
                            return best + 1.0;
                        return d;
                    };
                    double d = gap(*transform);
                    if (owner) d = std::min(d, gap(*owner));
                    if (d > best || (nearest != NULL_ENTITY && d == best) ||
                        !canMarkPlayer(target, player, instance->rarity)) continue;
                    nearest = target;
                    best = d;
                    if (best == 0) break;
                }
                if (nearest != NULL_ENTITY) {
                    instance->markTarget = nearest;
                    instance->markReadyAtMillis = nowMillis + (frozenMark
                        ? frozenMarkDelayMillis(instance->rarity)
                        : darkMarkDelayMillis(instance->rarity));
                    instance->ringVelocity = Vec2{};
                    world.get<Transform>(petal).position = world.get<Transform>(nearest).position;
                }
            }
            continue;
        }
        if (config.id == "meteor" && (attackHeld || defending)) {
            int owned = 0; Query<PlantedMeteor> existing{world};
            existing.each([&](Entity, PlantedMeteor& meteor){ if(meteor.owner == player) ++owned; });
            if (owned >= 3) continue;
            const auto* ownerAt = world.tryGet<Transform>(player);
            if (!ownerAt) continue;
            constexpr double radius = 198.0;
            const Realm realm = ownerAt->realm;
            const Vec2 origin = ownerAt->position;
            const Vec2 orbit = transform->position - origin;
            const double orbitReach = orbit.length();
            const Vec2 outward = orbitReach > 1.0 ? orbit / orbitReach
                                                  : Vec2::fromAngle(instance->facingAngle);
            // Put the rock on the perimeter, close enough for neighbouring
            // stones to overlap when the player places a ring of three.
            const Vec2 aim = origin + outward * std::max(orbitReach + 32.0, radius * 0.9);
            Vec2 from = aim;
            if (terrain_) {
                if (terrain_->blocked(origin, realm)) continue;
                // The blocker can meet a static wall. Only its centre needs
                // to stay on the flower's side, even in narrow corridors.
                if (terrain_->segmentBlocked(origin, aim, realm)) {
                    const Vec2 span = aim - origin;
                    double clear = 0.0, solid = 1.0;
                    for (int step = 0; step < 10; ++step) {
                        const double mid = (clear + solid) * 0.5;
                        if (terrain_->segmentBlocked(origin, origin + span * mid, realm)) {
                            solid = mid;
                        } else {
                            clear = mid;
                        }
                    }
                    from = origin + outward * std::max(0.0, span.length() * clear - 4.0);
                }
            }
            const auto rarity = instance->rarity; const auto index = instance->configIndex;
            const auto tier = ladderRarity(rarity);
            const bool waveMeteor = world.has<WavePlayer>(player) &&
                                    (tier == Rarity::Ultra || tier == Rarity::Super);
            const double health = stats.health * (waveMeteor ? 0.80 : 1.0);
            const Entity rock = world.create();
            world.add<Transform>(rock, Transform{from, 0, realm});
            world.add<Body>(rock, Body{radius, 1000000.0});
            world.add<Health>(rock, Health{health, health});
            world.add<Faction>(rock, Faction{Team::Players, false});
            world.add<LoosePetal>(rock);world.add<PlantedMeteor>(rock, PlantedMeteor{player});
            world.add<Lifetime>(rock, Lifetime{hyperAmount(profile, HyperTechnique::LongMeteor, 20.0)});
            Replicated art;art.kind=net::EntityKind::Projectile;art.typeIndex=index;art.rarity=rarity;
            world.add<Replicated>(rock,art);assignNetId(world,rock);
            world.add<Dead>(petal,Dead{player});continue;
        }
        if (config.id == "honey" && attackHeld) {
            int owned = 0; Query<HoneyBait> existing{world};
            existing.each([&](Entity, HoneyBait& bait){ if(bait.owner == player) ++owned; });
            if (owned >= 8) continue;
            const auto* anchor = world.tryGet<Transform>(thrownBody);
            const Realm realm = transform->realm;
            if (!anchor || anchor->realm != realm) continue;
            Vec2 from = transform->position;
            const Vec2 outward = from - anchor->position;
            const double angle = outward.lengthSq() > 1.0 ? outward.angle() : transform->angle;
            if (terrain_) {
                const auto launch = terrain_->resolveWall(from, stats.radius, realm);
                if (launch.collided || launch.unresolved || terrain_->segmentBlocked(anchor->position, from, realm)) {
                    // The ring can overlap walls. Throw from its anchor when
                    // the honey's orbit position is not a valid launch point.
                    from = anchor->position;
                    const auto fallback = terrain_->resolveWall(from, stats.radius, realm);
                    if (fallback.collided || fallback.unresolved) continue;
                }
            }
            const auto rarity = instance->rarity;
            const auto index = instance->configIndex;
            constexpr double lifetimeSeconds = 12.0;
            const double durability = stats.health;
            const Vec2 direction = Vec2::fromAngle(angle);
            const Motion* thrower = world.tryGet<Motion>(thrownBody);
            // Keep the bait ahead of a flower running in the throw direction,
            // without changing its heading or letting momentum add range.
            const double carried = thrower ? std::max(0.0, direction.x * thrower->velocity.x +
                                                          direction.y * thrower->velocity.y) : 0.0;
            const double reach = hyperAmount(profile, HyperTechnique::DistantBait);
            HoneyBait flight{player, direction * (195.0 * reach + carried), 390.0 * reach};
            Transform launch{from, angle, realm};
            const auto* honeyMods = world.tryGet<PlayerModifiers>(player);
            const double baitRadius = stats.radius * (honeyMods ? honeyMods->honeySizeScale : 1.0);
            advanceHoneyBait(flight, launch, baitRadius, terrain_, dt);
            const Entity bait = world.create();
            world.add<Transform>(bait, launch);
            world.add<Body>(bait, Body{baitRadius, 2.0});
            world.add<Health>(bait, Health{durability, durability, 0.0,
                                           nowMillis + lifetimeSeconds * 1000.0});
            world.add<Faction>(bait, Faction{Team::Players, false});
            world.add<HoneyBait>(bait, flight);
            GroundEffect honeyField; honeyField.owner = player; honeyField.rarity = rarity;
            honeyField.kind = GroundEffectKind::Poison;
            world.add<GroundEffect>(bait, honeyField); world.add<GroundEffectTag>(bait);
            world.add<Lifetime>(bait, Lifetime{lifetimeSeconds});
            Replicated art; art.kind = net::EntityKind::Projectile; art.typeIndex = index; art.rarity = rarity;
            world.add<Replicated>(bait, art); assignNetId(world, bait);
            world.add<Dead>(petal, Dead{player});
            continue;
        }
        if (config.id == "pharaoh_s_crown") {
            if (pharaohSummoned) continue;
            pharaohSummoned = true;
            auto* state = world.tryGet<PetalSlotState>(player);
            if (!state || nowMillis < state->nextPharaohSummonMillis) continue;
            state->nextPharaohSummonMillis = nowMillis + 1000.0;
            const auto mob = registry.mobIndex("mummy_beetle");
            const auto* at = world.tryGet<Transform>(player);
            if (mob == kInvalidIndex || !at)
                continue;

            const PetalInstance* crown = instance;
            if (crown->rarity != Rarity::Zenith) {
                for (const Entity candidate : actionList_) {
                    const auto* other = world.tryGet<PetalInstance>(candidate);
                    if (other && other->configIndex == instance->configIndex &&
                        other->slot < kLoadoutSlots && world.has<Transform>(candidate) &&
                        !world.has<Dead>(candidate) &&
                        (pharaohCrownSummonSeconds(other->rarity) > pharaohCrownSummonSeconds(crown->rarity) ||
                         (pharaohCrownSummonSeconds(other->rarity) == pharaohCrownSummonSeconds(crown->rarity) &&
                          (other->rarity == Rarity::Zenith ||
                           pharaohCrownSummonStatsRarity(other->rarity) > pharaohCrownSummonStatsRarity(crown->rarity))))) {
                        crown = other;
                        if (crown->rarity == Rarity::Zenith) break;
                    }
                }
            }
            const auto summonTier = pharaohCrownSummonRarity(crown->rarity);
            summonPets(world, registry, player, crown->slot, mob, summonTier, 1, at->position,
                       *state, 1.0, nowMillis + pharaohCrownSummonSeconds(crown->rarity) * 1000.0, true);
            continue;
        }

        if (config.id == "magic_battery" && nowMillis - instance->spawnedAtMillis >= 3000.0) {
            restoreMana(world, player, 5.0 * instance->formationMana);
            world.add<Dead>(petal, Dead{player});
            continue;
        }
        if (config.id == "lightning" || config.id == "magic_lightning" || config.id == "magic_hel_lightning" || config.id == "magic_usain_bolt") {
            Entity touched = NULL_ENTITY;
            double nearest = std::numeric_limits<double>::infinity();
            const auto consider = [&](Entity e, const Transform& at, const Body& body) {
                if (at.realm != transform->realm) return;
                const double distance = distanceSq(at.position, transform->position);
                const double reach = stats.radius + body.radius;
                if (distance >= nearest || distance > reach * reach ||
                    !CombatSystem::canHit(world, e, petal, nowMillis)) return;
                touched = e;
                nearest = distance;
            };
            mobs_->each([&](Entity e, MobTag&, Transform& at, Body& body) { consider(e, at, body); });
            npcs_->each([&](Entity e, NpcTag&, Transform& at, Body& body, Faction&) { consider(e, at, body); });
            for (const Entity e : playerList_) {
                if (const auto* at = world.tryGet<Transform>(e)) {
                    if (const auto* body = world.tryGet<Body>(e)) consider(e, *at, *body);
                }
            }
            if (touched == NULL_ENTITY || instance->spawnedAtMillis != nowMillis)
                instance->lightningReloadCarryMillis = 0.0;
            if (touched != NULL_ENTITY) {
                const auto slot = instance->slot;
                const auto sub = instance->subIndex;
                strikeLightning(world, player, transform->position, stats.lightningDamagePerHit,
                                instance->rarity, nowMillis, stats.lightningBounces,
                                hyperAmount(profile, HyperTechnique::WideArc), false, touched, false,
                                config.id == "magic_hel_lightning" ? helLightningBaseBurnRate(config, instance->rarity) : 0.0,
                                false, config.id == "magic_usain_bolt" ? 4.0 * referenceOffenseScale(config, instance->rarity) : 0.0);
                spendPetal(world, registry, player, petal, slot, sub, stats, nowMillis);
            }
            continue;
        }

        // Scripted behaviour comes first: a petal that parks until it touches
        // something is armed by contact rather than by a timer.
        const PetalBehaviour behaviour = behaviourOf(config.id);
        if (config.id == "magic_bubble_bomb") {
            // Any approach can trigger the wave, even opposite the orbiting petal.
            if (instance->collisionFired || !isStanding(world, petal)) continue;
            const auto& owner = world.get<Transform>(player);
            const double radius = explosionTalentRadius(world, player, bubbleBombBaseRadius(instance->rarity, true));
            if (!touchesGridMob(world, owner.realm, owner.position, radius, false, true)) continue;
            instance->collisionFired = true;
            stampSpentReload(world, registry, player, instance->slot, instance->subIndex, stats, nowMillis);
            runBehaviour(world, player, petal, config, stats, instance->rarity,
                         owner.position, PetalTrigger::Collision, nowMillis);
            continue;
        }
        if (behaviour.waitsForCollision && !instance->collisionFired &&
            touchesGridMob(world, transform->realm, transform->position, stats.radius, true,
                           behaviour.kind == PetalBehaviourKind::MagicBubbleBomb)) {
            // Armed BEFORE firing: the effect is allowed to destroy this very
            // petal, which moves the instance out from under the pointer.
            instance->collisionFired = true;
            runBehaviour(world, player, petal, config, stats, instance->rarity,
                         transform->position, PetalTrigger::Collision, nowMillis);
            continue;
        }

        if (config.id == "magic_bloom" && attackHeld && squads && nowMillis >= instance->spawnedAtMillis + 4000.0) {
            const auto* origin = world.tryGet<Transform>(player);
            const auto* members = squads->membersOf(player);
            if (!origin || !members) continue;
            Vec2 farthest = origin->position;
            for (const auto& member : *members) {
                const auto* at = world.tryGet<Transform>(member.body);
                if (at && at->realm == origin->realm && isStanding(world, member.body) &&
                    distanceSq(at->position, origin->position) > distanceSq(farthest, origin->position)) farthest = at->position;
            }
            if (farthest == origin->position) continue;
            Vec2 dest = origin->position + (farthest - origin->position) * magicBloomTravelFraction(instance->rarity);
            const auto* body = world.tryGet<Body>(player);
            if (terrain_) dest = terrain_->resolveCircle(dest, body ? body->radius : kPlayerBaseRadius, origin->realm);
            if (terrain_ && (terrain_->blocked(dest, origin->realm) ||
                terrain_->segmentBlocked(origin->position, dest, origin->realm))) continue;
            const auto* map = worldMaps ? worldMaps->forRealm(origin->realm) : nullptr;
            if (map && std::any_of(map->elements().begin(), map->elements().end(), [&](const MapElement& pad) {
                if (pad.kind != MapElementKind::Teleporter || pad.targetMap.empty()) return false;
                const double radius = kTeleporterSuctionRadius * pad.padScale();
                return distanceSq(dest, pad.centre()) <= radius * radius;
            })) continue;
            world.get<Transform>(player).position = dest;
            world.add<Dead>(petal, Dead{player});
            continue;
        }
        if (config.id == "magic_compass") {
            const auto* origin = world.tryGet<Transform>(player);
            double closest = std::numeric_limits<double>::infinity();
            Vec2 bearing{};
            if (origin) mobs_->each([&](Entity e, MobTag&, Transform& at, Body&) {
                const auto* type = world.tryGet<MobType>(e);
                if (!type || type->rarity != Rarity::Unique || at.realm != origin->realm || world.has<Pet>(e) || !isStanding(world,e)) return;
                const auto offset = at.position - origin->position;
                if (offset.lengthSq() < closest) { closest = offset.lengthSq(); bearing = offset; }
            });
            if (bearing.lengthSq() > 0) {
                world.get<Transform>(petal).angle = bearing.angle();
                instance->facingAngle = bearing.angle();
            }
        }
        if (config.id == "magic_candlestick" && defending && nowMillis >= instance->spawnedAtMillis + 1000.0) {
            if (rng_.chance(magicCandlestickSuccessChance(instance->rarity))) {
                if (auto* mana = world.tryGet<ManaPool>(player)) mana->current = mana->max;
            } else if (auto* hp = world.tryGet<Health>(player)) hp->current = std::max(1.0, hp->current - .15 * hp->max);
            world.add<Dead>(petal, Dead{player});
            continue;
        }
        if (config.id == "magic_corruption" && attackHeld &&
            nowMillis >= instance->spawnedAtMillis +
                (instance->rarity == Rarity::Zenith ? kUniqueCorruptionChargeMillis : 2000.0)) {
            if (auto* visuals = world.tryGet<PlayerVisuals>(player)) {
                if (visuals->pureWard) continue;
                visuals->corrupted = true;
                visuals->activatedMagicCorruption = true;
            }
            world.add<Dead>(petal, Dead{player});
            continue;
        }
        if (config.id == "magic_pill" && defending) {
            const auto tier = petalGameplayRarity(instance->rarity);
            const double charge = tier == Rarity::Ascendant ? 1000.0 :
                                  tier == Rarity::Apex ? 1500.0 : 2000.0;
            if (nowMillis < instance->spawnedAtMillis + charge) continue;
            Entity closest = NULL_ENTITY;
            double reach = 180.0 * 180.0;
            for (Entity e : playerList_) {
                const auto* at = world.tryGet<Transform>(e);
                const auto* visuals = world.tryGet<PlayerVisuals>(e);
                if (!at || !visuals || !visuals->corrupted || !isStanding(world,e) || at->realm != transform->realm) continue;
                const double distance = distanceSq(at->position, transform->position);
                if (distance <= reach && (e == player || (squads && squads->membersOf(player) &&
                    std::any_of(squads->membersOf(player)->begin(), squads->membersOf(player)->end(), [e](const SquadBody& m){return m.body == e;})))) { closest = e; reach = distance; }
            }
            if (closest != NULL_ENTITY) {
                auto& visuals = world.get<PlayerVisuals>(closest);
                visuals.corrupted = false;
                visuals.activatedMagicCorruption = false;
                world.add<Dead>(petal, Dead{player});
            }
            continue;
        }
        if(config.id=="bloom" && attackHeld && squads) {
            static constexpr double charge[]={600000,400000,270000,180000,120000,80000,50000,30000,20000,10000};
            if(nowMillis<instance->spawnedAtMillis+charge[ladderIndex(instance->rarity)])continue;
            const auto slot=instance->slot,sub=instance->subIndex;
            const auto realm=transform->realm;
            const auto* members=squads->membersOf(player);
            std::vector<Entity> corpses;
            if(members)for(const auto& member:*members)if(member.body!=player)corpses.push_back(member.body);
            bool revived=false;
            for(const Entity corpse:corpses) {
                const auto* position=world.tryGet<Transform>(corpse);
                if(position && position->realm==realm)
                    revived=revivePlayerNear(world,player,realm,position->position,nowMillis,1.0,corpse)||revived;
            }
            if(revived)spendPetal(world,registry,player,petal,slot,sub,stats,nowMillis);
            continue;
        }
        // Yggdrasil raises a corpse it is carried over, and is spent doing it.
        // Not gated on PvP, on extension or on any action window: the reference
        // runs this for every live instance, every tick.
        if (config.id == "yggdrasil" &&
            revivePlayerNear(world, player, transform->realm, transform->position, nowMillis,
                             hyperAmount(profile, HyperTechnique::RescueReach))) {
            // Zeroed rather than destroyed, as the reference does it, so the
            // slot's ordinary break path pays the reload: a revive costs the
            // petal exactly what a mob killing it would.
            if (Health* health = world.tryGet<Health>(petal)) health->current = 0.0;
            continue;
        }

        if (config.id == "void_landmine" &&
            nowMillis >= instance->spawnedAtMillis + 500.0) {
            const Entity owner = player;
            const auto slot = instance->slot;
            const auto sub = instance->subIndex;
            const auto rarity = instance->rarity;
            const auto index = instance->configIndex;
            const double combination=instance->combinationStrength;
            const auto realm = transform->realm;
            const Vec2 destination = transform->position;
            if (terrain_ && terrain_->blocked(destination, realm)) continue;
            const Entity mine = world.create();
            world.add<Transform>(mine, Transform{destination,0,realm});
            world.add<PlantedMine>(mine, PlantedMine{owner,rarity,nowMillis,nowMillis+30000.0,false,combination});
            world.add<Body>(mine,Body{25.0,1.0});
            world.add<Health>(mine,Health{combination,combination});
            const auto* side=world.tryGet<Faction>(player);
            world.add<Faction>(mine,side?*side:Faction{Team::Players,false});
            Replicated art;
            art.kind=net::EntityKind::Projectile;
            art.typeIndex=index;
            art.rarity=rarity;
            world.add<Replicated>(mine,art);
            assignNetId(world,mine);
            spendPetal(world,registry,player,petal,slot,sub,stats,nowMillis);
            continue;
        }

        if (config.id == "void_scar" &&
            nowMillis >= instance->spawnedAtMillis + 6660.0) {
            const auto slot = instance->slot;
            const auto sub = instance->subIndex;
            const Realm realm = transform->realm;
            const MapData* map = worldMaps ? worldMaps->forRealm(realm) : nullptr;
            const auto* body = world.tryGet<Body>(player);
            const double radius = body ? body->radius : kPlayerBaseRadius;
            const Vec2 extent = terrain_ ? terrain_->realmExtent(realm)
                                         : Vec2{kWorldSize, kWorldSize};
            bool teleported = false;
            for (int attempt = 0; attempt < 64 && !teleported; ++attempt) {
                Vec2 destination{rng_.range(radius, std::max(radius, extent.x-radius)),
                                 rng_.range(radius, std::max(radius, extent.y-radius))};
                if (terrain_) {
                    const auto safe = terrain_->resolveCircle(destination, radius, realm);
                    if (terrain_->blocked(safe, realm) ||
                        distanceSq(safe, destination) > 1e-6) continue;
                    destination = safe;
                }
                // Landing in the pull of an enabled pad can turn a same-map
                // Scar jump into an unsolicited realm change a second later.
                if (map && std::any_of(map->elements().begin(), map->elements().end(),
                        [&](const MapElement& pad) {
                            if (pad.kind != MapElementKind::Teleporter || pad.targetMap.empty()) return false;
                            const double reach = kTeleporterSuctionRadius * pad.padScale();
                            return distanceSq(destination, pad.centre()) <= reach * reach;
                        })) continue;
                world.get<Transform>(player).position = destination;
                if (auto* motion = world.tryGet<Motion>(player)) motion->velocity = {};
                teleported = true;
            }
            if (teleported)
                spendPetal(world, registry, player, petal, slot, sub, stats, nowMillis);
            continue;
        }

        if (config.id == "void_cross" && defending &&
            nowMillis >= instance->spawnedAtMillis + 1000.0) {
            const auto slot = instance->slot;
            const auto sub = instance->subIndex;
            Vec2 destination = transform->position;
            const auto* body = world.tryGet<Body>(player);
            const double radius = body ? body->radius : kPlayerBaseRadius;
            const Realm realm = transform->realm;
            if (terrain_) {
                destination = terrain_->resolveCircle(destination, radius, realm);
                destination = terrain_->clampInside(destination, radius, realm);
                if (terrain_->blocked(destination, realm)) continue;
            }
            world.get<Transform>(player).position = destination;
            if (auto* motion = world.tryGet<Motion>(player)) motion->velocity = {};
            spendPetal(world, registry, player, petal, slot, sub, stats, nowMillis);
            continue;
        }

        // Extension consumes web and pollen immediately. Web stays at its
        // neutral orbit while attacking and is thrown 620 units along its own
        // bearing; defending plants it where the pulled-in ring put it.
        if (attacking || defending) {
            if (config.id == "blood" && nowMillis >= instance->spawnedAtMillis +
                secondaryActionWait(1000.0, secondaryActionRate(world, player, config))) {
                const auto slot = instance->slot;
                const auto sub = instance->subIndex;
                const Vec2 at = transform->position;
                const auto* owner = world.tryGet<Transform>(player);
                if (!terrain_ || (owner && !terrain_->segmentBlocked(owner->position, at, owner->realm))) {
                    SpillSpec blood;
                    blood.kind = SpillKind::Blood;
                    blood.spreadPerSecond = bloodSpillRate(instance->rarity);
                    blood.strength = stats.armorReduction;
                    blood.durationMillis = 2000.0;
                    CombatSystem::createSpill(world, player, at, instance->rarity, blood, 1.0,
                                             allocateNetId ? allocateNetId() : 0);
                }
                spendPetal(world, registry, player, petal, slot, sub, stats, nowMillis);
                continue;
            }
            if (stats.webRadius > 0.0) {
                Vec2 at = transform->position;
                if (attacking) {
                    const auto* modifiers=world.tryGet<PlayerModifiers>(player);
                    const double extraReach=modifiers?std::max(0.0,modifiers->attackRange):0.0;
                    const double throwDistance = kWebThrowDistance * (config.id == "magic_web" ? 1.6 : 1.0);
                    at += Vec2::fromAngle(transform->angle, throwDistance + extraReach);
                }
                const Vec2 launch = transform->position;
                const bool electric = config.id == "electric_web";
                double webDamage = electric ? stats.damage : 0.0;
                if (const auto* modifiers = world.tryGet<PlayerModifiers>(player))
                    webDamage *= modifiers->petalDamageScale;
                const double radius = stats.webRadius *
                    (defending ? hyperAmount(profile, HyperTechnique::DefensiveWeb) : 1.0);
                const Entity web = emitGroundEffect(world, player, attacking ? launch : at,
                                 electric ? GroundEffectKind::ElectricWeb : GroundEffectKind::Web,
                                 radius, 0.0, kPlayerWebMoveFactor,
                                 instance->rarity, kWebLifetimeSeconds, webDamage, 1000.0);
                if (attacking && web != NULL_ENTITY) {
                    const double flight = hyperAmount(profile, HyperTechnique::RapidWeb, 0.35);
                    world.add<WebFlight>(web, WebFlight{launch, at, 0.0, flight, radius});
                    world.get<GroundEffect>(web).radius = 0.0;
                    world.add<Body>(web, Body{stats.webRadius * 0.2, 1.0});
                }
                world.add<Dead>(petal, Dead{player});
                continue;
            }
            if (config.id == "pollen" || config.id == "magic_pollen") {
                double damage = stats.damage;
                if (const PlayerModifiers* modifiers = world.tryGet<PlayerModifiers>(player)) {
                    damage *= modifiers->petalDamageScale;
                }
                // Dropping pollen transfers its remaining durability; it must
                // not become an invulnerable damage field or heal on release.
                const Health durability = world.get<Health>(petal);
                auto& clouds = world.get<PetalSlotState>(player).pollenClouds;
                clouds.erase(std::remove_if(clouds.begin(), clouds.end(), [&](Entity old) {
                    return !world.isAlive(old) || world.has<Dead>(old);
                }), clouds.end());
                // Retain a complete rolling cycle for one normal pollen slot.
                // Additional slots can cover new ground without leaving
                // dozens of overlapping damage fields around the same boss.
                if (clouds.size() >= kMaxPollenCloudsPerBody) {
                    world.destroy(clouds.front());
                    clouds.erase(clouds.begin());
                }
                const double spread = defending ? hyperAmount(profile, HyperTechnique::BroadPollen) : 1.0;
                const Entity cloud = emitGroundEffect(world, player, transform->position,
                                 GroundEffectKind::Poison,
                                 stats.size * kPollenRadiusPerSize * spread,
                                 0.0, 1.0, instance->rarity,
                                 (config.id == "magic_pollen" ? 3.0 : 1.0) * kPollenLifetimeSeconds, damage,
                                 kPollenHitIntervalMillis);
                world.add<Health>(cloud, Health{durability.current, durability.max});
                clouds.push_back(cloud);
                world.add<Dead>(petal, Dead{player});
                continue;
            }
        }

        // Rose and shell charge in orbit, fly home only when useful, deliver
        // on body contact, and are consumed into the normal reload path.
        if (stats.heal > 0.0 || stats.shield > 0.0 || stats.mana > 0.0) {
            // Re-read per petal rather than held across the loop: raising a
            // corpse moves that flower into the living archetype, and every
            // column the player owns can move with it.
            ShieldState& shield = world.get<ShieldState>(player);
            const Health* ownerHealth = world.tryGet<Health>(player);
            // A locked flower does not even CALL its rose home: gardn refuses
            // the charge itself (Process/Petal.cc asks `dandy_ticks == 0`
            // beside the health test), so the petal stays in orbit and is
            // still there when the lockout lapses rather than being spent on
            // a heal that lands nothing.
            const auto* tree = world.tryGet<PlayerSkillTree>(player);
            const double heal = stats.heal * (tree ? tree->skills.effectScale(SkillId::Medic) : 1.0);
            const auto* afflicted = world.tryGet<Afflictions>(player);
            const bool wantsCure = config.id == "pill" && afflicted && afflicted->cancer > 0.0;
            const bool wantsHeal = heal > 0.0 && ownerHealth && ownerHealth->alive() &&
                                   ownerHealth->current < ownerHealth->max &&
                                   !CombatSystem::healingBlocked(world, player, nowMillis);
            // Absorbed as a rose is: a shell flies home whenever the shield is
            // below the flower's max health, and ADDS its figure on delivery,
            // capped at that max (gardn Process/Petal.cc).
            const double shieldCap = ownerHealth ? ownerHealth->max : 0.0;
            const bool wantsShield = stats.shield > 0.0 && ownerHealth && ownerHealth->alive() &&
                                     shield.amount < shieldCap;
            // Mana is delivered on the same path for the same reason healing
            // is: an orb that flew home on a full pool would spend itself and
            // reload for nothing. A flower with no pool at all never wants it,
            // which is what keeps an orb worn without a magic flower orbiting
            // rather than cycling.
            const ManaPool* pool = world.tryGet<ManaPool>(player);
            const bool wantsMana =
                stats.mana > 0.0 && pool != nullptr && pool->max > 0.0 && pool->current < pool->max;
            const double charge = std::max(
                0.0, stats.mana > 0.0 ? stats.manaChargeMillis : stats.healChargeMillis) *
                hyperAmount(profile, HyperTechnique::QuickCharge) /
                secondaryActionRate(world, player, config);
            // Canopy guard pieces charge in orbit. A deliberate guard releases
            // them; a launched delivery finishes even if the player lets go.
            if (config.canopyBit && config.defendOnly && !instance->homing &&
                (!defending || attackHeld)) continue;
            const bool wasHoming = instance->homing;
            instance->homing = (instance->skipPreparation || nowMillis - instance->spawnedAtMillis >= charge) &&
                               (wantsCure || wantsHeal || wantsShield || wantsMana);
            // The dive's own clock, started on the tick it begins. A petal
            // that gives up homing -- the flower was healed by something else,
            // the pool filled -- goes back to the ring and starts a fresh
            // window next time it is called in.
            if (!instance->homing) {
                instance->homingSinceMillis = 0.0;
            } else if (!wasHoming) {
                instance->homingSinceMillis = nowMillis;
            }
            if (instance->homing) {
                const Transform* owner = world.tryGet<Transform>(player);
                const Body* ownerBody = world.tryGet<Body>(player);
                const double contact = ownerBody ? ownerBody->radius : kPlayerBaseRadius;
                const bool touched =
                    owner && distanceSq(transform->position, owner->position) <= contact * contact;
                // Absorbed anyway. Contact is the normal way a burst is
                // spent, but a wall can hold the petal off for as long as
                // the flower stands behind it, and then the petal
                // would be stranded mid-dive forever -- no heal, and a slot
                // that never reloads because the petal never died. Waiting
                // out the window is the same delivery without the touch.
                const bool overdue =
                    nowMillis - instance->homingSinceMillis >= kPetalHomingTimeoutMillis;
                if (touched || overdue) {
                    if (wantsCure) {
                        const int tier = petalTier(instance->rarity);
                        auto& cancer = world.get<Afflictions>(player).cancer;
                        cancer = std::max(0.0, cancer - (1.0 + tier + 5.0 * std::max(0, tier - 7)));
                    }
                    if (wantsHeal) {
                        healPlayer(world, player, heal, nowMillis);
                        if (config.id == "magic_fries" && wantsMana) restoreMana(world, player, stats.mana);
                        if (config.id == "arctic_ice_rose")
                            world.ensure<Afflictions>(player).applyFrost(kIceRoseSelfFrostFactor, kIceRoseSelfFrostMs, nowMillis);
                    }
                    if (wantsShield && (!wantsHeal || config.id == "bud_6_4")) {
                        const auto* modifiers = world.tryGet<PlayerModifiers>(player);
                        const double scale = modifiers ? modifiers->chloroplastShieldScale : 1.0;
                        shield.amount = std::min(shield.amount + stats.shield * scale, shieldCap);
                    } else if (!wantsHeal && wantsMana) {
                        restoreMana(world, player, stats.mana);
                        if (config.id == "magic_arctic_ice_rose")
                            world.ensure<Afflictions>(player).applyFrost(0.75, kMagicIceRoseReturnFrostMs, nowMillis);
                    }
                    if (config.id == "magic_pumpkin_seed") {
                        instance->spawnedAtMillis = nowMillis;
                        instance->homing = false;
                        instance->homingSinceMillis = 0;
                        continue;
                    }
                    if(config.id=="blood_rose")world.get<Afflictions>(player).blindUntilMillis=
                        nowMillis+(2.0+ladderIndex(instance->rarity))*1000.0;
                    if (wantsHeal && wantsShield && config.id == "blood_rose")
                        shield.amount=std::min(shieldCap,shield.amount+stats.shield);
                    world.add<Dead>(petal, Dead{player});
                }
                continue;
            }
        }

        // The defend input pops bubbles even while attack holds the ring out.
        // The pop still pays the petal's rarity-scaled reload.
        const bool magicBubble = config.id == "magic_bubble";
        if ((config.id == "bubble" || magicBubble) && defending) {
            // The body the burst throws: the flower, or the moon its ring is
            // laid out around -- the user's rule: a moon is boosted in the
            // flower's place.
            Transform* owner = world.tryGet<Transform>(thrownBody);

            // Where the burst throws the flower, and the one thing that is not
            // shared between the two petals.
            //
            // A plain bubble is a thing that went off: it shoves the flower
            // clear of ITSELF, so the bearing is read off the ring and a player
            // steers it by choosing which side of the ring to pop from.
            //
            // The magic one is STEERED. It throws the flower the way the
            // player is already asking to go, which makes it a dash rather
            // than a shove -- and with no direction asked for there is nothing
            // to steer, so the burst is held rather than spent on a bearing
            // the player did not choose. Held, not wasted: the petal stays in
            // the ring at full charge, and goes the instant a key is pressed.
            // The pop itself is free; its mana was paid when it spawned.
            std::optional<double> heading;
            if (input != nullptr) {
                heading = input->current.moveStrength > 0.0
                    ? std::optional<double>(input->current.moveAngle) : input->mirroredBubbleHeading;
            }
            Vec2 push;
            if (magicBubble) {
                if (!heading) continue;
                // The bearing alone, never the strength: a dash is a fixed
                // distance, and scaling it by how far an analogue stick
                // happens to be pushed would make the same petal a different
                // petal on a controller.
                push = Vec2::fromAngle(*heading, 1.0);
            } else if (owner != nullptr) {
                push = owner->position + popDisplacement - transform->position;
            }

            if (!magicBubble && technique == HyperTechnique::SteeredBubble && heading &&
                push.lengthSq() > 0.0) {
                const double bearing = push.angle();
                push = Vec2::fromAngle(
                    bearing + angleDelta(bearing, *heading) * profile->amount, 1.0);
            }
            Motion* motion = world.tryGet<Motion>(thrownBody);
            if (owner != nullptr && motion != nullptr && push.lengthSq() > 0.0) {
                const double reach = kBubblePopDistance * (magicBubble
                    ? hyperAmount(profile, HyperTechnique::SteeredBubble) : 1.0);
                const Vec2 bearing = push.normalized();
                // Added to the velocity the flower already has, as the
                // reference adds it: a pop taken while running carries the run
                // with it, and one taken into the run's own heading is the
                // faster for it.
                motion->velocity += bearing * popImpulse(reach, dt);
                // Preserve the running velocity and every pop's impulse.
                // Movement checks the complete path instead of capping speed.
                popDisplacement += bearing * reach;
            }
            const std::uint8_t poppedSlot = instance->slot;
            const std::uint8_t poppedSub = instance->subIndex;
            world.add<Dead>(petal, Dead{player});
            // A plain bubble is charged as a break by the ring's fold once it
            // is gone. The magic one is invulnerable, so the fold never sees
            // it go and its pop starts the reload here; otherwise it re-forms
            // on the next tick, unpaid, for as long as defend is held.
            if (!stats.breakable) {
                stampSpentReload(world, registry, player, poppedSlot, poppedSub, stats, nowMillis);
            }
            continue;
        }

        if (technique == HyperTechnique::GlitchJam && defending && isStanding(world, petal)) {
            constexpr double radius = 75.0;
            const Vec2 at = transform->position;
            attractionGrid_.query(transform->realm, at, radius, attractionCandidates_);
            const auto target = std::find_if(attractionCandidates_.begin(), attractionCandidates_.end(),
                [&](Entity mob) {
                    const auto* location = world.tryGet<Transform>(mob);
                    return location && world.has<MobTag>(mob) && !world.has<Pet>(mob) &&
                        isStanding(world, mob) && CombatSystem::canDamage(world, player, mob) &&
                        distanceSq(location->position, at) <= radius * radius;
                });
            if (target == attractionCandidates_.end()) continue;
            const auto slot = instance->slot;
            const auto sub = instance->subIndex;
            if (emitGroundEffect(world, player, at, GroundEffectKind::Web,
                                 radius, 0.0, profile->amount, instance->rarity, 0.8) != NULL_ENTITY) {
                spendPetal(world, registry, player, petal, slot, sub, stats, nowMillis);
            }
            continue;
        }
        const auto* hyperShot = hyperShotSpec(world, player, technique);
        if (!hyperShot && !hasTimedAction(config, stats)) continue;
        if (config.burrowDurationMillis > 0) {
            if (defending && nowMillis >= instance->nextActionMillis) {
                const auto* existing = world.tryGet<BurrowState>(player);
                if (!existing || !existing->active)
                    startShovelBurrow(world, registry, player, petal, *instance,
                                      config.burrowDurationMillis, stats, nowMillis);
            }
            continue;
        }

        // Snowballs can launch while defending without changing their orbit category.
        const bool shooting = attackHeld ||
            ((config.defendOnly || config.id == "arctic_snowball") && defending);
        const bool peas = config.id == "peas";
        const bool electron = config.id == "electron_missile";
        bool projectilePrepared = true;
        bool trackPreparationCredit = false;
        double preparationBudget = 0.0;
        if ((peas || electron) && !instance->skipPreparation) {
            if (electron && instance->projectilePreparationStartedMillis < 0.0 &&
                attackHeld && nowMillis >= instance->nextProjectileMillis && isStanding(world, petal)) {
                instance->projectilePreparationStartedMillis = nowMillis;
            }
            const double started = peas ? instance->spawnedAtMillis : instance->projectilePreparationStartedMillis;
            const double base = peas ? kBerryLoadMillis : 500.0;
            auto& slot = world.get<PetalSlotState>(player).slots[instance->slot];
            const double rate = secondaryActionRate(world, player, config);
            if (slot.projectilePreparationRate != rate) {
                slot.projectilePreparationRate = rate;
                slot.projectilePreparationCreditMillis.clear();
            }
            double wait = base;
            if (rate > 1.0) {
                auto& credits = slot.projectilePreparationCreditMillis;
                if (instance->subIndex >= credits.size()) credits.resize(instance->subIndex + 1);
                trackPreparationCredit = true;
                const double saved = base - secondaryActionWait(base, rate);
                // Apply complete 50 ms steps immediately and carry only
                // the fractional step into the next successful shot.
                const double wholeSteps = std::floor(saved / net::kTickMillis) * net::kTickMillis;
                wait -= wholeSteps;
                preparationBudget = credits[instance->subIndex] + saved - wholeSteps;
                if (preparationBudget >= net::kTickMillis) {
                    wait -= net::kTickMillis;
                    preparationBudget -= net::kTickMillis;
                }
            }
            // Releasing attack cannot fire the shot, but the already started
            // preparation continues, as it does for Peas.
            projectilePrepared = started >= 0.0 && nowMillis >= started + wait;
        }
        if ((config.projectile.present || hyperShot) && config.id != "diamond" && config.id != "arctic_snowflake" && shooting &&
            projectilePrepared && nowMillis >= instance->nextProjectileMillis) {
            // No mana is asked here: a magic missile paid for itself when it
            // spawned, and the shot it is spent on is free.
            //
            // The same cooldown the break path pays, on the same talent: a
            // missile petal's reload IS its rate of fire, so a tree that halves
            // one and leaves the other would cap the ring at the slower of two
            // numbers that are meant to be one.
            instance->nextProjectileMillis =
                nowMillis + reloadMillisFor(stats, reloadScaleOf(world, registry, player));
            // Read before the volley: firing is structural, and spending the
            // petal below moves the instance out from under the pointer.
            const std::uint8_t firedSlot = instance->slot;
            const std::uint8_t firedSub = instance->subIndex;
            if (fireProjectiles(world, registry, player, petal, config, stats, instance->configIndex,
                                instance->rarity, hyperShot)) {
                if (trackPreparationCredit) {
                    // fireProjectiles can relocate the player's ECS row. The
                    // per-grain credit belongs to the same equipped slot.
                    auto& state = world.get<PetalSlotState>(player).slots[firedSlot];
                    state.projectilePreparationCreditMillis[firedSub] = preparationBudget;
                }
                // The shot IS the petal leaving the ring: firing spends it, the
                // same way being thrown spends web and pollen, and the
                // reference launches the petal ITSELF as the missile.
                spendPetal(world, registry, player, petal, firedSlot, firedSub, stats, nowMillis);
                continue;
            }
        }

        if (config.spill.kind != SpillKind::None && !config.spill.onHit &&
            config.id != "pyrite" && config.id!="latrine" && config.id!="magic_latrine" && config.id!="arctic_nitrogen" && config.id!="magic_arctic_nitrogen" && !attackHeld && !defending) continue;

        // Other defend-only actions (notably web) fire only while pulled in.
        // Burst heal/shield was handled above because it homes when useful,
        // independently of the current input, as in the reference ring.
        if (config.defendOnly && !defending) continue;
        if (config.id == "magic_iodine" && !attackHeld && !defending) continue;
        if (!hasNonProjectileAction(config, stats)) continue;
        if (nowMillis < secondaryActionReadyAt(world, player, config, *instance)) continue;

        // Keep the unmodified deadline, so resetting a talent also restores the
        // unmodified timing for a charge that has not been spent yet.
        const double actionInterval = actionIntervalMillis(config, stats, world, player);
        instance->nextActionIntervalMillis = actionInterval;
        instance->nextActionMillis = nowMillis + actionInterval;
        const Vec2 at = transform->position;
        const Rarity rarity = instance->rarity;
        const auto slot = instance->slot;

        if (config.id == "chromosome" && isStanding(world, petal)) {
            repairChromosomePetals(world, player, transform->realm, actionList_, rarity, nowMillis);
        } else if (config.id == "magic_chromosome" && isStanding(world, petal)) {
            const Realm realm = transform->realm;
            const double amount = chromosomeShieldAmount(rarity);
            const double mana = chromosomeShieldMana(rarity);
            const auto eligible = [&](Entity target) -> PetalInstance* {
                auto* active = world.tryGet<PetalInstance>(target);
                const auto* location = world.tryGet<Transform>(target);
                if (!active || active->slot >= kLoadoutActiveSlots || !location ||
                    location->realm != realm || !world.has<Health>(target) ||
                    !isStanding(world, target)) return nullptr;
                return active;
            };
            const auto current = [&](const PetalInstance& active) {
                return nowMillis < active.chromosomeShieldUntilMillis ? active.chromosomeShield : 0.0;
            };
            const auto cap = [&](Entity target) { return kChromosomeShieldCap * world.get<Health>(target).max; };
            bool hasTarget = false;
            bool canAddShield = false;
            for (const Entity target : actionList_) {
                if (const auto* active = eligible(target)) {
                    hasTarget = true;
                    if (current(*active) < cap(target)) {
                        canAddShield = true;
                        break;
                    }
                }
            }
            // Retain the established strength and paid refresh of full shields.
            // With only one charge available, prioritize flowers with room for it.
            const bool doubleGrant = canAddShield && canAffordMana(world, player, squads, 2.0 * mana);
            const bool refreshFull = !canAddShield || doubleGrant;
            if (hasTarget && spendPetalMana(world, player, squads, doubleGrant ? 2.0 * mana : mana)) {
                for (const Entity target : actionList_) {
                    auto* active = eligible(target);
                    if (!active) continue;
                    const double shield = current(*active);
                    const double limit = cap(target);
                    if (!refreshFull && shield >= limit) continue;
                    const double first = std::min(limit, shield + amount);
                    active->chromosomeShield = doubleGrant ? std::min(limit, first + amount) : first;
                    active->chromosomeShieldUntilMillis = nowMillis + kSupportShieldDurationMillis;
                }
            }
        }
        if (config.id == "iodine" || config.id == "magic_iodine") {
            const Realm realm = transform->realm;
            const double radius = iodineHealRadius(rarity);
            const double amount = iodineHealAmount(rarity);
            for (const Entity target : playerList_) {
                const auto* location = world.tryGet<Transform>(target);
                if (!location || location->realm != realm || playerIsDown(world, target) ||
                    distanceSq(location->position, at) > radius * radius ||
                    (target != player && CombatSystem::canDamage(world, player, target))) continue;
                if (config.id == "magic_iodine") restoreMana(world, target, 2.0 * petalManaScale(rarity));
                else healPlayer(world, target, amount, nowMillis);
            }
        }

        if (config.id == "coffee" || config.id == "chilly") {
            const auto sub = instance->subIndex;
            auto& boost = world.ensure<JurassicSpeedBoost>(player);
            if (config.id == "coffee") {
                boost.coffeeUntilMillis = nowMillis + 2600.0;
                boost.coffeeScale = 1.09;
            } else {
                boost.chillyUntilMillis = nowMillis + 2200.0;
                boost.chillyScale = 1.09 + 0.009 * rarityIndex(ladderRarity(rarity));
                if (auto* health = world.tryGet<Health>(player))
                    health->current -= std::min(std::max(0.0, health->current - 1.0), health->max * .025);
                CombatSystem::ignite(world, player, petal, NULL_ENTITY, .006, 1800.0, nowMillis, true);
            }
            spendPetal(world, registry, player, petal, slot, sub, stats, nowMillis);
            continue;
        }
        const bool offensiveFluid = isOffensiveSpill(config.spill.kind);
        const double effectScale = (offensiveFluid?referenceOffenseScale(config,rarity):petalStrengthScale(rarity))*instance->combinationStrength;
        if (config.spill.kind != SpillKind::None && !config.spill.onHit) {
            const auto sub = instance->subIndex;
            CombatSystem::createSpill(world, player, at, rarity, config.spill, effectScale,
                                      allocateNetId ? allocateNetId() : 0, instance->combinationStrength, &rng_);
            spendPetal(world, registry, player, petal, slot, sub, stats, nowMillis);
            continue;
        }
        if ((config.id == "torch" || config.id == "magic_torch") && isStanding(world, petal)) {
            const double shave = 55.0 + 10.0 * ladderIndex(rarity);
            if (config.id == "torch") {
                if (auto* frost = world.tryGet<Afflictions>(player);
                    frost && frost->frostUntilMillis > nowMillis)
                    frost->frostUntilMillis = std::max(nowMillis, frost->frostUntilMillis - shave);
            } else {
                const Realm realm = transform->realm;
                bool paid = false;
                Query<Pet, Health, Transform, Afflictions> frozen{world};
                frozen.without<Dead>();
                frozen.each([&](Entity, Pet& pet, Health& health, Transform& location, Afflictions& frost) {
                    if (pet.owner != player || !health.alive() || location.realm != realm ||
                        frost.frostUntilMillis <= nowMillis) return;
                    if (!paid) paid = spendPetalMana(world, player, squads, .08 * petalManaScale(rarity));
                    if (paid) frost.frostUntilMillis = std::max(nowMillis, frost.frostUntilMillis - shave);
                });
            }
        }
        if (config.id == "magic_fire") {
            if (!attacking || !isStanding(world, petal)) continue;
            constexpr double radius = 72.0;
            const Realm realm = transform->realm;
            attractionGrid_.query(realm, at, radius, attractionCandidates_);
            Entity nearest = NULL_ENTITY;
            double nearestGap = radius * radius;
            const double burnRate = petalBaseBurnRate(config, rarity) * instance->combinationStrength;
            for (const Entity candidate : attractionCandidates_) {
                if ((!world.has<MobTag>(candidate) &&
                     !CombatSystem::isPracticeDummy(world, registry, candidate)) ||
                    !CombatSystem::canHit(world, candidate, petal, nowMillis, true)) continue;
                const auto* target = world.tryGet<Transform>(candidate);
                const auto* body = world.tryGet<Body>(candidate);
                if (!target || !body || target->realm != realm) continue;
                const double gap = std::max(0.0, (target->position - at).length() - body->radius);
                const double gapSq = gap * gap;
                if (gapSq > nearestGap || (nearest != NULL_ENTITY && gapSq == nearestGap) ||
                    (terrain_ && terrain_->segmentBlocked(at, target->position, realm))) continue;
                nearest = candidate;
                nearestGap = gapSq;
            }
            if (nearest == NULL_ENTITY || !spendPetalMana(world, player, squads, 0.6 * petalManaScale(rarity)))
                continue;
            const auto sub = instance->subIndex;
            // The spent petal keys this cast. Its remaining ticks still credit the owner.
            CombatSystem::ignite(world, nearest, petal, player, burnRate,
                                 config.burnMillis, nowMillis);
            spendPetal(world, registry, player, petal, slot, sub, stats, nowMillis);
            continue;
        }
        if (config.passivePetHeal > 0.0 && isStanding(world, petal)) {
            const Realm realm = transform->realm;
            const double heal = passivePetHealAmount(config, rarity);
            const bool canShield = petal == shieldLeaf;
            bool paidShield = false;
            bool attemptedShield = false;
            Query<Pet, Health, Transform> pets{world};
            pets.without<Dead>();
            pets.each([&](Entity target, Pet& ally, Health& health, Transform& location) {
                if (ally.owner != player || location.realm != realm || !health.alive() ||
                    CombatSystem::healingBlocked(world, target, nowMillis)) return;
                CombatSystem::landHeal(world, target, health, heal);
                if (!canShield) return;
                const double grant = std::min(health.max * kCrystalLeafShieldCap, crystalLeafShieldAmount(rarity));
                const double current = nowMillis < ally.crystalLeafShieldUntilMillis
                    ? ally.crystalLeafShield : 0.0;
                if (grant <= 0.0 || current > grant) return;
                if (!attemptedShield) {
                    attemptedShield = true;
                    paidShield = spendPetalMana(world, player, squads, crystalLeafShieldMana(rarity));
                }
                if (!paidShield) return;
                // Refill to the grant without adding a second shield.
                ally.crystalLeafShield = grant;
                ally.crystalLeafShieldUntilMillis = nowMillis + kSupportShieldDurationMillis;
            });
        }
        if (config.passivePetalHeal > 0.0) {
            const double repair = config.passivePetalHeal * petalHealScale(rarity);
            auto& slots = world.get<PetalSlotState>(player).slots;
            std::array<bool, kLoadoutActiveSlots> repaired{};
            for (const Entity target : actionList_) {
                const auto* active = world.tryGet<PetalInstance>(target);
                auto* health = world.tryGet<Health>(target);
                if (!active || !health || !isStanding(world, target)) continue;
                if (active->slot >= kLoadoutActiveSlots) continue;
                auto& state = slots[active->slot];
                if (!state.independent && !repaired[active->slot]) {
                    state.poolHealth = std::min(state.poolMax, state.poolHealth + repair);
                    repaired[active->slot] = true;
                }
                health->current = std::min(health->max, health->current + repair);
            }
        }

        if (config.radiation.present) {
            // The field is re-laid at the petal's feet every interval rather
            // than parented to it: a ground effect has no transform to follow,
            // and a patch that expires on the interval tracks the ring for free.
            const double interval = std::max(config.radiation.intervalMillis, net::kTickMillis);
            const auto& radiation = config.radiation;
            const double offensiveRatio=referenceOffenseScale(config,rarity)/petalStrengthScale(rarity);
            const double strength = petalStrengthScale(rarity)*instance->combinationStrength;
            const auto* modifiers = world.tryGet<PlayerModifiers>(player);
            const double damageScale = modifiers ? modifiers->petalDamageScale : 1.0;
            const bool plutonium = config.id == "arctic_plutonium";
            const bool corium = config.id == "arctic_corium" || config.id=="void_corium";
            const double radius = baseRadiationRadius(config, rarity) *
                hyperAmount(profile, HyperTechnique::WideRadiation) *
                (modifiers ? modifiers->radiationRadiusScale : 1.0);
            // Keep wearer poison on the pre-existing rate, separate from offensive scaling.
            const double radiationPower = modifiers ? modifiers->radiationDamageScale : 1.0;
            if (radiation.lightningBounces > 0 && radiation.pulseDamage > 0.0) {
                strikeLightning(world, player, at, radiation.pulseDamage * strength * offensiveRatio * kRadiationDamageScale * radiationPower, rarity,
                                nowMillis, radiation.lightningBounces+(config.id=="void_lithium"?ladderIndex(rarity)/2:0), radius / 240.0);
                continue;
            }
            const double pulse = radiation.burnDamage > 0.0 ? radiation.poisonDamage * strength * damageScale :
                (radiation.poisonPerSecond > 0.0
                                      ? radiation.poisonPerSecond * strength : stats.damage) * damageScale;
            const bool uranium = config.id == "uranium";
            const double enemyScale = offensiveRatio * kRadiationDamageScale * radiationPower;
            const double enemyPulse = uranium
                ? uraniumRadiationDps(registry, rarity) * instance->combinationStrength * damageScale *
                    kRadiationDamageScale * radiationPower
                : pulse * enemyScale;
            const double directHit = radiation.pulseDamage * strength * damageScale * enemyScale;
            const double lifetime = interval + (directHit > 0.0 ? net::kTickMillis * 0.5 : 0.0);
            const auto kind = plutonium ? GroundEffectKind::Plutonium : corium ? GroundEffectKind::Corium
                : GroundEffectKind::Radiation;
            const Entity cloud = emitGroundEffect(world, player, at, kind,
                                                  radius, enemyPulse, 1.0, rarity, lifetime / 1000.0,
                                                  directHit, interval);
            if (GroundEffect* field = world.tryGet<GroundEffect>(cloud)) {
                // Uranium's stronger offensive radiation uses the original self-poison rate.
                field->poisonDurationMillis = config.radiation.poisonDurationMillis;
                field->ownerPoisonPerSecond = pulse * config.radiation.selfPoisonScale * selfDamageRatio(rarity);
                const double burn = radiation.burnDamage * strength * damageScale * enemyScale;
                if (config.id == "pyrite") {
                    field->burnPerSecond = burn * (2000.0 / kFireBombBurnMillis);
                    // Each pulse refreshes this petal’s burn without replacing the others.
                    field->stackedDamageEmitter = petal;
                } else {
                    field->burnDamage = burn;
                    if (config.id == "magic_void_stardust") field->stackedDamageEmitter = petal;
                }
                // Monster-tier damage must not instantly kill the wearer.
                // Retain real self-harm, bounded to 4% max flower HP per second.
                if (uranium) {
                    field->uraniumSelfPoison = true;
                    if (const auto* health = world.tryGet<Health>(player)) {
                        field->ownerPoisonPerSecond = std::min(field->ownerPoisonPerSecond,
                            health->max * kUraniumSelfPoisonHealthFraction);
                    }
                }
            }
        }
        if (config.petMobIndex != kInvalidIndex) {
            // Looked up here rather than carried down the loop: raising a
            // corpse moves a flower between archetypes, and the player's
            // columns move with it.
            if (config.petLifetimeMillis > 0.0) {
                summonTimedPets(world, registry, player, slot, config, stats, rarity,
                                world.get<PetalSlotState>(player), nowMillis);
            } else {
                const bool ready = maintainPets(world, registry, player, slot, config, rarity,
                                               world.get<PetalSlotState>(player));
                if (!ready && petalIsEgg(config)) {
                    // The incubation completed. Retry placement or capacity
                    // without paying the full incubation a second time.
                    constexpr double kHatchRetryMillis = 250.0;
                    if (auto* shell = world.tryGet<PetalInstance>(petal)) {
                        shell->nextActionMillis = nowMillis + kHatchRetryMillis;
                        shell->nextActionIntervalMillis = 0.0;
                    }
                }
            }
        }
        if (behaviour.intervalMillis > 0.0) {
            runBehaviour(world, player, petal, config, stats, rarity, at, PetalTrigger::Interval,
                         nowMillis);
        }
    }
}

void PetalSystem::spendPetal(World& world, const ContentRegistry& registry, Entity player,
                             Entity petal, std::uint8_t slotId, std::uint8_t subIndex,
                             const PetalStats& stats, double nowMillis) {
    if (Health* health = world.tryGet<Health>(petal)) {
        // Zeroed rather than destroyed, exactly as yggdrasil's revive spends
        // its petal: the slot's ordinary break path is then what takes the
        // instance off the ring and pays the reload, and that path is already
        // the one that reloads an independent clump per grain -- each pea on
        // its own shot -- and a shared pool once for the slot.
        //
        // Not Dead: the server reaps a Dead entity at the END of this tick, so
        // the grain would be gone before the fold that stamps its timer ever
        // saw it, and it would come back with no reload at all.
        health->current = 0.0;
        return;
    }

    // A petal with no health pool at all -- gas and rainbow, whose JSON health
    // is null -- has no break path to fall through. Nothing would take it off
    // the ring and nothing would stamp its slot, so it would stand there and
    // fire again the moment its shot timer came round. Do both by hand.
    world.add<Dead>(petal, Dead{player});
    stampSpentReload(world, registry, player, slotId, subIndex, stats, nowMillis);
}

bool PetalSystem::fireProjectiles(World& world, const ContentRegistry& registry, Entity player,
                                  Entity petal, const PetalConfig& config, const PetalStats& stats,
                                  std::uint16_t configIndex, Rarity rarity, const ProjectileSpec* hyperShot,
                                  const Vec2* breakPosition) {
    const ProjectileSpec& spec = hyperShot ? *hyperShot : config.projectile;
    // A shot with no speed or no reach is not a volley, it is an entity that
    // expires where it was born.
    if (spec.speed <= 0.0 || spec.distance <= 0.0) return false;

    const Transform* origin = world.tryGet<Transform>(petal);
    const auto* ownerAt = world.tryGet<Transform>(player);
    if (!origin && (!breakPosition || !ownerAt)) return false;
    Vec2 from = breakPosition ? *breakPosition : origin->position;
    if (hyperShot && terrain_ && ownerAt && origin &&
        terrain_->segmentBlocked(ownerAt->position, from, origin->realm)) from = ownerAt->position;
    // The INSTANCE's facing, not the slot's: the grains of a clump each sit out
    // on their own sub-bearing and each fires down it, so four peas leave in
    // four directions instead of stacking on one. Reported by the ring step
    // rather than recomputed here, so the two cannot drift apart.
    const PetalInstance* shooter = world.tryGet<PetalInstance>(petal);
    const double effectStrength=shooter?shooter->combinationStrength:1.0;
    const double heading = breakPosition ? rng_.angle() :
        shooter != nullptr ? shooter->facingAngle : origin->angle;
    const Faction* ownerFaction = world.tryGet<Faction>(player);
    const Faction faction = ownerFaction ? *ownerFaction : Faction{Team::Players, false};
    // Baked in at spawn because a shot outlives the ring that fired it: the
    // summon/projectile damage talent is stamped onto the volley
    // when it leaves, and nothing re-reads the shooter afterwards.
    const double hitDamage=config.lightningDamage&&stats.lightningDamagePerHit>0?stats.lightningDamagePerHit:stats.damage;
    const auto* tree = world.tryGet<PlayerSkillTree>(player);
    double damage = hitDamage * (tree ? tree->skills.effectScale(SkillId::PetDamage) : 1.0);

    // A shot is a scale model of the flower that fired it. The petal states
    // the shot's size at a STOCK flower, and a flower that has grown -- a
    // level, a size-changing petal -- fires proportionally bigger ones. Stated
    // against the body radius rather than against the modifier that produced
    // it so that every future way of growing a flower is inherited for free.
    //
    // The shot's own calibre comes off the petal's `size` stat and not off its
    // radius, which is what the reference does and what keeps a volley where
    // it was when the petal's body changed scale.
    const Body* ownerBody = world.tryGet<Body>(player);
    const double ownerScale =
        ownerBody != nullptr && kPlayerBaseRadius > 0.0
            ? std::max(0.05, ownerBody->radius / kPlayerBaseRadius)
            : 1.0;
    const bool beam=config.id=="void_gamma_ray";
    const double shotRadius = beam?referencePetalLengthRadius(config.id,rarity)*ownerScale:
        std::max(1.0, stats.size * kProjectileRadiusPerSize * ownerScale);
    // The same calibre at a stock flower. The weave is stated against it, so a
    // grown shot draws the stock shot's curve at a larger size.
    const double stockShotRadius = std::max(1.0, stats.size * kProjectileRadiusPerSize);
    const double calibreScale = shotRadius / stockShotRadius;
    // Speed does NOT ride the calibre. `speed` in petals.json is what the shot
    // flies at, full stop: a grown flower fires a wider pea at the same pace,
    // not a faster one. Only an explicit flight technique changes that speed.
    const auto* profile = hyperTechniqueInfo(config.id, rarity, shooter && shooter->mimicked);
    const auto technique = profile ? profile->technique : HyperTechnique::None;
    if (hyperShot && profile) damage *= profile->amount;
    double seekRange = spec.seekRange;
    if (technique == HyperTechnique::LongShip) {
        const auto* mods = world.tryGet<PlayerModifiers>(player);
        if (mods && computerPartCount(mods->computerParts[rarityIndex(Rarity::Apex)]) >= 3) {
            seekRange *= hyperAmount(wornHyperTechnique(world, registry, player, "computer_chip"),
                                     HyperTechnique::ChipTracking);
        }
    }
    const auto* visuals = world.tryGet<PlayerVisuals>(player);
    const bool guided = config.id == "mecha_missile" && visuals && (visuals->equipFlags & EquipObserver);
    const auto* input = world.tryGet<PlayerInput>(player);
    const bool defending = input && input->current.defending();
    const std::string_view id = config.id;
    const std::string_view missileSuffix = "missile";
    const bool missile = id.size() >= missileSuffix.size() &&
        id.substr(id.size() - missileSuffix.size()) == missileSuffix;
    const auto* modifiers = world.tryGet<PlayerModifiers>(player);
    const bool eyeballHoming = missile && modifiers &&
        petalTier(rarity) <= modifiers->homingMissileMaxTier;
    double shotSpeed = spec.speed * (missile && modifiers ? modifiers->missileSpeedScale : 1.0);
    double shotDistance = spec.distance;
    switch (technique) {
        case HyperTechnique::MissileSpeed: shotSpeed *= profile->amount; break;
        case HyperTechnique::MagicMissileRange: shotDistance *= profile->amount; break;
        case HyperTechnique::CarrotBank:
            shotDistance *= profile->amount;
            break;
        case HyperTechnique::PatientGrapes:
            if (!defending) shotDistance *= profile->amount;
            break;
        case HyperTechnique::StableBlueberry:
            if (defending) shotSpeed *= profile->amount;
            break;
        case HyperTechnique::FastMecha:
            if (!guided) shotSpeed *= profile->amount;
            break;
        case HyperTechnique::LongShip:
            shotDistance *= profile->amount;
            break;
        default: break;
    }

    // The flower's own motion, carried into the volley. Taken from the FLOWER
    // and not from the petal because a petal's velocity is dominated by its
    // orbit, which would fan a volley sideways by however far round the ring
    // the petal happened to be.
    const Motion* ownerMotion = world.tryGet<Motion>(player);
    const bool steady = defending && technique == HyperTechnique::SteadyPeas;
    const Vec2 inherited = ownerMotion && !steady && !hyperShot ? ownerMotion->velocity : Vec2{};
    const Realm realm = ownerAt != nullptr ? ownerAt->realm : Realm::Overworld;

    // The pool that makes a shot penetrate. It is the petal's own health,
    // graded at the tier it was fired at, so nothing new has to be tuned: a
    // petal that survives a mob's bite survives shooting through the same mob.
    const double shotHealth =
        stats.breakable && stats.health > 0.0 ? stats.health : kProjectileDefaultHealth;

    const int count = std::max(1, spec.count);
    if (volleyEntityLimit > 0) {
        int& active = volleyEntitiesByOwner_[player];
        if (active + count > volleyEntityLimit) return false;
        active += count;
    }
    // spreadAngle is the STEP between adjacent shots, not the width of the fan,
    // so the volley is centred on the petal's outward heading.
    const double first = heading - spec.spreadAngle * (count - 1) * 0.5;
    const std::uint8_t slot = shooter ? shooter->slot : 0;

    for (int i = 0; i < count; ++i) {
        const double angle = wrapAngle(first + spec.spreadAngle * i);
        const Entity shot = world.create();
        world.add<ProjectileTag>(shot);
        world.add<Transform>(shot, Transform{from, angle, realm});
        world.add<Motion>(shot, Motion{Vec2::fromAngle(angle, shotSpeed) + inherited});
        // Mass is area on the same scale a mob's is, so the shove a shot
        // delivers grows with the square of the flower that grew it.
        world.add<Body>(shot, Body{shotRadius, projectileMass(shotRadius)});
        world.add<Faction>(shot, faction);
        world.add<Health>(shot, Health{shotHealth, shotHealth});
        if(stats.petalArmor>0)world.add<Armor>(shot,Armor{stats.petalArmor,false});
        // Added at spawn, never mid-flight: arming a ledger during the hit
        // loop would relocate the shot out from under it.
        world.add<HitCooldowns>(shot, HitCooldowns{});

        Projectile projectile;
        projectile.effectStrength=effectStrength;
        if(beam)projectile.collisionHalfWidth=referencePetalHalfWidth(config.id,rarity)*ownerScale;
        projectile.owner = player;
        projectile.creditTo = player;
        projectile.damage = damage;
        projectile.remainingDistance = shotDistance;
        projectile.petalConfigIndex = configIndex;
        projectile.rarity = rarity;
        projectile.slot = slot;
        projectile.seekRange = seekRange;
        projectile.wildOnly = hyperShot != nullptr;
        projectile.seekCone = spec.seekCone;
        if (guided || eyeballHoming) {
            projectile.seekRange = std::max(projectile.seekRange, std::min(1200.0, shotDistance));
            projectile.seekCone = kPi;
        }
        // A petal that fires ITSELF is its own ammunition, so the weave comes
        // off the same config either way. Stated against the shot's radius,
        // which is where the flower's own growth already landed.
        //
        // The wavelength has to grow with the calibre the same way, or a grown
        // shot swings a bigger amplitude between crossings spaced for a stock
        // one -- a buzz rather than the same curve at a larger size. Wavelength
        // is speed over frequency and speed no longer grows with the shot, so
        // the pitch is what has to carry it: dividing the authored frequency by
        // the calibre is what keeps the shape.
        projectile.waveAmplitude = config.waveAmplitude * shotRadius;
        projectile.waveFrequency = config.waveFrequency / calibreScale;
        // A shot that has not moved yet has flown a segment of zero length.
        projectile.lastPosition = from;
        projectile.bouncesOffWalls = petalShotBounces(config);
        world.add<Projectile>(shot, projectile);

        // Distance is the authority on range; the lifetime is the same limit
        // expressed in time, so a projectile that never hits anything still
        // dies on schedule even if nothing decrements the distance.
        world.add<Lifetime>(shot, Lifetime{shotDistance / shotSpeed});

        Replicated replicated;
        replicated.kind = net::EntityKind::Projectile;
        replicated.typeIndex = configIndex;
        replicated.rarity = rarity;
        world.add<Replicated>(shot, replicated);
        assignNetId(world, shot);
    }
    return true;
}

Entity PetalSystem::emitGroundEffect(World& world, Entity player, Vec2 at, GroundEffectKind kind,
                                     double radius, double damagePerSecond, double slowFactor,
                                     Rarity rarity, double lifetimeSeconds,
                                     double damagePerHit, double damageIntervalMillis) {
    if (radius <= 0.0 || lifetimeSeconds <= 0.0) return NULL_ENTITY;
    if (kind == GroundEffectKind::ElectricWeb || kind == GroundEffectKind::Web) {
        // Bound overlapping fields across all equipped copies, not per slot.
        std::vector<std::pair<double, Entity>> existing;
        Query<GroundEffect, Lifetime> fields{world};fields.without<Dead>();
        fields.each([&](Entity e, GroundEffect& field, Lifetime& life) {
            if (field.owner == player && field.kind == kind)
                existing.emplace_back(life.remainingSeconds, e);
        });
        std::sort(existing.begin(), existing.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (std::size_t i=0; i+8<=existing.size(); ++i) world.add<Dead>(existing[i].second);
    }
    const Transform* ownerAt = world.tryGet<Transform>(player);
    const Entity effect = world.create();
    world.add<GroundEffectTag>(effect);
    world.add<Transform>(effect,
                         Transform{at, 0.0, ownerAt != nullptr ? ownerAt->realm : Realm::Overworld});
    world.add<GroundEffect>(effect, GroundEffect{kind, player, radius, damagePerSecond,
                                                 slowFactor, rarity, damagePerHit,
                                                 damageIntervalMillis});
    world.add<Lifetime>(effect, Lifetime{lifetimeSeconds});

    Replicated replicated;
    replicated.kind = net::EntityKind::Effect;
    // The kind IS the artwork for a ground effect -- a web field and a
    // radiation patch share every other replicated field -- so it rides in
    // typeIndex, which no other Effect uses.
    replicated.typeIndex = static_cast<std::uint16_t>(kind);
    replicated.rarity = rarity;
    world.add<Replicated>(effect, replicated);
    assignNetId(world, effect);
    return effect;
}

// ---------------------------------------------------------------------------
// Scripted behaviours
// ---------------------------------------------------------------------------

void PetalSystem::drainBehaviourQueues(World& world, const ContentRegistry& registry,
                                       Entity player, double nowMillis) {
    // A break effect runs before a spawn effect for the same reason the
    // reference's does: the petal that broke is already gone, and the one that
    // replaces it has not been armed yet.
    for (const PendingBreak& broken : pendingBreaks_) {
        const PetalConfig& config = registry.petal(broken.configIndex);
        PetalStats stats = registry.petalStats(broken.configIndex, broken.rarity);
        scaleCombination(stats,broken.combinationStrength);
        if (broken.splits && stats.damage > 0) {
            const auto* origin = world.tryGet<Transform>(player);
            if (origin) {
                const auto realm = origin->realm;
                const auto* mods = world.tryGet<PlayerModifiers>(player);
                const double total = stats.damage * (mods ? mods->petalDamageScale : 1.0);
                constexpr int count = 10;
                const double phase = rng_.angle();
                for (int i = 0; i < 2; ++i) {
                    const int children = (count - 2 + i) / 2;
                    CombatSystem::spawnPetalShard(world,player,Transform{broken.at,phase+kPi*i,realm},
                        broken.configIndex,broken.rarity,total/count,children,rng_.chance(.2),
                        allocateNetId ? allocateNetId() : 0);
                }
            }
        }
        if (config.id == "broccoli") {
            ProjectileSpec burst;
            burst.present = true;
            burst.count = 3;
            burst.distance = 240.0;
            burst.speed = 600.0;
            burst.spreadAngle = kTau / burst.count;
            PetalStats shotStats = stats;
            shotStats.damage /= burst.count;
            fireProjectiles(world, registry, player, NULL_ENTITY, config, shotStats, broken.configIndex,
                            broken.rarity, &burst, &broken.at);
        }
        if (config.id == "diamond" || config.id == "arctic_snowflake") {
            fireProjectiles(world, registry, player, NULL_ENTITY, config, stats, broken.configIndex,
                            broken.rarity, nullptr, &broken.at);
        }
        runBehaviour(world, player, NULL_ENTITY, config, stats, broken.rarity, broken.at,
                     PetalTrigger::Break, nowMillis, broken.mimicked,broken.combinationStrength);
    }
    pendingBreaks_.clear();

    // The flower's position, not the ring point: the reference builds a spawn
    // context before the petal has been placed, so a blood leaf that detonates
    // the moment it appears does so on top of the flower.
    const Transform* ownerTransform = world.tryGet<Transform>(player);
    const Vec2 origin = ownerTransform ? ownerTransform->position : Vec2{};
    for (const Entity petal : pendingSpawns_) {
        const PetalInstance* instance = world.tryGet<PetalInstance>(petal);
        if (instance == nullptr) continue;
        const std::uint16_t configIndex = instance->configIndex;
        const Rarity rarity = instance->rarity;
        const PetalConfig& config = registry.petal(configIndex);
        const PetalStats stats = registry.petalStats(configIndex, rarity);
        runBehaviour(world, player, petal, config, stats, rarity, origin, PetalTrigger::Spawn,
                     nowMillis);
    }
    pendingSpawns_.clear();
}

void PetalSystem::queueBreakBehaviour(World& world, const ContentRegistry& registry,
                                      Entity petal) {
    const PetalInstance* instance = world.tryGet<PetalInstance>(petal);
    const Transform* transform = world.tryGet<Transform>(petal);
    if (instance == nullptr || transform == nullptr) return;
    const auto& config = registry.petal(instance->configIndex);
    const PetalBehaviour behaviour = behaviourOf(config.id);
    const auto technique = hyperTechnique(config.id, instance->rarity, instance->mimicked);
    const bool splits = config.id == "magic_coral";
    if (!splits && behaviour.kind == PetalBehaviourKind::None && technique != HyperTechnique::BroccoliBurst &&
        technique != HyperTechnique::CoralFragments && config.id != "diamond" &&
        config.id != "arctic_snowflake" && config.id != "broccoli") return;
    // A petal that detonated itself on contact is already spent. The reference
    // puts it straight on cooldown, and a slot on cooldown never reaches the
    // break branch -- which is what stops a bomb exploding twice for one hit.
    if (behaviour.breaksSelfOnCollision && instance->collisionFired) return;
    pendingBreaks_.push_back({instance->configIndex, instance->rarity, transform->position, instance->mimicked,instance->combinationStrength,splits});
}

void PetalSystem::runBehaviour(World& world, Entity player, Entity petal,
                               const PetalConfig& config, const PetalStats& stats, Rarity rarity,
                               Vec2 at, PetalTrigger trigger, double nowMillis, bool copiedFromOtherTier, double combinationStrength) {
    const PetalBehaviour behaviour = behaviourOf(config.id);
    const auto* instance = world.tryGet<PetalInstance>(petal);
    const double effectStrength=instance?instance->combinationStrength:combinationStrength;
    const auto* technique = hyperTechniqueInfo(config.id, rarity,
                                              copiedFromOtherTier || (instance && instance->mimicked));
    // A break fires every effect the petal has, unconditionally: the reference
    // ran the same script in an "immediate mode" that skipped every guard, so
    // a starfish heals on the way out whatever the flower's health was and a
    // parked bomb detonates when something else destroys it.
    const bool guarded = trigger != PetalTrigger::Break;
    if (!guarded && technique) {
        if (technique->technique == HyperTechnique::BroccoliBurst) {
            emitDamageBurst(world, player, at, 80.0, stats.damage * technique->amount);
        } else if (technique->technique == HyperTechnique::CoralFragments) {
            emitGroundEffect(world, player, at, GroundEffectKind::Web, 60.0, 0.0,
                             technique->amount, rarity, 0.35);
        }
    }

    switch (behaviour.kind) {
        case PetalBehaviourKind::None:
            return;
        case PetalBehaviourKind::Spikeball: {
            if(trigger!=PetalTrigger::Collision && trigger!=PetalTrigger::Break)return;
            const auto* flower=world.tryGet<Transform>(player);if(!flower)return;
            const auto realm=flower->realm;
            const auto* modifier=world.tryGet<PlayerModifiers>(player);
            const bool pinecone=config.id=="arctic_pinecone";
            const int count = spikeballNeedleCount(config);
            const double lifetime=pinecone?1.2:1.0;
            const double damage=stats.damage*(modifier?modifier->petalDamageScale:1.0)/count;
            const auto* ownerSide=world.tryGet<Faction>(player);const Faction side=ownerSide?*ownerSide:Faction{Team::Players,false};
            const ContentRegistry& art = activeRegistry_ ? *activeRegistry_ : content();
            const auto index=art.petalIndex("spikeball");
            for(int i=0;i<count;++i) {
                const double angle=kTau*i/count;Entity needle=world.create();
                world.add<ProjectileTag>(needle);world.add<Transform>(needle,Transform{at,angle,realm});
                world.add<Motion>(needle,Motion{Vec2::fromAngle(angle,1000)});world.add<Body>(needle,Body{2,1});
                world.add<Health>(needle,Health{effectStrength,effectStrength});world.add<Faction>(needle,side);world.add<HitCooldowns>(needle);
                Projectile shot;shot.owner=player;shot.creditTo=player;shot.damage=damage;shot.remainingDistance=1000*lifetime;
                shot.petalConfigIndex=index;shot.rarity=rarity;shot.lastPosition=at;
                world.add<Projectile>(needle,shot);world.add<Lifetime>(needle,Lifetime{lifetime});
                if (pinecone) world.add<PracticePetalSource>(needle, PracticePetalSource{art.petalIndex(config.id), rarity});
                Replicated art;art.kind=net::EntityKind::Projectile;art.typeIndex=index;art.rarity=rarity;
                world.add<Replicated>(needle,art);assignNetId(world,needle);
            }
            if(trigger==PetalTrigger::Collision && world.isAlive(petal))world.add<Dead>(petal,Dead{player});
            return;
        }
        case PetalBehaviourKind::Fractal:
            if(trigger==PetalTrigger::Collision || trigger==PetalTrigger::Break)
                strikeFractal(world,player,at,rarity,nowMillis,effectStrength);
            if(trigger==PetalTrigger::Collision && world.isAlive(petal))world.add<Dead>(petal,Dead{player});
            return;

        case PetalBehaviourKind::BloodLeaf: {
            if (trigger == PetalTrigger::Collision || trigger == PetalTrigger::Interval) return;
            if (guarded) {
                // `memory:player:extended`: the leaf only opens while the ring
                // is held out.
                const PlayerInput* input = world.tryGet<PlayerInput>(player);
                const bool extended = input != nullptr && input->current.attacking() &&
                                      !input->current.defending();
                if (!extended) return;
            }
            explodePetal(world, player, at, stats.size, 100.0, nowMillis);
            healFromBehaviour(world, player, -1.0, rarity, nowMillis);
            return;
        }

        case PetalBehaviourKind::Starfish: {
            if (stats.conditionalHealPerSecond > 0) return;
            if (trigger == PetalTrigger::Collision || trigger == PetalTrigger::Interval) return;
            if (guarded) {
                const Health* health = world.tryGet<Health>(player);
                if (health == nullptr || health->current >= kStarfishHealthThreshold) return;
            }
            healFromBehaviour(world, player, 25.0, rarity, nowMillis);
            return;
        }

        case PetalBehaviourKind::Bomb:
        case PetalBehaviourKind::CryoBomb:
        case PetalBehaviourKind::GasBomb:
        case PetalBehaviourKind::Nuke:
            if (trigger == PetalTrigger::Spawn || trigger == PetalTrigger::Interval) return;
            if (behaviour.kind == PetalBehaviourKind::CryoBomb) {
                const int tier = ladderIndex(rarity);
                const auto field = emitGroundEffect(world, player, at, GroundEffectKind::Cryo,
                    explosionTalentRadius(world,player,(config.blastRadiusPerTier > 0 ? config.blastRadiusPerTier : 50.0) * (tier + 1)), 0.0, 0.0, rarity, 0.20);
                if (auto* effect = world.tryGet<GroundEffect>(field))
                    effect->slowDurationMillis = cryoBombFreezeMillis(rarity, config.id == "magic_void_cryo_bomb");
                if (config.blastDamage > 0) {
                    const double radius = explosionTalentRadius(world, player, config.blastRadiusPerTier * (tier + 1));
                    emitDamageBurst(world, player, at, radius, config.blastDamage * referenceOffenseScale(config, rarity) * effectStrength, false, nowMillis, true);
                }
            } else if (behaviour.kind == PetalBehaviourKind::GasBomb) {
                const double radius = explosionTalentRadius(world, player, gasBombBaseRadius(config, rarity));
                emitDamageBurst(world, player, at, radius, gasBombBaseBlastDamage(config, rarity) * effectStrength,
                                false, nowMillis, true);
                const Entity gas = emitGroundEffect(world, player, at, GroundEffectKind::Poison,
                    radius, gasBombBasePoisonPerSecond(config, rarity) * effectStrength, 1.0, rarity, .20);
                auto& cloud = world.get<GroundEffect>(gas);
                cloud.poisonDurationMillis = kGasBombPoisonDurationMillis;
                if (config.id == "magic_gas_bomb") cloud.stackedDamageEmitter = gas;
            } else if (behaviour.kind == PetalBehaviourKind::Nuke) {
                const int tier = ladderIndex(rarity);
                const int mythic = ladderIndex(Rarity::Mythic);
                const double radius = 70.0 * (std::min(tier, mythic) + 1) +
                                      35.0 * std::max(0, tier - mythic);
                const double strength = (referenceOffenseScale(config,rarity)*effectStrength);
                emitDamageBurst(world, player, at, explosionTalentRadius(world,player,radius), 135.0 * strength, false, nowMillis, true);
                const int count = 3 + tier / 2;
                // More sub-blasts cover more ground without raising the total damage budget.
                const double subDamage = 75.0 * strength / count;
                for (int i = 0; i < count; ++i) {
                    const double angle = kTau * i / count;
                    const Vec2 centre = at + Vec2{std::cos(angle), std::sin(angle)} * (radius * 0.75);
                    emitDamageBurst(world, player, centre, explosionTalentRadius(world,player,radius * 0.5), subDamage, false,
                                    nowMillis + net::kTickMillis * (i + 1), true);
                }
            } else if (config.blastRadiusPerTier > 0.0) {
                if (rng_.chance(config.blastChance)) {
                    const double radius = explosionTalentRadius(world,player,config.blastRadiusPerTier * (1 + ladderIndex(rarity)));
                    emitDamageBurst(world, player, at, radius, config.blastDamage * (referenceOffenseScale(config,rarity)*effectStrength), false, nowMillis, true);
                }
            } else {
                explodePetal(world, player, at, stats.size * hyperAmount(technique, HyperTechnique::WideBlast),
                             kFallbackBombBlastDamage, nowMillis);
            }
            // Consumed by its own blast, which is what puts the slot on its
            // reload; the break effect above is guarded against firing again.
            if (trigger == PetalTrigger::Collision && world.isAlive(petal)) {
                world.add<Dead>(petal, Dead{player});
            }
            return;

        case PetalBehaviourKind::MagicBubbleBomb: {
            if (trigger != PetalTrigger::Collision) return;
            const auto* owner = world.tryGet<Transform>(player);
            if (!owner) return;
            const Realm realm = owner->realm;
            Vec2 outward = at - owner->position;
            if (outward.lengthSq() < 1e-12) outward = Vec2::fromAngle(owner->angle, 1.0);
            outward = outward.normalized();
            const bool magic = config.id == "magic_bubble_bomb";
            const double radius = explosionTalentRadius(world, player, bubbleBombBaseRadius(rarity, magic));
            const double damage = magic ? magicBubbleBombBaseDamage(rarity)
                                        : bubbleBombBaseDamage(rarity);
            emitDamageBurst(world, player, at, radius, damage * effectStrength, false, nowMillis, true);
            attractionGrid_.query(realm, at, radius, attractionCandidates_);
            for (const Entity mob : attractionCandidates_) {
                if (!world.isAlive(mob)) continue;
                if (!world.has<Motion>(mob) || world.has<Pet>(mob) ||
                    world.has<NpcTag>(mob) || world.has<Dead>(mob)) continue;
                const Vec2 away = world.get<Transform>(mob).position - at;
                const auto* body = world.tryGet<Body>(mob);
                const double reach = radius + (magic && body ? body->radius : 0.0);
                if (away.lengthSq() > reach * reach) continue;
                const double mass = bodyMass(body);
                // A direct centre hit still shoves the mob away from the flower.
                const Vec2 bearing = away.lengthSq() >= 1e-12 ? away.normalized() : outward;
                // Convert the reference multiplier to the local 100-unit impulse at mass one.
                const double shove = 100.0 * bubbleBombKnockbackScale(rarity, magic) / std::max(1.0, mass);
                const Vec2 impulse = bearing * shove;
                auto& pending = world.ensure<Knockback>(mob).impulse;
                if (impulse.lengthSq() > pending.lengthSq()) pending = impulse;
            }
            world.add<Dead>(petal, Dead{player});
            return;
        }

        case PetalBehaviourKind::FireBomb: {
            if (trigger == PetalTrigger::Spawn || trigger == PetalTrigger::Interval) return;
            const bool configuredBlast = config.blastRadiusPerTier > 0.0;
            const double radius = explosionTalentRadius(world,player,fireBombRadius(config, rarity));
            const double strength = (referenceOffenseScale(config,rarity)*effectStrength);
            if (configuredBlast) {
                emitDamageBurst(world, player, at, radius, config.blastDamage * strength,
                                false, nowMillis, true);
            } else {
                explodePetal(world, player, at, stats.size, 12.0, nowMillis);
            }
            const Entity field = emitGroundEffect(world, player, at, GroundEffectKind::Fire,
                radius, 0.0, 1.0, rarity, 0.20);
            if (auto* effect = world.tryGet<GroundEffect>(field)) {
                effect->burnPerSecond = fireBombBaseBurnRate(config) * strength;
                world.add<FireBombField>(field, {config.id == "magic_void_fire_bomb"});
            }
            if (trigger == PetalTrigger::Collision && world.isAlive(petal))
                world.add<Dead>(petal, Dead{player});
            return;
        }

        case PetalBehaviourKind::Shield: {
            if (trigger == PetalTrigger::Collision) return;
            // Flat, and neither rarity- nor talent-scaled. Tops up rather than
            // stacks, exactly as a second shell's burst does -- and never
            // lowers a bigger shield that is still up.
            ShieldState& shield = world.ensure<ShieldState>(player);
            shield.amount = std::max(shield.amount, kBehaviourShieldAmount);
            return;
        }

        case PetalBehaviourKind::Healing:
            if (trigger == PetalTrigger::Collision) return;
            healFromBehaviour(world, player, 20.0, rarity, nowMillis);
            return;

        case PetalBehaviourKind::TestExplosive:
            if (trigger == PetalTrigger::Collision) return;
            explodePetal(world, player, at, stats.size, 50.0, nowMillis);
            return;
    }
}

Entity PetalSystem::emitDamageBurst(World& world, Entity player, Vec2 at, double radius,
                                  double damage, bool lightning, double activatesAtMillis, bool showExplosion) {
    if (radius <= 0.0 || damage <= 0.0) return NULL_ENTITY;
    // An instantaneous area hit, expressed as a damage field that lives for a
    // single tick.
    //
    // The reference walks the mobs itself and damages each one, but the one
    // damage path here belongs to combat -- it is what credits the kill, pays
    // the bounty and raises the death -- and this system runs before it. So the
    // strike leaves behind exactly the thing combat already knows how to
    // resolve: a per-hit field, which carries the same "every non-pet mob whose
    // centre is inside, once" rule the strike and the blast both want. One and
    // a half ticks of life makes it fire on this tick's field pass and expire
    // on the next one's.
    //
    // The burst entity itself is deliberately NOT replicated: it is a poison
    // field standing in for an instant hit, and streaming it would draw a
    // purple cloud that is not there. What the client sees of a strike is the
    // Lightning event reportLightning sends, which describes the strike
    // itself.
    const Transform* ownerAt = world.tryGet<Transform>(player);
    const Entity burst = world.create();
    world.add<GroundEffectTag>(burst);
    world.add<Transform>(burst,
                         Transform{at, 0.0, ownerAt != nullptr ? ownerAt->realm : Realm::Overworld});
    world.add<GroundEffect>(burst, GroundEffect{GroundEffectKind::Poison, player, radius, 0.0,
                                                1.0, Rarity::Common, damage, 0.0});
    world.add<Lifetime>(burst, Lifetime{net::kTickSeconds * 1.5});
    // Nothing about the field changes -- same reach rule, same rim rule, same
    // one chip per victim. The tag says only that the number combat reports for
    // it is a strike's cyan rather than an ordinary hit's red.
    auto& field = world.get<GroundEffect>(burst);
    field.activatesAtMillis = activatesAtMillis;
    field.showExplosion = showExplosion;
    if (lightning) world.add<LightningBurst>(burst);
    return burst;
}

void PetalSystem::castMagicEye(World& world, const ContentRegistry& registry, Entity player,
                               const Loadout& loadout, double nowMillis) {
    const auto* state = world.tryGet<PetalSlotState>(player);
    const auto* mana = world.tryGet<ManaPool>(player);
    const auto* owner = world.tryGet<Transform>(player);
    if (!state || nowMillis < state->nextMagicEyeMillis || !mana || mana->current < 0.5 || !owner)
        return;

    const auto* tree = world.tryGet<PlayerSkillTree>(player);
    const int activeSlots = tree ? slotCountForPlayer(world, player, tree->skills) : kLoadoutActiveSlots;
    const auto index = registry.petalIndex("magic_eye");
    if (index == kInvalidIndex) return;
    const int slot = bestCopySlot(index, [&](int i) {
        return i < activeSlots ? equippedPetal(registry, loadout, i) : EquippedPetal{};
    });
    if (slot < 0) return;

    const auto eye = equippedPetal(registry, loadout, slot);
    const auto stats = equippedPetalStats(registry, eye);
    const auto* profile = hyperTechniqueInfo("magic_eye", eye.rarity, !samePetalTier(eye.rarity, eye.reloadRarity));
    const double reachScale = hyperAmount(profile, HyperTechnique::WideMagicEye);
    const int tier = std::min(rarityIndex(eye.rarity), rarityIndex(Rarity::Unique));
    const int targets = std::clamp(tier - 3, 1, 5);
    // Was half the pool per cast -- burned dry in two shots. A quarter
    // keeps the same conversion rate while leaving mana for other magic.
    const double spent = mana->current * kMagicEyeManaFraction;
    const double damage = spent * magicEyeDamagePerMana(eye.rarity);
    if (!strikeLightning(world, player, owner->position, damage, eye.rarity,
                         nowMillis, targets - 1, reachScale, true)) return;
    spendPetalMana(world, player, squads, spent);
    world.get<PetalSlotState>(player).nextMagicEyeMillis =
        nowMillis + std::max(1000.0, stats.reloadMillis);
}

void PetalSystem::strikeFractal(World& world, Entity player, Vec2 origin, Rarity rarity, double nowMillis, double combinationStrength) {
    const auto* flower=world.tryGet<Transform>(player);if(!flower)return;
    const Transform at{origin,0,flower->realm};
            const int depthLimit=static_cast<int>(std::floor(2+.3*ladderIndex(rarity)));
            const auto* modifiers=world.tryGet<PlayerModifiers>(player);
            const ContentRegistry& art = activeRegistry_ ? *activeRegistry_ : content();
            const double damage=fractalBaseLightningDamage(art.petal(art.petalIndex("fractal")),rarity)*combinationStrength*(modifiers?modifiers->petalDamageScale:1.0);
            struct Branch {Vec2 from;int depth;};
            std::vector<Branch> queue{{at.position,0}};
            std::vector<Entity> struck,candidates;
            mobs_->collect(candidates);
            npcs_->each([&](Entity npc, NpcTag&, Transform&, Body&, Faction&) {
                if (CombatSystem::isPracticeDummy(world, art, npc)) candidates.push_back(npc);
            });
            for(std::size_t next=0;next<queue.size();++next) {
                const auto node=queue[next];
                for(int branch=0;branch<(next==0?1:2);++branch) {
                    Entity target=NULL_ENTITY;double best=240.0*240.0;
                    for(Entity candidate:candidates) {
                        const auto* position=world.tryGet<Transform>(candidate);
                        if(!position || position->realm!=at.realm ||
                           std::find(struck.begin(),struck.end(),candidate)!=struck.end() ||
                           world.has<Pet>(candidate) || !CombatSystem::canHit(world,candidate,player,nowMillis))continue;
                        double gap=distanceSq(position->position,node.from);
                        if (next == 0) {
                            const double edge = std::max(0.0, std::sqrt(gap) - world.get<Body>(candidate).radius);
                            gap = edge * edge;
                        }
                        if(gap<best){best=gap;target=candidate;}
                    }
                    if(target==NULL_ENTITY)break;
                    struck.push_back(target);
                    const auto destination=world.get<Transform>(target).position;
                    const Entity burst=emitGroundEffect(world,player,destination,GroundEffectKind::Poison,
                        1.0,0.0,1.0,rarity,net::kTickSeconds*1.5,damage,0.0);
                    world.add<LightningBurst>(burst);
                    world.add<LightningTarget>(burst,LightningTarget{target,false,rarity});
                    if(events_)events_->lightning(node.from,240.0,at.realm,{destination},false,player);
                    if(node.depth<depthLimit)queue.push_back({destination,node.depth+1});
                }
            }

}

bool PetalSystem::strikeLightning(World& world, Entity player, Vec2 at, double damage,
                                  Rarity rarity, double nowMillis, int bounces, double reachScale,
                                  bool magicEye, Entity firstTarget,
                                  bool fromBattery, double burnPerSecond, bool multiHit, double poisonPerSecond,
                                  std::uint16_t practicePetal) {
    // A strike is a petal hitting something, so it is paid at the PETAL rate --
    // the steep effect table getDamageMultiplier() puts a puff, a pulse and a
    // shot on, not the gentle stat table a body slam takes. The reference hands
    // the raw stat over instead; that is a bug there, and it is the one thing
    // a fully talented flower could do that its Damage talent did not touch.
    //
    // Applied here rather than at each of the three callers, so the lightning
    // petal's strike, the cutter's and the battery's discharge cannot drift
    // apart: they are one strike with three triggers.
    const PlayerModifiers* modifiers = world.tryGet<PlayerModifiers>(player);
    const double scale = modifiers != nullptr ? modifiers->petalDamageScale : 1.0;
    // `damage` arrives already up the rarity ladder -- it is stats.damage, and
    // petalStats multiplied it. The fallback has not been anywhere, so it is
    // put on the SAME ladder here rather than landing a common's number on an
    // apex petal.
    const double base =
        damage > 0.0 ? damage : kLightningFallbackDamage * petalDamageScale(rarity);
    if (bounces >= 0) {
        const auto* ownerAt = world.tryGet<Transform>(player);
        const Realm realm = ownerAt ? ownerAt->realm : Realm::Overworld;
        std::vector<Entity> candidates, selected;
        mobs_->each([&](Entity e, MobTag&, Transform& t, Body&) {
            if (t.realm == realm && isStanding(world,e) && !world.has<Pet>(e) &&
                CombatSystem::canDamage(world, player, e)) candidates.push_back(e);
        });
        npcs_->each([&](Entity e, NpcTag&, Transform& t, Body&, Faction& f) {
            if (t.realm == realm && f.team != Team::Players && isStanding(world,e)) candidates.push_back(e);
        });
        if (firstTarget != NULL_ENTITY && bounces > 0) {
            for (const Entity e : playerList_) {
                const auto* target = world.tryGet<Transform>(e);
                if (target && target->realm == realm && world.has<Body>(e) && isStanding(world, e)) {
                    candidates.push_back(e);
                }
            }
        }
        // A refused hit cannot conduct the chain or spend a jump. In
        // particular, an invisible ghost or a non-solid decoration must not
        // beat the next target that the player can actually damage.
        candidates.erase(std::remove_if(candidates.begin(), candidates.end(), [&](Entity e) {
            return !CombatSystem::canHit(world, e, player, nowMillis);
        }), candidates.end());
        Vec2 from = at;
        double fromRadius = world.has<Body>(player) ? world.get<Body>(player).radius : 0.0;
        std::vector<Vec2> points;
        for (int hop = 0; hop <= bounces; ++hop) {
            Entity next = hop == 0 ? firstTarget : NULL_ENTITY;
            double best = kChainSearchRange * reachScale;
            if (next == NULL_ENTITY) for (Entity e : candidates) {
                if (!multiHit && std::find(selected.begin(),selected.end(),e) != selected.end()) continue;
                // Reach is between body edges: large touching mobs must chain too.
                const double gap = std::max(0.0, distance(from,world.get<Transform>(e).position) -
                    fromRadius - world.get<Body>(e).radius);
                if (gap < best) { next=e; best=gap; }
            }
            if (next==NULL_ENTITY) break;
            selected.push_back(next); from=world.get<Transform>(next).position; points.push_back(from);
            fromRadius=world.get<Body>(next).radius;
            if (hop == 0 && world.has<Dead>(next)) continue;
            const Entity burst=world.create(); world.add<GroundEffectTag>(burst);
            world.add<Transform>(burst,Transform{from,0,realm});
            world.add<GroundEffect>(burst,GroundEffect{GroundEffectKind::Poison,player,1.0,0.0,
                1.0,Rarity::Common,base*scale,0.0});
            world.add<Lifetime>(burst,Lifetime{net::kTickSeconds*1.5});
            world.add<LightningBurst>(burst);
            world.add<LightningTarget>(burst, LightningTarget{
                next, magicEye, rarity, fromBattery, burnPerSecond, poisonPerSecond});
        }
        if (events_ && !points.empty()) {
            const auto style = magicEye ? net::LightningMagicEye : 0;
            events_->lightning(at, kChainSearchRange * reachScale, realm, points, true, player, style);
        }
        return !points.empty();
    }
    const double radius = kLightningRadius * reachScale;
    const Entity burst = emitDamageBurst(world, player, at, radius, base * scale, true);
    if (burst != NULL_ENTITY && practicePetal != kNoPetal) {
        world.add<PracticePetalSource>(burst, PracticePetalSource{practicePetal, rarity});
    }
    reportLightning(world, player, at, radius);
    return true;
}

void PetalSystem::reportLightning(World& world, Entity player, Vec2 at, double radius) {
    if (events_ == nullptr) return;
    const Transform* ownerAt = world.tryGet<Transform>(player);
    const Realm realm = ownerAt != nullptr ? ownerAt->realm : Realm::Overworld;

    // The bolts are worked out HERE rather than left to the client, and they
    // are worked out AGAIN rather than read off the burst: the burst is a
    // damage field that combat resolves a tick later, by which time the mobs it
    // killed have been destroyed and the client has been told to forget them.
    // A bolt to a mob that is already gone is exactly the bolt the strike
    // should draw.
    //
    // Centres inside the disc, which is the STRICTER half of the field's own
    // rule: the field adds the victim's radius and so also catches a boss whose
    // edge alone is in reach. Erring this way means every arm drawn belongs to
    // a mob that was certainly hit, and the one it can miss is a body already
    // wider than the flash.
    collectMobsNear(world, realm, at, radius, mobScratch_);
    lightningTargets_.clear();
    lightningTargets_.reserve(mobScratch_.size());
    const auto* visuals = world.tryGet<PlayerVisuals>(player);
    for (const Entity mob : mobScratch_) {
        if (const auto* ghost = ghostBodyOrRing(world, mob);
            ghost && (!visuals || !visuals->canSeeGhost(ghost->rarity))) continue;
        const Transform* transform = world.tryGet<Transform>(mob);
        if (transform == nullptr) continue;
        lightningTargets_.push_back(transform->position);
    }
    if (lightningTargets_.empty()) return;

    // Drawn to the nearest of them when there are more than fit: the queue
    // trims (EventQueue::lightning).
    events_->lightning(at, radius, realm, lightningTargets_, false, player);
}

void PetalSystem::explodePetal(World& world, Entity player, Vec2 at, double petalSize,
                               double damage, double nowMillis) {
    auto& state = world.get<PetalSlotState>(player);
    if (nowMillis < state.nextExplosionMillis) return;
    state.nextExplosionMillis = nowMillis + kExplosionThrottleMillis;

    const double radius = explosionTalentRadius(world,player,petalSize * kExplosionRadiusPerSize);
    emitDamageBurst(world, player, at, radius, damage);

    // Knockback is dealt here rather than left to the field, because a field
    // has no direction to push along. Collected first: writing the impulse adds
    // a component, which moves the mob between archetypes. In the owner's
    // realm, as the burst itself is.
    const Transform* ownerAt = world.tryGet<Transform>(player);
    collectMobsNear(world, ownerAt != nullptr ? ownerAt->realm : Realm::Overworld, at, radius,
                    mobScratch_);
    for (const Entity mob : mobScratch_) {
        const Transform* transform = world.tryGet<Transform>(mob);
        if (transform == nullptr) continue;
        const Vec2 away = transform->position - at;
        if (away.lengthSq() <= 0.0) continue;   // exactly co-located: no direction to push along
        world.ensure<Knockback>(mob).impulse = away.normalized() * kExplosionKnockback;
    }
}

void PetalSystem::healFromBehaviour(World& world, Entity player, double amount, Rarity rarity,
                                    double nowMillis) {
    Health* health = world.tryGet<Health>(player);
    if (health == nullptr || !health->alive()) return;
    // A scripted `heal -1` is SELF-DAMAGE and must still land: the lockout
    // stops healing, it does not grant immunity to a petal that hurts its own
    // flower. Only the positive half is refused.
    if (amount > 0.0 && CombatSystem::healingBlocked(world, player, nowMillis)) return;
    const PlayerSkillTree* tree = world.tryGet<PlayerSkillTree>(player);
    const double talent = tree ? tree->skills.effectScale(SkillId::Medic) : 1.0;
    const double scaled = amount * std::pow(std::sqrt(3.0), ladderIndex(rarity)) * talent *
                          kBehaviourHealScale;
    if (scaled > 0.0) {
        CombatSystem::landHeal(world, player, *health, scaled, scaled);
    } else {
        health->current = std::min(health->max, health->current + scaled);
    }
    // A scripted `heal -1` is self-damage, and it stops one point short of
    // lethal: taking a flower to zero raises a death, and the death notice
    // belongs to the combat path this system cannot reach.
    if (health->current < 1.0) health->current = 1.0;
}

void PetalSystem::collectMobsNear(World& world, Realm realm, Vec2 at, double radius,
                                  std::vector<Entity>& out) {
    bindTo(world);
    out.clear();
    const double reachSq = radius * radius;
    mobs_->each([&](Entity e, MobTag&, Transform& transform, Body&) {
        if (transform.realm != realm) return;
        if (distanceSq(transform.position, at) <= reachSq) out.push_back(e);
    });
    npcs_->each([&](Entity e, NpcTag&, Transform& transform, Body&, Faction& faction) {
        if (faction.team == Team::Players || transform.realm != realm) return;
        if (distanceSq(transform.position, at) <= reachSq) out.push_back(e);
    });
}

bool PetalSystem::revivePlayerNear(World& world, Entity reviver, Realm realm, Vec2 at,
                                   double nowMillis, double reachScale, Entity onlyTarget) {
    const double range = kYggdrasilRevivalRange * reachScale;
    for (const Entity other : playerList_) {
        if (other == reviver || !world.isAlive(other) || (onlyTarget!=NULL_ENTITY && other!=onlyTarget)) continue;
        if(const auto* lock=world.tryGet<Unrevivable>(other);lock && lock->active(nowMillis))continue;
        if (!playerIsDown(world, other)) continue;
        const Transform* transform = world.tryGet<Transform>(other);
        if (transform == nullptr) continue;
        // A corpse at the same numbers on another map is not within reach of
        // anything.
        if (transform->realm != realm) continue;
        const double gap = distanceSq(transform->position, at);
        if (gap > range * range) continue;
        if (gap > kYggdrasilRevivalRange * kYggdrasilRevivalRange && terrain_ &&
            terrain_->segmentBlocked(at, transform->position, realm)) continue;
        if (revivalBlocked && revivalBlocked(other)) continue;
        Health* health = world.tryGet<Health>(other);
        if (health == nullptr) continue;
        health->current = health->max;
        health->invulnerableUntilMillis =
            nowMillis + kRespawnInvulnerabilitySeconds * 1000.0;
        world.ensure<ManaPool>(other).current = 0.0;
        // Written before the tag comes off: removing a component moves the
        // flower to another archetype and `health` goes with it.
        if (world.has<Dead>(other)) world.remove<Dead>(other);
        if (onPlayerRevived) onPlayerRevived(other, reviver);
        // One corpse per petal. The reference breaks out of its scan here, so a
        // yggdrasil carried through a pile raises one body per reload.
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// The flower's own aura
// ---------------------------------------------------------------------------

void PetalSystem::applyRaindropAura(World& world, const ContentRegistry& registry, Entity player,
                                    PetalSlotState& state, const Aggregate& aggregate,
                                    double nowMillis) {
    if (nowMillis < state.raindropReadyAtMillis) return;
    const Loadout* loadout = world.tryGet<Loadout>(player);
    const Transform* transform = world.tryGet<Transform>(player);
    if (loadout == nullptr || transform == nullptr) return;

    double bestDamage = 0;
    double bestRadius = 0;
    for (int i = 0; i < kLoadoutActiveSlots; ++i) {
        // A reloading raindrop projects nothing, as an on-cooldown one does not
        // in the reference.
        if (loadout->slots[static_cast<std::size_t>(i)].broken) continue;
        const EquippedPetal slot = equippedPetal(registry, *loadout, i);
        if (slot.empty()) continue;
        if (registry.petal(slot.configIndex).id != "raindrop") continue;
        // Maximised INDEPENDENTLY: a wide common raindrop next to a narrow
        // mythic one projects the common's reach at the mythic's damage.
        bestDamage = std::max(bestDamage,
                              registry.petalStats(slot.configIndex, slot.rarity).damage);
        bestRadius = std::max(bestRadius,
                              kRaindropAuraBaseRadius +
                                  ladderIndex(slot.rarity) * kRaindropAuraRadiusPerRarity);
    }
    if (bestDamage <= 0.0 || bestRadius <= 0.0) return;

    // Armed before the pulse: emitting creates an entity, and nothing after
    // this line may depend on the flower's columns staying put.
    state.raindropReadyAtMillis = nowMillis + kRaindropAuraDamageIntervalMillis;
    emitDamageBurst(world, player, transform->position, bestRadius,
                    bestDamage * aggregate.modifiers.petalDamageScale);
}

void PetalSystem::strikeWornLightning(World& world, const ContentRegistry& registry,
                                      Entity player, double nowMillis) {
    PetalSlotState* state = world.tryGet<PetalSlotState>(player);
    if (state == nullptr || nowMillis < state->nextLightningMillis) return;
    const Loadout* loadout = world.tryGet<Loadout>(player);
    const Transform* transform = world.tryGet<Transform>(player);
    if (loadout == nullptr || transform == nullptr) return;

    // The strongest blade strikes, once. The cutter is worn rather than spawned
    // -- there is no ring instance to hang a timer off -- so the loadout is
    // what drives this, and the flower's own limiter is what paces it.
    double damage = 0;
    // The tier that produced `damage`, carried along so a cutter with no damage
    // stat at all falls back onto the ladder at its OWN tier rather than at
    // common's.
    Rarity tier = Rarity::Common;
    bool worn = false;
    for (int i = 0; i < kLoadoutActiveSlots; ++i) {
        const EquippedPetal slot = equippedPetal(registry, *loadout, i);
        if (slot.empty()) continue;
        if (registry.petal(slot.configIndex).id != "lightning_cutter") continue;
        worn = true;
        damage = std::max(damage, registry.petalStats(slot.configIndex, slot.rarity).damage);
        // Maximised independently of the damage, as the raindrop aura maximises
        // its reach: two cutters are one strike, and it is thrown at the best
        // of everything the flower is wearing.
        if (petalRank(slot.rarity) > petalRank(tier)) tier = slot.rarity;
    }
    if (!worn) return;

    // Armed before the strike: emitting creates an entity, and nothing after
    // this line may depend on the flower's columns staying put.
    state->nextLightningMillis = nowMillis + kLightningCutterIntervalMillis;
    strikeLightning(world, player, transform->position, damage, tier, nowMillis);
}

void PetalSystem::strikeBatteries(World& world, const ContentRegistry& registry, Entity player,
                                  double nowMillis) {
    auto* state = world.tryGet<PetalSlotState>(player);
    const auto* health = world.tryGet<Health>(player);
    if (!state || !health) return;
    if (state->batteryHurtSerial != health->directHurtSerial) {
        state->batteryHurtSerial = health->directHurtSerial;
        // Keep one recent hit through the per-charge cooldown. A newly
        // loaded battery starts at the owner's current serial and cannot
        // spend a hit taken before it arrived.
        state->batteryRetryUntilMillis = nowMillis + kBatteryStrikeIntervalMillis;
    }
    if (state->batteryRetryUntilMillis <= 0.0 || nowMillis > state->batteryRetryUntilMillis)
        return;
    const auto serial = state->batteryHurtSerial;
    const Entity attacker = health->directHurtPlayer;
    const auto* loadout = world.tryGet<Loadout>(player);
    const auto* transform = world.tryGet<Transform>(player);
    const auto* body = world.tryGet<Body>(player);
    if (!loadout || !transform || !body) return;
    const Vec2 at = transform->position;
    const Realm realm = transform->realm;
    const double bodyRadius = body->radius;

    batteryList_.clear();
    bool waiting = false;
    for (const Entity petal : loadout->spawned) {
        const auto* instance = world.tryGet<PetalInstance>(petal);
        if (!instance || instance->charges == 0 || instance->batteryDischargedFor == serial ||
            world.has<Dead>(petal)) continue;
        if (nowMillis < instance->nextChargeMillis) {
            waiting = true;
            continue;
        }
        batteryList_.push_back(petal);
    }

    for (const Entity petal : batteryList_) {
        const auto* instance = world.tryGet<PetalInstance>(petal);
        const auto rarity = instance->rarity;
        const auto stats = registry.petalStats(instance->configIndex, rarity);
        const auto slot = instance->slot;
        const auto sub = instance->subIndex;
        const auto* technique = hyperTechniqueInfo("battery", rarity, instance->mimicked);
        const double reachScale = hyperAmount(technique, HyperTechnique::WideArc);
        const auto* attackerAt = world.tryGet<Transform>(attacker);
        const auto* attackerBody = world.tryGet<Body>(attacker);
        const bool retaliate = attackerAt && attackerBody && attackerAt->realm == realm &&
            distance(at, attackerAt->position) < 240.0 * reachScale + bodyRadius + attackerBody->radius &&
            CombatSystem::canHit(world, attacker, player, nowMillis);
        if (!strikeLightning(world, player, at, stats.lightningDamagePerHit, rarity,
                             nowMillis, retaliate ? 0 : stats.lightningBounces, reachScale, false,
                             retaliate ? attacker : NULL_ENTITY, true)) {
            waiting = true;
            continue;
        }
        auto& live = world.get<PetalInstance>(petal);
        live.batteryDischargedFor = serial;
        live.nextChargeMillis = nowMillis + kBatteryStrikeIntervalMillis;
        if (slot < kLoadoutActiveSlots) {
            auto& gauge = world.get<PetalSlotState>(player).slots[slot];
            if (gauge.counter > 0.0 && gauge.count > 0) {
                --gauge.counter;
                gauge.healthFraction = gauge.counter / (kBatteryCharges * gauge.count);
            }
        }
        if (--live.charges == 0) spendPetal(world, registry, player, petal, slot, sub, stats, nowMillis);
    }
    if (!waiting) world.get<PetalSlotState>(player).batteryRetryUntilMillis = 0.0;
}

void PetalSystem::dischargeCapacitors(World& world, const ContentRegistry& registry,
                                      Entity player, double nowMillis, double dt) {
    const Loadout* loadout = world.tryGet<Loadout>(player);
    if (loadout == nullptr) return;

    // Snapshotted for the reason the batteries are: a strike creates entities,
    // and the loadout's own list must not be walked while that happens.
    capacitorList_.clear();
    for (const Entity petal : loadout->spawned) {
        const PetalInstance* instance = world.tryGet<PetalInstance>(petal);
        if (instance == nullptr || world.has<Dead>(petal)) continue;
        if (registry.petal(instance->configIndex).id != "capacitor") continue;
        capacitorList_.push_back(petal);
    }
    if (capacitorList_.empty()) return;

    for (const Entity petal : capacitorList_) {
        PetalInstance* instance = world.tryGet<PetalInstance>(petal);
        const Transform* transform = world.tryGet<Transform>(petal);
        if (instance == nullptr || transform == nullptr) continue;
        const Rarity rarity = instance->rarity;
        const PetalStats stats = registry.petalStats(instance->configIndex, rarity);
        const Vec2 at = transform->position;

        const bool touching = touchesGridMob(world, transform->realm, at, stats.radius);
        if (touching) instance->contactMillis += dt * 1000.0;
        // Thirty ticks of 1000/30 ms can sum to a hair under a second in
        // floating point, so the window closes with a tolerance rather than
        // running a tick long.
        const bool windowOver = instance->contactMillis >= kCapacitorWindowMillis - 1e-6;
        if (instance->contactMillis <= 0.0 || (touching && !windowOver)) continue;

        // Everything the strike needs is read and the clock is reset BEFORE it
        // is thrown, because the strike creates entities and nothing past this
        // point may reach back through `instance`.
        const double charge =
            std::min(instance->contactMillis * kCapacitorChargePerMillis, kCapacitorChargeLimit);
        instance->contactMillis = 0.0;
        const auto* modifiers = world.tryGet<PlayerModifiers>(player);
        const double setScale = modifiers ? computerDamageScale(modifiers->computerParts[petalTier(rarity)]) : 1.0;
        const auto* technique = hyperTechniqueInfo("capacitor", rarity, instance->mimicked);
        const double reach = !touching && charge < kCapacitorChargeLimit - 1e-6 &&
            hyperDefending(world, player) ? hyperAmount(technique, HyperTechnique::CapacitorRelease) : 1.0;
        strikeLightning(world, player, at, charge * petalDamageScale(rarity) * setScale,
                        rarity, nowMillis, -1, reach, false, NULL_ENTITY, false, 0.0, false, 0.0,
                        instance->configIndex);
    }
}

bool PetalSystem::touchesGridMob(World& world, Realm realm, Vec2 at, double radius,
                               bool includeDeadNpcs, bool bubbleBomb) {
    // Wild mobs stay in place during this phase. An earlier petal can kill
    // one, so validate live eligibility after querying the frozen grid.
    attractionGrid_.query(realm, at, radius, attractionCandidates_);
    for (const Entity mob : attractionCandidates_) {
        if (!world.isAlive(mob)) continue;
        if (bubbleBomb && (world.has<Pet>(mob) || world.has<NpcTag>(mob))) continue;
        if (world.has<Dead>(mob) && !(includeDeadNpcs && world.has<NpcTag>(mob))) continue;
        const Transform* transform = world.tryGet<Transform>(mob);
        const Body* body = world.tryGet<Body>(mob);
        if (transform == nullptr || body == nullptr) continue;
        const double reach = radius + body->radius;
        const double gap = distanceSq(transform->position, at);
        if (gap < reach * reach) return true;
    }
    return false;
}

double PetalSystem::compassBearing(World& world, const ContentRegistry& registry,
                                   PetalInstance& compass, Vec2 at, Entity player, Realm realm,
                                   double fallback, double nowMillis) {
    const double wobble =
        kCompassWobble * std::sin((nowMillis - compass.spawnedAtMillis) * kCompassWobbleRate);
    const auto* owner = world.tryGet<Transform>(player);
    const Vec2 origin = owner ? owner->position : at;
    const auto eligible = [&](Entity mob, const Transform& transform) {
        if (transform.realm != realm || !isStanding(world, mob) || world.has<Pet>(mob) ||
            world.has<NpcTag>(mob) || world.has<Intangible>(mob)) return false;
        const auto* type = world.tryGet<MobType>(mob);
        const auto* faction = world.tryGet<Faction>(mob);
        return type && (type->rarity == Rarity::Apex || type->rarity == Rarity::Ascendant) &&
               (!faction || faction->team != Team::Players);
    };

    const Entity held = compass.compassTarget;
    const auto* target = held != NULL_ENTITY ? world.tryGet<Transform>(held) : nullptr;
    const bool lostTarget = held != NULL_ENTITY && (!target || !eligible(held, *target));
    if (lostTarget || nowMillis >= compass.compassScanAtMillis) {
        compass.compassScanAtMillis = nowMillis + kCompassScanIntervalMillis;
        compass.compassTarget = NULL_ENTITY;
        double nearest = std::numeric_limits<double>::infinity();
        mobs_->each([&](Entity mob, MobTag&, Transform& transform, Body&) {
            if (!eligible(mob, transform)) return;
            const double gap = distanceSq(origin, transform.position);
            if (gap >= nearest) return;
            nearest = gap;
            compass.compassTarget = mob;
        });
        target = compass.compassTarget != NULL_ENTITY
            ? world.tryGet<Transform>(compass.compassTarget) : nullptr;
    }
    const Vec2* goal = target ? &target->position : nullptr;
    if (spawning) {
        // Share the population scan across all compasses on a map. Between scans only
        // the short list of already encountered sleeping bosses needs a distance check.
        auto& sites = sleepingCompassSites_[realm];
        if (nowMillis >= sites.refreshAtMillis) {
            spawning->sleepingCompassSites(realm, registry, sites.positions);
            sites.refreshAtMillis = nowMillis + kCompassScanIntervalMillis;
        }
        double nearest = goal ? distanceSq(origin, *goal) : std::numeric_limits<double>::infinity();
        for (const Vec2& site : sites.positions) {
            const double gap = distanceSq(origin, site);
            if (gap < nearest) {
                nearest = gap;
                goal = &site;
            }
        }
    }
    if (goal) {
        const Vec2 toward = *goal - at;
        if (toward.lengthSq() > 1e-9) return wrapAngle(toward.angle() + wobble);
    }
    const auto* input = world.tryGet<PlayerInput>(player);
    return wrapAngle((input ? input->current.aimAngle : fallback) + kPi + wobble);
}

void PetalSystem::recoverDistantPets(World& world, Entity player, std::uint16_t meteorMob) {
    auto* state = world.tryGet<PetalSlotState>(player);
    const auto* owner = world.tryGet<Transform>(player);
    if (!state || !owner) return;
    const auto* ownerBody = world.tryGet<Body>(player);
    for (const auto& slot : state->slots) for (const Entity pet : slot.pets) {
        if (!isStanding(world, pet)) continue;
        auto* ai = world.tryGet<MobAi>(pet);
        auto* at = world.tryGet<Transform>(pet);
        const auto* body = world.tryGet<Body>(pet);
        if (!ai || !at) continue;
        // Sandstorms use their leash within a map. Only the realm-transfer
        // recovery can take them through a portal with their owner.
        if (ai->kind == AiKind::Sandstorm && at->realm == owner->realm) continue;
        const auto* type = world.tryGet<MobType>(pet);
        // Meteors cannot walk back to their owner when they fall behind.
        const bool isMeteor = type && meteorMob != kInvalidIndex && type->configIndex == meteorMob;
        const double recallDistance = isMeteor ? kPetFollowDistance : kPetRecallDistance;
        if (!ai->petRecall && at->realm == owner->realm &&
            distanceSq(at->position, owner->position) <= recallDistance * recallDistance) continue;
        const double radius = body ? body->radius : kMobWallRadius;
        const double ownerRadius = ownerBody ? ownerBody->radius : kPlayerBaseRadius;
        const auto occupiedByOwnedPet = [&](Vec2 candidate) {
            for (const auto& otherSlot : state->slots) {
                for (const Entity other : otherSlot.pets) {
                    if (other == pet || !isStanding(world, other)) continue;
                    const auto* otherAt = world.tryGet<Transform>(other);
                    const auto* otherBody = world.tryGet<Body>(other);
                    if (!otherAt || !otherBody || otherAt->realm != owner->realm) continue;
                    const double clearance = radius + otherBody->radius;
                    if (distanceSq(candidate, otherAt->position) < clearance * clearance) return true;
                }
            }
            return false;
        };
        // Keep the pet on the side it approached from; a blocked bearing can
        // still use either neighbouring sector. Never privilege world-right.
        const Vec2 previousOffset = at->position - owner->position;
        const double bearing = at->realm == owner->realm &&
            std::isfinite(previousOffset.x) && std::isfinite(previousOffset.y) &&
            previousOffset.lengthSq() > 1e-8 ? previousOffset.angle() : owner->angle;
        const auto findLanding = [&](double wallRadius) -> std::optional<Vec2> {
            const double separation = ownerRadius + wallRadius + 12.0;
            for (int ring = 0; ring < 3; ++ring) for (int i = 0; i < 16; ++i) {
                const Vec2 candidate = owner->position +
                    Vec2::fromAngle(bearing + kPi / 8.0 *
                        (i == 0 ? 0 : ((i + 1) / 2) * (i % 2 ? 1 : -1)),
                        separation + ring * 100.0);
                if (terrain_ && (terrain_->outside(candidate, owner->realm) ||
                    distanceSq(candidate, terrain_->clampInside(candidate, wallRadius, owner->realm)) > 1e-8 ||
                    terrain_->blocked(candidate, owner->realm) ||
                    terrain_->segmentBlocked(owner->position, candidate, owner->realm))) continue;
                if (terrain_) {
                    const auto wall = terrain_->resolveWall(candidate, wallRadius, owner->realm);
                    if (wall.collided || wall.unresolved) continue;
                }
                // Earlier recalls in this tick already occupy their new positions.
                if (!occupiedByOwnedPet(candidate)) return candidate;
            }
            return std::nullopt;
        };
        auto destination = findLanding(radius);
        // Large pets already walk narrow passages on this hull. Keep full-body
        // separation from other pets, while allowing their art to extend over walls.
        if (!destination && terrain_ && radius > kMobWallRadius) {
            destination = findLanding(kMobWallRadius);
        }
        // A portal can land the owner in a pocket that fits the storm's
        // movement hull but has no space on the surrounding rings. As on its
        // first summon, a sandstorm can enter at the owner's feet.
        if (!destination && terrain_ && ai->kind == AiKind::Sandstorm &&
            !terrain_->outside(owner->position, owner->realm) &&
            !terrain_->blocked(owner->position, owner->realm)) {
            const double wallRadius = std::min(radius, kMobWallRadius);
            const auto wall = terrain_->resolveWall(owner->position, wallRadius, owner->realm);
            if (!wall.collided && !wall.unresolved &&
                distanceSq(owner->position, terrain_->clampInside(owner->position, wallRadius, owner->realm)) <= 1e-8)
                destination = owner->position;
        }
        if (!destination) continue;
        at->position = *destination; at->realm = owner->realm;
        ai->target = NULL_ENTITY; ai->petRecall = false; ai->petReturning = false;
        ai->crabPhase = CrabPhase::None;
        if (auto* motion = world.tryGet<Motion>(pet)) motion->velocity = {};
        if (auto* knockback = world.tryGet<Knockback>(pet)) {
            knockback->impulse = {}; knockback->carry = {};
        }
    }
}

Vec2 PetalSystem::loosePetalRestPoint(World& world, Entity player, const Transform& owner,
                                      double radius, double placementScale) const {
    const Body* ownerBody = world.tryGet<Body>(player);
    const double ownerRadius = ownerBody != nullptr ? ownerBody->radius : kPlayerBaseRadius;
    const double reach = (ownerRadius + radius + kLoosePetalSpawnGap) * placementScale;
    const Vec2 preferred = owner.position - Vec2::fromAngle(owner.angle, reach);
    if (terrain_ == nullptr) return preferred;

    // A clear circle on the far side of a wall is still unreachable from
    // the flower. Try beside the flower before falling back to its position.
    const auto resolved = [&](Vec2 point) {
        return terrain_->clampInside(terrain_->resolveCircle(point, radius, owner.realm),
                                     radius, owner.realm);
    };
    const auto reachable = [&](Vec2 point) {
        if ((point - owner.position).length() > reach + 1e-6) return false;
        const auto wall = terrain_->resolveWall(point, radius, owner.realm);
        return !wall.collided && !wall.unresolved &&
               !terrain_->segmentBlocked(owner.position, point, owner.realm);
    };
    const Vec2 adjusted = resolved(preferred);
    if (reachable(adjusted)) return adjusted;
    for (const double offset : {1.0, -1.0, 2.0, -2.0, 3.0, -3.0, 4.0}) {
        const Vec2 beside = resolved(owner.position -
            Vec2::fromAngle(owner.angle + offset * (kTau / 8.0), reach));
        if (reachable(beside)) return beside;
    }
    const Vec2 nearOwner = resolved(owner.position);
    return reachable(nearOwner) ? nearOwner : owner.position;
}

void PetalSystem::carryLoosePetalsAcrossRealms(World& world, Entity player) {
    const Loadout* loadout = world.tryGet<Loadout>(player);
    const Transform* ownerTransform = world.tryGet<Transform>(player);
    if (loadout == nullptr || ownerTransform == nullptr) return;
    // Distance is deliberately NOT a reason to touch it: a wax stays wherever
    // it was left on its map, however far its flower walks (the user's rule).
    // Only a slab its flower can never get back to is moved -- one in another
    // realm, or at a coordinate that is not a place at all.
    for (const Entity petal : loadout->spawned) {
        if (!world.has<LoosePetal>(petal) || world.has<Dead>(petal)) continue;
        Transform* transform = world.tryGet<Transform>(petal);
        if (transform == nullptr) continue;
        const bool stranded = transform->realm != ownerTransform->realm ||
                              !std::isfinite(transform->position.x) ||
                              !std::isfinite(transform->position.y);
        if (!stranded) continue;
        const Body* body = world.tryGet<Body>(petal);
        transform->realm = ownerTransform->realm;
        transform->position =
            loosePetalRestPoint(world, player, *ownerTransform, body != nullptr ? body->radius : 0.0);
        // A moon still coasting on a pop arrives standing, as the flower does
        // off a teleporter -- and the ring it anchors is laid out around where
        // it landed from this tick on, not flown in from the realm it left.
        if (Motion* motion = world.tryGet<Motion>(petal)) motion->velocity = Vec2{};
        if (world.has<RingAnchor>(petal)) {
            if (PetalSlotState* state = world.tryGet<PetalSlotState>(player)) {
                state->ringCentreValid = false;
            }
        }
    }
}

void PetalSystem::reloadEggForPet(World& world, const ContentRegistry& registry,
                                  PetalSlotState& state, Loadout& loadout, std::uint8_t hatchedBy,
                                  std::uint16_t mobIndex, double reloadScale, double nowMillis) {
    if (mobIndex == kInvalidIndex || hatchedBy >= kLoadoutActiveSlots) return;
    // The egg the pet was filed under, and only that one: eggs of one type
    // stack, so a second stick's pair is no business of the first stick's.
    // Nothing is charged when that slot is already reloading, or no longer
    // holds an egg of this mob -- a cracked flower's squad, or a queen's
    // soldiers, cost the ring nothing at all.
    const int i = hatchedBy;
    const auto index = static_cast<std::size_t>(i);
    LoadoutSlot& slot = loadout.slots[index];
    if (slot.empty() || slot.broken) return;
    const EquippedPetal equipped = equippedPetal(registry, loadout, i);
    if (registry.petal(equipped.configIndex).petMobIndex != mobIndex) return;

    const PetalStats stats = equippedPetalStats(registry, equipped);
    const double reload = reloadMillisFor(stats, reloadScale);
    PetalSlotState::Slot& slotState = state.slots[index];
    destroySlotPetals(world, loadout, hatchedBy);
    // Not "the cluster was just destroyed": left set, the fold at the top
    // of the next tick would charge every missing instance to the shared
    // pool and break a slot that is already serving its reload.
    slotState.populated = false;
    if (slotState.independent) {
        for (double& ready : slotState.instanceReadyAtMillis) ready = nowMillis + reload;
    }
    slot.broken = true;
    slot.reloadReadyAtMillis = nowMillis + reload;
}

bool PetalSystem::maintainPets(World& world, const ContentRegistry& registry, Entity player,
                               std::uint8_t slot, const PetalConfig& config, Rarity rarity,
                               PetalSlotState& state) {
    PetalSlotState::Slot& slotState = state.slots[static_cast<std::size_t>(slot)];
    std::size_t kept = 0;
    for (const Entity pet : slotState.pets) {
        if (world.isAlive(pet) && !world.has<Dead>(pet)) slotState.pets[kept++] = pet;
    }
    slotState.pets.resize(kept);

    // The EQUIPPED petal's rarity is the pet's tier. `petMobRarity` is written
    // in the JSON but no spawn path in the reference reads it, and taking it
    // instead pinned every summon to common: mob stats scale by 3 per tier, so
    // an egg above common was worth nothing.
    const auto* tree = world.tryGet<PlayerSkillTree>(player);
    const int wanted = configuredSummonCount(config, rarity, tree ? &tree->skills : nullptr, slot);
    const Rarity petRarity = config.petSummonTiers || apexEggHatchesHyper(config, rarity)
        ? configuredSummonStatsRarity(config, rarity) : rarity;
    if (wanted <= 0) return true;

    // Counted per SLOT: eggs of one type stack, so a second stick hatches a
    // pair of its own beside the first one's. The reference counts per mob
    // type across the owner, which made every egg past the first dead weight;
    // the entity cap (kMaxPetEntitiesPerPlayer) is what bounds a full row.
    const int current = countPetsOfType(world, state, slot, config.petMobIndex);
    if (current >= wanted) return true;
    // A squad the cap cut short stays as it is: rebuilding it would recall
    // and re-hatch the same few every tick, since the cap is what is missing,
    // not the pets.
    const int room = kMaxPetEntitiesPerPlayer - (countOwnedPets(world, state) - current);
    if (room <= current) return false;

    const Transform* ownerTransform = world.tryGet<Transform>(player);
    if (!ownerTransform) return false;
    const Vec2 ownerPosition = ownerTransform->position;

    // Replace only missing hatchlings. Recalling surviving siblings whenever
    // one dies made Hyper eggs visibly reset the whole brood on every hatch.
    const int missing = std::min(wanted - current, room - current);
    // Offset the Hyper promotion factor to preserve the existing contact damage
    // and health budget.
    double strength = configuredSummonStrength(config, rarity, tree ? &tree->skills : nullptr, slot);
    const auto* modifiers = world.tryGet<PlayerModifiers>(player);
    const int eggTier = petalTier(rarity);
    const Rarity hatchTier = petalGameplayRarity(petRarity);
    const Rarity mutation = hatchTier == Rarity::Apex ? Rarity::Ascendant : upgradeRarity(hatchTier);
    // DNA applies to eggs at its own tier or below. Mutate the actual
    // hatchling, including eggs whose normal summon is one tier lower.
    const bool egg = petalIsEgg(config);
    if (egg && modifiers && hatchTier == Rarity::Ascendant) {
        const int copies = std::min<int>(modifiers->eggMutationSources[petalTier(Rarity::Ascendant)],
                                         kApexDnaStrengthMaxSources);
        strength *= 1.0 + kApexDnaStrengthPerSource * copies;
    }
    const bool canTwin = egg && modifiers && modifiers->twinHatchTier >= eggTier;
    const double mutationChance = egg && modifiers && mutation != hatchTier
        ? dnaMutationChance(modifiers->eggMutationSources[eggTier], modifiers->luck)
        : 0.0;
    const auto hatch = [&](int count) {
        if (mutationChance == 0.0)
            return summonPets(world, registry, player, slot, config.petMobIndex, petRarity,
                              count, ownerPosition, state, strength);
        int spawned = 0;
        for (int i = 0; i < count; ++i) {
            const Rarity tier = rng_.chance(mutationChance) ? mutation : petRarity;
            spawned += summonPets(world, registry, player, slot, config.petMobIndex, tier,
                                  1, ownerPosition, state, strength);
        }
        return spawned;
    };
    const int ordinary = hatch(missing);
    const double twinCost = 3.0 * petalManaScale(rarity);
    if (canTwin && ordinary > 0 && current + ordinary < room &&
        canAffordMana(world, player, squads, twinCost) && rng_.chance(.10) &&
        hatch(std::min(ordinary, room - current - ordinary)) > 0)
        spendPetalMana(world, player, squads, twinCost);
    return ordinary > 0;
}

int PetalSystem::countPetsOfType(World& world, const PetalSlotState& state, std::uint8_t slot,
                                 std::uint16_t mobIndex) {
    if (mobIndex == kInvalidIndex) return 0;
    int count = 0;
    for (const Entity pet : state.slots[static_cast<std::size_t>(slot)].pets) {
        if (!world.isAlive(pet) || world.has<Dead>(pet) || isTimedPet(world, pet)) continue;
        const MobType* type = world.tryGet<MobType>(pet);
        if (type != nullptr && type->configIndex == mobIndex) ++count;
    }
    return count;
}

int PetalSystem::countOwnedPets(World& world, const PetalSlotState& state, bool crownSummons) {
    int count = 0;
    for (const PetalSlotState::Slot& slot : state.slots) {
        for (const Entity pet : slot.pets) {
            if (!world.isAlive(pet) || world.has<Dead>(pet)) continue;
            const auto* summon = world.tryGet<Pet>(pet);
            if (summon && summon->crownSummon == crownSummons) ++count;
        }
    }
    return count;
}

void PetalSystem::recallPetsOfType(World& world, PetalSlotState& state, std::uint8_t slot,
                                   std::uint16_t mobIndex) {
    if (mobIndex == kInvalidIndex) return;
    std::vector<Entity>& pets = state.slots[static_cast<std::size_t>(slot)].pets;
    // A magic stick's storms outlive a stick's squad being replaced: they were
    // paid for one at a time and run out on their own clock.
    const auto recalled = [&](Entity pet) {
        const MobType* type = world.tryGet<MobType>(pet);
        return type != nullptr && type->configIndex == mobIndex && !isTimedPet(world, pet);
    };
    // A recalled centipede's body goes with its head, in the same pass, so
    // the replacement is not held back by a body still counted to the cap.
    const auto bodyOfRecalled = [&](Entity pet) {
        const BodySegment* segment = world.tryGet<BodySegment>(pet);
        return segment != nullptr && segment->chainHead != pet &&
               world.isAlive(segment->chainHead) && recalled(segment->chainHead);
    };
    std::vector<Entity> doomed;
    std::size_t kept = 0;
    for (std::size_t i = 0; i < pets.size(); ++i) {
        const Entity pet = pets[i];
        // A summon the world has already reaped leaves its handle behind.
        // Dropping it here is the only prune a slot whose petal summons
        // nothing itself -- the flower's -- ever gets.
        if (!world.isAlive(pet)) continue;
        if (recalled(pet) || bodyOfRecalled(pet)) {
            doomed.push_back(pet);
            continue;
        }
        pets[kept++] = pet;
    }
    pets.resize(kept);
    // Destroyed after the walk, heads last, so every body could still find
    // its head above. Destroyed, not marked Dead: a recalled summon has not
    // been killed, so it must not raise a death event or drop anything.
    std::stable_partition(doomed.begin(), doomed.end(),
                          [&](Entity pet) { return !recalled(pet); });
    for (const Entity pet : doomed) world.destroy(pet);
}

void PetalSystem::summonTimedPets(World& world, const ContentRegistry& registry, Entity player,
                                  std::uint8_t slot, const PetalConfig& config,
                                  const PetalStats& stats, Rarity rarity, PetalSlotState& state,
                                  double nowMillis) {
    const Transform* ownerTransform = world.tryGet<Transform>(player);
    if (ownerTransform == nullptr) return;
    int room = kMaxPetEntitiesPerPlayer - countOwnedPets(world, state);
    if (room <= 0) return;
    const double manaCost = stats.petManaCost * magicGoldenLeafManaScale(world, registry, player);
    if (config.id == "magic_stick") {
        // Permanent sandstorms from either stick take priority over temporary casts.
        for (std::size_t i = 0; i < state.slots.size(); ++i) {
            const auto& source = state.slots[i];
            if (source.configIndex >= registry.petalCount()) continue;
            const auto& stick = registry.petal(source.configIndex);
            if (!isPermanentSandstormStick(stick)) continue;
            const int missing = summonSquadSize(stick.petCount, source.rarity) -
                countPetsOfType(world, state, static_cast<std::uint8_t>(i), stick.petMobIndex);
            room -= std::max(0, missing);
        }
    }
    int count = std::min(room, configuredSummonCount(config, rarity, nullptr, slot));
    if (config.id=="magic_wand") {
        // One shared allowance across all wands. Only visit this owner's cached summons.
        int freeWandPets = 3;
        for (const auto& source : state.slots) {
            if (source.pets.empty() || source.configIndex >= registry.petalCount() ||
                registry.petal(source.configIndex).id != "magic_wand") continue;
            for (const Entity e : source.pets)
                if (world.tryGet<Pet>(e) && --freeWandPets == 0) return;
        }
        count=std::min({room,freeWandPets,1+static_cast<int>(rng_.below(3))});
    }
    if (count <= 0) return;
    if (!canAffordMana(world, player, squads, manaCost)) {
        if (onTimedSummonManaShortage) onTimedSummonManaShortage(player);
        return;
    }

    const auto summonRarity = configuredSummonStatsRarity(config, rarity);
    if (config.id=="magic_wand") {
        const auto origin=ownerTransform->position;
        static constexpr const char* pool[]={"bee","ladybug","soldier_ant","hornet"};
        for (int i=0;i<count && canAffordMana(world,player,squads,manaCost);++i) {
            const auto mob=registry.mobIndex(pool[rng_.below(std::size(pool))]);
            if (mob!=kInvalidIndex && summonPets(world,registry,player,slot,mob,summonRarity,1,
                origin,state,strengthBoost(rarity),nowMillis+config.petLifetimeMillis)>0)
                spendPetalMana(world,player,squads,manaCost);
        }
        return;
    }
    const int spawned = summonPets(world, registry, player, slot, config.petMobIndex, summonRarity,
                                   count, ownerTransform->position, state,
                                   strengthBoost(rarity) * hyperSummonScale(config, rarity),
                                   nowMillis + config.petLifetimeMillis);
    if (spawned > 0) spendPetalMana(world, player, squads, manaCost);
}

void PetalSystem::expireTimedPets(World& world, Entity player, double nowMillis) {
    PetalSlotState* state = world.tryGet<PetalSlotState>(player);
    if (state == nullptr) return;
    const auto* tree = world.tryGet<PlayerSkillTree>(player);
    const auto* modifiers = world.tryGet<PlayerModifiers>(player);
    const double talentScale = (tree ? tree->skills.effectScale(SkillId::PetDamage) : 1.0) *
        (modifiers ? modifiers->summonDamageScale : 1.0);
    for (PetalSlotState::Slot& slot : state->slots) {
        std::size_t kept = 0;
        for (const Entity pet : slot.pets) {
            if (!world.isAlive(pet)) continue;
            Pet* tag = world.tryGet<Pet>(pet);
            if (tag && tag->damageTalentScale != talentScale) {
                const double ratio = talentScale / tag->damageTalentScale;
                if (auto* damage = world.tryGet<ContactDamage>(pet))
                    damage->amount *= ratio;
                // Ring ammunition inherits contact damage at hatch. Updating
                // only the hull leaves already-stocked seeds at the old talent.
                if (const auto* ring = world.tryGet<MobPetalRing>(pet))
                    for (const Entity seed : ring->seats)
                        if (auto* damage = world.tryGet<ContactDamage>(seed)) damage->amount *= ratio;
                tag->damageTalentScale = talentScale;
            }
            if (tag && modifiers && !world.has<Dead>(pet)) {
                auto* health = world.tryGet<Health>(pet);
                const auto* type = world.tryGet<MobType>(pet);
                if (health && health->alive() && type) {
                    const double chance = std::min(kStemCellHealChanceCap,
                        modifiers->stemCellHealChance[petalTier(type->rarity)] * modifiers->luck);
                    double fraction = health->fraction();
                    for (const double threshold : {2.0 / 3.0, 1.0 / 3.0}) {
                        if (chance > 0.0 && fraction < threshold && tag->previousHealthFraction >= threshold &&
                            !CombatSystem::healingBlocked(world, pet, nowMillis) && rng_.chance(chance)) {
                            health->current = health->max;
                            fraction = 1.0;
                            break;
                        }
                    }
                    tag->previousHealthFraction = fraction;
                }
            }
            if (tag != nullptr && tag->expiresAtMillis > 0.0 && nowMillis >= tag->expiresAtMillis &&
                !world.has<Dead>(pet) && !(tag->crownSummon && world.has<Undead>(pet))) {
                // Destroyed, not killed, as an escort that runs out of time
                // is: the storm blowing itself out is not a death.
                world.destroy(pet);
                continue;
            }
            slot.pets[kept++] = pet;
        }
        slot.pets.resize(kept);
    }
}

Entity PetalSystem::hatchPetBody(World& world, const ContentRegistry& registry, Entity player,
                                 std::uint8_t slot, std::uint16_t mobIndex, Rarity rarity,
                                 Rarity statsRarity, Vec2 at, double angle, Realm realm, double radius,
                                 double sizeJitter, double strength, double expiresAtMillis) {
    const Faction* ownerFaction = world.tryGet<Faction>(player);
    const Faction faction = ownerFaction ? *ownerFaction : Faction{Team::Players, false};
    const MobConfig& config = registry.mob(mobIndex);
    MobStats mob = registry.mobStats(mobIndex, statsRarity);
    // Health and damage climb the PETAL ladder, not the mob one. A pet comes
    // out of an egg worn in the loadout, so a tier of egg is worth what a tier
    // of any other petal is worth: 3x. The wild health ladder is superlinear on
    // purpose, to make each tier a wall, and a unique pet on it carried over a
    // thousand times what this gives it. Damage is 3x a tier on both ladders
    // up to unique, the top a pet reaches, so taking it from here is what
    // keeps the two in step rather than a change in what a pet hits for.
    const double ladder = petalStatScale(statsRarity);
    // The summoned-only nerf (MobConfig::petHealthScale/petDamageScale), on
    // top of the ladder: the digger's wild line is tuned for a mob that crawls
    // out of a dying ant hole, and as a permanent escort it outclassed every
    // other egg at the same tier. Every other mob's scales are 1.
    const PetalConfig* source = nullptr;
    Rarity sourceRarity = rarity;
    if (const auto* state = world.tryGet<PetalSlotState>(player)) {
        if (slot < state->slots.size()) {
            const auto index = state->slots[slot].configIndex;
            if (index < registry.petalCount()) {
                source = &registry.petal(index);
                sourceRarity = state->slots[slot].rarity;
            }
        }
    }
    // Read talents at hatch so newly bought tiers reach the next pet.
    const auto* tree = world.tryGet<PlayerSkillTree>(player);
    if (source && source->id == "pharaoh_s_crown") {
        const auto stats = pharaohCrownCombatStats(*source, config, sourceRarity,
                                                  tree ? &tree->skills : nullptr);
        mob.health = stats.health;
        mob.damage = stats.contactDamage;
    } else {
        if (source) strength *= eggSummonCombatScale(*source) * hyperSummonPromotionScale(*source, statsRarity);
        mob.health = config.health * ladder * config.petHealthScale * strength * kSummonedMobHealthScale;
        mob.damage = (source ? hatchContactBase(*source, config) : config.damage) * ladder * config.petDamageScale * strength;
        if (source) {
            mob.health *= eggSummonHealthScale(*source) * ascendantSummonHealthScale(sourceRarity);
            mob.damage *= summonDamageScale(*source, statsRarity) * configuredSummonDamageScale(*source, sourceRarity);
        }
        if (tree) {
            mob.health *= tree->skills.healthScale(SkillId::Summoner);
            mob.damage *= tree->skills.effectScale(SkillId::PetDamage);
        }
    }
    // Summons get at least the default chase range before rarity bonuses.
    // In particular, small ants should notice enemies before body contact.
    const double aggroRange = std::max(mob.aggroRange, kEnemyChaseRange)
                           + petalTier(statsRarity) * kPetAggroRangePerRarity;

    const Entity pet = world.create();
    world.add<MobTag>(pet);
    world.add<Transform>(pet, Transform{at, angle, realm});
    world.add<Motion>(pet);
    world.add<Knockback>(pet);
    world.add<Body>(pet, Body{radius, mob.mass});
    world.add<Health>(pet, Health{mob.health, mob.health, 0.0, 0.0});
    // A summon is the same animal at the same tier, so it wears the same
    // armour. Unscaled by petHealthScale/petDamageScale: that nerf is the
    // digger's health and damage, which is what made it worth summoning.
    world.add<Armor>(pet, Armor{mob.armor});
    if (mob.evasion > 0.0) world.add<Evasion>(pet, Evasion{mob.evasion});
    world.add<Faction>(pet, faction);
    world.add<MobType>(pet, MobType{mobIndex, rarity == Rarity::Zenith ? rarity : petalGameplayRarity(rarity), sizeJitter});
    // A pet of an undead kind rises from its own killing blow too: florr's
    // pharaoh crown summons Undead beetles to fight at your side.
    if (const double undead = mobUndeadMillis(config, statsRarity); undead > 0.0) {
        world.add<RisesUndead>(pet, RisesUndead{undead});
    }

    MobAi ai;
    // Whatever the mob is in the wild, at this tier. The reference is
    // explicit that taming overrides nothing: a hostile or neutral mob
    // fights for its owner, a passive one still will not, and a sandstorm
    // still drifts, on a leash to its owner.
    ai.kind = mob.ai;
    ai.aggroRange = aggroRange;
    world.add<MobAi>(pet, ai);

    world.add<ContactDamage>(pet, ContactDamage{mob.damage, kMobHitIntervalMillis});
    world.add<HitCooldowns>(pet);
    world.add<Afflictions>(pet);
    // Deliberately no Bounty: a pet awards no XP and drops nothing, so a
    // player's summons cannot be farmed by whoever kills them.
    world.add<Pet>(pet, Pet{player, slot, expiresAtMillis});
    if (const auto* tree = world.tryGet<PlayerSkillTree>(player))
        world.get<Pet>(pet).damageTalentScale = tree->skills.effectScale(SkillId::PetDamage);

    Replicated replicated;
    replicated.kind = net::EntityKind::Mob;
    replicated.typeIndex = mobIndex;
    replicated.rarity = rarity;
    replicated.spawnFlags = net::SpawnIsPet;
    world.add<Replicated>(pet, replicated);
    assignNetId(world, pet);

    // An AMMUNITION ring, fitted and stocked at the hatch as a wild one is at
    // its spawn: a summoned dandelion sheds seeds when it is hit, and they hit
    // for what the pet hits for. Last, because the seeds are creates.
    if (config.petalRing.present && config.petalRing.shootOnHit &&
        config.petalRing.petalIndex != kInvalidIndex && config.petalRing.count > 0) {
        MobPetalRing ring;
        ring.seats.assign(static_cast<std::size_t>(config.petalRing.count), NULL_ENTITY);
        ring.orbit = radius * config.petalRing.orbitScale;
        ring.seedRadius = radius * config.petalRing.hitScale;
        world.add<MobPetalRing>(pet, ring);
        spawnMobRingSeeds(world, registry, pet, config.petalRing, mob.damage, mob.mass, rarity,
                          allocateNetId);
    }
    return pet;
}

int PetalSystem::summonPets(World& world, const ContentRegistry& registry, Entity player,
                             std::uint8_t slot, std::uint16_t mobIndex, Rarity rarity, int count,
                             Vec2 at, PetalSlotState& state, double strength,
                             double expiresAtMillis, bool crownSummon) {
    if (mobIndex == kInvalidIndex || count <= 0) return 0;
    PetalSlotState::Slot& slotState = state.slots[static_cast<std::size_t>(slot)];

    const MobConfig& config = registry.mob(mobIndex);
    const Rarity statsRarity = crownSummon ? pharaohCrownSummonStatsRarity(slotState.rarity) : rarity;
    const MobStats mob = registry.mobStats(mobIndex, statsRarity);
    // Smaller than the wild animal: sized on the old, smaller mob ladder
    // (kPetSizeScale) rather than the wild one, then on the reference's pet
    // ramp, with a further 15% reduction at every tier. Mass stays
    // the tier's, exactly as a wild mob's does whatever body it rolled.
    const std::size_t tier = static_cast<std::size_t>(ladderIndex(clampRarity(rarityIndex(statsRarity))));
    const double crownSizeScale = crownSummon && petalGameplayRarity(slotState.rarity) == Rarity::Ascendant ? 1.10 : 1.0;
    const auto* ownerModifiers = world.tryGet<PlayerModifiers>(player);
    const auto sourceIndex = slotState.configIndex;
    const bool eggSpawn = sourceIndex < registry.petalCount() && petalIsEgg(registry.petal(sourceIndex)) &&
                          !crownSummon && expiresAtMillis == 0.0;
    const double avocadoScale = ownerModifiers && eggSpawn
        ? avocadoEggRadiusScale(ownerModifiers->avocadoTier, petalTier(slotState.rarity)) : 1.0;
    const double radiusScale = ownerModifiers ? ownerModifiers->summonRadiusScale * avocadoScale : 1.0;
    constexpr double summonedBodyScale = 0.85;
    const double petSizeScale = summonedBodyScale * kPetSizeScale[tier] / kMobSizeScale[tier] *
                                mobSizeRamp(statsRarity, kPetSizeScaleAtUnique) * crownSizeScale * radiusScale;
    const Transform* ownerAt = world.tryGet<Transform>(player);
    const Realm realm = ownerAt != nullptr ? ownerAt->realm : Realm::Overworld;
    // A centipede or a leech arrives whole, as a wild one does: the head and
    // its body, every segment one more of the owner's pets.
    const bool closeHatch = config.ai == AiKind::Sandstorm;
    const PetalConfig* source = slotState.configIndex < registry.petalCount()
        ? &registry.petal(slotState.configIndex) : nullptr;
    // Preserve the identity on every direct hatch (including chain segments).
    // Recruits, the corruption escort and brood offspring keep their own tier.
    if (source && slotState.rarity == Rarity::Zenith &&
        (source->petMobIndex == mobIndex || source->id=="magic_wand" || source->projectile.summonMobIndex == mobIndex ||
         source->id == "magic_blood_sacrifice"))
        rarity = configuredSummonRarity(*source, slotState.rarity);
    const bool chain = config.segmentCount > 0 && config.segmentBodyIndex != kInvalidIndex;

    // Snapshot the relevant circles once per brood, not once per candidate.
    // No entity pointers survive hatchPetBody's structural changes.
    const auto* ownerBody=world.tryGet<Body>(player);
    const double ownerRadius=ownerBody?ownerBody->radius:kPlayerBaseRadius;
    const double maxRadius=mob.radius*petSizeScale*config.maxRandomSize();
    const double searchReach = ownerRadius + (closeHatch ? 4.0 : 14.0) * maxRadius + 10.0;
    const bool mobileHatch = !chain && mob.ai != AiKind::Stationary && config.speed != 0.0;
    const bool ownerSummon = ownerAt && at == ownerAt->position && source &&
        (source->petMobIndex == mobIndex || source->id=="magic_wand" || source->id == "magic_blood_sacrifice" || crownSummon);
    const bool canHatchAtOwner = !chain && ownerSummon;
    const bool checkNearbyHatchSpace = !closeHatch && ownerSummon &&
        (mobileHatch || (expiresAtMillis == 0.0 && petalIsEgg(*source)));
    enum class HatchOccupant { Shell, NewMobile, Fixed };
    struct HatchCircle {
        Vec2 at;
        double radius;
        HatchOccupant kind;
    };
    std::vector<HatchCircle> occupied;
    const auto collect = [&](const Transform& pos, const Body& body, HatchOccupant kind) {
        const double reach = searchReach + body.radius;
        if (pos.realm == realm && distanceSq(pos.position, at) < reach * reach)
            occupied.push_back({pos.position, body.radius, kind});
    };
    // Wild mobs and pets can overlap at hatch. Only NPC fixtures reserve
    // space here, leaving contact to the normal movement and combat passes.
    if (!closeHatch) {
        npcs_->each([&](Entity e, NpcTag&, Transform& pos, Body& body, Faction& faction) {
            if (faction.team != Team::Players && !world.has<Dead>(e) && !world.has<Pet>(e))
                collect(pos, body, HatchOccupant::Fixed);
        });
    }
    Query<PetalInstance,Transform,Body> eggs{world};
    eggs.each([&](Entity,PetalInstance& source,Transform& pos,Body& body){
        if(source.configIndex<registry.petalCount()&&registry.petal(source.configIndex).petMobIndex!=kInvalidIndex)
            collect(pos,body,HatchOccupant::Shell);
    });
    // Counted once and carried, because the summons below are what change it.
    int owned = countOwnedPets(world, state, crownSummon);
    const int capacity = crownSummon ? pharaohCrownSummonSeconds(slotState.rarity) : kMaxPetEntitiesPerPlayer;
    const auto* mutations = world.tryGet<PlayerModifiers>(player);
    const int hatchTier = source ? petalTier(slotState.rarity) : -1;
    const bool egg = source && petalIsEgg(*source) && !crownSummon && expiresAtMillis == 0.0;
    const bool canMutate = egg && mutations && mutations->magicalHatchTier >= hatchTier;
    const bool canAscend = egg && mutations && mutations->arcaneHatchTier >= hatchTier;
    const bool inherentlyMagic = source && source->id.compare(0, 6, "magic_") == 0;
    int spawned = 0;
    for (int i = 0; i < count; ++i) {
        // Checked per summon, as the reference checks it: a squad that runs
        // into the ceiling lands the members it had room for.
        if (owned >= capacity) break;
        double variantScale = 1.0;
        if (egg && (inherentlyMagic || (canMutate && rng_.chance(.12))))
            variantScale = canAscend && rng_.chance(kMagicDnaArcaneHatchChance) ? 1.25 : 1.10;
        const double sizeJitter = config.rollRandomSize(rng_) * petSizeScale * variantScale;
        const double radius = mob.radius * sizeJitter;
        // Hatch on the owner's connected side of a wall, clear of the flower,
        // NPCs and egg shells. Random points alone could land
        // across a one-tile wall or directly inside the incubating egg.
        Vec2 spawnAt;
        bool placed = false;
        constexpr int kRingSeats = 16;
        bool blockedByCrowd = false;
        const auto crossesBlocker = [&](Vec2 candidate) {
            if (!mobileHatch || !canHatchAtOwner || closeHatch) return false;
            const Vec2 step = candidate - at;
            const double lengthSq = step.lengthSq();
            if (lengthSq <= 1e-8) return false;
            return std::any_of(occupied.begin(), occupied.end(), [&](const HatchCircle& other) {
                if (other.kind != HatchOccupant::Fixed)
                    return false;
                const Vec2 offset = other.at - at;
                const double projection = (offset.x * step.x + offset.y * step.y) / lengthSq;
                if (projection <= 0.0 || projection >= 1.0) return false;
                const double clearance = other.radius + std::min(radius, kMobWallRadius);
                if (distanceSq(at + step * projection, other.at) >= clearance * clearance) return false;
                blockedByCrowd = true;
                return true;
            });
        };
        const auto tryLanding = [&](Vec2 candidate) {
            if (terrain_ && (terrain_->blocked(candidate, realm) ||
                terrain_->segmentBlocked(at, candidate, realm) ||
                terrain_->resolveWall(candidate, radius, realm).collided)) return false;
            if (crossesBlocker(candidate)) return false;
            for (const auto& circle : occupied) {
                const double clearance = radius + circle.radius + 2.0;
                if (distanceSq(circle.at, candidate) < clearance * clearance) return false;
            }
            spawnAt = candidate;
            return true;
        };
        const double nearest = ownerRadius + radius + 8.0;
        if (checkNearbyHatchSpace) {
            // The expanding random search can miss a narrow open direction
            // next to the owner. Check the closest rings before expanding.
            constexpr int kNearSeats = 2 * kRingSeats;
            const double start = rng_.angle();
            for (int ring = 0; ring < 3 && !placed; ++ring) {
                const double distance = nearest + radius * 0.10 * ring;
                for (int seat = 0; seat < kNearSeats && !placed; ++seat) {
                    const double angle = start + kTau * seat / kNearSeats;
                    placed = tryLanding(at + Vec2::fromAngle(angle, distance));
                }
            }
        }
        if (!placed && mobileHatch && canHatchAtOwner && !closeHatch &&
            (blockedByCrowd || std::any_of(occupied.begin(), occupied.end(), [](const HatchCircle& circle) {
                return circle.kind == HatchOccupant::Fixed;
            }))) {
            // A large pet's combat radius can push the first formation ring
            // outside a crowd even when its movement hull fits at the wearer.
            // Fill the pocket before looking for a distant, full-body seat.
            const double hull = std::min(radius, kMobWallRadius);
            const double start = rng_.angle();
            const auto fitsPocket = [&](Vec2 candidate) {
                if (terrain_) {
                    const auto wall = terrain_->resolveWall(candidate, hull, realm);
                    if (wall.collided || wall.unresolved || terrain_->blocked(candidate, realm) ||
                        terrain_->outside(candidate, realm) ||
                        terrain_->segmentBlocked(at, candidate, realm)) return false;
                }
                return std::none_of(occupied.begin(), occupied.end(), [&](const HatchCircle& other) {
                    if (other.kind == HatchOccupant::Shell) return false;
                    const double otherHull = other.kind == HatchOccupant::Fixed
                        ? other.radius : std::min(other.radius, kMobWallRadius);
                    const double clearance = hull + otherHull + 2.0;
                    return distanceSq(candidate, other.at) < clearance * clearance;
                });
            };
            for (double offset : {ownerRadius * 0.5, ownerRadius, ownerRadius * 1.5}) {
                for (int seat = 0; seat < kRingSeats && !placed; ++seat) {
                    const Vec2 candidate = at + Vec2::fromAngle(start + kTau * seat / kRingSeats, offset);
                    if (!fitsPocket(candidate) || crossesBlocker(candidate)) continue;
                    spawnAt = candidate;
                    placed = true;
                }
                if (placed) break;
            }
            if (!placed && fitsPocket(at)) {
                spawnAt = at;
                placed = true;
            }
        }
        const int attempts = closeHatch ? 4 * kRingSeats : 240;
        const double bearing = closeHatch ? rng_.angle() : 0.0;
        for (int attempt = 0; attempt < attempts && !placed; ++attempt) {
            const double extra = closeHatch ? attempt / kRingSeats : attempt / 20.0;
            const double angle = closeHatch ? bearing + kTau * (attempt % kRingSeats) / kRingSeats
                                            : rng_.angle();
            placed = tryLanding(at + Vec2::fromAngle(angle, nearest + radius * extra));
        }
        if (!placed && terrain_ && radius > ownerRadius) {
            // A large summon can walk a corridor its full combat radius
            // cannot fit. Try its normal movement hull at a clear point
            // on the owner's side before giving up on the hatch.
            const double startAngle = rng_.angle();
            // A duplicated Zatan brood needs more room along a straight corridor.
            const int fallbackRings = config.id == "void_zatan" ? 12 : 4;
            for (int seat = 0; seat < fallbackRings * kRingSeats && !placed; ++seat) {
                const double distance = ownerRadius + kMobWallRadius + 8 + 80 * (seat / kRingSeats);
                const Vec2 candidate = at + Vec2::fromAngle(
                    startAngle + kTau * (seat % kRingSeats) / kRingSeats, distance);
                if (crossesBlocker(candidate)) continue;
                const auto wall = terrain_->resolveWall(candidate, kMobWallRadius, realm);
                if (wall.collided || wall.unresolved || terrain_->blocked(candidate, realm) ||
                    terrain_->segmentBlocked(at, candidate, realm)) continue;
                if (std::any_of(occupied.begin(), occupied.end(), [&](const HatchCircle& other) {
                    const double hull = other.kind == HatchOccupant::Fixed ? radius : kMobWallRadius;
                    const double clearance = other.radius + hull + 2;
                    return distanceSq(other.at, candidate) < clearance * clearance;
                })) continue;
                spawnAt = candidate;
                placed = true;
            }
        }
        if (!placed && canHatchAtOwner) {
            // Mobile occupants and orbiting shells can yield after spawn.
            // A fixed summon still needs its footprint left clear.
            const bool clearOfWalls = [&] {
                if (!terrain_) return true;
                if (terrain_->blocked(at, realm)) return false;
                const auto wall = terrain_->resolveWall(at, mobileHatch ? kMobWallRadius : radius, realm);
                return !wall.collided && !wall.unresolved;
            }();
            if (clearOfWalls && std::none_of(occupied.begin(), occupied.end(), [&](const HatchCircle& other) {
                const double clearance = other.radius + radius + 2.0;
                return other.kind == HatchOccupant::Fixed &&
                    (other.at - at).lengthSq() < clearance * clearance;
            })) {
                spawnAt = at;
                placed = true;
            }
        }
        if (!placed) {
            if (slotState.configIndex >= registry.petalCount() ||
                registry.petal(slotState.configIndex).id != "pharaoh_s_crown") continue;

            // A crown can summon at its wearer when there is no room for the
            // full body. Use the mob movement hull so walls still block the
            // spawn, while the normal mob solver handles crowd overlap.
            if (terrain_) {
                const auto wall = terrain_->resolveWall(at, kMobWallRadius, realm);
                if (wall.collided || wall.unresolved || terrain_->blocked(at, realm)) continue;
            }
            spawnAt = at;
        }
        const double angle = rng_.angle();
        const Entity pet = hatchPetBody(world, registry, player, slot, mobIndex, rarity, statsRarity, spawnAt,
                                        angle, realm, radius, sizeJitter, strength,
                                        expiresAtMillis);
        world.get<Pet>(pet).variantSpeed = variantScale;
        world.get<Pet>(pet).crownSummon = crownSummon;
        if (crownSummon) {
            world.get<Replicated>(pet).rarity = pharaohCrownSummonLabelRarity(slotState.rarity);
            world.add<RisesUndead>(pet, RisesUndead{pharaohCrownSummonSeconds(slotState.rarity) * 1000.0});
        }
        slotState.pets.push_back(pet);
        // Keep spacing within this brood during the regular search.
        occupied.push_back({spawnAt, radius, mobileHatch ? HatchOccupant::NewMobile : HatchOccupant::Fixed});
        ++owned;
        ++spawned;

        // The queen's soldiers: her own clock, hatched as more of the owner's
        // pets (runPetBroods) rather than as the wild escorts a Spawner fields.
        if (config.periodicSpawn.present && config.periodicSpawn.mobIndex != kInvalidIndex) {
            world.add<PetBrood>(pet);
        }

        if (!chain) continue;
        BodySegment headLink;
        headLink.head = true;
        headLink.chainHead = pet;
        headLink.sharedHealth = config.sharedSegmentHealth;
        world.add<BodySegment>(pet, headLink);

        // Laid straight back from the head, at the head's tier and the pet's
        // scale, as SpawnSystem::spawnBodyChain lays a wild one.
        const MobStats bodyStats = registry.mobStats(config.segmentBodyIndex, statsRarity);
        const double bodyRadius = bodyStats.radius * petSizeScale;
        if (!(bodyRadius > 0.0)) continue;
        const Body* headBody = world.tryGet<Body>(pet);
        double leaderRadius = headBody != nullptr ? headBody->radius : bodyRadius;
        const Vec2 back = Vec2::fromAngle(angle + kPi);
        Entity ahead = pet;
        Vec2 place = spawnAt;
        for (int s = 1; s <= config.segmentCount && owned < kMaxPetEntitiesPerPlayer; ++s) {
            const double spacing = config.segmentSpacing(leaderRadius, bodyRadius);
            leaderRadius = bodyRadius;
            place = place + back * spacing;
            const Entity segment =
                hatchPetBody(world, registry, player, slot, config.segmentBodyIndex, rarity, statsRarity,
                             place, angle, realm, bodyRadius, petSizeScale, strength, expiresAtMillis);
            BodySegment link;
            link.ahead = ahead;
            link.spacing = spacing;
            link.chainHead = pet;
            link.segmentIndex = s;
            link.sharedHealth = config.sharedSegmentHealth;
            world.add<BodySegment>(segment, link);
            if (BodySegment* leader = world.tryGet<BodySegment>(ahead)) leader->behind = segment;
            slotState.pets.push_back(segment);
            occupied.push_back({place,bodyRadius,HatchOccupant::Fixed});
            ++owned;
            ahead = segment;
        }
    }
    return spawned;
}

void PetalSystem::runPetBroods(World& world, const ContentRegistry& registry, Entity player,
                               double nowMillis) {
    PetalSlotState* state = world.tryGet<PetalSlotState>(player);
    if (state == nullptr) return;
    // Snapshotted first: every hatch below is a create, and the slot lists it
    // appends to are the ones being walked.
    broodScratch_.clear();
    for (std::size_t s = 0; s < state->slots.size(); ++s) {
        for (const Entity pet : state->slots[s].pets) {
            if (world.isAlive(pet) && !world.has<Dead>(pet) && world.has<PetBrood>(pet)) {
                broodScratch_.push_back({pet, static_cast<std::uint8_t>(s)});
            }
        }
    }

    for (const auto& [queen, slot] : broodScratch_) {
        PetBrood* brood = world.tryGet<PetBrood>(queen);
        const MobType* type = world.tryGet<MobType>(queen);
        const Transform* transform = world.tryGet<Transform>(queen);
        if (brood == nullptr || type == nullptr || transform == nullptr) continue;

        std::size_t live = 0;
        for (const Entity child : brood->children) {
            if (world.isAlive(child) && !world.has<Dead>(child)) brood->children[live++] = child;
        }
        brood->children.resize(live);

        if (nowMillis < brood->nextSpawnMillis) continue;
        const PeriodicSpawnSpec& spec = registry.mob(type->configIndex).periodicSpawn;
        brood->nextSpawnMillis = nowMillis + std::max(1.0, spec.intervalMillis);
        if (static_cast<int>(live) >= spec.maxAlive) continue;

        // The wild queen's rule for her soldiers' tier: hers, offset, and held
        // to ultra like every minion. Timed on the spec's lifetime, which also
        // keeps them out of a soldier egg's squad count.
        const Rarity childRarity =
            minionRarity(clampLadderRarity(rarityIndex(type->rarity) + spec.rarityOffset));
        const double expires = spec.lifetimeMillis > 0.0 ? nowMillis + spec.lifetimeMillis : 0.0;
        const Vec2 from = transform->position;
        PetalSlotState* current = world.tryGet<PetalSlotState>(player);
        if (current == nullptr) return;
        const std::size_t before = current->slots[slot].pets.size();
        summonPets(world, registry, player, slot, spec.mobIndex, childRarity, 1, from,
                   *current, 1.0, expires);
        if (current->slots[slot].pets.size() > before) {
            const Entity child = current->slots[slot].pets[before];
            if (PetBrood* again = world.tryGet<PetBrood>(queen)) again->children.push_back(child);
        }
    }
}

void PetalSystem::landShots(World& world, const ContentRegistry& registry,
                            const std::vector<ShotLanding>& landings, const Terrain* terrain,
                            double nowMillis, EventQueue* events) {
    struct RestoreEvents {EventQueue*& slot;EventQueue* prior;~RestoreEvents(){slot=prior;}} restore{events_,events_};
    events_=events;
    // Placed rather than moved, so the rescue that movement must never use is
    // the right call here: a shot flies over walls, and where it touched a mob
    // hugging one can be inside it.
    const auto putDown = [&](Entity pet, Vec2 at, Realm realm) {
        Transform* transform = world.tryGet<Transform>(pet);
        if (transform == nullptr) return;
        const Body* body = world.tryGet<Body>(pet);
        transform->position =
            terrain != nullptr && body != nullptr ? terrain->resolveCircle(at, body->radius, realm)
                                                  : at;
    };

    for (const ShotLanding& landing : landings) {
        if (landing.petalIndex == kNoPetal || landing.slot >= kLoadoutActiveSlots) continue;
        const auto& config = registry.petal(landing.petalIndex);
        if (config.id == "magic_rocket" || config.id == "magic_grapes" ||
            config.id == "magic_arctic_blueberries" || config.id == "magic_cherry") {
            const auto* owner = world.tryGet<Transform>(landing.owner);
            if (!owner || owner->realm != landing.realm || !isStanding(world, landing.owner)) continue;
            const double scale = referenceOffenseScale(config, landing.rarity) * landing.effectStrength;
            if (config.id == "magic_rocket") {
                const double radius = explosionTalentRadius(world, landing.owner, config.blastRadiusPerTier * (1 + ladderIndex(landing.rarity)));
                emitDamageBurst(world, landing.owner, landing.at, radius, config.blastDamage * scale, false, nowMillis, true);
            } else {
                const bool berry = config.id == "magic_arctic_blueberries";
                strikeLightning(world, landing.owner, landing.at, 3.0 * scale, landing.rarity,
                    nowMillis, config.id == "magic_cherry" ? 5 : 3, .6, false, landing.victim, false,
                    berry ? magicBlueberryLightningBurnRate(config, landing.rarity) * landing.effectStrength : 0.0,
                    false, config.id == "magic_grapes" ? 3.0 * scale : 0.0);
            }
            continue;
        }
        if (config.id == "electron_missile" || config.id == "arctic_electron_missile" || config.id == "magic_electron_missile" || config.id=="void_plasma") {
            const auto* owner = world.tryGet<Transform>(landing.owner);
            if (owner && owner->realm == landing.realm && !world.has<Dead>(landing.owner) &&
                landing.victim != NULL_ENTITY && world.has<Body>(landing.victim)) {
                const bool magic = config.id == "magic_electron_missile";
                const double scale = referenceOffenseScale(config,landing.rarity)*landing.effectStrength;
                const bool plasma=config.id=="void_plasma";
                const int bounces = electronMissileChainBounces(config.id, landing.rarity);
                strikeLightning(world, landing.owner, landing.at,
                                (plasma?8.0:magic ? 7.0 : 3.0) * scale, landing.rarity,
                                nowMillis, bounces, .50, false, landing.victim, false,
                                magic ? 2.0 * scale : 0.0,plasma);
            }
            continue;
        }
        const ProjectileSpec& spec = config.projectile;
        const std::uint16_t mobIndex = spec.summonMobIndex;
        if (mobIndex == kInvalidIndex || spec.summonMax <= 0) continue;
        if (!world.isAlive(landing.owner) || world.has<Dead>(landing.owner)) continue;
        PetalSlotState* state = world.tryGet<PetalSlotState>(landing.owner);
        const Transform* ownerAt = world.tryGet<Transform>(landing.owner);
        if (state == nullptr || ownerAt == nullptr) continue;
        // A shot outlives the ring that fired it. One that lands after its
        // petal came off has nothing left to file a summon under -- filed
        // under whatever replaced it, the summon would outlast every recall
        // meant to take it -- and one that lands after the flower left the
        // realm would summon where the flower is not.
        PetalSlotState::Slot& slotState = state->slots[landing.slot];
        if (slotState.configIndex != landing.petalIndex || ownerAt->realm != landing.realm) {
            continue;
        }

        // A recalled, killed or retired summon leaves its handle behind.
        std::vector<Entity>& summons = state->shotSummons;
        summons.erase(std::remove_if(summons.begin(), summons.end(),
                                     [&](Entity pet) {
                                         return !world.isAlive(pet) || world.has<Dead>(pet);
                                     }),
                      summons.end());
        const auto ofType = [&](Entity pet) {
            const MobType* type = world.tryGet<MobType>(pet);
            return type != nullptr && type->configIndex == mobIndex;
        };
        const int out = static_cast<int>(std::count_if(summons.begin(), summons.end(), ofType));

        if (out < spec.summonMax) {
            // One landing still buys one pet, now at the actual equipped tier.
            const Rarity petRarity = landing.rarity;
            const std::size_t before = slotState.pets.size();
            summonPets(world, registry, landing.owner, landing.slot, mobIndex, petRarity, 1,
                       landing.at, *state, strengthBoost(landing.rarity));
            if (slotState.pets.size() > before) {
                const Entity pet = slotState.pets[before];
                putDown(pet, world.get<Transform>(pet).position, landing.realm);
                summons.push_back(pet);
                continue;
            }
            // The pet cap had no room for another: the ones out answer by
            // moving instead.
        }

        const auto oldest = std::find_if(summons.begin(), summons.end(), ofType);
        if (oldest == summons.end()) continue;
        const Entity pet = *oldest;
        const Transform* petAt = world.tryGet<Transform>(pet);
        if (petAt == nullptr || petAt->realm != landing.realm) continue;
        putDown(pet, landing.at, landing.realm);
        // Whatever it was doing where it was, as an admin teleport drops it.
        if (Motion* motion = world.tryGet<Motion>(pet)) motion->velocity = {0, 0};
        if (Knockback* knockback = world.tryGet<Knockback>(pet)) *knockback = Knockback{};
        // Placed now, so it is the newest: the next landing at the cap moves
        // the one that has stood longest instead of this one again.
        summons.erase(oldest);
        summons.push_back(pet);
    }
}

} // namespace flix

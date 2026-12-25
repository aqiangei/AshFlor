#include "shared/game/canopy_paths.h"
#include "server/systems/movement.h"
#include "server/systems/spawning.h"
#include "server/workers.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "shared/game/config.h"
#include "shared/game/body_contact.h"
#include "shared/game/constants.h"
#include "shared/game/map_elements.h"

namespace flix {
namespace {

/// A correction from resolveCircle smaller than this is floating-point noise
/// from the push-out arithmetic, not contact with a wall.
constexpr double kContactEpsilon = 1e-6;

/// Below this a step is not worth dividing by: a dt of zero (a paused server,
/// a test stepping with 0) must not turn into a division.
constexpr double kMinStepSeconds = 1e-9;

/// Below this an environmental scale is a full stop, and dividing a
/// displacement back out through it would manufacture speed.
constexpr double kMinEnvScale = 1e-4;

/// A projectile below this speed has no meaningful heading, so it neither
/// homes nor updates its facing.
constexpr double kMinProjectileSpeed = 1e-3;

/// A coasting moon slower than this, in units a second, has stopped.
constexpr double kMinCoastSpeed = 1e-3;

/// Range left on a projectile below this is rounding noise, not reach, and the
/// shot is spent. The last step of a flight is clamped to exactly the budget,
/// but `velocity * fraction * dt` and the displacement it produces round
/// differently, and the difference (~1e-13) is smaller than one ulp of a
/// coordinate near 5000. Asked to fly that residual, the shot moves by exactly
/// zero, spends nothing, and lives forever. A millionth of a unit is far below
/// anything drawable and far above any residual the arithmetic can leave.
constexpr double kSpentRangeEpsilon = 1e-6;

Vec2 sanitizePosition(const Terrain& terrain, Vec2 p, Realm realm) {
    // A body that arrived here non-finite has already lost its place in the
    // world; putting it at the centre of its realm is recoverable, propagating
    // NaN is not.
    if (!std::isfinite(p.x) || !std::isfinite(p.y)) {
        const Vec2 extent = terrain.realmExtent(realm);
        return {extent.x * 0.5, extent.y * 0.5};
    }
    return p;
}

/// A speed modifier that is missing, zero or corrupt means UNMODIFIED, not
/// rooted. Nothing in the game roots a player, and a PlayerModifiers that no
/// phase has recomputed yet reads as all zeroes -- which must not come out as
/// a flower frozen on its first tick.
double sanitizeSpeedScale(double scale) {
    if (!(scale > 0.0) || !std::isfinite(scale)) return 1.0;
    return scale;
}

double substepLength(double sanitizedRadius) {
    // Written against kMinSubstepLength rather than 0 so a NaN radius (which
    // fails every comparison) lands on the floor and not on the cap.
    if (!(sanitizedRadius > kMinSubstepLength)) return kMinSubstepLength;
    return sanitizedRadius < kMaxSubstepLength ? sanitizedRadius : kMaxSubstepLength;
}

/// True when the straight path between two body CENTRES touches solid.
///
/// The push-out picks a face per shape and is free to choose the far one, so a
/// centre pressed into a diagonal seam can be ejected into the open quadrant on
/// the other side of the wall. Accepting that is a teleport through solid, which
/// is why the caller refuses any ejection this reports.
///
/// Terrain's own test, against the AUTHORED SHAPES of `realm`. It used to walk
/// the grid here and test whole cell rectangles, which was the same
/// question while a cell was all wall or all air -- and is a different, much
/// stricter one now that a cell blocks only the triangle under its diagonal: a
/// body standing legitimately inside the open half of a wall cell had every
/// push-out refused, so it stopped a body-width short of an authored slope and
/// could not slide along one at all. There is one answer to "did this path cross
/// the wall" and it lives in Terrain.
bool centerPathCrossesWall(const Terrain& terrain, Vec2 a, Vec2 b, Realm realm) {
    // Terrain::kCenterPathInflation is the margin: every blocking shape is
    // grown by half a unit first, so a path that grazes the shared corner of a
    // diagonal seam -- which it can do by a fraction of a pixel -- still counts
    // as crossing it. Its default, rather than a second copy of the number.
    return terrain.segmentTouchesBlockingTile(a, b, Terrain::kCenterPathInflation, realm);
}

/// Drains the pending positional offset written by combat.
///
/// TypeScript's mob knockback is not velocity: it is `x += knockbackX`, then
/// `y += knockbackY` on the next movement step. This reads and clears the
/// impulse combat queued, so each queued push is taken once. How it is
/// delivered is the caller's: a flower's becomes momentum its friction spends
/// (shoveSpeed), a mob's is owed to Knockback::carry and spent over about a
/// third of a second (kKnockbackSpendDecay).
Vec2 takeKnockback(World& world, Entity e) {
    Knockback* kb = world.tryGet<Knockback>(e);
    if (!kb) return {0, 0};
    const Vec2 impulse = kb->impulse;
    kb->impulse = {0, 0};
    if (!std::isfinite(impulse.x) || !std::isfinite(impulse.y)) return {0, 0};
    return impulse;
}

/// The velocity to store after a step.
///
/// On contact, velocity is rebuilt from what the body actually achieved. That
/// is sliding, for free: the component into the wall is gone because the body
/// did not move that way, and the component along it survives because it did.
/// The length is capped at what was attempted so that being EJECTED from a
/// wall -- a body spawned inside geometry -- cannot be read as speed.
Vec2 velocityAfterStep(Vec2 attempted, const StepOutcome& out, double dt, double envScale) {
    Vec2 result = attempted;
    if (out.blocked && dt > kMinStepSeconds) {
        result = (out.displacement / dt).clampedLength(attempted.length());
    }
    if (envScale <= kMinEnvScale) return {0, 0};
    return sanitizeMovementVelocity(result / envScale);
}

/// One tick of SOFT contact between a loose petal and something pressed into
/// it: `push` of the overlap is taken back this tick (loosePetalContactPush),
/// the slab giving way by `slabShare` of it and the other body the rest.
///
/// `out` runs from the slab to the other body. The slab moves first and is
/// STEPPED, so a wall stops it, and whatever of its share the wall refused is
/// handed to the other body -- a slab pinned against a wall pushes back with
/// everything it has. The other body is stepped too, at `otherWallRadius`
/// (a mob's point hull, a flower's own radius), unless it does not move at
/// all -- an NPC, a mob that cannot walk -- in which case the slab takes it
/// all by being given a share of 1.
void softLooseContact(const Terrain& terrain, Realm realm, Vec2& slab, double slabRadius,
                      double slabShare, Vec2& other, double otherWallRadius, bool otherMoves,
                      Vec2 out, double push) {
    if (!(push > 0.0)) return;
    const Vec2 before = slab;
    stepCollide(terrain, realm, slab, out * (-push * slabShare), slabRadius, 1.0, true, true);
    if (!otherMoves) return;
    const Vec2 moved = before - slab;
    const double taken = std::max(0.0, moved.x * out.x + moved.y * out.y);
    const double rest = push - taken;
    if (rest > 0.0) {
        stepCollide(terrain, realm, other, out * rest, otherWallRadius, 1.0, true, true);
    }
}

} // namespace

// ---------------------------------------------------------------------------
// Shared with combat
// ---------------------------------------------------------------------------

bool anchoredAgainstKnockback(World& world, const ContentRegistry& registry, Entity e) {
    if (const MobAi* ai = world.tryGet<MobAi>(e); ai != nullptr && ai->kind == AiKind::Stationary) {
        return true;
    }
    const MobType* type = world.tryGet<MobType>(e);
    if (type == nullptr || type->configIndex >= registry.mobCount()) return false;
    // Zero, not "not positive": a moth's speed is written negative and it
    // flies.
    return registry.mob(type->configIndex).speed == 0.0;
}

// ---------------------------------------------------------------------------
// Sanitisers and the step
// ---------------------------------------------------------------------------

double sanitizeCollisionRadius(double radius) {
    if (!(radius > 0.0)) return 0.0;                 // negative, zero, or NaN
    return radius < kMaxCollisionRadius ? radius : kMaxCollisionRadius;
}

Vec2 sanitizeMovementVelocity(Vec2 velocity) {
    if (!std::isfinite(velocity.x) || !std::isfinite(velocity.y)) return {0, 0};
    return velocity;
}

Vec2 playerRespawnPosition(const Terrain& terrain, Realm realm, Vec2 around, double radius) {
    radius = sanitizeCollisionRadius(radius);
    const bool inside = terrain.blocked(around, realm);
    const auto safe = [&](Vec2 p) {
        const auto wall = terrain.resolveWall(p, radius, realm);
        return !wall.unresolved && distanceSq(wall.position, p) < 1e-8 &&
            (inside || !terrain.segmentTouchesBlockingTile(around, p, 0.0, realm));
    };
    if (safe(around)) return around;
    const Vec2 resolved = terrain.resolveWall(around, radius, realm).position;
    if (safe(resolved)) return resolved;
    // Search locally on the same side before the generic resolver can choose
    // an open tile across a thin sewer rail.
    for (double reach = 8; reach <= std::max(512.0, radius * 4); reach += 8) {
        for (int angle = 0; angle < 64; ++angle) {
            const Vec2 candidate = around + Vec2::fromAngle(kTau * angle / 64, reach);
            if (safe(candidate)) return candidate;
        }
    }
    return terrain.resolveCircle(around, radius, realm);
}

StepOutcome stepCollide(const Terrain& terrain, Realm realm, Vec2& position, Vec2 velocity,
                        double radius, double dt, bool collideTerrain,
                        bool refuseWallCrossing) {
    StepOutcome out;
    const double r = sanitizeCollisionRadius(radius);
    const double hull = r > kMinCollisionRadius ? r : kMinCollisionRadius;
    const Vec2 start = sanitizePosition(terrain, position, realm);
    position = start;

    Vec2 delta = sanitizeMovementVelocity(velocity) * (dt > 0.0 ? dt : 0.0);
    double distance = delta.length();

    // The reach is measured in substeps of the body's own size; a small body
    // then takes shorter ones than that, so it cannot step through a thin wall,
    // and more of them to cover the same ground.
    // Only the finite map bounds limit travel. Keep short collision steps,
    // adding steps rather than discarding legitimate bubble/powder momentum.
    const double stepLength = std::min(substepLength(hull), hull + kMaxSubstepPenetration);
    int steps = 1;
    // The realm-wide bound is at least the hull radius. A short step
    // already inside both bounds still goes through the same wall resolver.
    if (distance > std::min(stepLength, hull)) {
        const Vec2 extent = terrain.realmExtent(realm);
        const double reach = extent.length() + (start - extent * 0.5).length() + hull;
        if (distance > reach) {
            // Bound arithmetic work for corrupt magnitudes without imposing
            // a speed cap on a legitimate long move.
            delta *= reach / distance;
            distance = reach;
        }
        if (distance > stepLength) {
            const int maxSteps = static_cast<int>(std::ceil(reach / stepLength));
            steps = std::min(static_cast<int>(std::ceil(distance / stepLength)), maxSteps);
        }
    }

    const Vec2 stepDelta = delta / static_cast<double>(steps);
    for (int i = 0; i < steps; ++i) {
        const Vec2 from = position;
        const Vec2 want = from + stepDelta;
        Vec2 got = want;
        if (collideTerrain && isWorldRealm(realm)) {
            // resolveWall, not resolveCircle: a movement step needs the truth.
            // In a notch narrower than a right angle -- a straight wall meeting
            // a rising jagged edge -- every push out of one face is a push
            // into the other, and four passes end still overlapping.
            // resolveCircle's answer to that is to relocate the body to the
            // nearest coarse-OPEN cell, and every cell around an authored
            // wall reads as wall in the coarse grid, so that cell can be a
            // tile or more away: the flower was flung out of the corner in a
            // single tick. The containment guard below never saw it, because
            // the straight line to the open cell crosses nothing.
            const Terrain::WallResolution wall = terrain.resolveWall(want, hull, realm);
            got = wall.position;
            if (wall.unresolved) {
                if (terrain.blocked(from, realm)) {
                    // Already inside solid -- placed there, not walked there.
                    // The rescue is its only way out.
                    got = terrain.resolveCircle(want, hull, realm);
                } else {
                    // The reference's refusal (stepPlayerMovement): fall back
                    // to the pre-step position, taking its own push-out only
                    // if that comes out clean without crossing solid, and end
                    // the tick's movement there. A body pressed into a tight
                    // notch stops at its mouth; it is never relocated.
                    const Terrain::WallResolution back = terrain.resolveWall(from, hull, realm);
                    if (!back.unresolved
                        && !centerPathCrossesWall(terrain, from, back.position, realm)) {
                        position = terrain.clampInside(back.position, hull, realm);
                    }
                    out.blocked = true;
                    break;
                }
            }
        } else if (collideTerrain) {
            // The maze and the arena: each realm's own resolver, which slides
            // along its geometry and has no coarse grid to rescue into.
            got = terrain.resolveCircle(want, hull, realm);
        }

        // The containment guard is a TILE question, so it is asked of every
        // authored map -- each world realm has a grid of its own -- and of
        // nothing else: the maze's resolver slides along its own geometry and
        // the arena has nothing to cross. Same geometry, same physics,
        // whichever realm id the map was loaded into.
        if (refuseWallCrossing && collideTerrain && isWorldRealm(realm)
            && distanceSq(got, want) > kContactEpsilon * kContactEpsilon
            // A centre already inside a blocking tile is exempt: the
            // resolver's output is its only way out, arbitrary as the
            // direction may be.
            && !terrain.blocked(from, realm)
            && centerPathCrossesWall(terrain, from, got, realm)) {
            // The ejection would carry the centre across solid. Refuse it and
            // end the tick's movement where this substep started.
            out.blocked = true;
            break;
        }

        got = terrain.clampInside(got, hull, realm);
        if (distanceSq(got, want) > kContactEpsilon * kContactEpsilon) out.blocked = true;
        position = got;
        if (distanceSq(position, from) < 1e-18 && out.blocked) break;
    }

    out.displacement = position - start;
    return out;
}

// ---------------------------------------------------------------------------
// MovementSystem
// ---------------------------------------------------------------------------

MovementSystem::Queries::Queries(World& world)
    : players(world), mobs(world), projectiles(world),
      mobTargets(world), npcTargets(world), mobBodies(world), playerPositions(world),
      npcBodies(world), looseBodies(world), ringAnchors(world) {
    // A body marked Dead is still in the world so later systems can see it die,
    // but a corpse must not keep walking.
    players.without<Dead>();
    mobs.without<Dead>();
    projectiles.without<Dead>();
    // A guided shot locking onto an intangible mob would fly through it and
    // circle it for good.
    mobTargets.without<Dead, Intangible>();
    mobBodies.without<Dead>();
    // A broken wax is gone from the moment it breaks: nothing walks into it
    // for the rest of the tick while it waits for the reaper.
    looseBodies.without<Dead>();
    ringAnchors.without<Dead>();
    // playerPositions deliberately keeps corpses: a dead flower is about to
    // respawn where it stands, and letting the mobs around it coast for those
    // few ticks is the artefact the LOD gate exists to avoid.
}

void MovementSystem::bind(World& world) {
    if (boundWorld_ == &world && queries_) return;
    boundWorld_ = &world;
    queries_.emplace(world);
}

void MovementSystem::run(World& world, const Terrain& terrain, double nowMillis, double dt) {
    runPlayerPhase(world, terrain, nowMillis, dt);
    runWorldPhase(world, terrain, nowMillis, dt);
}

void MovementSystem::runPlayerPhase(World& world, const Terrain& terrain,
                                    double nowMillis, double dt, double controlSeconds) {
    bind(world);
    // Before the flowers, so the moon a flower walks into is where its own
    // momentum has already carried it this tick.
    coastRingAnchors(world, terrain, dt);
    const double steeringBoost = std::clamp((controlSeconds - dt) * 5.0, 0.0, 0.25);
    movePlayers(world, terrain, nowMillis, dt, steeringBoost);
    // The pads act on the position the tick has already settled on, which is
    // what makes the suction able to beat a shove: the reference runs them at
    // the very end of its per-player pipeline, on the coordinates it is about
    // to commit.
    if (worldMaps != nullptr) {
        teleportTerrain_ = &terrain;
        stepTeleporters(world, nowMillis, dt);
    }
}

void MovementSystem::runWorldPhase(World& world, const Terrain& terrain,
                                   double nowMillis, double dt, bool profile) {
    auto* timing = profile ? &worldPhaseTiming_ : nullptr;
    if (timing) *timing = {};
    using Clock = std::chrono::steady_clock;
    bind(world);
    seekTargetsReady_ = false;
    for (auto& discs : meteorDiscs_) discs.clear();
    Query<PlantedMeteor, Transform, Body> meteors{world};
    meteors.without<Dead>();
    meteors.each([&](Entity, PlantedMeteor& meteor, Transform& at, Body& body) {
        meteorDiscs_[realmIndex(at.realm)].push_back(
            {at.position, sanitizeCollisionRadius(body.radius), at.realm, meteor.owner});
    });
    const auto mobStepsStarted = timing ? Clock::now() : Clock::time_point{};
    moveMobs(world, terrain, nowMillis, dt, timing ? &timing->mobStepJoinMs : nullptr);
    if (timing) timing->mobStepsMs =
        std::chrono::duration<double, std::milli>(Clock::now() - mobStepsStarted).count();
    // Projectiles after mobs: a shot fired this tick takes its launch bearing
    // from where the mobs ended up, not from where they were.
    moveProjectiles(world, terrain, dt);
    // Separation last, once everything has moved -- the reference resolves
    // mob-vs-mob overlap in its combat phase for the same reason. A pass run
    // before the movers would have its work undone the same tick.
    separateMobs(world, terrain, nowMillis, timing);
    // Summons must stop at the same solid NPC skin as flowers. Their AI
    // still presses toward a training target, maintaining contact damage.
    collectNpcDiscs();
    queries_->mobBodies.each([&](Entity e, MobTag&, Transform& transform, Body& body, MobType& type) {
        const auto* pet = world.tryGet<Pet>(e);
        if (!pet) return;
        const Vec2 from = transform.position;
        const double radius = body.radius * mobBodyContactScale(content().mob(type.configIndex).id);
        pushOutOfNpcs(world, terrain, transform, radius);
        stopMobAtMeteors(terrain, transform.realm, from, transform.position,
                         radius, kMobWallRadius, pet->owner);
    });
    // And the loose petals after that, off the separation pass's own grid,
    // so what they are solid against is where the mobs finally stand.
    collideLooseBodies(world, terrain);
}

void MovementSystem::collectNpcDiscs() {
    npcDiscs_.clear();
    queries_->npcBodies.each([&](Entity e, NpcTag&, Transform& transform, Body& body) {
        npcDiscs_.push_back({transform.position, body.radius, transform.realm, NULL_ENTITY, e});
    });
}

// Contact can displace solid scenery without enabling combat knockback or AI movement.
// Holes, production buildings, targets and scripted hazards stay on their anchors.
static bool pushableObstacle(const MobConfig& config) {
    if (config.speed != 0.0 || config.noMobCollision || config.intangible) return false;
    const auto& id = config.id;
    return id == "rock" || id == "cactus" || id == "dandelion" || id == "bush" ||
           id == "sponge" || id == "bubble" || id == "cube" || id == "dust" ||
           id == "jurassic_fossil" || id == "jurassic_bush" || id == "jurassic_fern" ||
           id == "arctic_ice_cube" || id == "arctic_snowbush" || id == "arctic_stalagmite" ||
           id == "grove_ore_crystal" || id == "grove_sporecap" || id == "realm4_salt_nodule" ||
           id == "realm5_prism";
}

void MovementSystem::collectStationaryMobs(World& world) {
    stationaryMobGrid_.clearForDistinctEntities();
    const auto& registry = content();
    queries_->mobBodies.each([&](Entity e, MobTag&, Transform& at, Body& body, MobType& type) {
        if (type.configIndex >= registry.mobCount()) return;
        const auto& config = registry.mob(type.configIndex);
        if (world.has<Intangible>(e) || world.has<Pet>(e) ||
            !anchoredAgainstKnockback(world, registry, e)) return;
        const double half = squareMobHalfExtent(world, e);
        const double radius = half > 0.0 ? half * 1.4142135623730951 :
            sanitizeCollisionRadius(body.radius) * mobBodyContactScale(config.id);
        if (radius > 0.0) stationaryMobGrid_.insert(e, at.realm, at.position, radius);
    });
}

void MovementSystem::pushOutOfStationaryMobs(World& world, const Terrain& terrain,
                                             Transform& transform, double radius, Entity burrowedPlayer, Vec2 travel) {
    stationaryMobGrid_.query(transform.realm, transform.position, radius,
                             stationaryMobCandidates_, stationaryMobScratch_);
    for (const Entity mob : stationaryMobCandidates_) {
        if (burrowedPlayer != NULL_ENTITY && !canNoticeBurrowed(world, mob, burrowedPlayer)) continue;
        auto& at = world.get<Transform>(mob);
        const auto& type = world.get<MobType>(mob);
        const double mobRadius = sanitizeCollisionRadius(world.get<Body>(mob).radius) *
            mobBodyContactScale(content().mob(type.configIndex).id);
        const auto contact = shapedBodyContact(transform.position, radius, 0.0, 0.0,
            at.position, mobRadius, squareMobHalfExtent(world, mob), at.angle, 0.0);
        if (!(contact.depth > 0.0)) continue;
        const double approach = travel.x * contact.normal.x + travel.y * contact.normal.y;
        if (approach > 0.0 && pushableObstacle(content().mob(type.configIndex))) {
            // Only actual forward travel counts. Transfer any blocked portion back to the flower.
            const double push = std::min({contact.depth * 0.35, approach * 0.35, 4.0});
            softLooseContact(terrain, transform.realm, at.position, mobWallRadius(world.tryGet<Body>(mob)),
                             push / contact.depth, transform.position, radius, true,
                             contact.normal * -1.0, contact.depth);
        } else {
            stepCollide(terrain, transform.realm, transform.position, contact.normal * -contact.depth,
                        radius, 1.0, true, true);
        }
    }
}

void MovementSystem::collectLooseDiscs() {
    looseDiscs_.clear();
    const ContentRegistry& registry = content();
    queries_->looseBodies.each([&](Entity e, LoosePetal&, Transform& transform, Body& body) {
        if (boundWorld_->has<PlantedMeteor>(e)) return;
        // A degenerate coordinate would put a NaN into every flower and mob it
        // shoved; the petal pass retires a wax that has one.
        const Vec2 p = transform.position;
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) return;
        if (std::fabs(p.x) > kMaxSaneWorldCoord || std::fabs(p.y) > kMaxSaneWorldCoord) return;
        LooseDisc disc;
        disc.entity = e;
        disc.position = p;
        disc.radius = sanitizeCollisionRadius(body.radius);
        disc.mass = bodyMass(&body);
        disc.realm = transform.realm;
        const auto* instance = boundWorld_->tryGet<PetalInstance>(e);
        disc.wax = instance && registry.petal(instance->configIndex).id == kWaxPetalId;
        looseDiscs_.push_back(disc);
    });
}

void MovementSystem::storeLooseDiscs(World& world) const {
    for (const LooseDisc& disc : looseDiscs_) {
        if (Transform* transform = world.tryGet<Transform>(disc.entity)) {
            transform->position = disc.position;
        }
    }
}

void MovementSystem::coastRingAnchors(World& world, const Terrain& terrain, double dt) {
    queries_->ringAnchors.each([&](Entity, RingAnchor&, Transform& transform, Motion& motion,
                                   Body& body) {
        if (motion.velocity.lengthSq() <= 0.0) return;
        MoveState state{transform.position, motion.velocity};
        integrateVelocity(state, Vec2{0, 0}, dt);
        const Vec2 velocity = sanitizeMovementVelocity(state.velocity);
        // Stopped, rather than stepped through the walls forever at a speed
        // too small to draw.
        if (velocity.lengthSq() < kMinCoastSpeed * kMinCoastSpeed) {
            motion.velocity = Vec2{0, 0};
            return;
        }
        const StepOutcome out = stepCollide(terrain, transform.realm, transform.position, velocity,
                                            body.radius, dt, true, true);
        // Rebuilt from what it achieved, unlike a flower's: a moon thrown into
        // a wall slides along it and loses what it had going into it, rather
        // than pressing on with no one steering.
        motion.velocity = velocityAfterStep(velocity, out, dt, 1.0);
    });
}

void MovementSystem::movePlayers(World& world, const Terrain& terrain,
                                 double nowMillis, double dt, double steeringBoost) {
    collectNpcDiscs();
    collectLooseDiscs();
    collectStationaryMobs(world);

    queries_->players.each([&](Entity e, PlayerTag&, Transform& transform, Motion& motion,
                               Body& body, PlayerInput& input) {
        if (auto* swallowed = world.tryGet<WormSwallow>(e);
            swallowed && swallowed->worm != NULL_ENTITY) {
            const auto* worm = world.tryGet<Transform>(swallowed->worm);
            const bool attached = worm && worm->realm == transform.realm &&
                !world.has<Dead>(swallowed->worm) && distanceSq(worm->position, transform.position) < 600.0 * 600.0;
            if (attached && nowMillis < swallowed->releaseAtMillis) {
                const auto wall = terrain.resolveWall(worm->position, body.radius, transform.realm);
                if (!wall.unresolved && !terrain.segmentBlocked(transform.position, wall.position, transform.realm)) {
                    transform.position = wall.position;
                    motion.velocity = {};
                    input.previousWalkIntent = {};
                    if (auto* shove = world.tryGet<Knockback>(e)) shove->impulse = {};
                    return;
                }
            }
            swallowed->worm = NULL_ENTITY;
        }
        // Equipment can enlarge a flower while its centre is in a narrow gap.
        // That is placement, not a movement attempt: repair an already-invalid
        // hull before the containment guard refuses every possible escape.
        if (isWorldRealm(transform.realm) &&
            terrain.resolveWall(transform.position, body.radius, transform.realm).collided) {
            transform.position = playerRespawnPosition(terrain, transform.realm, transform.position, body.radius);
            motion.velocity = {};
            input.previousWalkIntent = {};
            if (auto* shove = world.tryGet<Knockback>(e)) shove->impulse = {};
        }
        // Facing is the WALK heading, and it is frozen while the flower is
        // standing still: it is where the flower went, not where its owner is
        // pointing. Under cursor control the two are the same value, so this
        // only reads differently on WASD -- where the client keeps sending the
        // cursor angle as the aim -- and at rest, where the reference holds
        // the heading it stopped on. The angle is what both clients ease the
        // pupils toward, so writing the cursor here makes every flower's eyes
        // track a mouse the reference never showed them.
        if (input.current.moveStrength > 0.0) {
            transform.angle = input.current.moveAngle;
        }

        // Every scale folds into the TARGET speed, never into the velocity
        // that came out of the last tick. That is what the client does, and a
        // player who walks into water must ease down to the slower speed
        // rather than have it applied retroactively to momentum they had.
        double maxSpeed = kPlayerMaxSpeed;
        if (const PlayerModifiers* mods = world.tryGet<PlayerModifiers>(e)) {
            maxSpeed *= sanitizeSpeedScale(mods->speedScale);
        }
        // Afflictions::slowFactor is deliberately NOT read. Slows are a mob
        // affliction in the reference -- its one writer refuses any victim
        // without a mob kind -- so a flower standing in a Web petal's field
        // keeps full speed. The one thing that does slow a flower is a MOB's
        // web, which is gardn's (speed_ratio 0.5 while the two overlap) and has
        // a field of its own.
        auto* burrow = world.tryGet<BurrowState>(e);
        const bool underground = burrow && burrow->active && nowMillis < burrow->untilMillis;
        if (const Afflictions* afflictions = world.tryGet<Afflictions>(e)) {
            const double web = !underground && afflictions->webbed(nowMillis)
                ? afflictions->webbedFactor : 1.0;
            maxSpeed *= std::min(clamp(web, 0.0, 1.0), afflictions->frostSpeed(nowMillis));
        }
        if (const int surface = terrain.groveSurface(transform.position, transform.realm)) {
            const auto* mods = world.tryGet<PlayerModifiers>(e);
            maxSpeed *= canopy::traversal(surface, mods ? mods->grovePass : 0,
                                         input.current.moveAngle, (input.current.flags & net::InputDefend) != 0);
        } else if (terrain.inWater(transform.position, transform.realm)) maxSpeed *= kWaterSpeedScale;

        MoveState state{transform.position, motion.velocity};
        Vec2 target = desiredVelocity(input.current.moveAngle, input.current.moveStrength, maxSpeed);
        const Vec2 intent = maxSpeed > 0.0 && std::isfinite(target.x) && std::isfinite(target.y)
                                ? target / maxSpeed : Vec2{};
        if(const auto* mods=world.tryGet<PlayerModifiers>(e))target+=mods->petalDriftVelocity;
        const auto* response=world.tryGet<PlayerModifiers>(e);
        integrateVelocity(state, target, dt * (response?response->accelerationScale:1.0));
        // In slow protection, give a changed command extra weight on its
        // first step. Displacement and existing momentum keep the world dt.
        if (steeringBoost > 0.0) {
            state.velocity += (intent - input.previousWalkIntent) * (maxSpeed * steeringBoost);
        }
        input.previousWalkIntent = intent;

        // A pending shove becomes momentum that the same friction spends, so
        // the flower slides the distance out over the next few ticks instead
        // of jumping it in one -- with the camera pinned to the flower, a jump
        // jolts the whole screen however smoothly the client then eases it.
        {
            const Vec2 shove = takeKnockback(world, e);
            const double reach = shove.length();
            if (reach > 0.0) {
                const double speed = shoveSpeed(reach, dt, /*decaysFirst=*/false);
                if (speed > 0.0) {
                    state.velocity += shove * (speed / reach);
                } else {
                    transform.position += shove;
                }
            }
        }
        const Vec2 velocity = sanitizeMovementVelocity(state.velocity);
        // The containment guard is the flower's, as it is in the reference:
        // it lives in stepPlayerMovement, and a mob's own step and a
        // projectile take the resolver's word for it. A player arrives here
        // from a contact knockback that already overlapped wall geometry
        // often enough that without it, diagonal seams are passable.
        const Vec2 beforeWalk = transform.position;
        const StepOutcome movement = stepCollide(terrain, transform.realm, transform.position, velocity, body.radius, dt, true,
                    true);
        // Loose petals are on the surface. A burrowed flower cannot shove them
        // or be pushed aside by them, just as with surface mobs.
        if (!underground && !looseDiscs_.empty()) shoveLooseBodies(terrain, transform, body);
        const auto* visuals = world.tryGet<PlayerVisuals>(e);
        if (!stationaryMobGrid_.empty() && (!visuals || !(visuals->equipFlags & EquipCutter))) {
            pushOutOfStationaryMobs(world, terrain, transform, body.radius, underground ? e : NULL_ENTITY,
                                    input.current.moveStrength > 0.0 ? transform.position - beforeWalk : Vec2{});
        }
        if (!npcDiscs_.empty() || burrow) pushOutOfNpcs(world, terrain, transform, body.radius,
            underground, burrow, visuals && (visuals->equipFlags & EquipCutter));
        // Discard velocity into a wall while retaining the achieved slide.
        // Otherwise turning away first has to cancel a full inward velocity.
        motion.velocity = velocityAfterStep(velocity, movement, dt, 1.0);
    });
    storeLooseDiscs(world);
}

void MovementSystem::shoveLooseBodies(const Terrain& terrain, Transform& transform,
                                      const Body& body) {
    const double radius = sanitizeCollisionRadius(body.radius);
    const double mass = bodyMass(&body);
    for (LooseDisc& disc : looseDiscs_) {
        // Moon is a ring centre, not an obstacle to any flower.
        if (boundWorld_->has<RingAnchor>(disc.entity)) continue;
        if (disc.realm != transform.realm) continue;
        const double reach = disc.radius + radius;
        const Vec2 offset = transform.position - disc.position;
        const double gapSq = offset.lengthSq();
        if (gapSq >= reach * reach) continue;
        const double gap = std::sqrt(gapSq);
        // Along the line between the centres, so a flower pressing on a slab
        // off-centre slides round it as it shoves. Dead centre has no line.
        const Vec2 out = gap > 1e-9 ? offset * (1.0 / gap) : Vec2{1.0, 0.0};
        // The slab's share of the push is the flower's mass over both.
        const double overlap = reach - gap;
        softLooseContact(terrain, transform.realm, disc.position, disc.radius,
                         mass / (mass + disc.mass), transform.position, radius, true, out,
                         disc.wax ? overlap : loosePetalContactPush(overlap));
    }
}

void MovementSystem::collideLooseBodies(World& world, const Terrain& terrain) {
    collectLooseDiscs();
    if (looseDiscs_.empty()) return;
    collectNpcDiscs();
    const ContentRegistry& registry = content();

    // How far separation may have carried a mob from where it filed it in
    // separationGrid_: the most one mob's summed push is ever allowed.
    constexpr double kFiledDrift = kMobSeparationMaxPushPerPair * kMobSeparationPushHeadroom;

    for (LooseDisc& disc : looseDiscs_) {
        const auto* anchor = world.tryGet<RingAnchor>(disc.entity);
        const auto* instance = anchor ? world.tryGet<PetalInstance>(disc.entity) : nullptr;
        const auto* ownerFaction = instance ? world.tryGet<Faction>(instance->owner) : nullptr;
        const auto alliedWithMoon = [&](Entity other) {
            if (!ownerFaction) return false;
            const auto* pet = world.tryGet<Pet>(other);
            if (pet && pet->owner == instance->owner) return true;
            const auto* side = world.tryGet<Faction>(pet ? pet->owner : other);
            return side && side->team == ownerFaction->team &&
                   (!side->friendlyFireEnabled || !ownerFaction->friendlyFireEnabled);
        };
        // Mobs. The separation set is exactly the mobs worth colliding this
        // tick -- awake, finite, not flagged no_mob_collision (an ant hole is
        // a hole in the ground, and a slab slides over it as a mob does) --
        // so the slab meets the mobs the way they meet each other.
        const double padding = disc.wax ? waxRadiusPadding_[realmIndex(disc.realm)] : 0.0;
        separationGrid_.query(disc.realm, disc.position, disc.radius + kFiledDrift + padding,
                              separationCandidates_);
        for (const Entity mob : separationCandidates_) {
            const std::uint32_t index = entityIndex(mob);
            const std::uint32_t slot =
                index < separationSlot_.size() ? separationSlot_[index] : kNoSeparationEntry;
            if (slot == kNoSeparationEntry) continue;
            const SeparationEntry& entry = separationSet_[slot];
            if (entry.entity != mob || entry.noCollision || entry.zatanOwner != NULL_ENTITY || alliedWithMoon(mob)) continue;
            Transform* transform = world.tryGet<Transform>(mob);
            if (transform == nullptr) continue;

            const double radius = disc.wax ? entry.fullRadius : entry.radius;
            const double reach = disc.radius + radius;
            const Vec2 offset = transform->position - disc.position;
            const double gapSq = offset.lengthSq();
            if (gapSq >= reach * reach) continue;
            const double gap = std::sqrt(gapSq);
            const Vec2 out = gap > 1e-9 ? offset * (1.0 / gap) : Vec2{-1.0, 0.0};

            // A mob that cannot walk -- a nest, a rock, a cactus -- is never
            // moved by anything, and a slab shoved into one is eased round it.
            // Everything else gives way by mass and keeps its own terrain hull.
            const bool anchored = anchoredAgainstKnockback(world, registry, mob);
            const double mobMass = bodyMass(world.tryGet<Body>(mob));
            // Wax is a deployable barrier. Its light carry-weight should not
            // make every monster flatten it; players can still push the slab.
            const double slabShare=anchored ? 1.0 : disc.wax ?
                std::min(0.2,mobMass/(mobMass+disc.mass)) : mobMass/(mobMass+disc.mass);
            const Vec2 from = transform->position;
            softLooseContact(terrain, disc.realm, disc.position, disc.radius,
                             slabShare,
                             transform->position, entry.wallRadius, !anchored, out,
                             disc.wax ? reach - gap : loosePetalContactPush(reach - gap));
            if (!anchored && !meteorDiscs_[realmIndex(disc.realm)].empty()) {
                stopMobAtMeteors(terrain, disc.realm, from, transform->position, entry.radius,
                                 entry.wallRadius, NULL_ENTITY);
            }
        }

        // NPCs never give way, to a flower or to anything else.
        for (ObstacleDisc& npc : npcDiscs_) {
            if (npc.realm != disc.realm || alliedWithMoon(npc.entity)) continue;
            const double reach = npc.radius + disc.radius;
            const Vec2 offset = npc.position - disc.position;
            const double gapSq = offset.lengthSq();
            if (gapSq >= reach * reach) continue;
            const double gap = std::sqrt(gapSq);
            const Vec2 out = gap > 1e-9 ? offset * (1.0 / gap) : Vec2{-1.0, 0.0};
            softLooseContact(terrain, disc.realm, disc.position, disc.radius, 1.0, npc.position,
                             npc.radius, false, out, loosePetalContactPush(reach - gap));
        }
    }

    // Slab against slab, by mass. A handful at most -- one per wax slot per
    // flower on screen -- so every pair is simply tested.
    for (std::size_t i = 0; i < looseDiscs_.size(); ++i) {
        for (std::size_t j = i + 1; j < looseDiscs_.size(); ++j) {
            LooseDisc& a = looseDiscs_[i];
            LooseDisc& b = looseDiscs_[j];
            if (a.realm != b.realm) continue;
            const double reach = a.radius + b.radius;
            const Vec2 offset = b.position - a.position;
            const double gapSq = offset.lengthSq();
            if (gapSq >= reach * reach) continue;
            const double gap = std::sqrt(gapSq);
            // Two slabs laid on the same spot -- two wax slots coming off one
            // reload -- have no line between them; split them sideways.
            const Vec2 out = gap > 1e-9 ? offset * (1.0 / gap) : Vec2{0.0, 1.0};
            softLooseContact(terrain, a.realm, a.position, a.radius, b.mass / (a.mass + b.mass),
                             b.position, b.radius, true, out, loosePetalContactPush(reach - gap));
        }
    }

    storeLooseDiscs(world);
}

void MovementSystem::pushOutOfNpcs(const World& world, const Terrain& terrain,
                                  Transform& transform, double radius, bool underground, BurrowState* burrow,
                                  bool cutter) const {
    const Entity previous = burrow ? burrow->overlappingTrainingDummy : NULL_ENTITY;
    if (burrow) burrow->overlappingTrainingDummy = NULL_ENTITY;
    bool moved = false;
    for (const ObstacleDisc& npc : npcDiscs_) {
        if (npc.realm != transform.realm) continue;
        const Vec2 offset = transform.position - npc.position;
        const double reach = npc.radius + radius;
        const double gapSq = offset.lengthSq();
        if (gapSq >= reach * reach) continue;
        if (cutter) {
            if (const auto* fixture = world.tryGet<Npc>(npc.entity)) {
                const auto& id = content().mob(fixture->configIndex).id;
                if (id == "target_dummy" || id == "test_dummy") continue;
            }
        }
        if (burrow && (underground || npc.entity == previous)) {
            if (const auto* fixture = world.tryGet<Npc>(npc.entity)) {
                const auto& id = content().mob(fixture->configIndex).id;
                if (id == "target_dummy" || id == "test_dummy") {
                    burrow->overlappingTrainingDummy = npc.entity;
                    continue;
                }
            }
        }
        // Straight out along the line between the two centres, which is what
        // lets a flower pressing into one slide round it rather than stick.
        // Dead centre has no line; any way out will do.
        const double gap = std::sqrt(gapSq);
        const Vec2 out = gap > 1e-9 ? offset * (1.0 / gap) : Vec2{1.0, 0.0};
        transform.position = npc.position + out * reach;
        moved = true;
    }
    // A wall still wins: an NPC parked against one must not be able to shove
    // a flower into it.
    if (moved) transform.position = terrain.resolveCircle(transform.position, radius, transform.realm);
}

void MovementSystem::stepTeleporters(World& world, double nowMillis, double dt) {
    teleportPlayers_.clear();
    queries_->players.each([&](Entity e, PlayerTag&, Transform&, Motion&, Body&, PlayerInput&) {
        teleportPlayers_.push_back(e);
    });

    for (const Entity e : teleportPlayers_) {
        // A flower the server keeps off the pads -- its bots -- is not even
        // pulled by one: the suction is the pad's first act, and a bot half
        // dragged onto a pad it can never take would stand there forever.
        if (takesTeleporters && !takesTeleporters(e)) continue;
        Transform* transform = world.tryGet<Transform>(e);
        if (!transform) continue;
        // Every world map has its own pads. The arena and the maze have none:
        // they are generated rather than authored, so there is nothing there
        // to stand on.
        const MapData* map = worldMaps->forRealm(transform->realm);
        if (map == nullptr) continue;
        // The state is per flower and starts empty, so it is created on the
        // first tick this runs for a player rather than by the prefab -- one
        // more component on every flower for a feature a handful of pads use.
        // Creating it MOVES the flower to another archetype, and the last
        // flower of the one it left is swapped into the row `transform` still
        // points at, so the Transform is fetched again after.
        TeleporterState& state = world.ensure<TeleporterState>(e);
        transform = world.tryGet<Transform>(e);
        const MapData::TeleportStep step =
            map->stepTeleporters(transform->position, dt, nowMillis, state, riftOpen);
        // The suction is committed raw, with no wall resolution and no world
        // clamp, exactly as the reference commits it: the pull is small and
        // every pad is authored on open ground.
        transform->position = step.position;

        if (step.fired < 0) continue;
        // A pad that fired leads to ANOTHER map, which means a realm change --
        // a new tile grid on the wire and a cleared view on the client. Only
        // the connection layer can do that, so it is handed up rather than
        // done here. Without a handler the pad is inert, which is what a
        // focused movement test gets and what it should get: a test with no
        // server has nowhere to send anyone.
        if (!onTeleport) continue;
        const MapElement& pad = map->elements()[static_cast<std::size_t>(step.fired)];
        WorldMaps::Destination destination;
        // No mob list: the arrival is a player being put down on authored
        // ground, and refusing to send them because a mob is standing on the
        // pad would leave them charging it forever.
        if (!worldMaps->resolveTeleporter(pad, teleportRng_, *teleportTerrain_, destination)) {
            continue;   // reported at load; nothing to do per tick
        }
        onTeleport(e, destination.realm, destination.position);
    }
}

bool MovementSystem::stopMobAtMeteors(const Terrain& terrain, Realm realm, Vec2 from,
                                     Vec2& position, double radius, double wallRadius, Entity petOwner) const {
    const auto& meteors = meteorDiscs_[realmIndex(realm)];
    if (meteors.empty()) return false;
    const Vec2 intended = position - from;
    bool blocked = false;
    for (const auto& meteor : meteors) {
        if (petOwner != NULL_ENTITY && petOwner == meteor.owner) continue;
        const double reach = meteor.radius + radius + kContactEpsilon;
        const Vec2 offset = from - meteor.position;
        if (offset.lengthSq() >= reach * reach) continue;

        // A meteor can be planted over an existing mob. Eject it toward its
        // own side, using the terrain step so the correction respects walls.
        Vec2 outward = offset.normalized();
        if (outward.lengthSq() == 0.0)
            outward = intended.lengthSq() > 0.0 ? (intended * -1.0).normalized() : Vec2{1.0, 0.0};
        const Vec2 edge = meteor.position + outward * reach;
        stepCollide(terrain, realm, from, edge - from, wallRadius, 1.0, true, true);
        blocked = true;
    }

    const Vec2 delta = position - from;
    const double lengthSq = delta.lengthSq();
    double limit = 1.0;
    if (lengthSq > 0.0) {
        for (const auto& meteor : meteors) {
            if (petOwner != NULL_ENTITY && petOwner == meteor.owner) continue;
            const double reach = meteor.radius + radius + kContactEpsilon;
            const Vec2 offset = from - meteor.position;
            const double toward = -(offset.x * delta.x + offset.y * delta.y);
            if (toward <= 0.0) continue;
            const double gapSq = std::max(0.0, offset.lengthSq() - reach * reach);
            const double discriminant = toward * toward - lengthSq * gapSq;
            if (discriminant <= 0.0) continue;
            // First intersection of the swept mob circle, even if both ends
            // of the move are clear. Clamp to the nearest meteor on the path.
            limit = std::min(limit, gapSq / (toward + std::sqrt(discriminant)));
        }
    }
    if (!blocked && limit >= 1.0) return false;
    position = from + delta * limit;
    return true;
}

void MovementSystem::moveMobs(World& world, const Terrain& terrain,
                              double nowMillis, double dt, double* joinMs) {
    const ContentRegistry& registry = content();
    const auto moveMob = [&](Entity e, Transform& transform, Motion& motion, const Body& body) {
        if (const auto* ai = world.tryGet<MobAi>(e); ai && ai->sleeping) return;
        const bool anchored = anchoredAgainstKnockback(world, registry, e);
        if (anchored) motion.velocity = Vec2{0,0};
        const double wallRadius = mobWallRadius(&body);
        double barrierRadius = 0.0;
        Entity petOwner = NULL_ENTITY;
        if (!anchored && !meteorDiscs_[realmIndex(transform.realm)].empty()) {
            if (const auto* pet = world.tryGet<Pet>(e)) petOwner = pet->owner;
            const auto* type = world.tryGet<MobType>(e);
            barrierRadius = sanitizeCollisionRadius(body.radius) *
                (type ? mobBodyContactScale(registry.mob(type->configIndex).id) : 1.0);
        }
        // The shove a petal or a blast queued. The TypeScript server wrote
        // this vector on every hit and then never read it back, so a mob
        // walked straight through a ring; that was a bug, not a design.
        //
        // Spent before the mob's own step, and through the wall resolver
        // rather than added raw as a flower's is: a rare jelly's shove is a
        // hundred units before mass divides it, and a mob pressed against a wall
        // would otherwise be put through it. The crossing guard is the same
        // one the flower's step takes after its shove. Speed 1 for the
        // displacement over one second, so a dt of zero still delivers it.
        //
        // Spent over several ticks rather than in this one; see
        // kKnockbackSpendDecay. A wall that stops the shove takes the rest of
        // it too, or a mob pinned against one would grind into it for the
        // whole recoil.
        if (Knockback* kb = world.tryGet<Knockback>(e)) {
            const Vec2 fresh = takeKnockback(world, e);
            if (anchored ||
                !std::isfinite(kb->carry.x) || !std::isfinite(kb->carry.y)) {
                kb->carry = Vec2{0, 0};
            } else {
                kb->carry += fresh;
                if (kb->carry.lengthSq() < kKnockbackSettleDistance * kKnockbackSettleDistance) {
                    kb->carry = Vec2{0, 0};
                } else {
                    // A step of no time delivers the lot, as the old one-shot
                    // did, rather than holding it owed forever.
                    const double kept =
                        dt > 0.0 ? std::pow(kKnockbackSpendDecay, dt * kKnockbackSpendRate) : 0.0;
                    const Vec2 spend = kb->carry * (1.0 - kept);
                    const Vec2 from = transform.position;
                    const StepOutcome out = stepCollide(terrain, transform.realm,
                                                        transform.position, spend, wallRadius,
                                                        1.0, true, true);
                    const bool stopped = stopMobAtMeteors(terrain, transform.realm, from,
                                                          transform.position, barrierRadius, wallRadius, petOwner);
                    kb->carry = out.blocked || stopped ? Vec2{0, 0} : kb->carry * kept;
                }
            }
        }

        const Vec2 velocity = sanitizeMovementVelocity(motion.velocity);

        // Unlike a player's, a mob's slow and water penalty scale the DISPLACEMENT
        // and are not written back into Motion. The AI publishes the velocity it
        // wants in world terms; if the penalty were folded into the stored value
        // it would compound every tick the AI left the velocity alone, and a mob
        // that paused in a river would never get out of it.
        double envScale = 1.0;
        if (terrain.inWater(transform.position, transform.realm)) envScale *= kMobWaterSpeedScale;
        // Slow already scales the desired speed in MobAiSystem. Applying it
        // again here squares the factor (a 0.5 web becomes 0.25 speed).

        Vec2 attempted = velocity * envScale;
        if (const auto* status = world.tryGet<Afflictions>(e); status && nowMillis < status->veerUntilMillis && velocity.lengthSq() > 0) {
            const double bend = kMagicNeurotoxinMaxBendRadians * std::sin(nowMillis * .009);
            attempted = Vec2::fromAngle(velocity.angle() + bend, attempted.length());
        }
        const Vec2 from = transform.position;
        StepOutcome out = stepCollide(terrain, transform.realm, transform.position, attempted,
                                      wallRadius, dt, true, body.wideMobWallHull);
        if (!anchored && stopMobAtMeteors(terrain, transform.realm, from, transform.position,
                                          barrierRadius, wallRadius, petOwner)) {
            out.blocked = true;
            out.displacement = transform.position - from;
        }

        // No friction is applied here: the AI phase owns a mob's velocity --
        // published raw, or carried under gardn's friction or the drift
        // machine's own (mob_ai.h) -- and a knockback is positional, so it
        // does not alter this stored velocity at all.
        motion.velocity = velocityAfterStep(attempted, out, dt, envScale);
    };

    if (!workers || !workerLimit || !workers->count() || queries_->mobs.count() < 256) {
        queries_->mobs.each([&](Entity e, MobTag&, Transform& transform, Motion& motion, Body& body) {
            moveMob(e, transform, motion, body);
        });
        return;
    }
    constexpr std::size_t batchSize = 32;
    mobMovementBatches_.clear();
    queries_->mobs.chunks([&](std::size_t size, const Entity* entities, MobTag*, Transform* transforms,
                              Motion* motions, Body* bodies) {
        for (std::size_t i = 0; i < size; i += batchSize) {
            mobMovementBatches_.push_back({entities + i, transforms + i, motions + i, bodies + i,
                                           std::min(batchSize, size - i)});
        }
    });
    // A mover writes only its own transform, motion and knockback. No query
    // or structural changes run until the terrain steps have all finished.
    workers->run(mobMovementBatches_.size(), workerLimit, [&](std::size_t index, unsigned) {
        const auto& batch = mobMovementBatches_[index];
        for (std::size_t i = 0; i < batch.size; ++i)
            moveMob(batch.entities[i], batch.transforms[i], batch.motions[i], batch.bodies[i]);
    }, joinMs);
}

void MovementSystem::moveProjectiles(World& world, const Terrain& terrain, double dt) {
    spentProjectiles_.clear();
    const auto javascript = content().petalIndex("javascript");
    const auto mechaMissile = content().petalIndex("mecha_missile");
    const auto gamma = content().petalIndex("void_gamma_ray");
    queries_->projectiles.each([&](Entity e, ProjectileTag&, Transform& transform,
                                   Motion& motion, Projectile& projectile) {
        // The holes' mob-fired rays end when the shooter or its summoner
        // dies, and never follow either entity to another map.
        if (gamma != kInvalidIndex && projectile.petalConfigIndex == gamma &&
            projectile.slot == kLoadoutSlots) {
            const auto* source = world.tryGet<Transform>(projectile.owner);
            const auto* summoner = world.tryGet<Transform>(projectile.creditTo);
            if (!source || source->realm != transform.realm || !isStanding(world, projectile.owner) ||
                (projectile.creditTo != projectile.owner &&
                 (!summoner || summoner->realm != transform.realm || !isStanding(world, projectile.creditTo)))) {
                projectile.remainingDistance = 0.0;
            }
        }
        if (!(projectile.remainingDistance > 0.0)) {
            // Park immediately so a spent shot cannot move or hit anything
            // else before the lifecycle phase reaps it below.
            motion.velocity = {0, 0};
            spentProjectiles_.push_back(e);
            return;
        }

        // The tail of this tick's segment, recorded before anything moves so
        // that combat can test the whole path the shot flew. Written here and
        // not derived from velocity * dt afterwards, because the weave carries
        // the shot sideways off its axis and the range budget can shorten the
        // last step: both would leave the derived tail somewhere the shot was
        // never at.
        projectile.lastPosition = transform.position;

        Vec2 velocity = sanitizeMovementVelocity(motion.velocity);
        // Mecha-wasp missiles have no stationary flight phase.
        if (mechaMissile != kInvalidIndex && projectile.petalConfigIndex == mechaMissile &&
            velocity.lengthSq() <= kMinProjectileSpeed * kMinProjectileSpeed) {
            const auto* faction = world.tryGet<Faction>(e);
            if (faction && faction->team == Team::Hostiles) {
                projectile.remainingDistance = 0.0;
                motion.velocity = {0, 0};
                spentProjectiles_.push_back(e);
                return;
            }
        }

        // Seeking is a LAUNCH correction, not a guidance system: the shot
        // snaps onto the nearest mob inside a cone around the bearing it was
        // fired on, once, and then holds that bearing. That is what the
        // reference does, and a shot that re-aimed mid-flight would be a
        // different weapon -- unmissable rather than merely well thrown.
        //
        // The weave below is not a second bite at this: it is a fixed,
        // target-blind pattern about the SAME bearing, which is why the two
        // can coexist. (The client eases a projectile toward its replicated
        // position rather than dead-reckoning it, so a curved path draws
        // faithfully, a beat behind, like every other entity.)
        //
        // The correction belongs to the volley, and the petal system spawns
        // the shot on the petal's orbit bearing; this runs on the shot's first
        // step, before it has moved, so it still measures from the petal's
        // own position. Consuming seekRange is what makes it one-shot.
        if (projectile.seekRange > 0.0 && velocity.lengthSq() > kMinProjectileSpeed * kMinProjectileSpeed) {
            velocity = aimAtLaunch(world, e, transform.position, projectile, velocity);
            projectile.seekRange = 0.0;
        }
        const double speed = velocity.length();

        // The weave. `velocity` stays the shot's AXIS for its whole flight --
        // the sideways carry is added to the step and never written back --
        // because a weave folded into the stored velocity is a rotation, and
        // a rotation compounds: the shot would spiral off instead of snaking
        // along the bearing it was fired on.
        //
        // Sideways OFFSET is amplitude * sin(phase), so what a step carries is
        // its derivative, amplitude * omega * cos(phase). The offset is zero
        // at launch and the shot crosses its own axis twice a cycle, which is
        // what makes the path read as a wave rather than as a shot that was
        // simply aimed wrong.
        Vec2 step = velocity;
        if (projectile.waveAmplitude > 0.0 && projectile.waveFrequency > 0.0 &&
            speed > kMinProjectileSpeed) {
            const double omega = 2.0 * kPi * projectile.waveFrequency;
            const double turn = omega * dt;
            // Sampled at the MIDDLE of the step, not at either end. Read at a
            // step boundary the cosines sum to sin(phase) plus a constant, and
            // that constant is a permanent sideways offset: the shot weaves
            // correctly about a line PARALLEL to the bearing it was fired on
            // instead of about the bearing itself, by a few units at the wasp's
            // numbers. The midpoint sum telescopes to exactly
            // amplitude * sin(phase), which is the curve this is meant to be.
            const Vec2 across{-velocity.y / speed, velocity.x / speed};
            step += across * (projectile.waveAmplitude * omega *
                              std::cos(projectile.wavePhase + turn * 0.5));
            projectile.wavePhase = wrapAngle(projectile.wavePhase + turn);
        }
        const double stepSpeed = step.length();

        // Range is a distance budget, not a timer: the last tick is shortened
        // so a fast shot dies exactly at its stated reach rather than one whole
        // tick past it. Measured on the STEP and not on the axis, so a weaving
        // shot spends the budget along the path it actually flies.
        Vec2 attempted = step;
        const double travel = stepSpeed * dt;
        if (travel > projectile.remainingDistance && travel > kMinStepSeconds) {
            attempted = step * (projectile.remainingDistance / travel);
        }

        double radius = 0.0;
        if (const Body* body = world.tryGet<Body>(e)) radius = body->radius;

        // Walls do not stop a shot: it flies over terrain as if the map were
        // open ground, so a volley fired along a corridor or across a bend
        // still reaches what it was aimed at. The world's edge is the one
        // thing it cannot cross -- the step still clamps to it, and that clamp
        // is what `blocked` reports.
        //
        // A carrot is the exception: it meets walls, and the edge, like a body
        // does, and comes off them mirror-fashion -- the part of its velocity
        // into the surface is turned round, the part along it kept. The
        // surface's normal is the way the resolver pushed it back out.
        const bool bounces = projectile.bouncesOffWalls;
        if ((projectile.wildOnly || (javascript != kInvalidIndex && projectile.petalConfigIndex == javascript)) &&
            terrain.segmentBlocked(transform.position, transform.position + attempted * dt,
                                   transform.realm)) {
            spentProjectiles_.push_back(e);
            return;
        }
        const StepOutcome out = stepCollide(terrain, transform.realm, transform.position,
                                            attempted, radius, dt, /*collideTerrain=*/bounces);
        projectile.remainingDistance -= out.displacement.length();
        if (!(projectile.remainingDistance > kSpentRangeEpsilon)) projectile.remainingDistance = 0.0;

        if (out.blocked && bounces) {
            const Vec2 pushedBack = out.displacement - attempted * dt;
            if (pushedBack.lengthSq() > 1e-12) {
                const Vec2 normal = pushedBack.normalized();
                const double into = velocity.x * normal.x + velocity.y * normal.y;
                if (into < 0.0) velocity -= normal * (2.0 * into);
            }
        } else if (out.blocked) {
            // The map edge eats shots.
            projectile.remainingDistance = 0.0;
            motion.velocity = {0, 0};
            spentProjectiles_.push_back(e);
            return;
        }

        motion.velocity = velocity;
        // Pointed along the STEP rather than along the axis: a weaving missile
        // that stayed square to its bearing would slide sideways like a crab.
        if (stepSpeed > kMinProjectileSpeed) transform.angle = step.angle();
        if (!(projectile.remainingDistance > 0.0)) {
            // Bouncing shots still hit along their final clipped segment.
            // Combat resolves and retires them in this same tick.
            if (bounces && out.displacement.lengthSq() > 0.0) return;
            motion.velocity = {0, 0};
            spentProjectiles_.push_back(e);
            return;
        }

        // The net under the distance rule. Every shot is spawned with its
        // range restated as a flight time, and a shot that cannot spend its
        // range -- a NaN velocity sanitised to zero, a step that rounds to no
        // movement -- must still die on that schedule instead of lying on the
        // ground until something walks into it. A whole tick of slack keeps
        // this strictly the backstop: the two clocks tie to within rounding,
        // and firing on the tie would cut a tick off ordinary flights.
        if (Lifetime* lifetime = world.tryGet<Lifetime>(e)) {
            lifetime->remainingSeconds -= dt;
            if (lifetime->remainingSeconds <= -net::kTickSeconds) {
                projectile.remainingDistance = 0.0;
                motion.velocity = {0, 0};
                spentProjectiles_.push_back(e);
            }
        }
    });

    // Expire spent shots here except a bouncing shot with a final swept
    // segment still pending in combat.
    for (const Entity e : spentProjectiles_) {
        if (world.isAlive(e) && !world.has<Dead>(e)) world.add<Dead>(e);
    }
}

void MovementSystem::collectSeekTargets(const World& world) {
    seekTargets_.clear();
    seekTargetsReady_ = true;

    // The reference seeks enemies rather than players or allied pets. Pets
    // share this query with wild mobs; the team check filters them below.
    queries_->mobTargets.each([&](Entity e, MobTag&, Transform& t, Faction& f, Health& h) {
        if (!h.alive()) return;
        seekTargets_.push_back({e, t.position, f.team, t.realm, world.has<GhostTag>(e) ? petalTier(world.tryGet<MobType>(e)->rarity) : -1});
    });
    // A target dummy draws a guided shot like the mob it is built from. The
    // players' own NPCs are not filed at all: a mob's volley that curled onto
    // the oracle would be wasted on something that takes no hits.
    queries_->npcTargets.each([&](Entity e, NpcTag&, Transform& t, Faction& f) {
        if (f.team == Team::Players) return;
        double practiceRadius = 0.0;
        if (const auto* npc = world.tryGet<Npc>(e)) {
            const auto& id = content().mob(npc->configIndex).id;
            const auto* body = world.tryGet<Body>(e);
            if (body && (id == "target_dummy" || id == "test_dummy")) {
                practiceRadius = std::max(0.0, body->radius);
            }
        }
        seekTargets_.push_back({e, t.position, f.team, t.realm, -1, practiceRadius});
    });
}

Entity MovementSystem::findSeekTarget(Entity self, const Projectile& projectile, Team team,
                                      Vec2 position, double heading, Realm realm, int ghostSightTier) const {
    // A config with a range but no cone re-aims within 45 degrees of the
    // firing bearing -- the reference's default. A full circle would let a
    // shot leave along a bearing nothing was ever fired on.
    const double cone = projectile.seekCone > 0.0 ? projectile.seekCone : kPi * 0.25;
    double bestDistanceSq = 0.0;
    Entity best = NULL_ENTITY;

    for (const SeekTarget& candidate : seekTargets_) {
        if (candidate.realm != realm || candidate.ghostTier > ghostSightTier) continue;
        if (candidate.entity == self || candidate.entity == projectile.owner) continue;
        if (candidate.entity == projectile.creditTo) continue;
        if (candidate.team == team || candidate.team == Team::Neutral) continue;

        const Vec2 toTarget = candidate.position - position;
        const double distanceSquared = toTarget.lengthSq();
        // A large practice target can be within the shot's reach even while
        // its centre is farther away. Keep the bearing and target ordering.
        const double range = projectile.seekRange + candidate.practiceRadius;
        // A target sitting exactly on the shot has no bearing to aim at.
        if (distanceSquared > range * range || distanceSquared < 1e-12) continue;
        // Strictly nearer, so an exact tie keeps the one found first.
        if (best != NULL_ENTITY && distanceSquared >= bestDistanceSq) continue;
        if (std::fabs(angleDelta(heading, toTarget.angle())) > cone) continue;

        bestDistanceSq = distanceSquared;
        best = candidate.entity;
    }
    return best;
}

Vec2 MovementSystem::aimAtLaunch(World& world, Entity self, Vec2 position,
                                 const Projectile& projectile, Vec2 velocity) {
    if (!seekTargetsReady_) collectSeekTargets(world);

    // A shot inherits its owner's team when it has none of its own, so a mob's
    // volley does not lock onto the mobs beside it.
    Team team = Team::Players;
    if (const Faction* faction = world.tryGet<Faction>(self)) team = faction->team;
    else if (const Faction* owner = world.tryGet<Faction>(projectile.owner)) team = owner->team;

    const double speed = velocity.length();
    const double heading = velocity.angle();
    const auto* at = world.tryGet<Transform>(self);
    const Entity owner = projectile.creditTo != NULL_ENTITY ? projectile.creditTo : projectile.owner;
    const auto* visuals = world.tryGet<PlayerVisuals>(owner);
    const Entity target = findSeekTarget(self, projectile, team, position, heading,
        at ? at->realm : Realm::Overworld, visuals ? visuals->ghostSightTier : -1);
    if (target == NULL_ENTITY) return velocity;

    const Transform* targetTransform = world.tryGet<Transform>(target);
    if (!targetTransform) return velocity;
    return Vec2::fromAngle((targetTransform->position - position).angle(), speed);
}

// ---------------------------------------------------------------------------
// Mob separation
// ---------------------------------------------------------------------------

bool MovementSystem::activeForSeparation(World& world, Entity entity, Vec2 position, Realm realm, Rarity rarity) const {
    // A boss is never off, the same exception the AI phase makes: it is an
    // announced event standing where the server said it would be, and a raid
    // arriving to find its escorts sitting inside each other is the visible
    // half of "asleep".
    if (alwaysSimulatesAsBoss(world, entity, rarity)) return true;
    // Nobody connected is the PERMISSIVE case, as it is in the reference's
    // activity field: with no observer there is nothing to save the work for,
    // and a bench or a test that never adds a player sees the unmodified rule.
    return separationObservers_.near(position, realm);
}

void MovementSystem::buildSeparationSet(World& world, const Terrain& terrain) {
    separationPlayers_.clear();
    queries_->playerPositions.each([&](Entity, PlayerTag&, Transform& transform) {
        if (!std::isfinite(transform.position.x) || !std::isfinite(transform.position.y)) return;
        separationPlayers_.push_back({transform.position, transform.realm});
    });
    separationObservers_.rebuild(separationPlayers_);

    // Retire last pass's slots before the set they index is dropped. The table
    // is keyed by entity INDEX, which the world recycles.
    for (const SeparationEntry& entry : separationSet_) {
        const std::uint32_t index = entityIndex(entry.entity);
        if (index < separationSlot_.size()) separationSlot_[index] = kNoSeparationEntry;
    }
    separationSet_.clear();
    separationGrid_.clearForDistinctEntities();
    std::array<bool, kMaxRealms> fitted{};
    waxRadiusPadding_.fill(0.0);

    const ContentRegistry& registry = content();
    queries_->mobBodies.each([&](Entity e, MobTag&, Transform& transform, Body& body,
                                 MobType& type) {
        // Summons keep their combat body and terrain hull.
        if (world.has<GhostTag>(e)) return;
        const auto* pet = world.tryGet<Pet>(e);
        if (pet && (pet->owner == NULL_ENTITY || registry.mob(type.configIndex).id != "void_zatan")) return;
        const Vec2 position = transform.position;
        // A degenerate coordinate makes the cell walks non-terminating and
        // would put a NaN into every push the mob takes part in. Such a mob
        // sits the pass out -- and, never entering the set, is excluded as a
        // push TARGET as well as a pusher.
        if (!std::isfinite(position.x) || !std::isfinite(position.y)) return;
        if (std::fabs(position.x) > kMaxSaneWorldCoord) return;
        if (std::fabs(position.y) > kMaxSaneWorldCoord) return;
        // Far from every flower: sit this tick out, the same LOD rule the AI
        // phase applies. A shove nobody is near enough to see is missed
        // outright rather than applied one-sided.
        if (!activeForSeparation(world, e, position, transform.realm, type.rarity)) return;

        SeparationEntry entry;
        if (pet) entry.zatanOwner = pet->owner;
        entry.entity = e;
        entry.position = position;
        entry.realm = transform.realm;
        entry.radius = sanitizeCollisionRadius(body.radius);
        entry.fullRadius = entry.radius;
        entry.wallRadius = mobWallRadius(&body);
        entry.squareHalf = squareMobHalfExtent(world,e);
        entry.angle = transform.angle;
        if (const BodySegment* segment = world.tryGet<BodySegment>(e)) {
            entry.chainHead = segment->chainHead;
            entry.ahead = segment->ahead;
            entry.behind = segment->behind;
        }
        if (const MobType* type = world.tryGet<MobType>(e)) {
            const MobConfig& config = registry.mob(type->configIndex);
            entry.radius *= mobBodyContactScale(config.id);
            entry.noCollision = config.noMobCollision;
            entry.pushableObstacle = pushableObstacle(config);
            entry.gardnChain = config.gardnChain;
            if (config.id == "garbage" && worldMaps) {
                const auto* map = worldMaps->forRealm(transform.realm);
                entry.garbageBag = world.has<WaveEnemy>(e) || (map && map->templateId() == "sewers");
            }
        }
        if(entry.squareHalf>0) entry.fullRadius = entry.radius = entry.squareHalf * 1.4142135623730951;
        // High-tier Zatan have enormous combat bodies. A small personal space
        // separates their centres without forcing them beyond the owner's leash.
        if (pet) {
            entry.radius = std::min(entry.radius, 32.0);
            entry.fullRadius = entry.radius;
        }
        if (const HoleTether* tether = world.tryGet<HoleTether>(e)) {
            if (tether->emerging) entry.emergingFrom = tether->hole;
        }

        const std::uint32_t index = entityIndex(e);
        if (index >= separationSlot_.size()) {
            separationSlot_.resize(static_cast<std::size_t>(index) + 1, kNoSeparationEntry);
        }
        separationSlot_[index] = static_cast<std::uint32_t>(separationSet_.size());
        separationSet_.push_back(entry);
        if (!entry.noCollision) {
            const auto realm = realmIndex(transform.realm);
            if (!fitted[realm]) {
                separationGrid_.fitEmptyRealm(transform.realm, terrain.realmSize(transform.realm));
                fitted[realm] = true;
            }
            separationGrid_.insert(e, transform.realm, position, entry.radius);
            auto& padding = waxRadiusPadding_[realmIndex(transform.realm)];
            padding = std::max(padding, entry.fullRadius - entry.radius);
        }
    });
}

void MovementSystem::separateMobs(World& world, const Terrain& terrain, double nowMillis,
                                  WorldPhaseTiming* timing) {
    using Clock = std::chrono::steady_clock;
    buildSeparationSet(world, terrain);
    if (separationSet_.empty()) return;

    // Jacobi, not in-place: every push is computed from the positions the pass
    // started with and applied afterwards, so the outcome does not depend on
    // the order the set happens to be walked in. Mass plays no part -- the
    // separation is symmetric and driven purely by the two radii.
    const ContentRegistry& registry = content();
    const auto silverfishIndex = registry.mobIndex("silverfish");
    const auto isSilverfish = [&](Entity entity) {
        return world.get<MobType>(entity).configIndex == silverfishIndex;
    };
    const auto accumulatePush = [&](SeparationEntry& self, SeparationScratch& scratch) {
        if (self.noCollision || (!self.garbageBag && !self.pushableObstacle &&
                                 anchoredAgainstKnockback(world, registry, self.entity))) return;
        // The grid files a mob under every cell its own circle touches, so a
        // query of this mob's radius plus the buffer already returns every
        // neighbour that can be inside the sum of the two radii.
        separationGrid_.query(self.realm, self.position, self.radius + kMobCollisionBuffer,
                              scratch.candidates, scratch.grid);

        for (const Entity candidate : scratch.candidates) {
            const std::uint32_t index = entityIndex(candidate);
            const std::uint32_t slot =
                index < separationSlot_.size() ? separationSlot_[index] : kNoSeparationEntry;
            if (slot == kNoSeparationEntry) continue;
            const SeparationEntry& other = separationSet_[slot];
            if (other.entity != candidate || other.entity == self.entity || other.zatanOwner != self.zatanOwner) continue;
            // Segments of one chain do not push each other where they are
            // joined: the chain pass holds that pair at its spacing. A
            // centipede's beads collide everywhere else, as gardn's do, so a
            // body that curls round on itself is pushed back out rather than
            // folding through its own beads; the chain pass turns the push into
            // a swing about the joints. A leech's tube never pushes itself.
            if (self.chainHead != NULL_ENTITY && self.chainHead == other.chainHead) {
                const bool joined = self.ahead == other.entity || self.behind == other.entity ||
                                    other.ahead == self.entity || other.behind == self.entity;
                if (joined || !(self.gardnChain && other.gardnChain)) continue;
            }
            // The exemption belongs to the PAIR: a mob flagged
            // no_mob_collision neither pushes nor is pushed.
            if (other.noCollision) continue;

            const Vec2 toOther = other.position - self.position;
            const double minDistance = self.radius + other.radius + kMobCollisionBuffer;
            const double squared = toOther.lengthSq();
            if (squared > minDistance * minDistance) continue;
            const double distance = std::sqrt(squared);
            if (!(distance < minDistance)) continue;
            const bool shaped = self.squareHalf>0 || other.squareHalf>0;
            BodyContactResult shape;
            if(shaped) {
                shape=shapedBodyContact(self.position,self.radius,self.squareHalf,self.angle,
                    other.position,other.radius,other.squareHalf,other.angle,kMobCollisionBuffer);
                if(shape.depth<=0) continue;
            }
            // A child still climbing out of the parent it was spawned inside
            // passes through it, both ways round, until the two are apart.
            if (self.emergingFrom == other.entity) {
                self.insideParent = true;
                continue;
            }
            if (other.emergingFrom == self.entity) continue;
            // Silverfish move their own bags through the carry constraint.
            const bool separateBags = self.garbageBag && other.garbageBag &&
                !world.has<WaveEnemy>(self.entity) && !world.has<WaveEnemy>(other.entity);
            if (self.garbageBag && !separateBags && (other.garbageBag || isSilverfish(other.entity) ||
                anchoredAgainstKnockback(world, registry, other.entity))) continue;
            self.garbageContact |= other.garbageBag && !self.garbageBag && !isSilverfish(self.entity);
            if (!(distance > 0.0)) {
                if (self.zatanOwner != NULL_ENTITY || self.garbageBag || other.garbageBag ||
                    self.pushableObstacle || other.pushableObstacle) {
                    // Coincident hatchlings need opposite normals on both worker lanes.
                    const auto lo = std::min(entityIndex(self.entity), entityIndex(other.entity));
                    const auto hi = std::max(entityIndex(self.entity), entityIndex(other.entity));
                    const auto phase = (lo * 2654435761u + hi * 2246822519u) & 1023u;
                    const double push = std::min(minDistance * 0.5, kMobSeparationMaxPushPerPair);
                    self.push += Vec2::fromAngle(phase * (2.0 * kPi / 1024.0),
                                                 self.entity < other.entity ? push : -push);
                }
                continue;
            }
            const double push = std::min((shaped ? shape.depth : minDistance - distance) * 0.5,
                                         kMobSeparationMaxPushPerPair);
            const Vec2 direction = toOther * (1.0 / distance);
            self.push -= (shaped?shape.normal:direction) * push;
        }
    };
    constexpr std::size_t batchSize = 16;
    const unsigned limit = workers ? std::min(workerLimit, workers->count()) : 0;
    separationScratch_.resize(limit + 1);
    const auto solveStarted = timing ? Clock::now() : Clock::time_point{};
    if (limit && separationSet_.size() >= 128) {
        workers->run((separationSet_.size() + batchSize - 1) / batchSize, limit,
                     [&](std::size_t batch, unsigned lane) {
            const auto end = std::min((batch + 1) * batchSize, separationSet_.size());
            for (std::size_t i = batch * batchSize; i < end; ++i)
                accumulatePush(separationSet_[i], separationScratch_[lane]);
        }, timing ? &timing->separationJoinMs : nullptr);
    } else {
        for (auto& entry : separationSet_) accumulatePush(entry, separationScratch_[0]);
    }

    if (timing) timing->separationSolveMs =
        std::chrono::duration<double, std::milli>(Clock::now() - solveStarted).count();

    // The cap is on the SUM, not on each pair: a mob wedged in a crowd would
    // otherwise be moved by every neighbour at once.
    const double cap = kMobSeparationMaxPushPerPair * kMobSeparationPushHeadroom;
    for (const SeparationEntry& entry : separationSet_) {
        // Out of its parent: from here on the two collide like any pair.
        if (entry.emergingFrom != NULL_ENTITY && !entry.insideParent) {
            if (HoleTether* tether = world.tryGet<HoleTether>(entry.entity)) {
                tether->emerging = false;
            }
        }
        if (entry.garbageContact) {
            constexpr double kGarbageContactLingerMillis = 150.0;
            if (auto* ai = world.tryGet<MobAi>(entry.entity)) {
                ai->garbageContactUntilMillis = nowMillis + kGarbageContactLingerMillis;
            }
        }
        if (entry.push.x == 0.0 && entry.push.y == 0.0) continue;
        Transform* transform = world.tryGet<Transform>(entry.entity);
        if (!transform) continue;
        // Separation must not shove a mob into a wall. This runs after the
        // wall pass, so a violation would be on screen for a whole tick. The
        // push is stepped, not resolved in one go: it can be longer than a
        // point is allowed to plunge into a thin wall in one substep.
        Vec2 position = entry.position;
        stepCollide(terrain, entry.realm, position, entry.push.clampedLength(entry.pushableObstacle ? 5.0 : cap),
                    entry.wallRadius, 1.0, true, entry.wallRadius > kMobWallRadius);
        if (!meteorDiscs_[realmIndex(entry.realm)].empty()) {
            stopMobAtMeteors(terrain, entry.realm, entry.position, position, entry.radius,
                             entry.wallRadius, entry.zatanOwner);
        }
        transform->position = position;
    }
}

} // namespace flix

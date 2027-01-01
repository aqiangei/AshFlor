#include "server/replication.h"

#include <algorithm>
#include <optional>
#include <array>
#include <atomic>
#include <cmath>

#include "server/systems/combat.h"
#include "server/systems/loot.h"
#include "server/systems/petals.h"
#include "shared/game/constants.h"
#include "shared/game/spatial.h"
#include "shared/game/terrain.h"

namespace flix {

void ClientView::deferPickup(const WireEvent& pickup) {
    for (auto& pending : deferredPickups) {
        if (pending.amount != pickup.amount || pending.flag != pickup.flag) continue;
        const auto remaining = UINT32_MAX - pending.pickupQuantity;
        pending.pickupQuantity += std::min(pickup.pickupQuantity, remaining);
        return;
    }
    deferredPickups.push_back(pickup);
}

const ClientView::Tracked* ClientView::trackedEntity(std::uint32_t id) const {
    const auto found = std::lower_bound(tracked.begin(), tracked.end(), id,
        [](const Tracked& entry, std::uint32_t key) { return entry.netId < key; });
    return found != tracked.end() && found->netId == id ? &*found : nullptr;
}

void ClientView::reset() {
    tracked.clear();
    selectionDistanceSq = 0;
    deferredPickups.clear();
    selfSent = false;
}

namespace {

/// ReplicationWireTotals as it is kept: one atomic per figure.
struct WireTotalCounters {
    using Counter = std::atomic<std::uint64_t>;
    Counter snapshots{0}, selfBytes{0};
    Counter spawnBytes{0}, spawnRecords{0};
    Counter updateBytes{0}, updateRecords{0};
    Counter removalBytes{0}, removalRecords{0};
    Counter eventBytes{0}, eventRecords{0};
    std::array<Counter, ReplicationWireTotals::kEntityKinds> updateBytesByKind{};
    std::array<Counter, ReplicationWireTotals::kEntityKinds> updateRecordsByKind{};
    std::array<Counter, ReplicationWireTotals::kUpdateFields> updateFieldRecords{};
    std::array<Counter, ReplicationWireTotals::kEventKinds> eventBytesByKind{};
    std::array<Counter, ReplicationWireTotals::kEventKinds> eventRecordsByKind{};
};

WireTotalCounters& wireTotalCounters() {
    static WireTotalCounters counters;
    return counters;
}

/// One snapshot's share of the totals, gathered in plain integers while the
/// snapshot is written and added to the shared counters once at the end.
struct WireMeter {
    ReplicationWireTotals local;

    void update(net::EntityKind kind, std::uint16_t mask, std::size_t bytes) {
        const std::size_t k = std::min<std::size_t>(static_cast<std::size_t>(kind),
                                                    ReplicationWireTotals::kEntityKinds - 1);
        local.updateBytesByKind[k] += bytes;
        ++local.updateRecordsByKind[k];
        for (std::size_t bit = 0; bit < ReplicationWireTotals::kUpdateFields; ++bit) {
            if (mask & (1u << bit)) ++local.updateFieldRecords[bit];
        }
    }

    void event(net::EventKind kind, std::size_t bytes) {
        const std::size_t k = std::min<std::size_t>(static_cast<std::size_t>(kind),
                                                    ReplicationWireTotals::kEventKinds - 1);
        local.eventBytesByKind[k] += bytes;
        ++local.eventRecordsByKind[k];
    }

    void flush() const {
        const auto relaxed = std::memory_order_relaxed;
        WireTotalCounters& total = wireTotalCounters();
        total.snapshots.fetch_add(1, relaxed);
        total.selfBytes.fetch_add(local.selfBytes, relaxed);
        total.spawnBytes.fetch_add(local.spawnBytes, relaxed);
        total.spawnRecords.fetch_add(local.spawnRecords, relaxed);
        total.updateBytes.fetch_add(local.updateBytes, relaxed);
        total.updateRecords.fetch_add(local.updateRecords, relaxed);
        total.removalBytes.fetch_add(local.removalBytes, relaxed);
        total.removalRecords.fetch_add(local.removalRecords, relaxed);
        total.eventBytes.fetch_add(local.eventBytes, relaxed);
        total.eventRecords.fetch_add(local.eventRecords, relaxed);
        for (std::size_t i = 0; i < ReplicationWireTotals::kEntityKinds; ++i) {
            if (local.updateRecordsByKind[i] == 0) continue;
            total.updateBytesByKind[i].fetch_add(local.updateBytesByKind[i], relaxed);
            total.updateRecordsByKind[i].fetch_add(local.updateRecordsByKind[i], relaxed);
        }
        for (std::size_t i = 0; i < ReplicationWireTotals::kUpdateFields; ++i) {
            if (local.updateFieldRecords[i] != 0)
                total.updateFieldRecords[i].fetch_add(local.updateFieldRecords[i], relaxed);
        }
        for (std::size_t i = 0; i < ReplicationWireTotals::kEventKinds; ++i) {
            if (local.eventRecordsByKind[i] == 0) continue;
            total.eventBytesByKind[i].fetch_add(local.eventBytesByKind[i], relaxed);
            total.eventRecordsByKind[i].fetch_add(local.eventRecordsByKind[i], relaxed);
        }
    }
};

/// A position as the client decodes it from ByteWriter::position: each axis
/// through an f32. What Tracked holds, so that a FieldPositionDelta is
/// measured from the very value the client will add it to.
Vec2 wirePosition(Vec2 p) {
    return {static_cast<double>(static_cast<float>(p.x)),
            static_cast<double>(static_cast<float>(p.y))};
}

/// FNV-1a over a skin id, for Tracked's change detection only.
///
/// A collision would cost one player one missed skin change until anything
/// else about their visuals moved, which for server-minted ids (a millisecond
/// clock plus a random tail) is not a case that occurs. The alternative --
/// keeping the id itself beside every tracked entity in every view -- costs
/// memory on every mob on the map, for all of them.
std::uint32_t skinIdHash(const std::string& id) {
    std::uint32_t h = 2166136261u;
    for (const char c : id) {
        h ^= static_cast<std::uint8_t>(c);
        h *= 16777619u;
    }
    return h;
}

/// The radius an entity is described at: its body's, or 10 for one without.
///
/// Webs and liquid pools show their actual reach. Other bodyless effects
/// can represent a small source, such as a pollen grain, with a wider reach.
double replicatedRadius(World& world, Entity e) {
    if (const Body* body = world.tryGet<Body>(e)) return body->radius;
    // A sacrifice's star, which is twice the mob it summons.
    if (const SacrificeRitual* ritual = world.tryGet<SacrificeRitual>(e)) return ritual->radius;
    // An opened tomb, at the size the tomb was drawn.
    if (const MobRemains* remains = world.tryGet<MobRemains>(e)) return remains->radius;
    if (const GroundEffect* effect = world.tryGet<GroundEffect>(e)) {
        const auto kind = effect->kind;
        const bool spill = isFluidField(kind);
        if ((spill || kind == GroundEffectKind::Web || kind == GroundEffectKind::ElectricWeb ||
             kind == GroundEffectKind::BlinkLanding) &&
            effect->radius > 0.0) return effect->radius;
    }
    return 10.0;
}

/// The facing an entity is described at: its transform's, except for a
/// flower's petal, which is sent the way its INSTANCE faces. That is the same
/// number for every petal but a clump's grain, whose transform holds the
/// clump's shared ring bearing while the grain itself faces out along its own
/// sub-bearing -- and the client needs the latter to turn a stinger's grains
/// in towards the middle of their clump.
double replicatedAngle(World& world, Entity e, const Transform& transform) {
    if (const PetalInstance* instance = world.tryGet<PetalInstance>(e)) {
        return instance->facingAngle;
    }
    return transform.angle;
}

/// Whose a record is, from the VIEWER's side: SpawnForeign when a player other
/// than the viewer owns it, plus SpawnIsPet on a shot a pet fired. Zero for
/// anything no player owns and for everything of the viewer's own.
///
/// A petal names its flower and a pet its owner. A shot names both the body
/// that fired it and the player it credits, which differ exactly when a pet
/// fired it -- and it can outlive either, so a shot is judged by its own
/// side first: a wild mob's is never on the players' team.
///
/// The viewer is matched by connection as well as by body, because a
/// splitter's parked half is not `viewer` and is still the viewer's own.
std::uint8_t ownershipFlags(World& world, Entity e, Entity viewer,
                            net::ConnectionId viewerOwner, Entity* owner = nullptr) {
    Entity player = NULL_ENTITY;
    std::uint8_t flags = 0;
    const auto isViewer = [&](Entity entity) {
        if (entity == viewer) return true;
        const auto* account = world.tryGet<PlayerAccount>(entity);
        return account && viewerOwner != 0 && account->connection == viewerOwner;
    };
    if (const PetalInstance* instance = world.tryGet<PetalInstance>(e)) {
        // A loan is visible to the flower carrying it and to its lender.
        if (instance->slot == kLentPetalSlot && isViewer(instance->creditTo)) return 0;
        player = instance->owner;
    } else if (const Pet* pet = world.tryGet<Pet>(e)) {
        player = pet->owner;
    } else if (const Projectile* shot = world.tryGet<Projectile>(e)) {
        const Faction* side = world.tryGet<Faction>(e);
        if (side == nullptr || side->team != Team::Players) return 0;
        player = shot->creditTo;
        if (shot->owner != shot->creditTo) flags |= net::SpawnIsPet;
        else if (player != NULL_ENTITY && isViewer(player)) flags |= net::SpawnOwnShot;
    } else if (const GroundEffect* field = world.tryGet<GroundEffect>(e)) {
        player = field->owner;
        if (const Pet* pet = world.tryGet<Pet>(player)) {
            player = pet->owner;
            flags |= net::SpawnIsPet;
        } else if (!world.has<PlayerTag>(player)) return 0;
    } else if (const PlantedMeteor* meteor = world.tryGet<PlantedMeteor>(e)) {
        player = meteor->owner;
    } else if (const HoneyBait* honey = world.tryGet<HoneyBait>(e)) {
        player = honey->owner;
    } else {
        return 0;
    }
    if (owner) *owner = player;
    return isViewer(player) ? flags : flags | net::SpawnForeign;
}

} // namespace

std::uint8_t computeEntityState(World& world, Entity e, double nowMillis) {
    std::uint8_t state = 0;

    if (const Health* health = world.tryGet<Health>(e)) {
        if (nowMillis < health->flashUntilMillis) state |= net::StateHurt;
        if (nowMillis < health->invulnerableUntilMillis) state |= net::StateInvulnerable;
    }
    if (const Afflictions* afflictions = world.tryGet<Afflictions>(e)) {
        if (afflictions->poisoned(nowMillis)) state |= net::StatePoisoned;
        if (afflictions->slowed(nowMillis) || afflictions->frostSpeed(nowMillis) < 1.0)
            state |= net::StateSlowed;
    }
    if (const PlayerInput* input = world.tryGet<PlayerInput>(e)) {
        if (input->current.attacking()) state |= net::StateAttacking;
        if (input->current.defending()) state |= net::StateDefending;
    }
    if (const MobAi* ai = world.tryGet<MobAi>(e)) {
        // A mending mob holds its target only to run from it, and a starfish
        // spinning as if it were hunting would say the opposite. So does a
        // digger on its last tenth.
        if (ai->target != NULL_ENTITY && !(ai->recoverPerSecond > 0.0)) {
            state |= net::StateChasing;
        }
        if (nowMillis < ai->stingLoadedAtMillis) state |= net::StateUnloaded;
    }
    // On a pad and charging it -- which the pad a jump put the flower down on
    // is not, until the flower has stepped off it. A cooldown blocks the jump,
    // not the charge, so a flower back on that pad spins all the same.
    if (const TeleporterState* pads = world.tryGet<TeleporterState>(e)) {
        if (pads->pad >= 0 && !pads->arriving) state |= net::StatePadCharging;
    }
    if (world.has<Dead>(e)) state |= net::StateDead;
    // A sacrifice whose pentagram is drawn and whose mob is out. See
    // net::StateRitualComplete.
    if (const SacrificeRitual* ritual = world.tryGet<SacrificeRitual>(e)) {
        if (ritual->mob != NULL_ENTITY) state |= net::StateRitualComplete;
    }

    return state;
}

PlayerVisualState computePlayerVisuals(World& world, Entity e, double nowMillis) {
    PlayerVisualState out;
    if (!world.has<PlayerTag>(e)) return out;
    if(const auto* burrow=world.tryGet<BurrowState>(e))if(burrow->active&&nowMillis<burrow->untilMillis)out.renderFlags|=PlayerRenderBurrowed;
    if (const auto* swallowed = world.tryGet<WormSwallow>(e);
        swallowed && swallowed->worm != NULL_ENTITY && nowMillis < swallowed->releaseAtMillis)
        out.renderFlags |= PlayerRenderSwallowed;

    if (const PlayerVisuals* visuals = world.tryGet<PlayerVisuals>(e)) {
        out.faceFlags = visuals->faceFlags;
        out.equipFlags = visuals->equipFlags;
        out.renderFlags |= (visuals->renderFlags & ~0xc000u)
            | (std::uint32_t(visuals->crownRank) << 14)
            | (std::uint32_t(visuals->medalStyle) << 8)
            | (std::uint32_t(visuals->disguise) << 16);
        // Borrowed, not copied; see PlayerVisualState::equippedSkinId.
        if (!visuals->equippedSkinId.empty()) out.equippedSkinId = &visuals->equippedSkinId;
        if (visuals->glitched) out.renderFlags |= PlayerRenderGlitch;
        // The corruption face also warns a flower when it enters an Apex aura.
        if (visuals->corrupted || visuals->equippedCorruption || visuals->nearbyCorruption ||
            visuals->hyperCorruptionExposed) out.faceFlags |= FaceHasCorruption;
    }
    if (const Afflictions* afflictions = world.tryGet<Afflictions>(e)) {
        if (afflictions->poisoned(nowMillis)) out.faceFlags |= FacePoisoned;
        if (nowMillis < afflictions->blindUntilMillis) out.renderFlags |= PlayerRenderBlinded;
        // A dandelion's lockout, which the client washes the body toward white
        // for. Derived from the timer rather than stored on PlayerVisuals for
        // the reason poison is: the affliction expires on its own clock, and a
        // flag written when it landed would need a second writer to clear it.
        if (afflictions->healBlocked(nowMillis)) out.faceFlags |= FaceDandelioned;
    }
    if (const PlayerInput* input = world.tryGet<PlayerInput>(e)) {
        // The ring itself gives defend precedence when both keys are held, so
        // the face must make the same choice rather than advertising a lunge.
        if (input->current.defending()) out.faceFlags |= FaceDefending;
        else if (input->current.attacking()) out.faceFlags |= FaceAttacking;
    }
    if (world.has<Dead>(e)) out.faceFlags |= FaceDeadEyes;
    // A bandage's Undead, which everyone sees: the flower is wrapped in it.
    if (world.has<Undead>(e)) out.faceFlags |= FaceUndead;
    if (const PlayerProgress* progress = world.tryGet<PlayerProgress>(e)) {
        out.level = static_cast<std::uint16_t>(std::max(1, progress->level));
    }
    // Shell's shield, measured against the pool it is protecting: the bar the
    // client draws it on is the health bar, so max health is the only scale it
    // can be quantised against.
    if (const ShieldState* shield = world.tryGet<ShieldState>(e)) {
        const Health* health = world.tryGet<Health>(e);
        if (shield->active() && health != nullptr && health->max > 0) {
            out.shield = static_cast<std::uint8_t>(
                std::lround(clamp(shield->amount / health->max, 0.0, 1.0) * 255.0));
        }
    }
    if (const ArenaScore* arena = world.tryGet<ArenaScore>(e)) {
        out.arenaScore = static_cast<std::uint32_t>(
            clamp(arena->score, 0.0, static_cast<double>(0xFFFFFFFFu)));
    }
    if (const Loadout* loadout = world.tryGet<Loadout>(e)) {
        // The best rarity ANYWHERE in the loadout, empty slots ignored: the
        // level label under the flower is tinted with it, which is how a
        // passing flower advertises what it is carrying.
        for (const LoadoutSlot& slot : loadout->slots) {
            if (slot.empty()) continue;
            if (petalRank(slot.rarity) > petalRank(out.bestRarity) ||
                (slot.rarity == Rarity::PermanentHyper && out.bestRarity == Rarity::Apex)) {
                out.bestRarity = slot.rarity;
            }
        }
    }
    return out;
}

static double snapshotBodyRadius(const World& world, Entity e, const Replicated& info) {
    const auto* body = (info.kind == net::EntityKind::Mob || info.kind == net::EntityKind::Npc)
        ? world.tryGet<Body>(e) : nullptr;
    return body && std::isfinite(body->radius) ? std::max(0.0, body->radius) : 0.0;
}

Replicator::VisibleEntity Replicator::describe(World& world, Entity e, const NetId& id,
                                                const Replicated& info, const Transform& at, double nowMillis) {
    return {at.position, at.realm, id.value, &info, world.tryGet<DropItem>(e),
            world.tryGet<GhostSparkle>(e), ghostBodyOrRing(world, e), snapshotBodyRadius(world, e, info),
            replicatedAngle(world, e, at), replicatedRadius(world, e),
            static_cast<std::uint8_t>(computeEntityState(world, e, nowMillis) & net::kReplicatedStateBits),
            world.tryGet<Health>(e)};
}

void Replicator::prepareParallelReads() {
    (void)componentId<Afflictions>();
    (void)componentId<ArenaScore>();
    (void)componentId<Body>();
    (void)componentId<BurrowState>();
    (void)componentId<WormSwallow>();
    (void)componentId<Dead>();
    (void)componentId<DropItem>();
    (void)componentId<Faction>();
    (void)componentId<GhostTag>();
    (void)componentId<GroundEffect>();
    (void)componentId<Health>();
    (void)componentId<Loadout>();
    (void)componentId<ManaPool>();
    (void)componentId<MobAi>();
    (void)componentId<MobRemains>();
    (void)componentId<MobRingPetal>();
    (void)componentId<NetId>();
    (void)componentId<Npc>();
    (void)componentId<Pet>();
    (void)componentId<PetalInstance>();
    (void)componentId<PetalSlotState>();
    (void)componentId<PlayerAccount>();
    (void)componentId<PlayerInput>();
    (void)componentId<PlayerLocation>();
    (void)componentId<PlayerProgress>();
    (void)componentId<PlayerTag>();
    (void)componentId<PlayerVisuals>();
    (void)componentId<Projectile>();
    (void)componentId<Replicated>();
    (void)componentId<SacrificeRitual>();
    (void)componentId<ShieldState>();
    (void)componentId<TeleporterState>();
    (void)componentId<Transform>();
    (void)componentId<Undead>();
}

void Replicator::sortCandidatesByNetId() {
    if (candidates_.size() < 256) {
        std::sort(candidates_.begin(), candidates_.end(),
                  [](const Candidate& a, const Candidate& b) { return a.netId < b.netId; });
        return;
    }

    // Count each byte in one scan. Stable passes from low to high byte
    // produce unsigned ID order; a byte shared by every ID needs no pass.
    std::array<std::array<unsigned, 256>, 4> counts{};
    const auto firstId = candidates_.front().netId;
    std::uint32_t differing = 0;
    for (const Candidate& candidate : candidates_) {
        const std::uint32_t id = candidate.netId;
        differing |= id ^ firstId;
        ++counts[0][id & 255];
        ++counts[1][(id >> 8) & 255];
        ++counts[2][(id >> 16) & 255];
        ++counts[3][id >> 24];
    }
    sortScratch_.resize(candidates_.size());
    for (unsigned byte = 0; byte < 4; ++byte) {
        const unsigned shift = 8 * byte;
        if (((differing >> shift) & 255) == 0) continue;
        auto& offset = counts[byte];
        unsigned next = 0;
        for (unsigned& count : offset) {
            const unsigned length = count;
            count = next;
            next += length;
        }
        for (const Candidate& candidate : candidates_)
            sortScratch_[offset[(candidate.netId >> shift) & 255]++] = candidate;
        candidates_.swap(sortScratch_);
    }
}

void Replicator::build(World& world, Entity viewer, ClientView& view,
                       const Frame& frame, ByteWriter& out) {
    const Transform* viewerTransform = world.tryGet<Transform>(viewer);
    if (!viewerTransform) return;

    const Vec2 flower = viewerTransform->position;
    // The viewer sees its own realm and nothing else. Every realm's
    // coordinates start at (0, 0), so a position alone says nothing about
    // whether an entity is anywhere near this client -- it has to be in the
    // same space first.
    const Realm realm = viewerTransform->realm;
    Vec2 viewport{kViewportWidth, kViewportHeight};
    if (frame.viewport) {
        viewport = *frame.viewport;
    } else if (const PlayerLocation* location = world.tryGet<PlayerLocation>(viewer)) {
        viewport = location->viewport;
    }
    Vec2 focus = flower;
    const auto* mods = world.tryGet<PlayerModifiers>(viewer);
    const auto* mana = world.tryGet<ManaPool>(viewer);
    const auto* aim = world.tryGet<PlayerInput>(viewer);
    if (mods && mods->magicAntennae && mana && mana->current >= 1 && aim)
        focus += Vec2::fromAngle(aim->current.aimAngle, 80.0);
    const Vec2 centre = frame.terrain ?
        boundedViewportCentre(focus, viewport, frame.terrain->cameraExtent(realm)) : focus;
    // A RECTANGLE, per axis, sized off the window the client says it is
    // drawing: the reference builds the same box every frame from the viewport
    // reported by the latest input packet, so a resize or a zoom widens what is
    // streamed on the very next tick rather than at the next join. The bound is
    // exclusive at exactly the edge, as the reference's `>=` test is.
    //
    // The drawn half, plus a margin. Up to the default screen the margin
    // scales with the viewport, so the box is exactly viewportReach viewports.
    // Past it, the margin stops growing. The margin exists so an entity is
    // known before it comes on screen, and things move at the same speed in
    // world units however far out the camera is. A ten-screen antennae view
    // still has to stream every entity it draws (all of the drawn half), but
    // not a margin ten screens wide: that would be the whole map.
    const auto halfExtent = [&](double axis, double defaultAxis, double multiple) {
        return axis * 0.5 + std::min(axis, defaultAxis) * (multiple - 0.5);
    };
    const double outerReach = frame.loadShedding ? 1.2 : viewportReach;
    const double reachX = halfExtent(viewport.x, kViewportWidth, outerReach);
    const double reachY = halfExtent(viewport.y, kViewportHeight, outerReach);

    const auto outsideView = [&](Vec2 at, double padding = 0.0) {
        const double dx = at.x - centre.x;
        const double dy = at.y - centre.y;
        return std::abs(dx) >= reachX + padding || std::abs(dy) >= reachY + padding;
    };
    // The inner box, on the same axes: inside it an entity is drawn, or close
    // enough to being drawn that it has to be current. Built the same way, so
    // everything on a big screen is updated every snapshot and the margin
    // around it stays the default screen's.
    // Under load, keep the full visible rectangle but sample distant mobs
    // at the existing far cadence even when the camera is pulled back.
    const double nearWidth = frame.loadShedding ? std::min(viewport.x, kViewportWidth) : viewport.x;
    const double nearHeight = frame.loadShedding ? std::min(viewport.y, kViewportHeight) : viewport.y;
    const double nearX = halfExtent(nearWidth, kViewportWidth, nearReach);
    const double nearY = halfExtent(nearHeight, kViewportHeight, nearReach);
    // Measured to the nearest edge of the BODY, not its centre. The margin is
    // a quarter screen, 270 units top and bottom, and an ultra is a radius of
    // 300 and more: tested on its centre, one can stand half on screen while
    // it is still in the far band, and step there at a quarter rate. The
    // extra quarter covers art drawn past the hitbox (visual_scale reaches
    // ~1.16) and the bar under the body.
    const double mobNearX = halfExtent(viewport.x, kViewportWidth, nearReach);
    const double mobNearY = halfExtent(viewport.y, kViewportHeight, nearReach);
    const auto outsideNearBox = [&](Vec2 at, double radius, bool mob = false) {
        const double reach = radius * kMobVisualReachPerRadius;
        const double dx = at.x - centre.x;
        const double dy = at.y - centre.y;
        return std::abs(dx) - reach >= (mob ? mobNearX : nearX) ||
            std::abs(dy) - reach >= (mob ? mobNearY : nearY);
    };
    // At most seven other squad bodies, scanned linearly: a set would cost
    // more to build each tick than it could ever save looking through.
    const auto exempt = [&](Entity e) {
        return frame.alwaysVisible != nullptr &&
               std::find(frame.alwaysVisible->begin(), frame.alwaysVisible->end(), e) !=
                   frame.alwaysVisible->end();
    };

    // --- gather what is in view ------------------------------------------
    candidates_.clear();
    constexpr double kNearbyLootReach = 700.0;
    std::array<Candidate, 48> nearbyLoot{};
    std::size_t nearbyLootCount = 0;
    std::optional<std::size_t> nearestHighDrop;
    const auto nearer = [](const Candidate& a, const Candidate& b) {
        if (a.selectionKey != b.selectionKey) return a.selectionKey < b.selectionKey;
        return a.netId < b.netId;
    };
    // The connection behind the viewer's body, which is what a drop's
    // reservation is keyed by -- a body dies, a claim does not. Read once
    // rather than per candidate entity.
    const PlayerAccount* viewerAccount = world.tryGet<PlayerAccount>(viewer);
    const net::ConnectionId viewerOwner =
        viewerAccount != nullptr ? viewerAccount->connection : 0;
    const auto hidden = [&](std::uint8_t flags) {
        if (!(flags & net::SpawnForeign)) return false;
        const auto setting = (flags & net::SpawnIsPet) ? net::InputHideForeignPets
                                                      : net::InputHideForeignPetals;
        return (frame.visibility & setting) != 0;
    };
    const bool hideOutsideSquad = (frame.visibility & net::InputHideOutsideSquad) != 0;
    const auto inSquad = [&](Entity owner) {
        if (exempt(owner)) return true;
        const auto* account = world.tryGet<PlayerAccount>(owner);
        if (!frame.alwaysVisible || !account || account->connection == 0) return false;
        return std::any_of(frame.alwaysVisible->begin(), frame.alwaysVisible->end(), [&](Entity member) {
            const auto* teammate = world.tryGet<PlayerAccount>(member);
            return teammate && teammate->connection == account->connection;
        });
    };
    const auto gather = [&](Entity e, const VisibleEntity& entry, bool indexed,
                            double knownDistanceSq = -1.0) {
        if (e != viewer && entry.realm != realm) return;
        const auto& info = *entry.info;
        const bool mob = info.kind == net::EntityKind::Mob;
        const double radius = entry.radius;
        if (e != viewer && outsideView(entry.position, radius * kMobVisualReachPerRadius) && !exempt(e)) return;
        bool beamOnly = false;
        if (frame.visibility) {
            Entity owner = NULL_ENTITY;
            const auto flags = info.spawnFlags | ownershipFlags(world, e, viewer, viewerOwner, &owner);
            if (hidden(flags)) return;
            const bool equipment = info.kind == net::EntityKind::Petal || (mob && (flags & net::SpawnIsPet));
            if (hideOutsideSquad && equipment && (flags & net::SpawnForeign) &&
                !inSquad(owner) && !CombatSystem::canDamage(world, e, viewer)) {
                beamOnly = info.kind == net::EntityKind::Petal && petalIsLaser(content().petal(info.typeIndex));
                if (!beamOnly) return;
            }
        }
        if (const auto* sparkle = indexed ? entry.sparkle : world.tryGet<GhostSparkle>(e)) {
            if (!isStanding(world, sparkle->ghost)) return;
            const auto* visuals = world.tryGet<PlayerVisuals>(viewer);
            if (visuals && visuals->canSeeGhost(world.tryGet<MobType>(sparkle->ghost)->rarity)) return;
        }
        if (const auto* ghost = indexed ? entry.ghost : ghostBodyOrRing(world, e)) {
            const auto* visuals = world.tryGet<PlayerVisuals>(viewer);
            if (!visuals || !visuals->canSeeGhost(ghost->rarity)) return;
        }
        const DropItem* drop = indexed ? entry.drop : world.tryGet<DropItem>(e);
        if (drop) {
            if (!drop->eligible.empty() && !claimed(drop->eligible, viewer, viewerOwner)) return;
            if (claimed(drop->pickedUpBy, viewer, viewerOwner)) return;
        }
        // The viewer's own body is always replicated, however the camera sits:
        // losing it would leave the client with no flower of its own to draw,
        // and no SpawnIsSelf record to learn which net id is its own.
        // A squadmate is exempt for its own reason -- see Frame::alwaysVisible
        // -- but only within the viewer's realm: a party member in the maze has
        // no position that means anything on an overworld screen.
        const double distanceSq = knownDistanceSq >= 0 ? knownDistanceSq : flix::distanceSq(entry.position, flower);
        if (drop && !frame.showAllVisibleLoot && info.rarity < Rarity::Ultra) {
            if (distanceSq > kNearbyLootReach * kNearbyLootReach) return;
            // Keep only the nearest low-tier stacks. High tiers and the
            // observer keep their existing priority in the snapshot.
            const Candidate candidate{e, distanceSq, entry.netId, false, info.kind};
            auto end = nearbyLoot.begin() + nearbyLootCount;
            if (nearbyLootCount < nearbyLoot.size()) {
                *end = candidate;
                ++nearbyLootCount;
                std::push_heap(nearbyLoot.begin(), end + 1, nearer);
            } else if (nearer(candidate, nearbyLoot.front())) {
                std::pop_heap(nearbyLoot.begin(), end, nearer);
                *(end - 1) = candidate;
                std::push_heap(nearbyLoot.begin(), end, nearer);
            }
            return;
        }
        // Reserve the observer and squad bodies before ordinary viewport candidates.
        // Without this priority, far squadmates lose their map positions at the cap.
        double selectionKey = distanceSq;
        if (e == viewer) selectionKey = -4.0;
        else if (exempt(e)) selectionKey = -3.5;
        else if (mob && !outsideNearBox(entry.position, radius, true))
            selectionKey = -2.0 - 1.0 / (1.0 + distanceSq);
        else if (drop && !outsideNearBox(entry.position, 0.0)) {
            selectionKey = -1.0 / (1.0 + distanceSq);
            const Candidate stack{e, selectionKey, entry.netId, beamOnly, info.kind};
            if (info.rarity >= Rarity::Ultra &&
                (!nearestHighDrop || nearer(stack, candidates_[*nearestHighDrop]))) {
                nearestHighDrop = candidates_.size();
            }
        }
        candidates_.push_back({e, selectionKey, entry.netId, beamOnly, info.kind});
    };

    const auto gatherUnindexed = [&](Entity e, const NetId& id, const Replicated& info, const Transform& at) {
        if (at.realm != realm && e != viewer) return;
        gather(e, {at.position, at.realm, id.value, &info, nullptr, nullptr, nullptr,
                   snapshotBodyRadius(world, e, info)}, false);
    };

    const Vec2 corner{reachX + frame.mobRadiusPadding, reachY + frame.mobRadiusPadding};
    const Vec2 min = centre - corner;
    const Vec2 max = centre + corner;
    const auto gatherExtraBodies = [&](bool alreadyQueried) {
        const auto addBody = [&](Entity e) {
            if (alreadyQueried && std::find(nearbyEntities_.begin(), nearbyEntities_.end(), e) != nearbyEntities_.end())
                return;
            const auto* id = world.tryGet<NetId>(e);
            const auto* at = world.tryGet<Transform>(e);
            const auto* info = world.tryGet<Replicated>(e);
            if (id && at && info) gatherUnindexed(e, *id, *info, *at);
        };
        addBody(viewer);
        if (!frame.alwaysVisible) return;
        const auto& group = *frame.alwaysVisible;
        for (auto it = group.begin(); it != group.end(); ++it)
            if (*it != viewer && std::find(group.begin(), it, *it) == it) addBody(*it);
    };

    // An earlier crowded snapshot suggests a search radius. Mobs, loot and
    // watched bodies can outrank nearby projectiles at any distance. Include
    // those separately and require a full budget of eligible current winners
    // before accepting the smaller query.
    const double limit = view.selectionDistanceSq;
    const auto gatherLimited = [&]() {
        if (!(limit > 0.0) || !frame.entityGrid || !frame.indexedEntities ||
            !frame.priorityEntities || frame.priorityEntities->size() > maxEntities || !std::isfinite(limit) ||
            !std::isfinite(flower.x) || !std::isfinite(flower.y)) return false;
        const double radius = std::sqrt(limit);
        const Vec2 extent{radius + 1.0, radius + 1.0};
        frame.entityGrid->queryPointBuckets(realm, flower - extent, flower + extent, nearbyEntities_);
        const auto& entries = *frame.indexedEntities;
        for (Entity e : nearbyEntities_) {
            const auto& entry = entries[entityIndex(e)];
            if (entry.info->kind == net::EntityKind::Mob || entry.drop || e == viewer || exempt(e)) continue;
            const double distanceSq = flix::distanceSq(entry.position, flower);
            if (distanceSq <= limit) gather(e, entry, true, distanceSq);
        }
        const auto ordinary = candidates_.size();
        for (Entity e : *frame.priorityEntities)
            if (e != viewer && !exempt(e)) gather(e, entries[entityIndex(e)], true);
        gatherExtraBodies(false);
        const auto inside = [&](const Candidate& c) { return c.selectionKey <= limit; };
        const auto priorityInside = std::count_if(candidates_.begin() + ordinary, candidates_.end(), inside) +
            std::count_if(nearbyLoot.begin(), nearbyLoot.begin() + nearbyLootCount, inside);
        if (ordinary + static_cast<std::size_t>(priorityInside) >= maxEntities) return true;
        nearbyLootCount = 0;
        nearestHighDrop.reset();
        candidates_.clear();
        return false;
    };
    const bool limited = gatherLimited();
    if (!limited) {
        if (frame.entityGrid &&
            std::isfinite(min.x) && std::isfinite(min.y) && std::isfinite(max.x) && std::isfinite(max.y)) {
            frame.entityGrid->queryPointBuckets(realm, min, max, nearbyEntities_);
            if (frame.indexedEntities) {
                for (Entity e : nearbyEntities_) gather(e, (*frame.indexedEntities)[entityIndex(e)], true);
            } else {
                for (Entity e : nearbyEntities_)
                    gatherUnindexed(e, world.get<NetId>(e), world.get<Replicated>(e), world.get<Transform>(e));
            }

            // A watched body and same-realm squadmates can be visible beyond the
            // indexed rectangle. Add them once if they did not come from a bucket.
            gatherExtraBodies(true);
        } else {
            Query<NetId, Replicated, Transform>{world}.each(
                [&](Entity e, NetId& id, Replicated& info, Transform& at) { gatherUnindexed(e, id, info, at); });
        }
    }
    candidates_.insert(candidates_.end(), nearbyLoot.begin(), nearbyLoot.begin() + nearbyLootCount);
    view.selectionDistanceSq = limited ? limit : 0.0;
    if (candidates_.size() > maxEntities) {
        // Keep one nearby claimable Ultra+ stack after the squad, ahead
        // of dense mobs. Additional loot must not crowd out threats.
        if (nearestHighDrop) candidates_[*nearestHighDrop].selectionKey = -3.25;
        std::nth_element(candidates_.begin(),
                         candidates_.begin() + static_cast<std::ptrdiff_t>(maxEntities),
                         candidates_.end(),
                         nearer);
        const double edge = candidates_[maxEntities].selectionKey;
        // Near the cap the full gather is cheaper than searching twice. A
        // successful limited search already proved the dense population.
        if ((limited || candidates_.size() - maxEntities >= maxEntities) &&
            edge > 0.0 && std::isfinite(edge))
            view.selectionDistanceSq = edge * 1.25;
        candidates_.resize(maxEntities);
    }
    // In net id order, so each record can name its entity by the gap from the
    // one before (see the Snapshots layout in protocol.h).
    sortCandidatesByNetId();

    WireMeter meter;
    const std::size_t wireStartAt = out.size();

    // --- header -----------------------------------------------------------
    out.u8(static_cast<std::uint8_t>(net::ServerMessage::Snapshot));
    out.u32(frame.tick);
    out.f64(frame.wallMillis.value_or(frame.nowMillis));

    // The viewer's own position, always: the camera eases toward it every
    // frame, so it never goes through the change-mask path.
    out.position(viewerTransform->position);

    // The viewer's own figures, at the exact values the HUD prints, but only
    // the groups that moved since this viewer was last told (net::SelfFields).
    // They sit still far more than they change, and restating all of them was
    // 34 bytes of every snapshot. Compared at the width they go out in, as
    // a health fraction is, so a change the wire cannot carry is no change.
    ClientView::SelfSent self;
    if (const Health* health = world.tryGet<Health>(viewer)) {
        self.health = static_cast<float>(health->current);
        self.maxHealth = static_cast<float>(health->max);
    }
    // A zero max is a flower wearing nothing that grants a pool, which is
    // almost all of them, and is what tells the client to draw no mana bar.
    if (const ManaPool* mana = world.tryGet<ManaPool>(viewer)) {
        self.mana = static_cast<float>(mana->current);
        self.maxMana = static_cast<float>(mana->max);
    }
    if (const auto* id = world.tryGet<NetId>(frame.splitOther)) {
        self.splitNetId = id->value;
        if (const auto* health = world.tryGet<Health>(frame.splitOther); health && health->max > 0)
            self.splitHealthRatio = static_cast<float>(clamp(health->current / health->max, 0.0, 1.0));
        if (const auto* transform = world.tryGet<Transform>(frame.splitOther))
            self.splitRealm = static_cast<std::uint8_t>(transform->realm);
        if (const auto* mana = world.tryGet<ManaPool>(frame.splitOther); mana && mana->max > 0) {
            self.splitMana = static_cast<float>(mana->current);
            self.splitMaxMana = static_cast<float>(mana->max);
        }
    }
    if (const auto* modifiers = world.tryGet<PlayerModifiers>(viewer))
        self.luck = std::isfinite(modifiers->luck) ? modifiers->luck : 1.0;
    const auto* pickupMods = world.tryGet<PlayerModifiers>(viewer);
    self.pickupReach = static_cast<float>(lootPickupReach(world.tryGet<Body>(viewer), pickupMods ? pickupMods->magnetism : 0.0));
    self.level = 1;
    self.wave = frame.wave;
    const auto remainingMillis = [&](double until) {
        return static_cast<float>(std::max(0.0, until - frame.nowMillis));
    };
    if (const auto* secondChance = world.tryGet<SecondChance>(viewer)) {
        self.secondChanceMillis = remainingMillis(secondChance->activeUntilMillis);
        self.secondChanceCooldownMillis = remainingMillis(secondChance->readyAtMillis);
    }
    if (const auto* bandage = world.tryGet<Undead>(viewer))
        self.bandageMillis = remainingMillis(bandage->untilMillis);
    if (const PlayerProgress* progress = world.tryGet<PlayerProgress>(viewer)) {
        self.totalXp = progress->totalXp;
        self.level = static_cast<std::uint16_t>(progress->level);
        self.stars = std::max(0.0, progress->stars);
    }
    const ClientView::SelfSent& last = view.self;
    std::uint8_t selfMask = 0;
    if (!view.selfSent || self.health != last.health || self.maxHealth != last.maxHealth) {
        selfMask |= net::SelfHealth;
    }
    if (!view.selfSent || self.mana != last.mana || self.maxMana != last.maxMana) {
        selfMask |= net::SelfMana;
    }
    if (!view.selfSent || self.totalXp != last.totalXp || self.level != last.level ||
        self.stars != last.stars) {
        selfMask |= net::SelfProgress;
    }
    if (self.splitNetId != last.splitNetId || self.splitMana != last.splitMana ||
        self.splitMaxMana != last.splitMaxMana || self.splitRealm != last.splitRealm ||
        self.splitHealthRatio != last.splitHealthRatio) {
        selfMask |= net::SelfSplitMana;
    }
    if (self.secondChanceMillis != last.secondChanceMillis ||
        self.secondChanceCooldownMillis != last.secondChanceCooldownMillis ||
        self.bandageMillis != last.bandageMillis) selfMask |= net::SelfCombatTimers;
    if (self.wave != last.wave) selfMask |= net::SelfWave;
    if (!view.selfSent || self.luck != last.luck) selfMask |= net::SelfLuck;
    if (!view.selfSent || self.pickupReach != last.pickupReach) selfMask |= net::SelfPickupReach;
    out.u8(selfMask);
    if (selfMask & net::SelfHealth) {
        out.f32(self.health);
        out.f32(self.maxHealth);
    }
    if (selfMask & net::SelfMana) {
        out.f32(self.mana);
        out.f32(self.maxMana);
    }
    if (selfMask & net::SelfProgress) {
        out.f64(self.totalXp);
        out.u16(self.level);
        out.f64(self.stars);
    }
    if (selfMask & net::SelfSplitMana) {
        out.u32(self.splitNetId);
        out.f32(self.splitMana);
        out.f32(self.splitMaxMana);
        out.f32(self.splitHealthRatio);
        out.u8(self.splitRealm);
    }
    if (selfMask & net::SelfCombatTimers) {
        out.f32(self.secondChanceMillis);
        out.f32(self.secondChanceCooldownMillis);
        out.f32(self.bandageMillis);
    }
    if (selfMask & net::SelfWave) {
        out.u32(self.wave.round);
        out.u32(self.wave.remainingMillis);
        out.u32(self.wave.durationMillis);
        out.u8(static_cast<std::uint8_t>(self.wave.theme));
    }
    if (selfMask & net::SelfLuck) out.f64(self.luck);
    if (selfMask & net::SelfPickupReach) out.f32(self.pickupReach);
    view.self = self;
    view.selfSent = true;

    // Which of the viewer's own slots are reloading or hurt, and by how much.
    // Only the owner's own bar draws the wedge and the drained tile, so this
    // rides the self block rather than the player's replicated visuals.
    //
    // Streamed rather than evented on purpose: a break event that a client
    // missed would leave its wedge sweeping forever, or its tile drained on a
    // petal long since back at full health.
    static_assert(net::kMaxReportedSlots == kLoadoutActiveSlots,
                  "the wire caps the slot list at the number of orbiting slots");
    const Loadout* viewerLoadout = world.tryGet<Loadout>(viewer);
    const PetalSlotState* viewerSlots = world.tryGet<PetalSlotState>(viewer);
    const PlayerModifiers* viewerModifiers = world.tryGet<PlayerModifiers>(viewer);

    // Self-hatching eggs can already be on the ring while their summons
    // are still charging. Expose that clock through the existing slot timer.
    std::array<double, kLoadoutActiveSlots> hatchRemaining{};
    std::array<int, kLoadoutActiveSlots> stormsPresent;
    stormsPresent.fill(-1);
    if (viewerLoadout && viewerSlots) {
        const auto* tree = world.tryGet<PlayerSkillTree>(viewer);
        std::array<int, kLoadoutActiveSlots> stormsWanted{};
        for (int i = 0; i < std::min(viewerLoadout->activeSlots, kLoadoutActiveSlots); ++i) {
            const auto equipped = equippedPetal(content(), *viewerLoadout, i);
            if (equipped.empty()) continue;
            const auto& config = content().petal(equipped.configIndex);
            if (!isPermanentSandstormStick(config) && config.id != "arctic_snow_stick") continue;
            stormsWanted[i] = configuredSummonCount(config, equipped.rarity, tree ? &tree->skills : nullptr, i);
            const auto& slot = viewerSlots->slots[i];
            stormsPresent[i] = 0;
            if (slot.configIndex != equipped.configIndex || slot.rarity != equipped.rarity) continue;
            for (Entity summon : slot.pets) {
                const auto* pet = world.tryGet<Pet>(summon);
                const auto* type = world.tryGet<MobType>(summon);
                const auto* at = world.tryGet<Transform>(summon);
                if (pet && pet->owner == viewer && type && type->configIndex == config.petMobIndex &&
                    at && at->realm == realm && isStanding(world, summon)) ++stormsPresent[i];
            }
        }
        for (const Entity petal : viewerLoadout->spawned) {
            const auto* egg = world.tryGet<PetalInstance>(petal);
            if (!egg || egg->slot >= kLoadoutActiveSlots ||
                egg->nextActionMillis <= frame.nowMillis || world.has<Dead>(petal)) continue;
            const auto& config = content().petal(egg->configIndex);
            if (config.petMobIndex == kInvalidIndex) continue;
            const auto& brood = viewerSlots->slots[egg->slot].pets;
            if (stormsPresent[egg->slot] >= 0) {
                if (stormsPresent[egg->slot] >= stormsWanted[egg->slot]) continue;
            } else if (!config.petSummonTiers || (config.petLifetimeMillis <= 0.0 &&
                std::any_of(brood.begin(), brood.end(), [&](Entity pet) {
                    const auto* mob = world.tryGet<MobType>(pet);
                    return mob && mob->configIndex == config.petMobIndex && !world.has<Dead>(pet);
                }))) continue;
            const double remaining =
                PetalSystem::secondaryActionReadyAt(world, viewer, config, *egg) - frame.nowMillis;
            if (remaining <= 0.0) continue;
            double& next = hatchRemaining[egg->slot];
            next = next > 0.0 ? std::min(next, remaining) : remaining;
        }
    }

    struct SlotReport {
        double reloadRemaining = 0;
        double health = 1.0;
        /// The whole number the bar prints inside the slot's top border, or
        /// a negative value for a petal that has none. Rounded UP, so a
        /// sponge still holding a sliver of a hit reads as 1 rather than
        /// dropping to 0 a moment early.
        double counter = -1.0;
    };
    const auto report = [&](int i, SlotReport& out) {
        if (viewerLoadout == nullptr) return false;
        const auto index = static_cast<std::size_t>(i);
        const LoadoutSlot& slot = viewerLoadout->slots[index];
        if (slot.empty()) return false;
        const PetalSlotState::Slot* live =
            viewerSlots != nullptr ? &viewerSlots->slots[index] : nullptr;

        // A clump -- sand, light, dahlia -- loses and reloads its grains one at
        // a time, and `slot.broken` only goes up once the LAST one is gone. The
        // bar reports the missing grain instead: the wedge runs while any
        // instance is out.
        //
        // Sized by the instance that returns LAST, not the first: taking the
        // soonest would complete the sweep while grains are still missing and
        // then snap it backwards to the next one's remainder.
        if (live != nullptr && live->independent) {
            for (const double readyAt : live->instanceReadyAtMillis) {
                out.reloadRemaining = std::max(out.reloadRemaining, readyAt - frame.nowMillis);
            }
        } else if (slot.broken) {
            out.reloadRemaining = slot.reloadReadyAtMillis - frame.nowMillis;
        }
        out.reloadRemaining = std::max(hatchRemaining[index], out.reloadRemaining);
        if (live != nullptr) out.health = live->healthFraction;
        if (live != nullptr && live->counter >= 0.0 && std::isfinite(live->counter))
            out.counter = std::ceil(live->counter);

        // The owner sees the same per-tier bonus used by contact damage, including
        // resolved Mimics. A reloading bone cannot land that hit.
        if (viewerModifiers && live && live->populated && !slot.broken && live->equippedIndex == slot.configIndex &&
            live->configIndex < content().petalCount() && content().petal(live->configIndex).id == "magic_bone") {
            out.counter = std::round(100.0 *
                viewerModifiers->magicBoneDamageBonus[ladderIndex(live->rarity)]);
        }
        if (stormsPresent[index] >= 0)
            out.counter = static_cast<std::uint16_t>(stormsPresent[index]);

        // A slot with a counter is reported every snapshot, even sitting at
        // zero with a whole petal: the number is a gauge, and a gauge that
        // vanishes while it reads empty is one the player learns to distrust.
        return out.reloadRemaining > 0.0 || out.health < 1.0 ||
               out.counter >= 0.0;
    };
    // Counted before it is written: the count leads the list, and ten slots is
    // cheaper to walk twice than a patch-back is to add to the writer.
    std::uint8_t reportCount = 0;
    for (int i = 0; i < kLoadoutActiveSlots; ++i) {
        SlotReport slotReport;
        if (report(i, slotReport)) ++reportCount;
    }
    out.u8(reportCount);
    for (int i = 0; i < kLoadoutActiveSlots; ++i) {
        SlotReport slotReport;
        if (!report(i, slotReport)) continue;
        out.u8(static_cast<std::uint8_t>(i));
        // A reload past a minute is one the bar cannot show meaningfully
        // anyway; clamping keeps the field two bytes.
        out.u16(static_cast<std::uint16_t>(std::min(slotReport.reloadRemaining, 65535.0)));
        out.unitByte(slotReport.health);
        if (slotReport.counter >= net::kWideSlotCounter) {
            out.u16(net::kWideSlotCounter);
            out.f64(slotReport.counter);
        } else {
            out.u16(slotReport.counter < 0.0 ? net::kNoSlotCounter
                                            : static_cast<std::uint16_t>(slotReport.counter));
        }
    }

    const std::size_t wireSpawnsAt = out.size();
    meter.local.selfBytes = wireSpawnsAt - wireStartAt;

    // --- spawns and updates ----------------------------------------------
    const std::size_t spawnCountAt = out.reserveU16();
    std::uint16_t spawnCount = 0;
    const std::size_t updateCountAt = out.reserveU16();
    std::uint16_t updateCount = 0;

    // Two passes over the same candidate list rather than two gathers: the
    // client must create an entity before it can be updated, and interleaving
    // the two record types would force it to tolerate either order.
    // Both sequences are sorted. Merge the previous view and this one once
    // to classify arrivals, departures and replacements in wire order.
    std::size_t previous = 0;
    nextTracked_.clear();
    removals_.clear();
    std::uint32_t previousSpawnId = 0;
    for (const Candidate& candidate : candidates_) {
        const auto* petal = candidate.kind == net::EntityKind::Petal
            ? world.tryGet<PetalInstance>(candidate.entity) : nullptr;
        const auto* wearer = petal ? world.tryGet<PlayerAccount>(petal->owner) : nullptr;
        const bool petalTypeHidden = candidate.beamOnly || (wearer && wearer->hidePetalTypes &&
            petal->owner != viewer && (viewerOwner == 0 || wearer->connection != viewerOwner));
        const Entity markTarget = petal ? petal->markTarget : NULL_ENTITY;
        const bool foreignLoan = petal && petal->slot == kLentPetalSlot &&
            (ownershipFlags(world, candidate.entity, viewer, viewerOwner) & net::SpawnForeign);
        while (previous < view.tracked.size() && view.tracked[previous].netId < candidate.netId)
            removals_.push_back(view.tracked[previous++].netId);
        if (previous < view.tracked.size() && view.tracked[previous].netId == candidate.netId) {
            const auto& last = view.tracked[previous++];
            if (last.petalTypeHidden == petalTypeHidden && last.markTarget == markTarget && last.foreignLoan == foreignLoan &&
                last.beamOnly == candidate.beamOnly) {
                nextTracked_.push_back(last);
                continue;
            }
        }
        // A privacy or lender change replaces the client's record with a fresh
        // spawn of the same ID, including its current position and health.
        const auto* entry = frame.indexedEntities ? &(*frame.indexedEntities)[entityIndex(candidate.entity)] : nullptr;
        const Transform* direct = entry ? nullptr : &world.get<Transform>(candidate.entity);
        const Vec2 position = entry ? entry->position : direct->position;
        const double radius = entry ? entry->wireRadius : replicatedRadius(world, candidate.entity);

        const Replicated& info = entry ? *entry->info : world.get<Replicated>(candidate.entity);
        std::uint8_t flags = info.spawnFlags;
        if (candidate.entity == viewer) flags |= net::SpawnIsSelf;
        Entity owner = NULL_ENTITY;
        flags |= ownershipFlags(world, candidate.entity, viewer, viewerOwner, &owner);
        // Decided here rather than beside the field itself: `flags` is written
        // near the top of the record and the health fraction near the bottom,
        // and the flag is what tells the reader how many bytes the latter is.
        if (markTarget != NULL_ENTITY) flags &= ~net::SpawnRingPetal;
        const Health* preHealth = entry ? entry->health : world.tryGet<Health>(candidate.entity);
        const bool spawnWide = net::healthFieldIsWide(preHealth ? preHealth->max : 1.0);
        if (spawnWide) flags |= net::SpawnHealthWide;
        // The optional name field also carries a summon's owner, who may
        // be outside this observer's view.
        const bool summonedMob = info.kind == net::EntityKind::Mob && (flags & net::SpawnIsPet);
        const auto* nameAccount = world.tryGet<PlayerAccount>(summonedMob ? owner : candidate.entity);
        if (nameAccount && !nameAccount->username.empty()) flags |= net::SpawnHasName;

        out.varU32(candidate.netId - previousSpawnId);
        previousSpawnId = candidate.netId;
        out.u8(static_cast<std::uint8_t>(info.kind));
        out.u16(petalTypeHidden ? kNoPetal : info.typeIndex);
        out.u8(static_cast<std::uint8_t>(info.rarity));
        out.u8(flags);
        const double angle = entry ? entry->angle : replicatedAngle(world, candidate.entity, *direct);
        out.position(position);
        out.angle(angle);
        out.f32(static_cast<float>(radius));
        // Current health and state travel WITH the spawn. Without them an
        // entity that enters view already hurt draws a full health bar until
        // it next changes, which for a fleeing mob may be never.
        const Health* spawnHealth = preHealth;
        const double spawnFraction = spawnHealth ? spawnHealth->fraction() : 1.0;
        const double spawnSent = net::writeHealthFraction(out, spawnFraction, spawnWide);
        const auto state = entry ? entry->state :
            static_cast<std::uint8_t>(computeEntityState(world, candidate.entity, frame.nowMillis) & net::kReplicatedStateBits);
        out.u8(state);
        if (info.kind == net::EntityKind::Drop)
            out.u32(world.get<DropItem>(candidate.entity).quantity);
        const PlayerVisualState visuals =
            computePlayerVisuals(world, candidate.entity, frame.nowMillis);
        if (info.kind == net::EntityKind::Player) {
            out.u8(visuals.faceFlags);
            out.u16(visuals.equipFlags);
            out.u32(visuals.renderFlags);
            out.u16(visuals.level);
            out.u8(static_cast<std::uint8_t>(visuals.bestRarity));
            out.u32(visuals.arenaScore);
            out.u8(visuals.shield);
            out.str(skinIdOf(visuals));
        }
        const PetalInstance* petalInstance = nullptr;
        if (info.kind == net::EntityKind::Petal) {
            // Petals are placed on an absolute ring around the owner's SERVER
            // position every tick, while the owner is drawn at its own eased
            // or predicted one. Without the owner's id the client cannot put
            // the two back together and the ring visibly trails the flower.
            // A flower's petal names its flower; a mob's ring seed names its
            // mob. Both anchor the same way on the client, which is the whole
            // reason a seed is replicated as a Petal at all.
            Entity owner = NULL_ENTITY;
            if (const PetalInstance* instance = world.tryGet<PetalInstance>(candidate.entity)) {
                owner = markTarget != NULL_ENTITY ? markTarget : instance->owner;
            } else if (const MobRingPetal* seed = world.tryGet<MobRingPetal>(candidate.entity)) {
                owner = seed->mob;
            }
            std::uint32_t ownerNetId = 0;
            if (const NetId* ownerId = world.tryGet<NetId>(owner)) ownerNetId = ownerId->value;
            out.u32(ownerNetId);
            petalInstance = world.tryGet<PetalInstance>(candidate.entity);
            if (petalTypeHidden) {
                const auto& config = content().petal(info.typeIndex);
                std::uint8_t cues = 0;
                if (config.hidden || config.id == "pharaoh_s_crown" || config.id == "corruption")
                    cues |= net::PrivatePetalInvisible;
                if (petalIsLaser(config)) cues |= net::PrivatePetalBeam;
                if (candidate.beamOnly) cues |= net::PrivatePetalBeamOnly;
                if (markTarget != NULL_ENTITY) cues |= net::PrivatePetalAttachedMark;
                out.u8(cues);
            } else {
                out.u8(markTarget != NULL_ENTITY ? net::kAttachedMarkVariant : !petalInstance ? 255
                    : petalInstance->cardSuit ? petalInstance->cardSuit
                    : petalInstance->diceFace ? petalInstance->diceFace : petalInstance->dominoPips);
            }
        }
        if (info.kind == net::EntityKind::Npc) {
            // Which of its mob's recipes an assembler makes; 0 for any other.
            const Npc* npc = world.tryGet<Npc>(candidate.entity);
            out.u8(npc != nullptr ? npc->recipe : 0);
            out.u8(npc != nullptr ? npc->nextRecipe : 0);
            out.f64(npc != nullptr ? npc->recipeRefreshAtMillis : 0);
        }
        if (flags & net::SpawnHasName) out.str(nameAccount->username);
        ++spawnCount;

        // Seed the tracked values from what the spawn record just carried, so
        // this tick's update pass has nothing left to say about it.
        ClientView::Tracked tracked;
        tracked.position = wirePosition(position);
        tracked.angle = angle;
        tracked.radius = radius;
        if (const auto* drop = world.tryGet<DropItem>(candidate.entity)) tracked.dropQuantity = drop->quantity;
        tracked.netId = candidate.netId;
        tracked.healthFraction = spawnSent;
        tracked.state = state;
        tracked.faceFlags = visuals.faceFlags;
        tracked.equipFlags = visuals.equipFlags;
        tracked.renderFlags = visuals.renderFlags;
        tracked.level = visuals.level;
        tracked.bestRarity = static_cast<std::uint8_t>(visuals.bestRarity);
        tracked.arenaScore = visuals.arenaScore;
        tracked.shield = visuals.shield;
        tracked.petalTypeHidden = petalTypeHidden;
        tracked.beamOnly = candidate.beamOnly;
        tracked.foreignLoan = foreignLoan;
        tracked.markTarget = markTarget;
        if (!petalTypeHidden && petalInstance &&
            (petalInstance->diceFace != 0 || content().petal(info.typeIndex).id == "dice")) {
            tracked.rollingDice = true;
            tracked.petalVariant = petalInstance->diceFace;
        }
        tracked.skinIdHash = skinIdHash(skinIdOf(visuals));
        nextTracked_.push_back(tracked);
    }
    out.patchU16(spawnCountAt, spawnCount);
    const std::size_t wireUpdatesAt = out.size();
    meter.local.spawnBytes = wireUpdatesAt - wireSpawnsAt;
    meter.local.spawnRecords = spawnCount;

    const int farStride = frame.loadShedding ? 6 : std::max(1, farSnapshotStride);
    std::uint32_t previousUpdateId = 0;
    for (std::size_t i = 0; i < candidates_.size(); ++i) {
        const Candidate& candidate = candidates_[i];
        ClientView::Tracked& tracked = nextTracked_[i];

        const auto* entry = frame.indexedEntities ? &(*frame.indexedEntities)[entityIndex(candidate.entity)] : nullptr;
        const Transform* direct = entry ? nullptr : &world.get<Transform>(candidate.entity);
        const Vec2 position = entry ? entry->position : direct->position;
        const auto kind = candidate.kind;
        // Off-screen and not due this snapshot: say nothing about it at all.
        //
        // Skipping the whole record rather than trimming its fields is the
        // point -- the id gap and the mask are bytes spent before a single
        // field is named, at a hundred-odd entities a snapshot. `tracked` is
        // left exactly as it was, so whenever this entity IS described the
        // diff is still measured against what the client actually holds, and
        // the spawn pass has already marked it seen, so skipping it never
        // reads as a removal.
        //
        // The viewer is exempt for the obvious reason, and a squadmate because
        // it is streamed from any distance precisely so the HUD can point at
        // it (see Frame::alwaysVisible). The radius is the one the client
        // holds, which is the size it draws the body at.
        if (candidate.entity != viewer && !exempt(candidate.entity) &&
            outsideNearBox(position, tracked.radius,
                           kind == net::EntityKind::Mob) &&
            (frame.snapshotIndex + candidate.netId) % static_cast<std::uint32_t>(farStride) != 0) {
            continue;
        }
        const Health* health = entry ? entry->health : world.tryGet<Health>(candidate.entity);
        const auto state = entry ? entry->state :
            computeEntityState(world, candidate.entity, frame.nowMillis) & net::kReplicatedStateBits;
        const PlayerVisualState visuals = kind == net::EntityKind::Player
            ? computePlayerVisuals(world, candidate.entity, frame.nowMillis) : PlayerVisualState{};

        std::uint16_t mask = 0;
        const auto* dice = tracked.rollingDice ? world.tryGet<PetalInstance>(candidate.entity) : nullptr;
        if (dice && dice->diceFace != tracked.petalVariant) mask |= net::FieldPetalVariant;
        const auto* stack = entry ? entry->drop : world.tryGet<DropItem>(candidate.entity);
        if (stack && stack->quantity != tracked.dropQuantity) mask |= net::FieldDropQuantity;
        if (distanceSq(position, tracked.position) >
            tolerances.position * tolerances.position) {
            mask |= net::FieldPosition;
        }
        const double angle = entry ? entry->angle : replicatedAngle(world, candidate.entity, *direct);
        if (std::fabs(wrapAngle(angle - tracked.angle)) > tolerances.angle) {
            mask |= net::FieldAngle;
        }
        // Compared AT THE WIDTH it would be sent in, which is the only
        // comparison that means anything: judged against the unrounded double,
        // a pool healing by a hundredth of a step would put bytes on the wire
        // every snapshot that decode to the value the client already holds.
        // Judged against a fixed threshold -- as a 1/255 tolerance once was --
        // a petal taking a millionth of an apex mob reads as no change at all,
        // and the bar sits still through the whole fight.
        const bool healthWide = health != nullptr && net::healthFieldIsWide(health->max);
        const double healthFraction =
            health ? net::quantizeHealthFraction(health->fraction(), healthWide) : -1.0;
        if (health && healthFraction != tracked.healthFraction) {
            mask |= net::FieldHealth;
            if (healthWide) mask |= net::FieldHealthWide;
        }
        if (state != tracked.state) mask |= net::FieldState;
        const double radius = entry ? entry->wireRadius : replicatedRadius(world, candidate.entity);
        if (std::fabs(radius - tracked.radius) > tolerances.radius) {
            mask |= net::FieldSize;
        }
        if (kind == net::EntityKind::Player &&
            (visuals.faceFlags != tracked.faceFlags ||
             visuals.equipFlags != tracked.equipFlags ||
             visuals.renderFlags != tracked.renderFlags ||
             visuals.level != tracked.level ||
             static_cast<std::uint8_t>(visuals.bestRarity) != tracked.bestRarity ||
             visuals.arenaScore != tracked.arenaScore || visuals.shield != tracked.shield ||
             skinIdHash(skinIdOf(visuals)) != tracked.skinIdHash)) {
            mask |= net::FieldPlayerVisuals;
        }
        // Prefer the compact movement record. Only quantize at the finer
        // step when a changed position cannot use the short encoding.
        double shortX = 0, shortY = 0, deltaX = 0, deltaY = 0;
        bool shortMove = false;
        if (mask & net::FieldPosition) {
            const Vec2 movement = position - tracked.position;
            shortX = std::round(movement.x * net::kPositionShortDeltaScale);
            shortY = std::round(movement.y * net::kPositionShortDeltaScale);
            if ((shortX != 0.0 || shortY != 0.0) && std::fabs(shortX) <= 127.0 &&
                std::fabs(shortY) <= 127.0) {
                shortMove = true;
                mask = static_cast<std::uint16_t>((mask & ~net::FieldPosition) |
                                                  net::FieldPositionDelta);
            } else {
                deltaX = std::round(movement.x * net::kPositionDeltaScale);
                deltaY = std::round(movement.y * net::kPositionDeltaScale);
                if (std::fabs(deltaX) <= 32767.0 && std::fabs(deltaY) <= 32767.0)
                    mask |= net::FieldPositionDelta;
            }
        }
        if (mask == 0) continue;

        const std::size_t recordAt = out.size();
        out.varU32(candidate.netId - previousUpdateId);
        previousUpdateId = candidate.netId;
        out.varU32(mask);
        if (shortMove) {
            out.i8(static_cast<std::int8_t>(shortX));
            out.i8(static_cast<std::int8_t>(shortY));
            tracked.position.x += shortX / net::kPositionShortDeltaScale;
            tracked.position.y += shortY / net::kPositionShortDeltaScale;
        } else if (mask & net::FieldPositionDelta) {
            out.i16(static_cast<std::int16_t>(deltaX));
            out.i16(static_cast<std::int16_t>(deltaY));
            tracked.position.x += deltaX / net::kPositionDeltaScale;
            tracked.position.y += deltaY / net::kPositionDeltaScale;
        } else if (mask & net::FieldPosition) {
            out.position(position);
            tracked.position = wirePosition(position);
        }
        if (mask & net::FieldDropQuantity) {
            out.u32(stack->quantity);
            tracked.dropQuantity = stack->quantity;
        }
        if (mask & net::FieldAngle) {
            out.angle(angle);
            tracked.angle = angle;
        }
        if (mask & net::FieldHealth) {
            net::writeHealthFraction(out, health->fraction(), healthWide);
            tracked.healthFraction = healthFraction;
        }
        if (mask & net::FieldState) {
            out.u8(state);
            tracked.state = state;
        }
        if (mask & net::FieldSize) {
            out.f32(static_cast<float>(radius));
            tracked.radius = radius;
        }
        if (mask & net::FieldPlayerVisuals) {
            out.u8(visuals.faceFlags);
            out.u16(visuals.equipFlags);
            out.u32(visuals.renderFlags);
            out.u16(visuals.level);
            out.u8(static_cast<std::uint8_t>(visuals.bestRarity));
            out.u32(visuals.arenaScore);
            out.u8(visuals.shield);
            out.str(skinIdOf(visuals));
            tracked.faceFlags = visuals.faceFlags;
            tracked.equipFlags = visuals.equipFlags;
            tracked.renderFlags = visuals.renderFlags;
            tracked.level = visuals.level;
            tracked.bestRarity = static_cast<std::uint8_t>(visuals.bestRarity);
            tracked.arenaScore = visuals.arenaScore;
            tracked.shield = visuals.shield;
            tracked.skinIdHash = skinIdHash(skinIdOf(visuals));
        }
        if (mask & net::FieldPetalVariant) {
            out.u8(dice->diceFace);
            tracked.petalVariant = dice->diceFace;
        }
        meter.update(kind, mask, out.size() - recordAt);
        ++updateCount;
    }
    out.patchU16(updateCountAt, updateCount);
    const std::size_t wireRemovalsAt = out.size();
    meter.local.updateBytes = wireRemovalsAt - wireUpdatesAt;
    meter.local.updateRecords = updateCount;

    // --- removals ---------------------------------------------------------
    //
    // IDs skipped during the merge are already in wire order. The remaining
    // suffix also left view; publish this snapshot's view for event filtering.
    while (previous < view.tracked.size()) removals_.push_back(view.tracked[previous++].netId);
    view.tracked.swap(nextTracked_);
    out.u16(static_cast<std::uint16_t>(std::min<std::size_t>(removals_.size(), 0xFFFF)));
    std::uint32_t previousRemovalId = 0;
    for (const std::uint32_t netId : removals_) {
        out.varU32(netId - previousRemovalId);
        previousRemovalId = netId;
    }

    const std::size_t wireEventsAt = out.size();
    meter.local.removalBytes = wireEventsAt - wireRemovalsAt;
    meter.local.removalRecords = removals_.size();

    // --- events -----------------------------------------------------------
    const std::size_t eventCountAt = out.reserveU16();
    std::uint16_t eventCount = 0;
    for (const auto& meter : frame.practiceMeters) {
        if (eventCount == UINT16_MAX) break;
        if (!view.trackedEntity(meter.netId)) continue;
        out.u8(static_cast<std::uint8_t>(net::EventKind::PracticeMeter));
        out.varU32(meter.netId);
        out.f64(meter.dps);
        out.f64(meter.total);
        out.f64(meter.lastHit);
        ++eventCount;
    }
    // The viewer's position as the header above carried it and the client
    // decoded it: what a near event's position is an offset from.
    const Vec2 eventOrigin = wirePosition(viewerTransform->position);
    const auto nearOffset = [&](Vec2 point, std::int16_t& x, std::int16_t& y) {
        const double dx = std::round((point.x - eventOrigin.x) * net::kEventPositionScale);
        const double dy = std::round((point.y - eventOrigin.y) * net::kEventPositionScale);
        // Written so that a NaN fails it and goes out in the absolute form.
        if (!(std::fabs(dx) <= 32767.0) || !(std::fabs(dy) <= 32767.0)) return false;
        x = static_cast<std::int16_t>(dx);
        y = static_cast<std::int16_t>(dy);
        return true;
    };
    const auto writeEvent = [&](const WireEvent& event, std::uint32_t other, std::uint8_t flag,
                                bool ownPickup) {
        const std::size_t eventAt = out.size();
        const std::size_t count = event.kind == net::EventKind::Lightning
            ? std::min(event.points.size(), net::kMaxLightningTargets) : 0;
        // One form for the whole record: near only when every point fits.
        std::int16_t nearX = 0;
        std::int16_t nearY = 0;
        bool nearPosition = nearOffset(event.position, nearX, nearY);
        for (std::size_t i = 0; nearPosition && i < count; ++i) {
            std::int16_t x = 0;
            std::int16_t y = 0;
            nearPosition = nearOffset(event.points[i], x, y);
        }
        const auto writePoint = [&](Vec2 point) {
            std::int16_t x = 0;
            std::int16_t y = 0;
            if (nearPosition && nearOffset(point, x, y)) {
                out.i16(x);
                out.i16(y);
            } else {
                out.position(point);
            }
        };
        const float radius = static_cast<float>(event.radius);
        std::uint8_t head = static_cast<std::uint8_t>(event.kind);
        if (nearPosition) head |= net::kEventNearPosition;
        if (radius == 0.0f) head |= net::kEventNoRadius;
        out.u8(head);
        out.varU32(event.netId);
        out.varU32(other);
        out.f32(static_cast<float>(event.amount));
        writePoint(event.position);
        if (radius != 0.0f) out.f32(radius);
        out.u8(flag);
        if (event.kind == net::EventKind::PickedUp) { out.u32(event.pickupQuantity); out.boolean(ownPickup); }
        if (event.kind == net::EventKind::Lightning) {
            out.u8(static_cast<std::uint8_t>(count));
            for (std::size_t i = 0; i < count; ++i) writePoint(event.points[i]);
        }
        meter.event(event.kind, out.size() - eventAt);
        ++eventCount;
    };
    if (!view.deferredPickups.empty() && view.deferredPickups.front().dealtByConnection == viewerOwner) {
        for (const auto& pickup : view.deferredPickups) {
            if (eventCount == UINT16_MAX) break;
            writeEvent(pickup, pickup.otherNetId, pickup.flag, true);
        }
        view.deferredPickups.clear();
    }
    if (frame.events) {
        // Which hits are this viewer's own. By connection as well as by body
        // -- the viewerOwner the gather above read -- because a splitter's two
        // halves are one person, and the parked half's ring is still theirs.
        // A bot's connection is 0, and so matches nobody.
        const auto dealtByViewer = [&](const WireEvent& event) {
            if (event.kind != net::EventKind::Damage || event.dealtBy == NULL_ENTITY) return false;
            return event.dealtBy == viewer ||
                   (event.dealtByConnection != 0 && event.dealtByConnection == viewerOwner);
        };
        // Events are cosmetic and one-shot. Scoping them to the same reach as
        // entities keeps a busy fight on the far side of the map from costing
        // every client bytes for numbers they will never see. A hit on a
        // squadmate goes out wherever it lands -- the party HUD's avatar
        // flashes with it -- under the same exemption, and in the same realm
        // only, that streams the squadmate itself; marked, so it puts no
        // number in a world nobody is looking at.
        const auto squadmateHit = [&](const WireEvent& event) {
            return event.kind == net::EventKind::Damage && event.struck != NULL_ENTITY &&
                   exempt(event.struck);
        };
        // A hit on one of this viewer's own worn petals flashes its tile on the
        // bar, which is the HUD and not the world: it goes out wherever the
        // petal is -- a wax left behind off screen, or in another realm -- and
        // the blow that broke it goes to the wearer alone.
        const auto ownTile = [&](const WireEvent& event) {
            return event.kind == net::EventKind::Damage && event.wornBy != NULL_ENTITY &&
                   event.wornBy == viewer;
        };
        for (const WireEvent& event : frame.events->events()) {
            if (eventCount == UINT16_MAX) break;
            const bool tile = ownTile(event);
            const bool ownPickup = event.kind == net::EventKind::PickedUp &&
                ((viewerOwner != 0 && event.dealtByConnection == viewerOwner) ||
                 (world.tryGet<NetId>(viewer) && event.otherNetId == world.get<NetId>(viewer).value));
            if (event.wearerOnly && !tile) continue;
            bool offView = event.positional && outsideView(event.position);
            // Large mobs can strike a visible flower while their centre is
            // outside the streamed view. Keep the bolt when an endpoint is
            // visible, without exposing effects from another realm.
            if (offView && event.kind == net::EventKind::Lightning) {
                for (const Vec2& endpoint : event.points) {
                    if (!outsideView(endpoint)) { offView = false; break; }
                }
            }
            if (event.positional && !tile && !ownPickup &&
                (event.realm != realm || (offView && !squadmateHit(event)))) {
                continue;
            }
            std::uint8_t flag = event.flag;
            if (event.kind == net::EventKind::Lightning && event.visualSource != NULL_ENTITY) {
                auto owned = ownershipFlags(world, event.visualSource, viewer, viewerOwner);
                if (world.has<PlayerTag>(event.visualSource)) {
                    const auto* account = world.tryGet<PlayerAccount>(event.visualSource);
                    if (event.visualSource != viewer && !(account && viewerOwner != 0 && account->connection == viewerOwner))
                        owned |= net::SpawnForeign;
                }
                if (owned & net::SpawnForeign) flag |= net::LightningForeign;
                if (owned & net::SpawnIsPet) flag |= net::LightningFromPet;
            }
            if (event.kind == net::EventKind::Lightning && (flag & net::LightningForeign) &&
                hidden(net::SpawnForeign | ((flag & net::LightningFromPet) ? net::SpawnIsPet : 0))) continue;
            if (dealtByViewer(event)) flag |= net::DamageByViewer;
            if (offView && event.kind == net::EventKind::Damage) flag |= net::DamageOffView;
            writeEvent(event, tile ? event.wornSlot + 1u : event.otherNetId, flag, ownPickup);
        }
    }
    out.patchU16(eventCountAt, eventCount);
    meter.local.eventBytes = out.size() - wireEventsAt;
    meter.local.eventRecords = eventCount;
    meter.flush();
}

ReplicationWireTotals takeReplicationWireTotals() {
    const auto relaxed = std::memory_order_relaxed;
    WireTotalCounters& total = wireTotalCounters();
    ReplicationWireTotals out;
    out.snapshots = total.snapshots.exchange(0, relaxed);
    out.selfBytes = total.selfBytes.exchange(0, relaxed);
    out.spawnBytes = total.spawnBytes.exchange(0, relaxed);
    out.spawnRecords = total.spawnRecords.exchange(0, relaxed);
    out.updateBytes = total.updateBytes.exchange(0, relaxed);
    out.updateRecords = total.updateRecords.exchange(0, relaxed);
    out.removalBytes = total.removalBytes.exchange(0, relaxed);
    out.removalRecords = total.removalRecords.exchange(0, relaxed);
    out.eventBytes = total.eventBytes.exchange(0, relaxed);
    out.eventRecords = total.eventRecords.exchange(0, relaxed);
    for (std::size_t i = 0; i < ReplicationWireTotals::kEntityKinds; ++i) {
        out.updateBytesByKind[i] = total.updateBytesByKind[i].exchange(0, relaxed);
        out.updateRecordsByKind[i] = total.updateRecordsByKind[i].exchange(0, relaxed);
    }
    for (std::size_t i = 0; i < ReplicationWireTotals::kUpdateFields; ++i) {
        out.updateFieldRecords[i] = total.updateFieldRecords[i].exchange(0, relaxed);
    }
    for (std::size_t i = 0; i < ReplicationWireTotals::kEventKinds; ++i) {
        out.eventBytesByKind[i] = total.eventBytesByKind[i].exchange(0, relaxed);
        out.eventRecordsByKind[i] = total.eventRecordsByKind[i].exchange(0, relaxed);
    }
    return out;
}

} // namespace flix

#pragma once
// Per-client snapshot construction.
//
// Each client sees only what is near it, and is told about an entity in three
// stages: a SPAWN record carrying the immutable facts (kind, type, rarity,
// name), then per-tick UPDATE records carrying only the fields that changed,
// then a REMOVE when it leaves view or dies.
//
// Removals are derived, not evented: every tick the replicator diffs what the
// client is believed to know against what is actually in view. There is no
// one-shot "this entity went away" message that can be dropped and leave a
// permanent ghost -- the diff regenerates the removal for as long as the
// discrepancy exists.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "shared/core/world.h"
#include "shared/game/components.h"
#include "shared/net/bytebuffer.h"
#include "shared/net/protocol.h"

namespace flix {

class Terrain;

class SpatialGrid;
struct WireEvent;

/// Allocates the ids entities are known by on the wire.
///
/// Separate from Entity because Entity encodes a slot that gets recycled: a
/// client that has not yet processed a removal would otherwise apply an update
/// meant for a brand-new entity to the corpse of the old one. Net ids are
/// monotonic and never reused within a server's lifetime.
class NetIdAllocator {
public:
    std::uint32_t next() { return ++counter_; }

private:
    std::uint32_t counter_ = 0;
};

/// What one client is believed to already know.
class ClientView {
public:
    /// The last values sent for one entity, so the next tick can send only
    /// what actually changed.
    struct Tracked {
        Vec2 position;
        double angle = 0;
        /// The last health fraction SENT, and -1 until one has been.
        ///
        /// Held as the value quantized at its wire width
        /// (net::quantizeHealthFraction) -- exactly what the client decodes --
        /// and compared for exact equality against the next one, so anything a
        /// hit changes about a mob's pool that survives the wire is a change the
        /// client must see. A threshold here used to be the bug -- at 1/255 a
        /// petal taking a millionth of an apex mob read as "unchanged" and the
        /// bar sat still through the whole fight.
        double healthFraction = -1;
        double radius = -1;
        std::uint32_t dropQuantity = 1;
        std::uint8_t state = 0xFF;    ///< 0xFF is not a valid state, forcing a first send
        std::uint8_t faceFlags = 0xFF;
        std::uint16_t equipFlags = 0xFFFF;
        std::uint32_t renderFlags = 0xFFFFFFFFu;
        std::uint16_t level = 0;      ///< 0 is not a valid level, forcing a first send
        std::uint8_t bestRarity = 0xFF;
        std::uint32_t arenaScore = 0;
        std::uint8_t shield = 0;
        std::uint8_t petalVariant = 255;
        bool rollingDice = false;
        Entity markTarget = NULL_ENTITY;
        bool petalTypeHidden = false;
        bool beamOnly = false;
        bool foreignLoan = false;
        /// A hash of the equipped skin id, not the id itself.
        ///
        /// One Tracked exists per entity per viewer -- mobs, petals, drops and
        /// all -- so a std::string here would be 32 bytes on every one of them
        /// to describe something only players ever have. The hash is used for
        /// change detection alone; the wire always carries the real id. 0 is
        /// the hash of "", so the sentinel for "never sent" has to be
        /// something else.
        std::uint32_t skinIdHash = 0xFFFFFFFFu;
        std::uint32_t netId = 0;
    };

    // Kept in the same network-ID order as the last snapshot.
    std::vector<Tracked> tracked;
    // Search hint from the last capped snapshot, revalidated before use.
    double selectionDistanceSq = 0;
    const Tracked* trackedEntity(std::uint32_t netId) const;

    /// The viewer's own figures as last sent (net::SelfFields), at the width
    /// they went out in. Meaningless until `selfSent`.
    struct SelfSent {
        float health = 0, maxHealth = 0;
        float mana = 0, maxMana = 0;
        float pickupReach = 0;
        double luck = 1.0;
        float splitHealthRatio = 0;
        std::uint8_t splitRealm = 0;
        std::uint32_t splitNetId = 0;
        float splitMana = 0, splitMaxMana = 0;
        float secondChanceMillis = 0, secondChanceCooldownMillis = 0, bandageMillis = 0;
        net::WaveHud wave;
        double totalXp = 0;
        std::uint16_t level = 0;
        double stars = 0;
    };
    SelfSent self;
    bool selfSent = false;

    // Own pickups also drive the client's per-run loot tally. Coalesce them
    // while snapshots are paused so this state can catch up with the world.
    void deferPickup(const WireEvent& pickup);
    std::vector<WireEvent> deferredPickups;

    /// Cleared when the client re-joins, so a fresh session re-learns the world
    /// rather than inheriting a stale belief about it.
    void reset();
};

/// Quantisation thresholds below which a field is considered unchanged.
///
/// These are the whole reason a snapshot is small. A mob drifting a hundredth
/// of a unit does not need eight bytes spent on it, and no player can see the
/// difference. Set them just under what a pixel represents at normal zoom.
/// Health is deliberately absent: it is compared exactly (see
/// ClientView::Tracked::healthFraction) rather than against a threshold,
/// because a mob's bar is read as a proportion of a pool that spans nine
/// orders of magnitude across the tier ladder, and any fixed fraction of it is
/// enormous at the top.
struct ReplicationTolerances {
    double position = 0.05;     ///< world units
    double angle = 0.01;        ///< radians, ~0.6 degrees
    double radius = 0.05;
};

/// One transient thing that happened this tick, for effects the client plays
/// without the server streaming per-frame animation state.
struct WireEvent {
    std::uint32_t pickupQuantity = 1;
    net::EventKind kind = net::EventKind::Damage;
    std::uint32_t netId = 0;
    std::uint32_t otherNetId = 0;
    double amount = 0;
    Vec2 position;
    /// The space `position` is in. A positional event is only sent to viewers
    /// in the same realm: a damage number in the maze means nothing to a
    /// flower in the overworld whose window happens to cover the same numbers.
    Realm realm = Realm::Overworld;
    double radius = 0;
    std::uint8_t flag = 0;

    /// Damage only, and never on the wire as such: the flower the hit is
    /// credited to (CombatSystem::creditedPlayer) and its connection, 0 for a
    /// bot. The replicator turns them into net::DamageByViewer for the one
    /// viewer they belong to -- by connection as well as by body, so a hit
    /// from the parked half of a split still reads as the splitter's own.
    Entity dealtBy = NULL_ENTITY;
    Entity visualSource = NULL_ENTITY;
    net::ConnectionId dealtByConnection = 0;

    /// Damage only, and never on the wire: the body `netId` names. A
    /// squadmate's hits reach the viewer however far away they land, as the
    /// squadmate itself does (Replicator::Frame::alwaysVisible), so the party
    /// HUD's avatar flashes with every one of them.
    Entity struck = NULL_ENTITY;

    /// Damage only, and never on the wire as such: the flower whose loadout
    /// slot `wornSlot` holds the struck petal, NULL_ENTITY for anything that
    /// is not a worn petal. That flower's bar flashes the slot's tile, so on
    /// ITS wire `otherNetId` is written as 1 + `wornSlot` (see
    /// net::DamageFlashOnly), and the hit reaches it wherever the petal is.
    Entity wornBy = NULL_ENTITY;
    std::uint8_t wornSlot = 0;
    /// Sent to `wornBy` alone: the blow that broke the petal, which leaves
    /// nothing in the world to flash but the tile it leaves behind.
    bool wearerOnly = false;

    /// Lightning only: where each bolt ends, in world space. Empty for every
    /// other kind, and the only variable-length thing on the event wire.
    std::vector<Vec2> points;

    /// Only clients in the same realm whose streamed box contains `position`
    /// are sent the event; every EventQueue factory sets it. A damage number
    /// on the far side of the map is bytes nobody will see.
    bool positional = false;
};

/// Collects the tick's events, then hands each client the ones it can see.
class EventQueue {
public:
    void clear() { events_.clear(); }

    /// `flags` is a net::DamageEventFlags mask. Poison is called out on the
    /// wire because the client colours and offsets a tick differently from a
    /// petal hit, and only the server knows which one landed. `dealtBy` and
    /// `dealtByConnection` name the flower behind the hit, if any; see
    /// WireEvent::dealtBy. `share` is what the hit took as a fraction of the
    /// victim's max health, which is how bright the client flashes it.
    /// `struck` is the body `netId` names; see WireEvent::struck. Returns the
    /// event, for the fields only some hits carry (WireEvent::wornBy).
    WireEvent& damage(std::uint32_t netId, double amount, Vec2 at, Realm realm,
                      std::uint8_t flags = 0, Entity dealtBy = NULL_ENTITY,
                      net::ConnectionId dealtByConnection = 0, double share = 0,
                      Entity struck = NULL_ENTITY) {
        WireEvent e;
        e.kind = net::EventKind::Damage;
        e.netId = netId;
        e.amount = amount;
        // A Damage event has no reach, so its radius slot carries the share
        // (see net::EventKind::Damage).
        e.radius = share;
        e.position = at;
        e.realm = realm;
        e.flag = flags;
        e.dealtBy = dealtBy;
        e.dealtByConnection = dealtByConnection;
        e.struck = struck;
        e.positional = true;
        events_.push_back(e);
        return events_.back();
    }

    void killed(std::uint32_t netId, Vec2 at, Realm realm) {
        WireEvent e;
        e.kind = net::EventKind::Killed;
        e.netId = netId;
        e.position = at;
        e.realm = realm;
        e.positional = true;
        events_.push_back(e);
    }

    /// `petalIndex` and `rarity` are the drop's LOOK, carried so the client can
    /// play the pickup for an item it never held: magnetism is a pickup radius,
    /// and loot that lands inside it is collected on the tick it spawned --
    /// before any snapshot has carried the entity. See net::EventKind::PickedUp.
    void pickedUp(std::uint32_t dropNetId, std::uint32_t byNetId, Vec2 at, Realm realm,
                  std::uint16_t petalIndex, Rarity rarity, std::uint32_t quantity = 1,
                  net::ConnectionId owner = 0) {
        WireEvent e;
        e.kind = net::EventKind::PickedUp;
        e.pickupQuantity = quantity;
        e.dealtByConnection = owner;
        e.netId = dropNetId;
        e.otherNetId = byNetId;
        e.amount = static_cast<double>(petalIndex);
        e.flag = static_cast<std::uint8_t>(rarityIndex(rarity));
        e.position = at;
        e.realm = realm;
        e.positional = true;
        events_.push_back(e);
    }

    /// `targets` is where the bolts end -- whatever the strike hit, read
    /// before the damage lands -- and the strike is drawn to the
    /// net::kMaxLightningTargets of them nearest `at` when there are more than
    /// fit. Nearest, not first: a plain truncation would take whatever order
    /// the archetypes happen to hold, which is a direction rather than a disc
    /// -- the browser build shipped that bug, and every bolt in a dense pile
    /// fanned the same way. Only the drawing is trimmed; what the strike
    /// damages is the caller's own list.
    void lightning(Vec2 at, double radius, Realm realm, std::vector<Vec2> targets, bool chained = false,
                   Entity source = NULL_ENTITY, std::uint8_t style = 0) {
        if (chained && targets.size() > net::kMaxLightningTargets) targets.resize(net::kMaxLightningTargets);
        if (targets.size() > net::kMaxLightningTargets) {
            const auto cap = static_cast<std::ptrdiff_t>(net::kMaxLightningTargets);
            std::partial_sort(targets.begin(), targets.begin() + cap, targets.end(),
                              [at](const Vec2& a, const Vec2& b) {
                                  return distanceSq(a, at) < distanceSq(b, at);
                              });
            targets.resize(net::kMaxLightningTargets);
        }
        WireEvent e;
        e.kind = net::EventKind::Lightning;
        e.visualSource = source;
        e.flag = (chained ? net::LightningChained : 0) | style;
        e.position = at;
        e.radius = radius;
        e.realm = realm;
        e.points = std::move(targets);
        e.positional = true;
        events_.push_back(std::move(e));
    }

    void explosion(Vec2 at, double radius, Realm realm) {
        WireEvent e;
        e.kind = net::EventKind::Explosion;
        e.position = at;
        e.radius = radius;
        e.realm = realm;
        e.positional = true;
        events_.push_back(e);
    }

    void markCriticalSince(std::size_t first, std::uint32_t victim) {
        for (std::size_t i=first;i<events_.size();++i)
            if (events_[i].kind==net::EventKind::Damage && events_[i].netId==victim)
                events_[i].flag |= net::DamageCritical;
    }
    const std::vector<WireEvent>& events() const { return events_; }

private:
    std::vector<WireEvent> events_;
};

/// Builds the Snapshot message for one client.
class Replicator {
public:
    // Register every component touched by this reader on the main thread,
    // before any worker can trigger lazy component registration.
    static void prepareParallelReads();
    // Built once from the final positions, then shared by all readers until send.
    struct VisibleEntity {
        Vec2 position;
        Realm realm;
        std::uint32_t netId;
        const Replicated* info;
        const DropItem* drop;
        const GhostSparkle* sparkle;
        const MobType* ghost;
        double radius;
        // These values are independent of the viewer. Capture them once at
        // the same simulation time used by every job in this snapshot batch.
        double angle = 0;
        double wireRadius = 0;
        std::uint8_t state = 0;
        const Health* health = nullptr;
    };
    static VisibleEntity describe(World& world, Entity e, const NetId& id,
                                  const Replicated& info, const Transform& at, double nowMillis);
    /// Everything the snapshot needs that is not in the world.
    struct Frame {
        std::uint32_t tick = 0;
        /// Counts SNAPSHOTS, not ticks: the wire runs slower than the
        /// simulation and on its own clock, so a cadence expressed in ticks
        /// would land unevenly on the frames that actually go out.
        std::uint32_t snapshotIndex = 0;
        double nowMillis = 0;
        const EventQueue* events = nullptr;
        const Terrain* terrain = nullptr;
        /// Bodies streamed to this client however far away they are.
        ///
        /// The viewer's squadmates, and nothing else: the reference's own
        /// visibility test lets a squad member through the viewport box, which
        /// is what makes the party HUD and the pink minimap dots work at a
        /// distance. Null when the viewer squads alone, which is the ordinary
        /// case and costs the gather nothing.
        const std::vector<Entity>* alwaysVisible = nullptr;
        /// The window to cull to, when it is not the viewer body's own claim
        /// (PlayerLocation::viewport). Set for an admin steering another
        /// player's flower: the stream is built around THAT flower, but in the
        /// box the admin's own client reported -- the steered player's claim is
        /// their own screen's, and it keeps culling their own stream.
        std::optional<Vec2> viewport;
        Entity splitOther = NULL_ENTITY;
        net::WaveHud wave;
        bool loadShedding = false;
        bool showAllVisibleLoot = false;
        std::uint8_t visibility = 0;
        /// All current replicated centres, shared read-only by workers.
        const SpatialGrid* entityGrid = nullptr;
        const std::vector<VisibleEntity>* indexedEntities = nullptr;
        // All mobs and loot in this realm, including those outside a guessed search radius.
        const std::vector<Entity>* priorityEntities = nullptr;
        double mobRadiusPadding = 0.0;
        std::optional<double> wallMillis;
        std::vector<net::PracticeMeter> practiceMeters;
    };

    /// Appends a complete Snapshot payload (message id included) to `out`.
    ///
    /// `viewer` must be a live player entity. `view` is mutated to record what
    /// this snapshot told the client.
    void build(World& world, Entity viewer, ClientView& view, const Frame& frame, ByteWriter& out);

    ReplicationTolerances tolerances;

    /// Per-AXIS half-extent of the replicated region, as a multiple of the
    /// client's own reported viewport.
    ///
    /// Two decisions live in this one number. It is a RECTANGLE rather than a
    /// circle, because the screen is one and a radius that covers the corners
    /// over-serves the edges; and it is two viewports rather than half of one,
    /// because the reference streams a box four screens wide so an entity is
    /// known long before it is drawn. Anything tighter pops mobs in at the
    /// screen edge as soon as the player zooms out or enlarges the window.
    ///
    /// Exact up to the default screen. On a bigger one (a camera petal) the
    /// margin past the drawn half stops growing at the default screen's, so
    /// the box is everything drawn plus the same distance a default screen
    /// gets. Without that cap, unique antennae's tenfold view would stream the
    /// whole map.
    double viewportReach = 1.2;

    /// How far out an entity still gets an update EVERY snapshot, as a
    /// multiple of the viewport per axis.
    ///
    /// Entities in the preload margin are known before they are drawn.
    /// The outer part of that margin needs sparser updates than the drawn
    /// rectangle and its immediate surroundings.
    ///
    /// The viewport a client reports is the world rectangle it DRAWS -- it
    /// divides by its own zoom before sending, so a wide loadout lens widens
    /// this box rather than seeing past it. The drawn rectangle is therefore
    /// 0.5 of it per axis, and 0.75 leaves a quarter-screen margin all round:
    /// 640 world units at 1440p, which the fastest thing in the game takes two
    /// seconds to cross and the far band is never more than a fifth of a
    /// second stale. Nothing reaches the drawn edge without having been at
    /// full rate for a long while first. That holds because the box is tested
    /// against the edge of an entity's body, not its centre: a big mob is
    /// wider than the margin. Its margin is capped the same way viewportReach's
    /// is, and the drawn half is never capped.
    double nearReach = 0.75;

    /// One snapshot in this many carries the far band. Staggered by net id, so
    /// the band's cost is spread evenly over the snapshots rather than landing
    /// on every fourth one as a spike.
    int farSnapshotStride = 4;

    /// Ceiling on entities in one snapshot.
    ///
    /// A frame-size backstop, NOT a cull rule: the reference caps nothing, and
    /// this sits far above what a four-screen box ever holds, so the nearest-
    /// wins tiebreak below should never actually fire in play. It exists only
    /// so a pathological world cannot ask the server to build a frame past the
    /// transport's limit.
    std::size_t maxEntities = 8000;
    static constexpr double kMobVisualReachPerRadius = 1.25;

private:
    struct Candidate {
        Entity entity;
        double selectionKey;
        std::uint32_t netId;
        bool beamOnly = false;
        net::EntityKind kind;
    };

    void sortCandidatesByNetId();

    std::vector<Candidate> candidates_;
    std::vector<ClientView::Tracked> nextTracked_;
    std::vector<Candidate> sortScratch_;
    std::vector<Entity> nearbyEntities_;
    std::vector<std::uint32_t> removals_;
};

/// What Replicator::build has written since it was last asked, by section.
///
/// A meter, not a model: every figure is a difference between two writer
/// offsets taken while a real snapshot was being built, so it cannot drift from
/// the layout the way a sum over field widths does (see bandwidth_tests.cpp for
/// what that drift cost the first time). Process-wide and lock-free, because
/// snapshots are built on worker threads; a dozen relaxed adds a snapshot.
struct ReplicationWireTotals {
    static constexpr std::size_t kEntityKinds = 12;
    static constexpr std::size_t kEventKinds = 16;
    static constexpr std::size_t kUpdateFields = 16;

    std::uint64_t snapshots = 0;
    /// Message id, tick, clock, own position, self block and slot reports.
    std::uint64_t selfBytes = 0;
    std::uint64_t spawnBytes = 0, spawnRecords = 0;
    std::uint64_t updateBytes = 0, updateRecords = 0;
    std::uint64_t removalBytes = 0, removalRecords = 0;
    std::uint64_t eventBytes = 0, eventRecords = 0;
    /// Update records and their bytes, by net::EntityKind.
    std::uint64_t updateBytesByKind[kEntityKinds] = {};
    std::uint64_t updateRecordsByKind[kEntityKinds] = {};
    /// How many update records set each net::UpdateFields bit.
    std::uint64_t updateFieldRecords[kUpdateFields] = {};
    /// Events and their bytes, by net::EventKind.
    std::uint64_t eventBytesByKind[kEventKinds] = {};
    std::uint64_t eventRecordsByKind[kEventKinds] = {};

    std::uint64_t totalBytes() const {
        return selfBytes + spawnBytes + updateBytes + removalBytes + eventBytes;
    }
};

/// Returns the totals and starts them again from zero.
ReplicationWireTotals takeReplicationWireTotals();

/// Derives the EntityState bits the client draws from. Called once per
/// replicated entity per tick.
std::uint8_t computeEntityState(World& world, Entity e, double nowMillis);

/// The player-specific flag families that define the flower sprite. Keeping
/// these separate from EntityState lets ordinary entities retain their compact
/// generic state while players carry the sprite's own flag families, as the
/// TypeScript renderer they were ported from drew them.
struct PlayerVisualState {
    std::uint8_t faceFlags = FaceNone;
    std::uint16_t equipFlags = EquipNone;
    std::uint32_t renderFlags = PlayerRenderNone;
    /// The plate under every flower reads its own level and tints itself with
    /// the best rarity anywhere in that flower's loadout, so both belong to
    /// the viewer of a player rather than to the player being viewed.
    std::uint16_t level = 1;
    Rarity bestRarity = Rarity::Common;
    /// The arena leaderboard's number; zero for anyone not in the ring.
    std::uint32_t arenaScore = 0;
    /// The live shield, as 255ths of this flower's MAX health -- which is the
    /// scale the bar it is drawn on is measured in. Zero when none is up, so
    /// a flower with no Shell in its loadout sends nothing but zeroes here.
    std::uint8_t shield = 0;
    /// Borrowed from PlayerVisuals, never owned: this is rebuilt for every
    /// player in every viewer's snapshot, and copying a ~20-character id that
    /// many times a second is a heap allocation per player per viewer for a
    /// string that has not changed since login. Null is "no custom skin", and
    /// the pointee outlives the snapshot it is written into -- the world is
    /// not mutated while one is being built.
    const std::string* equippedSkinId = nullptr;
};

/// The id a visual state names, or "" when it names none.
inline const std::string& skinIdOf(const PlayerVisualState& visuals) {
    static const std::string none;
    return visuals.equippedSkinId ? *visuals.equippedSkinId : none;
}

PlayerVisualState computePlayerVisuals(World& world, Entity e, double nowMillis);

} // namespace flix

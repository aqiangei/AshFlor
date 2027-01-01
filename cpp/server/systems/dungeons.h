#pragma once

#include "shared/game/wave.h"
// Dungeons: the nests a flower walks INTO.
//
// A mob whose config carries a `dungeon` (the termite mound) is a door. A
// flower that stands on it for a moment is carried into a private copy of the
// dungeon's map -- one of the realms a `copies` entry in maps.json loads that
// file into -- and the first flower in fills it with the nest's brood. Every
// flower that walks into the same nest afterwards joins that same copy; two
// nests are two copies, and nobody from one ever sees the other.
//
// The nest itself cannot be hurt (it is Intangible). Its dungeon stands in for
// its health: a swing on anything in there is credited to the nest's ledger
// too (combat's creditSwing), and on the tick the last thing in the dungeon
// dies the nest falls where it stands in the overworld -- loot, XP, gallery
// and all, to the players whose swings fill its ledger. Everyone inside is
// carried back out beside it a few seconds later, which is long enough to
// collect what the last of the brood dropped.
//
// The colony (MobConfig::colony, the ColonyMember tag spawnMobAt puts on a
// termite) is combat's business, not this system's: applyDamage shares a hit
// on one colony mob with every colony mob connected to it by distance, in a
// dungeon or out.
//
// A copy nobody is in for a minute is cleaned out and given back, and its nest
// goes back to being an ordinary unclaimed one -- the next flower to walk in
// finds a fresh brood.

#include <array>
#include <functional>
#include <string>
#include <vector>

#include "shared/core/types.h"
#include "shared/core/world.h"
#include "shared/game/config.h"
#include "shared/game/map_elements.h"
#include "shared/game/realm.h"
#include "shared/game/terrain.h"
#include "shared/net/protocol.h"

namespace flix {

class CombatSystem;
class SpawnSystem;

/// How long a flower stands on a nest before it is taken in. Long enough that
/// walking across one is not a trip inside.
inline constexpr double kDungeonEnterDwellMillis = 600.0;
/// How long a cleared dungeon keeps its party before carrying them back out:
/// time to pick up what the last of the brood dropped.
inline constexpr double kDungeonClearedLingerMillis = 5000.0;
/// How long a copy may stand empty before it is cleaned out and given back.
inline constexpr double kDungeonAbandonMillis = 60000.0;
/// How far outside its nest's rim a flower coming out is put down.
inline constexpr double kDungeonExitGap = 80.0;

class DungeonSystem {
public:
    void requestEntry(Entity player,double now){entryRequests_.push_back({player,now+1500});}
    std::vector<std::pair<Entity,double>> entryRequests_;
    /// The staged maps. Null leaves the system idle: no copies to claim.
    const WorldMaps* worldMaps = nullptr;
    /// Carries a player into another realm -- GameServer::moveEntityToRealm.
    std::function<void(Entity, Realm, Vec2)> moveToRealm;
    /// Whether this flower may be taken in at all. Bots may not: their
    /// controller only knows the overworld.
    std::function<bool(Entity)> admits;

    void run(World& world, const Terrain& terrain, const ContentRegistry& content,
             SpawnSystem& spawning, CombatSystem& combat, Rng& rng, double nowMillis,
             CommandBuffer& commands);

    /// One opt-in room on the staged Wave map.
    std::string waveCommand(World& world, const Terrain& terrain, Entity player,
                            const std::string& action, Rng& rng, double nowMillis);
    bool inWave(const World& world, Entity player) const;
    void switchWaveBody(Entity previous, Entity active);
    net::WaveHud waveHudFor(const World& world, Entity player, double nowMillis) const;
    bool waveExterior(const World& world, Entity player, Realm& realm) const;
    std::uint8_t waveOccupancy() const;
    std::function<void(Entity, const std::string&)> waveSummary;
    struct WaveAward {
        int stars = 0;
        bool dailyCapReached = false;
        bool bonusHammer = false;
    };
    std::function<WaveAward(Entity, std::uint64_t, bool)> waveAward;
    std::function<std::uint32_t(Entity)> waveBestCleared;
    std::function<void(Entity)> waveRevived;

    /// True when `realm` is one of the dungeon copies.
    bool isInstance(Realm realm) const;
    bool exteriorForRealm(Realm realm, Realm& outRealm, Vec2& outPosition) const;

    /// Where a flower leaving the copy `realm` by its own pad comes out:
    /// beside its nest, rather than wherever the pad's `targetMap` says. False
    /// when `realm` is not a copy somebody's nest has claimed.
    bool exitFor(Realm realm, Rng& rng, double bodyRadius, Realm& outRealm, Vec2& out) const;

private:
    struct Instance {
        Realm realm = Realm::Overworld;
        std::string mapId;
        int rarityBand = -1;
        bool live = false;
        Entity entrance = NULL_ENTITY;
        Realm returnRealm = Realm::Overworld;
        Vec2 returnAt;
        double returnRadius = 0;
        double clearedAtMillis = -1;
        double emptySinceMillis = -1;
        int dwellers = 0;
        int players = 0;
    };
    struct Approach {
        Entity player = NULL_ENTITY;
        Entity entrance = NULL_ENTITY;
        double sinceMillis = 0;
    };

    void index(const ContentRegistry& content);
    Instance* claim(const std::string& mapId, Rarity rarity);
    bool populate(World& world, const Terrain& terrain, const ContentRegistry& content,
                  SpawnSystem& spawning, Rng& rng, double nowMillis, Instance& instance,
                  Entity entrance);
    Vec2 arrivalPoint(const Instance& instance, Rng& rng, const Terrain& terrain) const;
    Vec2 exitPoint(const Instance& instance, Rng& rng, double bodyRadius) const;
    bool evict(World& world, Instance& instance, Rng& rng);
    void release(World& world, Instance& instance, CommandBuffer& commands);

    struct WaveMember {
        Entity player = NULL_ENTITY;
        Realm returnRealm = Realm::Overworld;
        Vec2 returnAt;
        std::uint64_t starsEarned = 0;
        bool qualifiedForClear = false;
        unsigned bonusHammers = 0;
        bool dailyCapReached = false;
    };
    struct WaveRound {
        std::uint64_t number = 0;
        int size = 0;
        int queued = 0;
        int largePartySize = 0;
        std::vector<Entity> enemies;
        std::array<Entity, kWaveMaxPlayers> participants{};
    };
    struct WaveRoom {
        Realm realm = Realm::Overworld;
        Realm sourceRealm = Realm::Overworld;
        bool chaos = false;
        bool listed = false;
        std::string theme;
        std::vector<std::pair<std::uint16_t, double>> roster;
        std::string code;
        std::vector<WaveMember> members;
        std::vector<WaveRound> rounds;
        std::uint64_t round = 0;
        std::uint64_t cleared = 0;
        double readyAtMillis = 0.0;
        double roundStartedMillis = 0.0;
        double nextBatchMillis = 0.0;
    };
    std::array<WaveRoom, kWaveRoomCount> waveRooms_{};
    const WaveRoom* waveRoomFor(const World& world, Entity player) const;
    std::uint64_t firstWave(const World& world, const WaveRoom& room) const;
    void runWave(WaveRoom& room, World& world, const Terrain& terrain, const ContentRegistry& content,
                 SpawnSystem& spawning, Rng& rng, double nowMillis, CommandBuffer& commands);
    void leaveWave(World& world, const WaveMember& member);
    void closeWave(WaveRoom& room, World& world, CommandBuffer& commands, const std::string& text);
    void summarizeWave(const WaveRoom& room, const WaveMember& member, const std::string& reason) const;

    bool indexed_ = false;
    std::vector<Instance> instances_;
    /// Realm -> index into instances_, or -1.
    std::array<int, kMaxRealms> byRealm_{};
    std::vector<Approach> approaches_;
};

} // namespace flix

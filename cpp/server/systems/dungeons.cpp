#include "server/systems/dungeons.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

#include "server/loot_eligibility.h"
#include "server/systems/combat.h"
#include "server/systems/movement.h"
#include "server/systems/spawning.h"
#include "shared/game/components.h"
#include "shared/game/content_report.h"
#include "shared/game/rarity.h"

namespace flix {

void DungeonSystem::index(const ContentRegistry& content) {
    indexed_ = true;
    instances_.clear();
    byRealm_.fill(-1);
    if (worldMaps == nullptr) return;
    std::vector<std::string> seen;
    for (std::size_t i = 0; i < content.mobCount(); ++i) {
        const MobConfig& config = content.mob(static_cast<std::uint16_t>(i));
        if (!config.dungeon.present) continue;
        const std::string& mapId = config.dungeon.mapId;
        if (std::find(seen.begin(), seen.end(), mapId) != seen.end()) continue;
        seen.push_back(mapId);
        const bool tiered = !worldMaps->copiesOf(mapId + "_t1").empty();
        const int bands = tiered ? kRarityCount : 1;
        for (int tier = 0; tier < bands; ++tier) {
            const auto copies = worldMaps->copiesOf(tier == 0 ? mapId : mapId + "_t" + std::to_string(tier));
            if (copies.empty()) contentWarning("[dungeon] missing staged map %s tier %d\n",mapId.c_str(),tier);
            for (const Realm realm : copies) {
                Instance instance;instance.realm=realm;instance.mapId=mapId;
                instance.rarityBand=tiered?tier:-1;
                byRealm_[realmIndex(realm)]=static_cast<int>(instances_.size());
                instances_.push_back(instance);
            }
        }
    }
}

bool DungeonSystem::isInstance(Realm realm) const {
    return indexed_ && byRealm_[realmIndex(realm)] >= 0;
}

bool DungeonSystem::exteriorForRealm(Realm realm, Realm& outRealm, Vec2& outPosition) const {
    if(!isInstance(realm))return false;
    const auto& instance=instances_[static_cast<std::size_t>(byRealm_[realmIndex(realm)])];
    if(!instance.live)return false;
    outRealm=instance.returnRealm;outPosition=instance.returnAt;return true;
}

DungeonSystem::Instance* DungeonSystem::claim(const std::string& mapId, Rarity rarity) {
    int band = rarityIndex(rarity);
    // Use the largest authored layout for a player-facing Apex mound.
    if (rarity == Rarity::Ascendant && mapId == "termite_mound") {
        band = -1;
        for (const Instance& instance : instances_) {
            if (instance.mapId == mapId) band = std::max(band, instance.rarityBand);
        }
    }
    for (Instance& instance : instances_) {
        if (!instance.live && instance.mapId == mapId &&
            (instance.rarityBand < 0 || instance.rarityBand == band)) return &instance;
    }
    return nullptr;
}

Vec2 DungeonSystem::arrivalPoint(const Instance& instance, Rng& rng,
                                 const Terrain& terrain) const {
    const MapData* map = worldMaps != nullptr ? worldMaps->forRealm(instance.realm) : nullptr;
    if (map == nullptr) return {};
    // The map's front door: its first player spawn in button order.
    return map->defaultSpawn(rng, terrain);
}

Vec2 DungeonSystem::exitPoint(const Instance& instance, Rng& rng, double bodyRadius) const {
    return instance.returnAt +
           Vec2::fromAngle(rng.angle(), instance.returnRadius + bodyRadius + kDungeonExitGap);
}

bool DungeonSystem::exitFor(Realm realm, Rng& rng, double bodyRadius, Realm& outRealm,
                            Vec2& out) const {
    if (!isInstance(realm)) return false;
    const Instance& instance = instances_[static_cast<std::size_t>(byRealm_[realmIndex(realm)])];
    if (!instance.live) return false;
    outRealm = instance.returnRealm;
    out = exitPoint(instance, rng, bodyRadius);
    return true;
}

bool DungeonSystem::populate(World& world, const Terrain& terrain, const ContentRegistry& content,
                             SpawnSystem& spawning, Rng& rng, double nowMillis,
                             Instance& instance, Entity entrance) {
    const MobType* type = world.tryGet<MobType>(entrance);
    const Transform* at = world.tryGet<Transform>(entrance);
    const Body* body = world.tryGet<Body>(entrance);
    const MapData* map = worldMaps != nullptr ? worldMaps->forRealm(instance.realm) : nullptr;
    if (type == nullptr || at == nullptr || body == nullptr || map == nullptr) return false;
    const DungeonSpec spec = content.mob(type->configIndex).dungeon;
    const Rarity nestTier = type->rarity;

    instance.live = true;
    instance.entrance = entrance;
    instance.returnRealm = at->realm;
    instance.returnAt = at->position;
    instance.returnRadius = body->radius;
    instance.clearedAtMillis = -1;
    instance.emptySinceMillis = -1;
    instance.dwellers = 0;

    // Every row that shares a door is spread over it as ONE population, so
    // the brood covers the room evenly -- soldiers, workers and babies mixed
    // through it -- instead of each termite rolling its own spot and the
    // three kinds each clumping wherever their dice fell.
    std::vector<std::pair<std::string, std::vector<Vec2>>> spots;
    for (const DungeonSpec::Entry& entry : spec.brood) {
        if (entry.door.empty()) continue;
        const auto known = std::find_if(spots.begin(), spots.end(),
                                        [&](const auto& s) { return s.first == entry.door; });
        if (known != spots.end()) continue;
        int count = 0;
        for (const DungeonSpec::Entry& other : spec.brood) {
            if (other.door == entry.door) count += other.count;
        }
        std::vector<Vec2> points;
        if (!map->spreadAt(entry.door, count, rng, terrain, points)) {
            contentWarning("[dungeon] map \"%s\" has no spawn \"%s\"; its brood goes in the "
                           "front door\n",
                           instance.mapId.c_str(), entry.door.c_str());
        }
        for (std::size_t i = points.size(); i > 1; --i) {
            std::swap(points[i - 1], points[rng.below(static_cast<std::uint32_t>(i))]);
        }
        spots.emplace_back(entry.door, std::move(points));
    }

    double broodHealth = 0.0;
    std::vector<Entity> placed;
    for (const DungeonSpec::Entry& entry : spec.brood) {
        std::vector<Vec2>* doorSpots = nullptr;
        for (auto& [door, points] : spots) {
            if (door == entry.door) doorSpots = &points;
        }
        // The overmind alone inherits Hyper or Apex; its brood caps at Eternal.
        const Rarity rarity = content.mob(entry.mobIndex).id == "termite_overmind"
            ? nestTier : std::min(nestTier, Rarity::Unique);
        for (int i = 0; i < entry.count; ++i) {
            Vec2 where;
            if (doorSpots != nullptr && !doorSpots->empty()) {
                where = doorSpots->back();
                doorSpots->pop_back();
            } else {
                where = map->defaultSpawn(rng, terrain);
            }
            const Entity mob = spawning.spawnMob(world, terrain, content, entry.mobIndex, rarity,
                                                 where, instance.realm, nowMillis, rng, SpawnSystem::MobSpawnScope::DungeonBrood);
            if (mob == NULL_ENTITY) continue;
            if (const Health* health = world.tryGet<Health>(mob)) broodHealth += health->max;
            placed.push_back(mob);
        }
    }
    // Tagged after every spawn: a spawn creates entities, and a component
    // added between two of them could be relocated under the next.
    for (const Entity mob : placed) {
        world.add<DungeonDweller>(mob, DungeonDweller{entrance});
        world.add<KeepAwake>(mob);
    }

    DungeonEntrance& door = world.get<DungeonEntrance>(entrance);
    door.claimed = true;
    door.realm = instance.realm;
    door.broodHealth = broodHealth;
    if (!world.has<KeepAwake>(entrance)) world.add<KeepAwake>(entrance);
    return true;
}

bool DungeonSystem::evict(World& world, Instance& instance, Rng& rng) {
    std::vector<std::pair<Entity, double>> inside;
    Query<PlayerTag, Transform> players{world};
    players.each([&](Entity e, PlayerTag&, Transform& transform) {
        if (transform.realm != instance.realm) return;
        const Body* body = world.tryGet<Body>(e);
        inside.emplace_back(e, body != nullptr ? body->radius : 25.0);
    });
    bool empty = true;
    for (const auto& [player, radius] : inside) {
        if (moveToRealm) moveToRealm(player, instance.returnRealm, exitPoint(instance, rng, radius));
        const auto* at = world.tryGet<Transform>(player);
        if (at && at->realm == instance.realm) empty = false;
    }
    return empty;
}

void DungeonSystem::release(World& world, Instance& instance, CommandBuffer& commands) {
    // Whatever is left in the copy -- the brood of a party that gave up, the
    // drops nobody collected, shots still in the air -- goes with it.
    Query<Transform> everything{world};
    everything.each([&](Entity e, Transform& transform) {
        if (transform.realm != instance.realm || world.has<PlayerTag>(e)) return;
        if (world.has<MobTag>(e) || world.has<DropItem>(e) || world.has<ProjectileTag>(e)) {
            commands.destroy(e);
        }
    });

    // A nest still standing goes back to being an unclaimed one: the next
    // flower to walk in finds a fresh brood, and nobody keeps a share of a
    // fight that was never finished.
    const Entity entrance = instance.entrance;
    if (world.isAlive(entrance) && !world.has<Dead>(entrance)) {
        if (DungeonEntrance* door = world.tryGet<DungeonEntrance>(entrance)) {
            door->claimed = false;
            door->broodHealth = 0.0;
        }
        if (Bounty* bounty = world.tryGet<Bounty>(entrance)) bounty->contributors.clear();
        if (world.has<KeepAwake>(entrance)) world.remove<KeepAwake>(entrance);
    }

    instance.live = false;
    instance.entrance = NULL_ENTITY;
    instance.clearedAtMillis = -1;
    instance.emptySinceMillis = -1;
    instance.dwellers = 0;
    instance.players = 0;
}

namespace {
constexpr std::uint32_t kWaveLobbyMillis = 30000;
constexpr double kWaveStallMillis = 180000.0;
constexpr double kWaveBatchMillis = 2000.0;
constexpr int kWaveExtraEnemies = 4;
constexpr int kWaveCleanupThreshold = 4;
constexpr double kWaveCleanupMillis = 15000.0;
constexpr std::uint64_t kWaveLevelGateRound = 400;
constexpr int kWaveLevelGateMinimum = 250;

bool meetsWaveLevelGate(const World& world, Entity player, std::uint64_t round) {
    if (round < kWaveLevelGateRound) return true;
    const auto* progress = world.tryGet<PlayerProgress>(player);
    return progress && progress->level >= kWaveLevelGateMinimum;
}

std::uint32_t waveRoundDurationMillis(std::uint64_t round) {
    if (round == 0) return kWaveLobbyMillis;
    const auto lateWaves = round > 30 ? std::min<std::uint64_t>(round - 30, 120) : 0;
    return 60000 + static_cast<std::uint32_t>(lateWaves) * 750;
}

int waveSwarmBatch(double elapsedMillis) {
    // Adapted from flooooio's MIT-licensed flat-top Gaussian (d4cdef8).
    // See docs/licenses/flooooio-MIT.txt. At our two-second cadence, the
    // original 7.5-batch rise reaches its plateau at 15 seconds.
    const double beforePeak = std::max(0.0, 7.5 - elapsedMillis / kWaveBatchMillis);
    return static_cast<int>(std::lround(1.0 + 25.0 * std::exp(-0.5 * beforePeak * beforePeak)));
}

net::WaveTheme waveTheme(std::uint64_t round) {
    if (round == 0) return net::WaveTheme::Normal;
    if (round % 10 == 0) return net::WaveTheme::HyperBoss;
    if (round % 5 == 0) return net::WaveTheme::EternalBoss;
    if (round % 20 == 7) return net::WaveTheme::Bubble;
    if (round % 20 == 13) return net::WaveTheme::Sandstorm;
    if (round % 20 == 17) return net::WaveTheme::Golden;
    return net::WaveTheme::Normal;
}

const char* waveBonusMob(net::WaveTheme theme) {
    if (theme == net::WaveTheme::Bubble) return "bubble";
    if (theme == net::WaveTheme::Sandstorm) return "sandstorm";
    if (theme == net::WaveTheme::Golden) return "golden_leafbug";
    return nullptr;
}

// Biome roster adapted from flooooio (MIT), with the remaining old-Florr
// species filled in from the Waves wiki. See docs/third-party/flooooio.txt.
struct WaveMob {
    const char* id;
    unsigned firstWave;
    double weight;
};

const char* rollWaveMob(Rng& rng, std::uint64_t wave) {
    static constexpr WaveMob garden[] = {
        {"bee", 1, 50}, {"baby_ant", 1, 50}, {"ladybug", 1, 50},
        {"worker_ant", 2, 50},
        {"spider", 3, 50}, {"hornet", 3, 50}, {"soldier_ant", 3, 50},
        {"jungle_ladybug", 3, 20},
        {"digger", 4, 2},
    };
    static constexpr WaveMob desert[] = {
        {"sandstorm", 1, 200}, {"cactus", 1, 200},
        {"beetle", 2, 200}, {"scorpion", 3, 200}, {"shiny_ladybug", 3, 1},
        {"desert_ladybug", 3, 80},
        {"soldier_fire_ant", 4, 80}, {"digger", 4, 4},
    };
    static constexpr WaveMob ocean[] = {
        {"bubble", 1, 1}, {"sponge", 1, 1}, {"shell", 1, 1},
        {"crab", 2, 1}, {"starfish", 3, 1}, {"jellyfish", 3, 1},
    };
    struct Roster {
        const WaveMob* first;
        const WaveMob* last;
    };
    static constexpr Roster biomes[] = {
        {std::begin(garden), std::end(garden)},
        {std::begin(desert), std::end(desert)},
        {std::begin(ocean), std::end(ocean)},
    };
    // A room visits all three rosters in order. Unlocks are based on the
    // overall wave, so later visits keep the full biome roster.
    const auto& roster = biomes[((wave - 1) / 3) % std::size(biomes)];
    double weight = 0;
    for (auto mob = roster.first; mob != roster.last; ++mob) {
        if (mob->firstWave <= wave) weight += mob->weight;
    }
    double roll = rng.range(0, weight);
    for (auto mob = roster.first; mob != roster.last; ++mob) {
        if (mob->firstWave > wave) continue;
        roll -= mob->weight;
        if (roll < 0) return mob->id;
    }
    return roster.first->id;
}

// Footprint caps for the 4096-wide room. Ordinary rounds stay close to the
// wild size of their tier (a size-1 Ultra is 261 in the open) so each tier
// reads bigger than the last; the solo bosses stop where they still fit a
// ring around a party pressed into a corner. Swarm rounds keep the compact
// caps so a 26-strong surge fits around the party.
double waveRadiusLimit(Rarity rarity, bool swarm) {
    if (swarm) return rarity == Rarity::Super ? 110.0 : 92.0;
    if (rarity == Rarity::Apex) return 600.0;
    if (rarity == Rarity::Unique) return 480.0;
    if (rarity == Rarity::Super) return 300.0;
    if (rarity == Rarity::Ultra) return 240.0;
    if (rarity == Rarity::Mythic) return 170.0;
    if (rarity == Rarity::Legendary) return 120.0;
    return 92.0;
}
}

const DungeonSystem::WaveRoom* DungeonSystem::waveRoomFor(const World& world, Entity player) const {
    const auto* at = world.tryGet<Transform>(player);
    if (!at) return nullptr;
    for (const auto& room : waveRooms_) {
        if (!room.code.empty() && at->realm == room.realm &&
            std::any_of(room.members.begin(), room.members.end(),
                        [&](const auto& member) { return member.player == player; })) return &room;
    }
    return nullptr;
}

bool DungeonSystem::inWave(const World& world, Entity player) const {
    return waveRoomFor(world, player) != nullptr;
}

std::uint8_t DungeonSystem::waveOccupancy() const {
    return static_cast<std::uint8_t>(std::count_if(waveRooms_.begin(), waveRooms_.end(),
        [](const auto& room) { return !room.code.empty(); }));
}

void DungeonSystem::switchWaveBody(Entity previous, Entity active) {
    for (auto& room : waveRooms_) {
        auto member = std::find_if(room.members.begin(), room.members.end(),
                                   [previous](const auto& entry) { return entry.player == previous; });
        if (member == room.members.end()) continue;
        member->player = active;
        for (auto& round : room.rounds) {
            for (auto& participant : round.participants) {
                if (participant == previous) participant = active;
            }
        }
        return;
    }
}

net::WaveHud DungeonSystem::waveHudFor(const World& world, Entity player, double nowMillis) const {
    const auto* room = waveRoomFor(world, player);
    if (!room) return {};
    const auto duration = waveRoundDurationMillis(room->round);
    const auto remaining = static_cast<std::uint32_t>(
        std::clamp(room->readyAtMillis - nowMillis, 0.0, static_cast<double>(duration)));
    const auto round = static_cast<std::uint32_t>(std::min<std::uint64_t>(
        room->round, std::numeric_limits<std::uint32_t>::max()));
    return {round, remaining, duration, waveTheme(room->round)};
}

bool DungeonSystem::waveExterior(const World& world, Entity player, Realm& realm) const {
    const auto* room = waveRoomFor(world, player);
    if (!room) return false;
    for (const auto& member : room->members) {
        if (member.player != player) continue;
        realm = member.returnRealm;
        return true;
    }
    return false;
}

std::string DungeonSystem::waveCommand(World& world, const Terrain& terrain, Entity player,
                                       const std::string& action, Rng& rng, double nowMillis) {
    if (!worldMaps || !moveToRealm) return "试炼房暂不可用。";
    if (action == "leave") {
        for (auto& room : waveRooms_) {
            auto member = std::find_if(room.members.begin(), room.members.end(),
                                       [&](const auto& entry) { return entry.player == player; });
            if (member == room.members.end()) continue;
            leaveWave(world, *member);
            if (inWave(world, player)) return "当前状态暂时无法离开试炼。";
            summarizeWave(room, *member, "主动退出");
            room.members.erase(member);
            return "已离开试炼。";
        }
        return "你还没进入试炼。";
    }
    const bool resume = action == "resume";
    const bool start = action == "start" || resume;
    const bool join = action.rfind("join ", 0) == 0;
    if (!start && !join) return "/wave start 从第 1 波开房，/wave resume 按进度开房，/wave join 房号 加入，/wave leave 退出。";
    if (const auto* room = waveRoomFor(world, player))
        return "你已在 试炼房内，房号 " + room->code + "。";
    const auto* at = world.tryGet<Transform>(player);
    if (!at || !isStanding(world, player) || world.has<RiftPlayer>(player) ||
        world.has<WavePlayer>(player) || at->realm == Realm::Arena ||
        at->realm == Realm::Maze || isInstance(at->realm)) return "请从主世界地图进入试炼。";

    auto selected = waveRooms_.end();
    if (start) {
        const auto realms = worldMaps->copiesOf("wave");
        if (realms.empty()) return "试炼地图暂不可用。";
        const auto end = waveRooms_.begin() + std::min(realms.size(), waveRooms_.size());
        selected = std::find_if(waveRooms_.begin(), end,
                                [](const auto& room) { return room.code.empty(); });
        if (selected == end) return "所有试炼房均已占用，等一间释放后再开房。";
        selected->realm = realms[static_cast<std::size_t>(selected - waveRooms_.begin())];
        auto code = 100000u + rng.below(900000u);
        do {
            selected->code = std::to_string(code);
            code = code == 999999u ? 100000u : code + 1;
        } while (std::any_of(waveRooms_.begin(), waveRooms_.end(), [&](const auto& other) {
            return &other != &*selected && other.code == selected->code;
        }));
        selected->readyAtMillis = nowMillis + kWaveLobbyMillis;
        selected->resume = resume;
    } else {
        selected = std::find_if(waveRooms_.begin(), waveRooms_.end(), [&](const auto& room) {
            return !room.code.empty() && action.compare(5, std::string::npos, room.code) == 0;
        });
        if (selected == waveRooms_.end()) return "试炼房号无效。";
        if (!meetsWaveLevelGate(world, player, selected->round)) return "第 400 波起需要达到 250 级。";
        const bool lobbyClosed = selected->round != 0 || nowMillis >= selected->readyAtMillis;
        if (lobbyClosed && (selected->resume || selected->largePartyStarted ||
                            selected->members.size() > kWaveStandardPlayers))
            return "试炼房准备期已结束，无法中途加入。";
        const auto seatLimit = lobbyClosed ? kWaveStandardPlayers : kWaveMaxPlayers;
        if (selected->members.size() >= static_cast<std::size_t>(seatLimit))
            return "试炼房已满。超过四人须在准备期入队。";
    }

    auto& room = *selected;
    const WaveMember member{player, at->realm, at->position};
    world.add<WavePlayer>(player);
    room.members.push_back(member);
    moveToRealm(player, room.realm, worldMaps->forRealm(room.realm)->defaultSpawn(rng, terrain));
    if (!inWave(world, player)) {
        world.remove<WavePlayer>(player);
        room.members.pop_back();
        if (start) room = {};
        return "当前状态暂时无法进入试炼。";
    }
    if (room.round != 0)
        return "已进入 试炼房 " + room.code + "，当前第 " + std::to_string(room.round) +
               " 波。对当波任一怪物造成至少 1% 伤害即可参与该波结算。";
    if (room.resume)
        return "已进入续打房 " + room.code + "。准备结束后按队员最高通关波次和等级确定起点。";
    return "已进入 试炼房 " + room.code + "，请看顶部准备倒计时。第 11 波起难度和通关星星提高。永恒／超凡每服分别每 6／12 分钟最多结算一次。";
}

std::uint64_t DungeonSystem::firstWave(const World& world, const WaveRoom& room) const {
    if (!room.resume || !waveBestCleared) return 1;
    std::uint64_t total = 0;
    std::uint64_t teamLimit = std::numeric_limits<std::uint64_t>::max();
    for (const auto& member : room.members) {
        const auto* progress = world.tryGet<PlayerProgress>(member.player);
        const auto levelLimit = static_cast<std::uint64_t>(std::max(1, progress ? progress->level / 2 : 1));
        const std::uint64_t best = waveBestCleared(member.player);
        total += std::min(levelLimit, best > 15 ? best - 15 : 1);
        // The team bonus can reduce the replay to 10 waves, but cannot
        // skip ahead of a member who has yet to clear them.
        teamLimit = std::min(teamLimit, std::min(levelLimit, best > 10 ? best - 10 : 1));
    }
    if (room.members.size() == 1) return total;
    return std::min(teamLimit, total / room.members.size() + 5);
}

void DungeonSystem::leaveWave(World& world, const WaveMember& member) {
    if (inWave(world, member.player) && moveToRealm)
        moveToRealm(member.player, member.returnRealm, member.returnAt);
    if (!inWave(world, member.player) && world.has<WavePlayer>(member.player)) {
        world.remove<WavePlayer>(member.player);
        world.remove<TotemRegeneration>(member.player);
    }
}

void DungeonSystem::summarizeWave(const WaveRoom& room, const WaveMember& member, const std::string& reason) const {
    if (!waveSummary) return;
    std::string summary = "试炼结算\n通关 " + std::to_string(room.cleared) +
        " 波 · 本局 +" + std::to_string(member.starsEarned) + " 星星";
    if (member.bonusHammers != 0) summary += " · +" + std::to_string(member.bonusHammers) + " 限时锤";
    summary += "\n" + reason;
    if (member.dailyCapReached) summary += "\n已领满每日 200,000 星星";
    else if (member.starsEarned == 0) {
        if (room.cleared == 0) summary += "\n本局未通关任何一波";
        else if (!member.qualifiedForStars) summary += "\n需对当波至少一只怪造成 1% 伤害";
        else summary += "\n星星暂未结算";
    }
    waveSummary(member.player, summary);
}

void DungeonSystem::closeWave(WaveRoom& room, World& world, CommandBuffer& commands, const std::string& text) {
    for (const auto& member : room.members) {
        summarizeWave(room, member, text);
        leaveWave(world, member);
    }
    Query<Transform>{world}.each([&](Entity e, Transform& at) {
        if (at.realm == room.realm && !world.has<PlayerTag>(e)) commands.destroy(e);
    });
    room = {};
}

void DungeonSystem::runWave(WaveRoom& room, World& world, const Terrain& terrain, const ContentRegistry& content,
                            SpawnSystem& spawning, Rng& rng, double nowMillis, CommandBuffer& commands) {
    if (room.code.empty()) return;
    room.members.erase(std::remove_if(room.members.begin(), room.members.end(), [&](const auto& member) {
        const auto* at = world.tryGet<Transform>(member.player);
        if (at && at->realm == room.realm) return false;
        if (world.has<WavePlayer>(member.player)) {
            world.remove<WavePlayer>(member.player);
            world.remove<TotemRegeneration>(member.player);
        }
        return true;
    }), room.members.end());

    if (room.members.empty()) {
        closeWave(room, world, commands, "队伍已结束挑战");
        return;
    }

    // Combat ran earlier this tick and the reaper has not removed the ledgers.
    bool clearedCurrent = false;
    int liveEnemies = 0;
    const auto finished = std::remove_if(room.rounds.begin(), room.rounds.end(), [&](WaveRound& round) {
        const auto defeated = std::remove_if(round.enemies.begin(), round.enemies.end(), [&](Entity e) {
            if (isStanding(world, e)) return false;
            room.lastProgressMillis = nowMillis;
            const auto* bounty = world.tryGet<Bounty>(e);
            const auto* health = world.tryGet<Health>(e);
            if (bounty && health) {
                for (const auto& share : bounty->contributors) {
                    if (share.damage < health->max * 0.01) continue;
                    const auto member = std::find_if(room.members.begin(), room.members.end(),
                        [&](const auto& entry) {
                            if (entry.player == share.player) return true;
                            const auto* account = world.tryGet<PlayerAccount>(entry.player);
                            return share.owner != 0 && account && account->connection == share.owner;
                        });
                    if (member == room.members.end()) continue;
                    for (auto& player : round.participants) {
                        if (player == member->player) break;
                        if (player != NULL_ENTITY) continue;
                        player = member->player;
                        break;
                    }
                }
            }
            return true;
        });
        round.enemies.erase(defeated, round.enemies.end());
        liveEnemies += static_cast<int>(round.enemies.size());
        if (!round.enemies.empty()) return false;
        // An overdue wave may still be cleared if all its batches were issued.
        // Unissued batches expire at the deadline rather than building a backlog.
        if (round.queued != round.size) return round.number != room.round;
        ++room.cleared;
        clearedCurrent |= round.number == room.round;
        for (auto& member : room.members) {
            if (std::find(round.participants.begin(), round.participants.end(), member.player) ==
                round.participants.end()) continue;
            member.qualifiedForStars = true;
            if (waveAward) {
                const auto reward = waveAward(member.player, round.number,
                                              waveBonusMob(waveTheme(round.number)) != nullptr);
                member.starsEarned += reward.stars;
                if (reward.bonusHammer) ++member.bonusHammers;
                member.dailyCapReached |= reward.dailyCapReached;
            }
        }
        return true;
    });
    room.rounds.erase(finished, room.rounds.end());

    if (std::none_of(room.members.begin(), room.members.end(),
            [&](const auto& member) { return isStanding(world, member.player); })) {
        closeWave(room, world, commands, "队伍已倒下");
        return;
    }
    if (room.round != 0 && nowMillis - room.lastProgressMillis >= kWaveStallMillis) {
        closeWave(room, world, commands, "连续 3 分钟未推进");
        return;
    }

    const bool atMobCap = spawning.census().mobs >= spawning.mobCap;
    const bool timerExpired = nowMillis >= room.readyAtMillis;
    if (room.round == 0 && timerExpired && atMobCap) {
        // A full world can spare a slot on the next population pass.
        // Allow one batch interval before returning the group to the entrance.
        if (nowMillis - room.readyAtMillis >= kWaveBatchMillis)
            closeWave(room, world, commands, "服务器怪物容量已满，本次试炼未开始，请稍后重新开房。");
        return;
    }
    const bool timedOut = room.round != 0 && timerExpired;
    if (!clearedCurrent && timedOut && !room.rounds.empty() &&
        room.rounds.back().number == room.round && room.rounds.back().queued == 0) {
        // A round that never got a single enemy must not advance to a higher tier.
        closeWave(room, world, commands, atMobCap
            ? "服务器怪物容量已满，当前波未刷出，请稍后重试。"
            : "当前波没有可用的刷怪位置，请重新开房。");
        return;
    }

    const int players = static_cast<int>(room.members.size());
    const int budgetPlayers = std::min(players, kWaveStandardPlayers);
    const Vec2 extent = terrain.realmExtent(room.realm);
    const Vec2 centre = extent * 0.5;
    if (!clearedCurrent && timedOut && liveEnemies > kWaveCleanupThreshold) {
        if (room.cleanupUntilMillis == 0.0) {
            room.cleanupUntilMillis = nowMillis + kWaveCleanupMillis;
            for (const auto& active : room.rounds) {
                for (const Entity enemy : active.enemies) {
                    world.get<WaveEnemy>(enemy).rushing = true;
                }
            }
        }
        if (nowMillis < room.cleanupUntilMillis) return;
    }
    if (clearedCurrent || nowMillis >= room.readyAtMillis) {
        if (room.round == 0) room.lastProgressMillis = nowMillis;
        if (room.round == std::numeric_limits<std::uint64_t>::max()) {
            closeWave(room, world, commands, "队伍已结束挑战");
            return;
        }
        const auto nextRound = room.round == 0 ? firstWave(world, room) : room.round + 1;
        if (std::any_of(room.members.begin(), room.members.end(), [&](const WaveMember& member) {
                return !meetsWaveLevelGate(world, member.player, nextRound);
            })) {
            closeWave(room, world, commands, "第 400 波起，全队需达到 250 级。");
            return;
        }
        WaveRound next;
        if (room.round == 0) room.largePartyStarted = players > kWaveStandardPlayers;
        room.round = nextRound;
        next.number = nextRound;
        if (players > kWaveStandardPlayers) next.largePartySize = players;
        next.size = room.round % 5 == 0 ? 1 : 12 + kWaveExtraEnemies + (budgetPlayers - 1) * 4 +
            2 * static_cast<int>(std::min<std::uint64_t>(room.round - 1, 8));
        if (waveBonusMob(waveTheme(next.number))) next.size += next.size / 2;
        next.enemies.reserve(next.size);
        room.rounds.push_back(std::move(next));
        room.readyAtMillis = nowMillis + waveRoundDurationMillis(room.round);
        room.nextBatchMillis = nowMillis;
        room.cleanupUntilMillis = 0.0;
        if (clearedCurrent && waveRevived) {
            for (const auto& member : room.members) {
                if (isStanding(world, member.player)) continue;
                waveRevived(member.player);
                moveToRealm(member.player, room.realm, centre);
            }
        }
    }

    if (room.rounds.empty()) return;
    auto& round = room.rounds.back();
    const int liveLimit = 48 + (budgetPlayers - 1) * 8;
    if (round.queued == round.size || nowMillis < room.nextBatchMillis ||
        liveEnemies >= liveLimit || spawning.census().mobs >= spawning.mobCap) return;
    room.nextBatchMillis = nowMillis + kWaveBatchMillis;

    constexpr Rarity tiers[] = {Rarity::Epic, Rarity::Legendary, Rarity::Mythic, Rarity::Ultra, Rarity::Ultra};
    const auto tier = tiers[std::min<std::uint64_t>(round.number - 1, 4)];
    const double healthScale = 1.12 + 0.09 * static_cast<double>(
        std::min<std::uint64_t>(round.number - 1, 24));
    const double lateProgress = round.number > 10
        ? static_cast<double>(std::min<std::uint64_t>(round.number - 10, 20)) : 0.0;
    const auto theme = waveTheme(round.number);
    const double elapsed = nowMillis - (room.readyAtMillis - waveRoundDurationMillis(round.number));
    // Legacy Florr's waves build to a surge. The themed rounds put more of
    // their budget in each pack, while the Eternal and Hyper waves are solo bosses.
    const int batchSize = waveBonusMob(theme) ? waveSwarmBatch(elapsed) :
                          elapsed < 6000.0 ? 2 : elapsed < 16000.0 ? 4 : 10;
    const bool hyper = theme == net::WaveTheme::HyperBoss;
    const bool eternal = theme == net::WaveTheme::EternalBoss;
    const char* rewardMob = waveBonusMob(theme);
    std::array<Vec2, kWaveMaxPlayers> anchors{};
    int standing = 0;
    for (const auto& member : room.members) {
        if (isStanding(world, member.player))
            anchors[standing++] = world.get<Transform>(member.player).position;
    }
    if (standing == 0) return;
    // Use the same live, planted bodies as mob movement. Snapshot them once
    // for the batch so blocked bearings do not repeat an ECS query.
    std::vector<std::pair<Vec2, double>> meteors;
    Query<PlantedMeteor, Transform, Body> planted{world};
    planted.without<Dead>();
    planted.each([&](Entity, PlantedMeteor&, Transform& at, Body& body) {
        if (at.realm == room.realm)
            meteors.emplace_back(at.position, sanitizeCollisionRadius(body.radius));
    });
    // Keep the average number of drop rolls per clear as the pack grows.
    const int dropBudgetPlayers = round.largePartySize > 0 ? kWaveStandardPlayers : budgetPlayers;
    const int originalBudget = 12 + (dropBudgetPlayers - 1) * 4 +
        2 * static_cast<int>(std::min<std::uint64_t>(round.number - 1, 8));
    const double dropChance = (rewardMob ? 0.50 : 0.25) * originalBudget / round.size;
    // From wave 150 onward, normal packs use more Supers. Keep the expected
    // number of loot-enabled monsters of each rarity at its previous budget.
    const bool mixedLatePack = round.number >= 150 && theme == net::WaveTheme::Normal;
    const int oldSupers = (round.size + 3) / 4;
    const int newSupers = (round.size + 1) / 2;

    for (int batch = 0; batch < batchSize && round.queued < round.size &&
         liveEnemies < liveLimit && spawning.census().mobs < spawning.mobCap; ++batch) {
        const int slot = round.queued;
        const bool elite = round.number >= 8 && slot % (mixedLatePack ? 2 : round.number >= 20 ? 4 : 8) == 0;
        const Rarity rarity = hyper ? Rarity::Apex : eternal ? Rarity::Unique : elite ? Rarity::Super : tier;
        const char* mob = hyper || eternal ? "beetle" : rewardMob ? rewardMob :
            rollWaveMob(rng, round.number);
        const auto type = content.mobIndex(mob);
        if (type == kInvalidIndex) break;
        const auto& config = content.mob(type);
        // The mixed pack keeps its Super stats but uses the same footprint
        // limit for both tiers, so extra Super bodies do not block the queue.
        const double radiusLimit = waveRadiusLimit(mixedLatePack ? Rarity::Ultra : rarity,
                                                   rewardMob != nullptr);
        const double radius = std::min(radiusLimit,
                                       content.mobStats(type, rarity).radius * config.maxRandomSize());
        // Rotate through survivors and approach from different bearings.
        // At a wall or corner the search moves to the next usable bearing.
        constexpr int lanes = 3, sectors = 32, positions = lanes * sectors;
        // Big bodies start further out; the outer lane stays 960 from the party.
        const double inner = std::max(520.0, radius + 200.0);
        const double step = std::max(0.0, (960.0 - inner) / (lanes - 1));
        const int firstSector = (slot * 7 + round.number % sectors) % sectors;
        const double heading = kTau * (round.number % sectors) / (sectors * sectors);
        std::optional<Vec2> position;
        // This slot can be retried with the same queue index. Search the
        // other standing players too so one blocked anchor cannot stall it.
        const auto findSpawn = [&](double firstDistance, double laneStep, bool requireClearPath) {
            for (int offset = 0; offset < standing && !position; ++offset) {
                const Vec2 anchor = anchors[(slot + offset) % standing];
                for (int attempt = 0; attempt < positions; ++attempt) {
                    const int index = (firstSector * lanes + attempt) % positions;
                    const int lane = index % lanes;
                    const double angle = heading + kTau * (index / lanes + lane * 0.5) / sectors;
                    const Vec2 at = anchor + Vec2::fromAngle(angle, firstDistance + lane * laneStep);
                    const auto wall = terrain.resolveWall(at, radius, room.realm);
                    if (wall.collided || wall.unresolved) continue;
                    if (std::any_of(meteors.begin(), meteors.end(), [&](const auto& meteor) {
                            const double reach = radius + meteor.second;
                            return distanceSq(at, meteor.first) < reach * reach;
                        })) continue;
                    const auto tooClose = [&](Entity other, double gap) {
                        const auto* transform = world.tryGet<Transform>(other);
                        const auto* body = world.tryGet<Body>(other);
                        if (!transform || !body || transform->realm != room.realm) return false;
                        const double reach = radius + body->radius + gap;
                        return distanceSq(transform->position, at) < reach * reach;
                    };
                    if (std::any_of(room.members.begin(), room.members.end(),
                                    [&](const auto& member) { return tooClose(member.player, 150.0); }) ||
                        std::any_of(room.rounds.begin(), room.rounds.end(), [&](const auto& active) {
                            return std::any_of(active.enemies.begin(), active.enemies.end(),
                                               [&](Entity e) { return tooClose(e, 20.0); });
                        })) continue;
                    if (requireClearPath && terrain.segmentBlocked(anchor, at, room.realm)) continue;
                    position = at;
                    break;
                }
            }
        };
        findSpawn(inner, step, false);
        // A full late pack contains large bodies. Reserve more space behind
        // the inner packs if their original spawn ring is already occupied.
        if (!position && round.number > 30 && theme == net::WaveTheme::Normal)
            findSpawn(1120.0, 360.0, true);
        if (!position) break;
        const Entity enemy = spawning.spawnMob(world, terrain, content, type, rarity, *position,
                                                room.realm, nowMillis, rng,
                                                SpawnSystem::MobSpawnScope::Wave);
        if (enemy == NULL_ENTITY) break;
        // Keep the standard hit ledger to check participation in this wave.
        world.get<Bounty>(enemy).xp = 0.0;
        const double rarityDropScale = !mixedLatePack ? 1.0 : elite
            ? static_cast<double>(oldSupers) / newSupers
            : static_cast<double>(round.size - oldSupers) / (round.size - newSupers);
        const bool canDrop = hyper || eternal || rng.chance(dropChance * rarityDropScale);
        const int lootSlots = round.largePartySize > 0 ? kWaveStandardPlayers : 0;
        world.add<WaveEnemy>(enemy, WaveEnemy{canDrop, round.number, false, lootSlots});
        world.add<KeepAwake>(enemy);
        if (auto* ai = world.tryGet<MobAi>(enemy)) {
            if (ai->kind != AiKind::Sandstorm) ai->kind = AiKind::Hostile;
            ai->aggroRange = extent.length();
            ai->recoverPerSecond = 0.0;
        }
        // High tiers keep their combat stats. Bound their footprints so the
        // next pack fits around the ring instead of sitting on existing mobs.
        auto& body = world.get<Body>(enemy);
        if (body.radius > radiusLimit) {
            const double scale = radiusLimit / body.radius;
            body.radius = radiusLimit;
            body.mass *= scale * scale;
        }
        // The generic spawner resolves walls with the full-size body.
        // The checked Wave position fits the capped body and preserves spacing.
        world.get<Transform>(enemy).position = *position;
        auto& health = world.get<Health>(enemy);
        if (hyper) {
            // Use the Hyper beetle's behaviour with the trial's health and damage.
            const double strength = 2.0 + 0.5 * static_cast<double>(
                std::min<std::uint64_t>(round.number / 5 - 1, 8));
            health.max = content.mobStats(type, Rarity::Super).health * strength;
        } else if (eternal) {
            health.max = content.mobStats(type, Rarity::Super).health * 1.5;
        }
        health.max *= healthScale * (1.0 + 0.02 * lateProgress);
        // Keep the health to clear per player at the four-player baseline,
        // without adding bodies or raising damage taken from individual hits.
        if (round.largePartySize > 0)
            health.max *= static_cast<double>(round.largePartySize) / kWaveStandardPlayers;
        health.current = health.max;
        if (auto* contact = world.tryGet<ContactDamage>(enemy)) {
            // Trial bosses retain their own contact tuning.
            if (hyper || eternal) contact->amount = content.mobStats(type, Rarity::Unique).damage;
            contact->amount *= 1.0 + 0.01 * lateProgress;
        }
        round.enemies.push_back(enemy);
        ++round.queued;
        ++liveEnemies;
    }
}

void DungeonSystem::run(World& world, const Terrain& terrain, const ContentRegistry& content,
                        SpawnSystem& spawning, CombatSystem& combat, Rng& rng, double nowMillis,
                        CommandBuffer& commands) {
    if (!indexed_) index(content);
    for (auto& room : waveRooms_)
        runWave(room, world, terrain, content, spawning, rng, nowMillis, commands);
    if (instances_.empty()) return;

    // --- who is standing on a nest -----------------------------------------
    struct Flower {
        Entity entity;
        Realm realm;
        Vec2 position;
        double radius;
    };
    std::vector<Flower> flowers;
    Query<PlayerTag, Transform, Body> players{world};
    players.each([&](Entity e, PlayerTag&, Transform& transform, Body& body) {
        if (!isStanding(world, e)) return;
        flowers.push_back({e, transform.realm, transform.position, body.radius});
    });

    entryRequests_.erase(std::remove_if(entryRequests_.begin(),entryRequests_.end(),[&](const auto& request){return request.second<nowMillis||!world.isAlive(request.first);}),entryRequests_.end());
    std::vector<Approach> stillApproaching;
    std::vector<std::pair<Entity, Entity>> entering;   // (player, nest)
    Query<DungeonEntrance, Transform, Body> nests{world};
    nests.each([&](Entity nest, DungeonEntrance&, Transform& transform, Body& body) {
        if (!isStanding(world, nest)) return;
        for (const Flower& flower : flowers) {
            if (flower.realm != transform.realm) continue;
            if(std::none_of(entryRequests_.begin(),entryRequests_.end(),[&](const auto& request){return request.first==flower.entity;}))continue;
            const auto* type = world.tryGet<MobType>(nest);
            if (!type || type->configIndex >= content.mobCount()) continue;
            const double reach = dungeonEntryReach(content.mob(type->configIndex), body.radius, flower.radius);
            if (distanceSq(flower.position, transform.position) > reach * reach) continue;
            if (admits && !admits(flower.entity)) continue;
            const TeleporterState* pads = world.tryGet<TeleporterState>(flower.entity);
            if (pads != nullptr && nowMillis < pads->cooldownUntilMillis) continue;
            double since = nowMillis;
            for (const Approach& old : approaches_) {
                if (old.player == flower.entity && old.entrance == nest) since = old.sinceMillis;
            }
            stillApproaching.push_back({flower.entity, nest, since});
            if (nowMillis - since >= kDungeonEnterDwellMillis) {
                entering.emplace_back(flower.entity, nest);
            }
        }
    });
    approaches_ = std::move(stillApproaching);

    for (const auto& [player, nest] : entering) {
        if (!world.isAlive(nest) || !world.isAlive(player)) continue;
        if(world.get<Transform>(player).realm!=world.get<Transform>(nest).realm)continue;
        const MobType* type = world.tryGet<MobType>(nest);
        const DungeonEntrance* door = world.tryGet<DungeonEntrance>(nest);
        if (type == nullptr || door == nullptr) continue;
        Instance* instance = nullptr;
        if (door->claimed && isInstance(door->realm)) {
            instance = &instances_[static_cast<std::size_t>(byRealm_[realmIndex(door->realm)])];
        } else {
            // Every copy taken: the flower stays out until one comes free.
            instance = claim(content.mob(type->configIndex).dungeon.mapId, type->rarity);
            if (instance == nullptr) continue;
            if (!populate(world, terrain, content, spawning, rng, nowMillis, *instance, nest)) {
                instance->live = false;
                continue;
            }
        }
        if (instance->clearedAtMillis >= 0.0) continue;
        if (moveToRealm) moveToRealm(player, instance->realm, arrivalPoint(*instance, rng, terrain));
        // Copied out: a lambda may not capture a structured binding before C++20.
        const Entity entered = player;
        approaches_.erase(std::remove_if(approaches_.begin(), approaches_.end(),
                                         [&](const Approach& a) { return a.player == entered; }),
                          approaches_.end());
    }

    // --- every live copy ------------------------------------------------------
    for (Instance& instance : instances_) {
        instance.dwellers = 0;
        instance.players = 0;
    }
    std::vector<std::pair<Entity, Instance*>> adopted;
    Query<MobTag, Transform> mobs{world};
    mobs.without<Pet>();
    mobs.each([&](Entity e, MobTag&, Transform& transform) {
        const int slot = byRealm_[realmIndex(transform.realm)];
        if (slot < 0) return;
        Instance& instance = instances_[static_cast<std::size_t>(slot)];
        if (!instance.live || !isStanding(world, e)) return;
        ++instance.dwellers;
        if (!world.has<DungeonDweller>(e)) {
            // Born in here after the brood was put down -- by any mob whose
            // config spawns others -- and every bit as much a part of the
            // dungeon.
            adopted.emplace_back(e, &instance);
        }
    });
    for (const auto& [mob, instance] : adopted) {
        world.add<DungeonDweller>(mob, DungeonDweller{instance->entrance});
        if (!world.has<KeepAwake>(mob)) world.add<KeepAwake>(mob);
    }
    for (const Flower& flower : flowers) {
        const int slot = byRealm_[realmIndex(flower.realm)];
        if (slot >= 0) ++instances_[static_cast<std::size_t>(slot)].players;
    }
    // Dead flowers count as inside too: one waiting on the death screen has
    // not left, and its party should not be cleaned out from under it.
    players.each([&](Entity e, PlayerTag&, Transform& transform, Body&) {
        if (isStanding(world, e)) return;
        const int slot = byRealm_[realmIndex(transform.realm)];
        if (slot >= 0) ++instances_[static_cast<std::size_t>(slot)].players;
    });

    for (std::size_t i = 0; i < instances_.size(); ++i) {
        Instance& instance = instances_[i];
        if (!instance.live) continue;
        const Entity nest = instance.entrance;
        const bool nestStands = isStanding(world, nest);

        if (instance.clearedAtMillis < 0.0) {
            if (!nestStands) {
                // The nest went some other way -- an operator, a reset. There
                // is nothing to come out beside but where it stood.
                if (evict(world, instance, rng)) release(world, instance, commands);
                continue;
            }
            if (instance.dwellers == 0) {
                // Cleared. The nest falls where it stands, to whoever did the
                // most: its ledger holds every swing the dungeon took.
                Entity killer = NULL_ENTITY;
                if (const Bounty* bounty = world.tryGet<Bounty>(nest)) {
                    double best = 0.0;
                    for (const Bounty::Share& share : bounty->contributors) {
                        const Entity body = liveContributorBody(world, share);
                        if (share.damage > best && body != NULL_ENTITY && world.isAlive(body)) {
                            best = share.damage;
                            killer = body;
                        }
                    }
                }
                combat.fell(world, nest, killer);
                instance.clearedAtMillis = nowMillis;
                continue;
            }
        } else if (nowMillis - instance.clearedAtMillis >= kDungeonClearedLingerMillis) {
            if (evict(world, instance, rng)) release(world, instance, commands);
            continue;
        }

        if (instance.players == 0) {
            if (instance.emptySinceMillis < 0.0) instance.emptySinceMillis = nowMillis;
            if (nowMillis - instance.emptySinceMillis >= kDungeonAbandonMillis) {
                release(world, instance, commands);
            }
        } else {
            instance.emptySinceMillis = -1;
        }
    }
}

} // namespace flix

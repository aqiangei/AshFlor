#include "shared/game/canopy_spawns.h"
#include "test.h"
#include "test_data.h"
#include "server/systems/spawning.h"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

using namespace flix;

// Keep the real realm slots (collision grids are keyed by realm) without
// stocking the unrelated 200+ maps. Empty-server ticks must not create a
// global Super pool or a full sleeping population for unexplored rooms.
TEST(canopy_idle_population_is_local_and_sleeps_after_last_disconnect) {
    const auto& registry = testsupport::shippedContent();
    Terrain terrain;
    WorldMaps full;
    std::string error;
    CHECK(full.load(testsupport::dataDir(), &terrain, error));
    std::vector<MapData> selected(full.maps().size());
    for (std::size_t i = 0; i < selected.size(); ++i)
        selected[i].setId("unused_" + std::to_string(i));
    std::vector<RealmPoint> viewers;
    for (const char* id : {"canopy_grove", "canopy_fen", "canopy_ridge",
                           "canopy_reef", "canopy_hollow", "canopy_crown"}) {
        const SpawnChoice* door = full.choice(id);
        CHECK(door);
        if (!door) return;
        const auto& map = *full.forRealm(door->realm);
        selected[worldMapSlot(door->realm)] = map;
        viewers.push_back({map.elements().at(door->element).centre(), door->realm});
    }
    WorldMaps maps;
    maps.adoptMaps(std::move(selected));
    World world;
    CommandBuffer commands{world};
    SpawnSystem spawn;
    spawn.worldMaps = &maps;
    spawn.sizePlacementGrids(terrain);
    Rng rng{1212};
    double now = 0;
    const auto run = [&](const std::vector<RealmPoint>& present, double millis) {
        const double end = now + millis;
        while (now < end) {
            spawn.run(world, terrain, registry, present, rng, now, net::kTickSeconds, commands);
            commands.flush();
            now += net::kTickMillis;
        }
    };
    Query<MobTag, Transform> mobs(world);
    const auto live = [&](Realm realm) {
        int count = 0;
        mobs.each([&](Entity, MobTag&, Transform& t) { if (t.realm == realm) ++count; });
        return count;
    };
    const auto asleep = [&](Realm realm) {
        std::vector<SpawnSystem::LatentSite> records;
        spawn.latentSites(realm, records);
        return records.size();
    };

    run({}, 4 * kPopulationIntervalMillis);
    for (const auto& v : viewers) {
        CHECK_EQ(live(v.realm), 0);
        CHECK_EQ(asleep(v.realm), std::size_t(0));
    }
    run({viewers.front()}, 10 * kPopulationIntervalMillis);
    CHECK(live(viewers.front().realm) > 0);
    for (std::size_t i = 1; i < viewers.size(); ++i) {
        CHECK_EQ(live(viewers[i].realm), 0);
        CHECK_EQ(asleep(viewers[i].realm), std::size_t(0));
    }
    // A remote viewer can wake the Grove's northern arena without
    // waking any of the adjacent maps through their portal links.
    std::vector<RealmPoint> arenas;
    for (const auto& band : full.forRealm(viewers.front().realm)->elements()) {
        if (band.isSingularBand())
            arenas.push_back({band.centre(), viewers.front().realm});
    }
    CHECK_EQ(arenas.size(), 5u);
    run(arenas, 10 * kPopulationIntervalMillis);
    CHECK(live(viewers.front().realm) > 0);
    for (std::size_t i = 1; i < viewers.size(); ++i) {
        CHECK_EQ(live(viewers[i].realm), 0);
        CHECK_EQ(asleep(viewers[i].realm), std::size_t(0));
    }
    run(viewers, 12 * kPopulationIntervalMillis);
    for (const auto& v : viewers) CHECK(live(v.realm) > 0);
    run({}, kLatentSleepDelayMillis + 3 * kPopulationIntervalMillis);
    for (const auto& v : viewers) {
        // Announced bosses keep their identity and health across disconnects.
        // Ordinary mobs must still return to sleeping records.
        mobs.each([&](Entity e, MobTag&, Transform& t) {
            if (t.realm == v.realm) CHECK(world.get<AmbientMob>(e).managedPopulation);
        });
        CHECK(asleep(v.realm) > 0);
    }
    run(viewers, 4 * kPopulationIntervalMillis);
    for (const auto& v : viewers) CHECK(live(v.realm) > 0);

    // Advance the real biome clocks without burning thousands of physics ticks.
    const auto step = [&](double delta) {
        now += delta;
        spawn.run(world, terrain, registry, viewers, rng, now, net::kTickSeconds, commands);
        commands.flush();
    };
    for (int i = 0; i < 3; ++i) step(kApexSpawnCooldownMillis + 1000);
    for (int i = 0; i < 20; ++i) step(1000);
    const auto stock = [&](Realm realm) {
        std::array<std::vector<Entity>, 3> result;
        const auto& map = *maps.forRealm(realm);
        const auto limits = canopySpawns(map.id());
        mobs.each([&](Entity e, MobTag&, Transform& t) {
            if (t.realm != realm || world.has<Dead>(e)) return;
            const auto rarity = world.get<MobType>(e).rarity;
            if (rarity < Rarity::Super) return;
            CHECK(world.get<AmbientMob>(e).managedPopulation);
            const int slot = rarity == Rarity::Super ? 0 : rarity == Rarity::Unique ? 1 : 2;
            CHECK_EQ(world.has<SuperFarmMob>(e), slot == 0);
            const int floor = slot == 0 ? limits.superFloor :
                              slot == 1 ? limits.eternalFloor : limits.hyperFloor;
            bool inside = false;
            for (const auto& band : map.elements())
                if (band.isSpawnBand() && !band.singular && band.forceRarity < 0 &&
                    band.difficulty >= floor && band.contains(t.position)) inside = true;
            CHECK(inside);
            result[slot].push_back(e);
        });
        return result;
    };
    int hyper = 0;
    std::vector<Entity> victims;
    for (const auto& v : viewers) {
        const auto groups = stock(v.realm);
        const auto limits = canopySpawns(maps.forRealm(v.realm)->id());
        CHECK_EQ(int(groups[0].size()), limits.supers);
        CHECK_EQ(int(groups[1].size()), kEternalPopulationTarget);
        CHECK_EQ(int(groups[2].size()), kHyperPopulationTarget);
        for (auto e : groups[2]) {
            if (world.get<MobType>(e).rarity == Rarity::Apex) ++hyper;
        }
        for (const auto& group : groups) if (!group.empty()) victims.push_back(group.front());
    }
    const auto killVictims = [&] {
        for (auto e : victims) world.add<Dead>(e);
        step(1000);
        for (auto e : victims) if (world.isAlive(e)) world.destroy(e);
        victims.clear();
    };
    CHECK(hyper > 0);
    CHECK_EQ(victims.size(), viewers.size() * 3);
    killVictims();
    const auto checkDeficits = [&](int s, int eternal, int h) {
        for (const auto& v : viewers) {
            const auto groups = stock(v.realm);
            CHECK_EQ(int(groups[0].size()), canopySpawns(maps.forRealm(v.realm)->id()).supers - s);
            CHECK_EQ(int(groups[1].size()), kEternalPopulationTarget - eternal);
            CHECK_EQ(int(groups[2].size()), kHyperPopulationTarget - h);
        }
    };
    step(29000);
    checkDeficits(1, 1, 1);
    for (int i = 0; i < 20; ++i) step(1000);
    checkDeficits(0, 1, 1);
    step(kUniqueSpawnCooldownMillis);
    for (int i = 0; i < 20; ++i) step(1000);
    checkDeficits(0, 0, 1);
    step(kApexSpawnCooldownMillis);
    for (int i = 0; i < 20; ++i) step(1000);
    checkDeficits(0, 0, 0);

    // Clock expiry alone must never repopulate an empty realm.
    for (const auto& v : viewers)
        for (const auto& group : stock(v.realm))
            if (!group.empty()) victims.push_back(group.front());
    killVictims();
    now += kApexSpawnCooldownMillis + 1000;
    run({}, 3 * kPopulationIntervalMillis);
    checkDeficits(1, 1, 1);
    for (int i = 0; i < 20; ++i) step(1000);
    checkDeficits(0, 0, 0);

    // Exercise the actual promotion roll, without depending on a rare
    // outcome within the first three arrivals on any particular map.
    std::vector<bool> sawApex(viewers.size());
    for (int round = 0; round < 100; ++round) {
        for (std::size_t i = 0; i < viewers.size(); ++i) {
            const auto groups = stock(viewers[i].realm);
            for (auto e : groups[2])
                if (world.get<MobType>(e).rarity == Rarity::Ascendant) sawApex[i] = true;
            if (!groups[2].empty()) victims.push_back(groups[2].front());
        }
        if (std::all_of(sawApex.begin(), sawApex.end(), [](bool seen) { return seen; })) break;
        killVictims();
        step(kApexSpawnCooldownMillis + 1000);
    }
    for (bool seen : sawApex) CHECK(seen);
}

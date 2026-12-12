#include "test.h"
#include "test_data.h"
#include "server/systems/spawning.h"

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
        CHECK_EQ(live(v.realm), 0);
        CHECK(asleep(v.realm) > 0);
    }
    run(viewers, 4 * kPopulationIntervalMillis);
    for (const auto& v : viewers) CHECK(live(v.realm) > 0);
}

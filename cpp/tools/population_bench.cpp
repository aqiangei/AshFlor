// Run from a native build directory with staged data. Compare the digest
// between builds as well as timings: stocking must not change the RNG stream.
#include "server/systems/spawning.h"
#include "tests/test_data.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <functional>
#include <string>
#include <vector>

using namespace flix;

namespace {
#ifdef __EMSCRIPTEN__
// std::clock() does not measure CPU time under Node.
constexpr const char* kClock = "wall";
double millis() {
    return std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
#else
constexpr const char* kClock = "CPU";
double millis() { return 1000.0 * std::clock() / CLOCKS_PER_SEC; }
#endif
} // namespace

int main() {
    const auto& content = testsupport::shippedContent();
    WorldMaps maps;
    Terrain terrain;
    std::string error;
    if (!maps.load(testsupport::dataDir(), &terrain, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    World world;
    CommandBuffer commands{world};
    SpawnSystem spawner;
    spawner.worldMaps = &maps;
    Rng rng{12345};
    const std::vector<RealmPoint> players{{{5000, 5000}, Realm::Overworld}};
    std::vector<double> costs;
    std::uint64_t digest = 0;
    const auto mix = [&](std::uint64_t value) {
        digest = (digest ^ value) * 1099511628211ull;
    };
    std::size_t records = 0;
    // Skip the cold fill in timings, but include it in the digest.
    constexpr int stride = static_cast<int>(kPopulationIntervalMillis / net::kTickMillis);
    static_assert(stride > 0 && stride * net::kTickMillis == kPopulationIntervalMillis);
    for (int tick = 0; tick <= 80 * stride; ++tick) {
        const auto start = millis();
        spawner.run(world, terrain, content, players, rng, tick * net::kTickMillis,
                    net::kTickSeconds, commands);
        commands.flush();
        if (tick % stride != 0) continue;
        if (tick > 0) costs.push_back(millis() - start);
        auto check = rng;
        mix(check.next());
        Query<MobTag, MobType, Transform> mobs{world};
        mobs.each([&](Entity e, MobTag&, MobType& type, Transform& at) {
            ++records;
            mix(e);
            mix(type.configIndex);
            mix(static_cast<unsigned>(type.rarity));
            mix(realmIndex(at.realm));
            mix(std::hash<double>{}(at.position.x));
            mix(std::hash<double>{}(at.position.y));
        });
    }
    std::sort(costs.begin(), costs.end());
    std::printf("population %s ms p50 %.3f p95 %.3f records %zu digest %016llx\n",
                kClock, costs[costs.size() / 2], costs[costs.size() * 95 / 100], records,
                static_cast<unsigned long long>(digest));
    return records == 0 ? 1 : 0;
}

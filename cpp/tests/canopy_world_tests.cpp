#include "test.h"
#include "shared/game/canopy_catalog.h"
#include "server_harness.h"
#include "server/systems/loot.h"
#include "client/render/sprites.h"
#include "test_data.h"

#include <cstdint>
#include <utility>
#include <vector>
#include <set>
#include <string>

using namespace flix;
using namespace flix::testsupport;

namespace {
constexpr const char* destinations[] = {
    "garden", "canopy_grove", "canopy_fen", "canopy_ridge",
    "canopy_reef", "canopy_hollow", "canopy_crown"
};
}

TEST(canopy_world_round_trip_all_portals) {
    Harness h("canopy-doors", [](const std::string& path) {
        seedUser(path, "canopydoor", "password7");
    }, dataDir(), 0);
    NetClient client;
    if (!h.ready || !loginAs(h, client, "canopydoor", "password7")) {
        CHECK(false);
        return;
    }
    client.joinGame(1920, 1080, "", "canopydoor", false);
    CHECK(h.stepUntil({&client}, [&] { return client.status() == NetClient::Status::Playing; }, 200));
    auto& world = h.server.world();
    auto& maps = h.server.worldMaps();
    auto& terrain = h.server.terrain();
    const Entity player = bodyNamed(world, "canopydoor");
    CHECK(player != NULL_ENTITY);
    if (player == NULL_ENTITY) return;
    world.get<Health>(player).invulnerableUntilMillis = h.clock + 600000;
    // Both directions of each cycle edge, each chord and the Garden link.
    int current = 0;
    std::set<int> checked;
    for (int next : {1, 2, 5, 2, 3, 6, 3, 4, 5, 6, 1, 6, 5, 4, 3, 2, 1, 0}) {
        const Realm from = world.get<Transform>(player).realm;
        const auto* map = maps.forRealm(from);
        CHECK(map && map->id() == destinations[current]);
        if (!map || map->id() != destinations[current]) return;
        if (current && checked.insert(current).second) {
            // A local transfer cannot be detected by a realm change. Drive
            // each pad until the server puts the player at its named stop.
            const double tile = terrain.realmExtent(from).x / map->width();
            std::set<std::string> stops;
            for (const auto& shortcut : map->elements()) {
                if (shortcut.kind != MapElementKind::Teleporter || shortcut.targetMap != map->id())
                    continue;
                const auto* station = map->playerSpawn(shortcut.targetSpawn);
                CHECK(station);
                if (!station) return;
                CHECK(stops.insert(shortcut.targetSpawn).second);
                CHECK((station->centre() - shortcut.centre()).lengthSq() > tile * tile);
                h.step(3, {&client});
                bool arrived = false;
                for (int tick = 0; tick < 140 && !arrived; ++tick) {
                    world.get<Transform>(player).position = shortcut.centre();
                    h.step(1, {&client});
                    const auto landed = world.get<Transform>(player);
                    CHECK(landed.realm == from);
                    if (landed.realm != from) return;
                    arrived = (landed.position - station->centre()).lengthSq() <= tile * tile;
                }
                CHECK(arrived);
                CHECK(!terrain.resolveWall(world.get<Transform>(player).position,
                                           kPlayerBaseRadius, from).collided);
            }
            CHECK_EQ(stops.size(), 3u);
        }
        const MapElement* pad = nullptr;
        for (auto& e : map->elements()) if (e.targetMap == destinations[next]) pad = &e;
        CHECK(pad);
        if (!pad) return;
        CHECK(!terrain.resolveWall(pad->centre(), kPlayerBaseRadius, from).collided);
        h.step(3, {&client});
        for (int n = 0; n < 140 && world.get<Transform>(player).realm == from; ++n) {
            world.get<Transform>(player).position = pad->centre();
            h.step(1, {&client});
        }
        const Transform landed = world.get<Transform>(player);
        const auto* target = maps.forRealm(landed.realm);
        if (!target || target->id() != destinations[next]) {
            std::printf("canopy transfer failed %s -> %s\n", destinations[current], destinations[next]);
            CHECK(false);
            return;
        }
        CHECK(!terrain.resolveWall(landed.position, kPlayerBaseRadius, landed.realm).collided);
        const bool synced = h.stepUntil({&client}, [&] {return client.view().realm() == landed.realm;}, 15);
        if (!synced) std::printf("snapshot delay %s to %s, client=%d, realm=%d, server=%d\\n",
            destinations[current], destinations[next], int(client.status()), int(client.view().realm()),
            int(world.get<Transform>(player).realm));
        CHECK(synced);
        current = next;
    }
}

TEST(canopy_world_shipped_doors_bands_and_art) {
    const auto& registry = shippedContent();
    Terrain terrain;
    WorldMaps maps;
    std::string error;
    CHECK(maps.load(dataDir(), &terrain, error));
    for (const auto& map: maps.maps()) if (map.prestige()) {
        for (const auto& e: map.elements())
            CHECK(e.kind != MapElementKind::Teleporter || e.targetMap.rfind("canopy_",0)!=0);
    }
    DropTables tables;
    CHECK(tables.load(registry, dataFile("mob_drops.json"), error));
    SpriteCache sprites;
    CHECK(sprites.build(registry, dataDir()));
    for (int i = 1; i <= 6; ++i) {
        const std::string id = destinations[i];
        const auto* door = maps.choice(id);
        CHECK(door && door->pickable && door->biome == id);
        if (!door) continue;
        const auto* map = maps.forRealm(door->realm);
        CHECK(map && map->id() == id);
        if (!map) continue;
        std::set<std::string> mobs;
        for (const auto& zone : map->elements()) {
            if (!zone.isSpawnBand()) continue;
            for (const auto& row : zone.mobDistribution) {
                CHECK(row.weight > 0);
                mobs.insert(row.name);
            }
        }
        CHECK(mobs.size() >= 22);
        {
            const auto prefix = i == 1 ? std::string("grove_") : "realm" + std::to_string(i) + "_";
            CHECK(map->width() >= 120);
            CHECK(map->height() >= 120);
            CHECK_NEAR(map->worldScale(), 1.45, 1e-6);
            std::set<std::uint16_t> petals;
            int sources = 0;
            for (const auto& name : mobs) {
                const auto m = registry.mobIndex(name);
                CHECK(m != kInvalidIndex && sprites.mobDrawable(m));
                if (m == kInvalidIndex) continue;
                const auto apex = registry.mobStats(m,Rarity::Apex);
                CHECK_NEAR(apex.radius,registry.mob(m).size * registry.mobStats(registry.mobIndex("ladybug"),Rarity::Apex).radius,1e-8);
                CHECK_NEAR(registry.mobStats(m,Rarity::Ascendant).radius,apex.radius*1.10,1e-8);
                CHECK(apex.aggroRange <= 810.0);
                const auto& rows = tables.forMob(m);
                CHECK(rows.size() >= 2 && rows.size() <= 5);
                std::set<std::uint16_t> local;
                for (const auto& row : rows) {
                    CHECK(row.kind == DropTables::Kind::Petal && row.rollGroup == 0);
                    CHECK(row.petalIndex != kNoPetal && sprites.petalDrawable(row.petalIndex));
                    if (row.petalIndex == kNoPetal) continue;
                    const auto& id = registry.petal(row.petalIndex).id;
                    CHECK(id.rfind("bud_" + std::to_string(i) + "_", 0) == 0 || id.rfind(prefix, 0) == 0);
                    CHECK(petalHasOwnSource(registry.petal(row.petalIndex)));
                    CHECK(local.insert(row.petalIndex).second);
                    petals.insert(row.petalIndex);
                    if (id == "grove_comb") ++sources;
                    for (auto tier : {Rarity::Common, Rarity::Legendary, Rarity::Unique}) {
                        CHECK(rollDropRates(row.rates, tier, 0.0) >= 0);
                        if (id == "grove_comb" && name == "grove_queen") {
                            CHECK(rollDropRates(row.rates, tier, .73999) >= 0);
                            CHECK(rollDropRates(row.rates, tier, .74001) < 0);
                        }
                    }
                }
            }
            CHECK(petals.size() >= 21);
            if (i == 1) CHECK(sources >= 2);
        }
        for (int j = 1; j <= 4; ++j) {
            auto key = std::to_string(i) + "_" + std::to_string(j);
            CHECK(mobs.count("canopy_" + key));
            auto m = registry.mobIndex("canopy_" + key);
            auto p = registry.petalIndex("bud_" + key);
            CHECK(m != kInvalidIndex && sprites.mobDrawable(m));
            CHECK(p != kNoPetal && sprites.petalDrawable(p));
        }
        if (i == 1) {
            for (int zone = 0; zone < 9; ++zone)
                for (int tile = 0; tile < 16; ++tile)
                    CHECK(sprites.tileArt("grove_" + std::to_string(zone) + "_" +
                                          std::to_string(tile) + ".svg") != nullptr);
        } else {
            for (const auto& file : map->artFiles())
                CHECK(sprites.tileArt(file) != nullptr);
        }
    }
}

TEST(canopy_world_each_species_pays_its_petal_to_a_contributor) {
    const auto& registry = shippedContent();
    LootSystem loot;
    std::string error;
    CHECK(loot.loadTables(registry, dataFile("mob_drops.json"), error));
    DropTables tables;
    CHECK(tables.load(registry, dataFile("mob_drops.json"), error));
    Rng rng(1212);
    std::vector<std::pair<std::string, std::uint16_t>> cases;
    // Exercise the real claimant/loot/pickup path for every species.
    for (std::size_t i = 0; i < registry.mobCount(); ++i) {
        const auto index = static_cast<std::uint16_t>(i);
        const auto& name = registry.mob(index).id;
        if (name.rfind("grove_", 0) != 0 && name.rfind("canopy_", 0) != 0 &&
            name.rfind("realm",0) != 0) continue;
        const auto& rows = tables.forMob(index);
        if (!rows.empty()) cases.emplace_back(name, rows.front().petalIndex);
    }
    CHECK(cases.size() >= 132u);
    cases.emplace_back("grove_queen", registry.petalIndex("grove_nectar"));
    for (const auto& [key, petal] : cases) {
        const auto mob = registry.mobIndex(key);
        CHECK(mob != kInvalidIndex && petal != kNoPetal);
        if (mob == kInvalidIndex || petal == kNoPetal) continue;
        World world;
        SpatialGrid grid;
        CommandBuffer commands{world};
        EventQueue events;
        const Entity player = world.create();
        world.add<PlayerTag>(player);
        world.add<Transform>(player, Transform{{30000,30000},0});
        world.add<Body>(player, Body{kPlayerBaseRadius,1});
        world.add<Health>(player, Health{100,100});
        world.add<PlayerModifiers>(player);
        world.add<NetId>(player, NetId{7});
        bool collected = false;
        for (int n = 0; n < 64 && !collected; ++n) {
            grid.clear();
            const Entity corpse = world.create();
            world.add<MobTag>(corpse);
            world.add<Transform>(corpse, Transform{{25000,30000},0});
            world.add<MobType>(corpse, MobType{mob, Rarity::Legendary, 1.0});
            world.add<Bounty>(corpse).credit(player, 10.0);
            world.add<Dead>(corpse, Dead{player});
            loot.run(world, grid, registry, rng, n*100., net::kTickSeconds, commands, events);
            commands.flush();
            Query<DropTag, DropItem> drops(world);
            for (Entity e : drops.collect()) {
                if (world.get<DropItem>(e).configIndex != petal) {
                    world.destroy(e);
                    continue;
                }
                world.get<Transform>(player).position = world.get<Transform>(e).position;
                Query<Transform, Body> bodies(world);
                bodies.each([&](Entity b, Transform& t, Body& body) {
                    grid.insert(b, t.realm, t.position, body.radius);
                });
                loot.run(world, grid, registry, rng, n*100.+50, net::kTickSeconds, commands, events);
                commands.flush();
                for (const auto& pickup : loot.pickups())
                    if (pickup.petalIndex == petal && pickup.player == player) collected = true;
                break;
            }
        }
        if (!collected) std::printf("no pickup from %s\n", key.c_str());
        CHECK(collected);
    }
}

// Check the actual engine collision grid, independent of the map generator's
// tile ids. Canopy uses whole-cell walls and cardinal corridors.
TEST(canopy_world_walk_from_entrance_to_each_gate_and_boss) {
    Terrain terrain;
    WorldMaps maps;
    std::string error;
    CHECK(maps.load(dataDir(), &terrain, error));
    for (int i = 1; i <= 6; ++i) {
        const auto* door = maps.choice(destinations[i]);
        CHECK(door);
        if (!door) continue;
        const Realm realm = door->realm;
        const auto* map = maps.forRealm(realm);
        if (!map || door->element < 0 || std::size_t(door->element) >= map->elements().size()) {
            CHECK(false);
            continue;
        }
        const int w = map->width(), h = map->height();
        const Vec2 extent = terrain.realmExtent(realm);
        const auto cell = [&](Vec2 p) {
            return int(p.x*w/extent.x) + w*int(p.y*h/extent.y);
        };
        std::vector<bool> walkable(w*h), visited(w*h);
        int floorCount = 0;
        unsigned hazards = 0;
        for (int n = 0; n < w*h; ++n) {
            const Vec2 middle{(n%w+.5)*extent.x/w, (n/w+.5)*extent.y/h};
            if (!terrain.resolveWall(middle, kPlayerBaseRadius, realm).collided) {
                ++floorCount;
                hazards |= terrain.groveSurface(middle,realm);
                walkable[n] = true;
            }
        }
        CHECK(floorCount > 6000 && floorCount < w*h);
        CHECK_EQ(hazards,7u << (3*(i-1)));
        const int start = cell(map->elements()[door->element].centre());
        CHECK(start >= 0 && start < w*h && walkable[start]);
        if (start < 0 || start >= w*h || !walkable[start]) continue;
        std::vector<int> queue{start};
        visited[start] = true;
        for (std::size_t k = 0; k < queue.size(); ++k) {
            const int n = queue[k];
            for (int next : {n-w, n+w, n-1, n+1}) {
                if (next < 0 || next >= w*h || !walkable[next] || visited[next]) continue;
                if (std::abs(n%w-next%w) > 1) continue;
                visited[next] = true;
                queue.push_back(next);
            }
        }
        CHECK_EQ(int(queue.size()), floorCount);
        if (i == 1) {
            // Sample authored cells in world coordinates, after scale.
            // All three slow surfaces must remain reachable on foot.
            const auto checkSurface = [&](int x, int y, int expected) {
                const Vec2 p{(x+.5)*extent.x/w, (y+.5)*extent.y/h};
                CHECK(visited[x + w*y]);
                CHECK_EQ(terrain.groveSurface(p, realm), expected);
            };
            checkSurface(27, 115, 1);  // honey shortcut
            checkSurface(115, 136, 2); // ford
            checkSurface(120, 22, 4);  // inner web
            checkSurface(74, 135, 0);  // meadow
            checkSurface(118, 102, 0); // north bridge
            checkSurface(127, 117, 0); // south bridge
        }
        int bosses = 0, localPads = 0, exits = 0;
        Rng rng(1212);
        for (const auto& e : map->elements()) {
            if (!e.isSingularBand() && e.targetMap.empty()) continue;
            const int goal = cell(e.centre());
            CHECK(goal >= 0 && goal < w*h && visited[goal]);
            if (e.isSingularBand()) ++bosses;
            if (e.kind == MapElementKind::Teleporter) {
                WorldMaps::Destination landing;
                CHECK(maps.resolveTeleporter(e, rng, terrain, landing));
                if (landing.realm == realm) {
                    ++localPads;
                    const int target = cell(landing.position);
                    CHECK(target >= 0 && target < w*h && visited[target]);
                } else {
                    ++exits;
                }
            }
        }
        CHECK_EQ(bosses, 5);
        {
            CHECK_EQ(localPads, 3);
            CHECK_EQ(exits, i == 4 ? 2 : 3);
        }
    }
}

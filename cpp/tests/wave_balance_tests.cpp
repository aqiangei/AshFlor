#include "test.h"
#include "test_data.h"

#include "server/db.h"
#include "server/systems/combat.h"
#include "server/systems/dungeons.h"
#include "server/systems/spawning.h"
#include "shared/game/wave_rules.h"

using namespace flix;

TEST(wave_bands_and_all_enemy_drops_hold_across_every_boundary) {
    const struct { unsigned wave; int supers, eternals, hypers; } cases[] = {
        {1, 40, 0, 0}, {100, 40, 0, 0}, {101, 20, 20, 0}, {125, 20, 20, 0},
        {126, 8, 32, 0}, {150, 8, 32, 0}, {151, 0, 35, 5}, {170, 0, 35, 5},
        {171, 0, 20, 20}, {200, 0, 20, 20}, {201, 0, 0, 40},
    };
    for (const auto& row : cases) {
        std::array<int, kRarityCount> count{}, loot{};
        for (int slot = 0; slot < 40; ++slot) {
            const auto tier = rarityIndex(waveEnemyRarity(row.wave, slot));
            ++count[tier];
            if (waveLootSlot(row.wave, slot, 40)) ++loot[tier];
        }
        CHECK_EQ(count[rarityIndex(Rarity::Super)], row.supers);
        CHECK_EQ(count[rarityIndex(Rarity::Unique)], row.eternals);
        CHECK_EQ(count[rarityIndex(Rarity::Apex)], row.hypers);
        CHECK_EQ(loot[rarityIndex(Rarity::Super)], row.supers);
        CHECK_EQ(loot[rarityIndex(Rarity::Unique)], row.eternals);
        CHECK_EQ(loot[rarityIndex(Rarity::Apex)], row.hypers);
    }
    CHECK_EQ(waveEnemyCount(1, 1), 16);
    CHECK_EQ(waveEnemyCount(100000, 8), 44);
    CHECK_EQ(waveStartingRound(1), 1);
    CHECK_EQ(waveStartingRound(249), 124);
}

TEST(wave_real_rooms_use_the_host_map_and_average_without_a_timeout) {
    World world;
    WorldMaps maps;
    Terrain terrain;
    std::string error;
    CHECK(maps.load(testsupport::dataDir(), &terrain, error));
    if (!error.empty()) return;
    bool found = false;
    const Realm desert = maps.realmOfId("desert", found);
    CHECK(found);
    DungeonSystem dungeon;
    dungeon.worldMaps = &maps;
    dungeon.moveToRealm = [&](Entity e, Realm realm, Vec2 at) {
        world.get<Transform>(e) = Transform{at, 0.0, realm};
    };
    SpawnSystem spawner;
    spawner.worldMaps = &maps;
    CombatSystem combat;
    Rng rng{452};
    CommandBuffer commands{world};
    auto tick = [&](double now) {
        dungeon.run(world, terrain, testsupport::shippedContent(), spawner, combat, rng, now, commands);
        commands.flush();
    };
    auto flower = [&](Realm realm, int level) {
        const auto p = world.create();
        world.add<PlayerTag>(p);
        world.add<Body>(p, Body{25, 1});
        world.add<Health>(p, Health{100, 100});
        world.add<Transform>(p, Transform{terrain.spawnPoint(realm), 0.0, realm});
        world.add<PlayerProgress>(p).level = level;
        return p;
    };
    const Entity host = flower(desert, 360), guest = flower(Realm::Overworld, 40);
    const auto opened = dungeon.waveCommand(world, terrain, host, "start", rng, 1000.0);
    const auto pos = opened.find_first_of("0123456789");
    CHECK(pos != std::string::npos);
    if (pos == std::string::npos) return;
    const std::string join = "join " + opened.substr(pos, 6);
    world.add<Dead>(guest);
    const auto denied = dungeon.waveCommand(world, terrain, guest, join, rng, 1500.0);
    CHECK(denied.find("复活") != std::string::npos);
    CHECK(!dungeon.inWave(world, guest));
    world.remove<Dead>(guest);
    dungeon.waveCommand(world, terrain, guest, join, rng, 2000.0);
    CHECK(dungeon.inWave(world, guest));
    tick(31000);
    CHECK_EQ(dungeon.waveHudFor(world, host, 31000).round, 100u);
    CHECK(world.get<Transform>(host).realm != desert);
    const auto enemies = Query<WaveEnemy, MobType, Transform>{world}.collect();
    CHECK(!enemies.empty());
    for (const auto e : enemies) {
        const auto& type = world.get<MobType>(e);
        CHECK(type.rarity == Rarity::Super);
        CHECK(world.get<Transform>(e).realm == world.get<Transform>(host).realm);
        const auto& entry = testsupport::shippedContent().mob(type.configIndex);
        CHECK(entry.id != "bee");
        CHECK(entry.id != "baby_ant");
        CHECK(world.get<Bounty>(e).xp == 0.0);
    }
    const Entity late = flower(desert, 500);
    dungeon.waveCommand(world, terrain, late, join, rng, 32000.0);
    CHECK(!dungeon.inWave(world, late));
    tick(2000000);
    CHECK(dungeon.inWave(world, host));
    CHECK_EQ(dungeon.waveHudFor(world, host, 2000000).durationMillis, 0u);
    CHECK_EQ(dungeon.waveHudFor(world, host, 2000000).round, 100u);
}

TEST(wave_clear_records_progress_without_paying_stars_and_avocado_has_a_small_cap) {
    Database db;
    db.progress("wave-test").stars = 12345;
    db.recordWaveClear("wave-test", 175);
    db.recordWaveClear("wave-test", 32);
    CHECK_EQ(db.waveBestCleared("wave-test"), 175u);
    CHECK_EQ(db.progress("wave-test").stars, 12345.0);
    const auto& registry = testsupport::shippedContent();
    CHECK(registry.petalIndex("avocado") != kInvalidIndex);
    CHECK_EQ(avocadoEggRadiusScale(7, 8), 1.0);
    CHECK_EQ(avocadoEggRadiusScale(8, 8), 1.08);
    CHECK_EQ(avocadoEggRadiusScale(9, 7), 1.08);
}

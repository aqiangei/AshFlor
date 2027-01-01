#include "test.h"
#include "test_data.h"
#include "server/replication.h"
#include "server/systems/loot.h"
#include "shared/game/spatial.h"
#include "server/systems/petals.h"

using namespace flix;

TEST(pet_lifecycle_reaps_unlisted_summons_but_not_distant_or_wild_bodies) {
    World w;
    PetalSystem petals;
    CommandBuffer commands{w};
    auto owner = [&] {
        auto e = w.create();
        w.add<PlayerTag>(e);
        w.add<Transform>(e, Transform{{100,100},0});
        w.add<Health>(e, Health{100,100});
        w.add<Loadout>(e);
        return e;
    };
    auto summon = [&](Entity player) {
        auto e = w.create();
        w.add<MobTag>(e);
        w.add<Transform>(e, Transform{{9000,9000},0});
        w.add<Pet>(e, Pet{player, 0});
        return e;
    };
    auto gone = owner();
    auto orphan = summon(gone);
    w.destroy(gone);
    auto live = owner();
    auto distant = summon(live);
    auto child = summon(gone);
    auto down = owner();
    auto abandoned = summon(down);
    w.add<Dead>(down);
    auto moved = owner();
    auto stranded = summon(moved);
    w.get<Transform>(moved).realm = static_cast<Realm>(3);
    auto carried = summon(moved);
    w.get<Transform>(carried).realm = static_cast<Realm>(3);
    auto wild = w.create();
    w.add<MobTag>(wild);
    w.add<Transform>(wild);
    auto step = [&] {
        petals.run(w, testsupport::shippedContent(), 500, .05, commands);
        commands.flush();
    };
    step();
    CHECK(!w.isAlive(orphan));
    CHECK(!w.isAlive(child));
    CHECK(!w.isAlive(abandoned));
    CHECK(!w.isAlive(stranded));
    CHECK(w.isAlive(distant));
    CHECK(w.isAlive(carried));
    CHECK(w.isAlive(wild));
    w.destroy(live);
    step();
    CHECK(!w.isAlive(distant));
    CHECK(w.isAlive(carried));
    CHECK(w.isAlive(wild));
}

TEST(pet_lifecycle_mass_recall_is_silent_and_never_rewards_a_kill) {
    const auto& data = testsupport::shippedContent();
    World world;
    CommandBuffer commands{world};
    PetalSystem petals;
    LootSystem loot;
    SpatialGrid grid;
    EventQueue events;
    Rng rng(1);
    const auto gone = world.create();
    world.add<Transform>(gone);
    const auto live = world.create();
    world.add<PlayerTag>(live);
    world.add<Transform>(live);
    world.add<Health>(live, Health{100,100});
    world.add<PlayerProgress>(live).totalXp = 12345;
    for (int i = 0; i < 2048; ++i) {
        auto pet = world.create();
        world.add<Pet>(pet, Pet{i % 2 ? gone : live, 0});
        world.add<MobTag>(pet);
        world.add<Transform>(pet);
        world.add<Health>(pet, Health{100,100});
        world.add<MobType>(pet, MobType{data.mobIndex("bee"), Rarity::Ascendant, 1.0});
    }
    world.destroy(gone);
    for (int tick = 1; tick <= 3; ++tick) {
        if (tick == 3) world.add<Dead>(live);
        petals.run(world, data, tick * 50., .05, commands, nullptr, &events);
        commands.flush();
        loot.run(world, grid, data, rng, tick * 50., .05, commands, events);
        commands.flush();
        CHECK_EQ(Query<Pet>{world}.count(), tick == 3 ? 0u : 1024u);
        CHECK_EQ(Query<DropTag>{world}.count(), 0u);
        CHECK(loot.pickups().empty());
        CHECK(events.events().empty());
        CHECK_EQ(world.get<PlayerProgress>(live).totalXp, 12345.);
    }
}

#include "test.h"
#include "test_data.h"
#include "server/systems/combat.h"
#include "shared/game/components.h"
#include "shared/game/spatial.h"
#include "shared/net/protocol.h"

using namespace flix;

namespace {
// Use a real hostile contact without the player colliding or the victim
// moving into a second petal. The positive X offset fixes the push direction.
struct CanopyHit {
    const ContentRegistry& registry = testsupport::shippedContent();
    World world;
    SpatialGrid grid;
    CommandBuffer commands{world};
    EventQueue events;
    CombatSystem combat;
    Entity player = world.create();
    Entity victim = world.create();

    explicit CanopyHit(const char* id, double armor = 0) {
        world.add<PlayerTag>(player);
        world.add<PlayerProgress>(player);
        world.add<Transform>(player, Transform{{1000, 1000}, 0});
        world.add<Faction>(player, Faction{Team::Players, false});
        world.add<Motion>(player);
        world.add<Health>(player, Health{50,100});
        world.add<Body>(player, Body{20,1});
        world.add<MobTag>(victim);
        world.add<MobType>(victim, MobType{registry.mobIndex("canopy_1_1"), Rarity::Common, 1.0});
        world.add<Bounty>(victim);
        world.add<Motion>(victim);
        world.add<Transform>(victim, Transform{{1105, 1000}, 0});
        world.add<Faction>(victim, Faction{Team::Hostiles, false});
        world.add<Health>(victim, Health{1000,1000});
        world.add<Body>(victim, Body{20,1});
        if (armor > 0) world.add<Armor>(victim,Armor{armor});
        const Entity petal = world.create();
        PetalInstance instance;
        instance.owner = player;
        instance.configIndex = registry.petalIndex(id);
        instance.rarity = Rarity::Common;
        CHECK(instance.configIndex != kNoPetal);
        world.add<PetalTag>(petal);
        world.add<PetalInstance>(petal, instance);
        world.add<Transform>(petal, Transform{{1100,1000},0});
        world.add<Body>(petal, Body{8,.2});
        Query<Transform,Body> bodies(world);
        bodies.each([&](Entity e, Transform& t, Body& b) {
            grid.insert(e, t.realm, t.position, b.radius);
        });
        combat.run(world,grid,registry,1000,net::kTickSeconds,commands,events);
        commands.flush();
        CHECK(world.get<Health>(victim).current < 1000);
    }
    const Afflictions* status() { return world.tryGet<Afflictions>(victim); }
    double impulse() {
        const auto* push = world.tryGet<Knockback>(victim);
        return push ? push->impulse.x : 0;
    }
};
}

TEST(canopy_effects_poison_and_burn_contacts) {
    for (const char* id : {"bud_1_1", "bud_5_3", "bud_6_3"}) {
        CanopyHit h(id);
        const auto* a = h.status();
        CHECK(a && a->poisoned(1001));
        if (a) CHECK_NEAR(a->poisonUntilMillis, std::string(id)=="bud_5_3"?4000:3000, 1e-6);
        if (std::string(id)=="bud_5_3") CHECK(h.impulse() < 0);
    }
    CanopyHit maple("bud_3_1");
    const auto* a = maple.status();
    // Contact ignition is keyed by emitter. The legacy single-rate burn
    // fields are a separate damage source.
    CHECK(a && a->burns.size()==1);
    if (a && !a->burns.empty()) {
        CHECK(a->burns.front().perSecond > 0);
        CHECK_NEAR(a->burns.front().untilMillis, 3000, 1e-6);
    }
}

TEST(canopy_effects_push_pull_and_healing_lock) {
    CanopyHit shell("bud_2_1");
    CHECK(shell.impulse() > 0);
    CanopyHit reed("bud_2_2");
    CHECK(reed.impulse() < 0);
    CHECK(reed.status() && reed.status()->noHealUntilMillis == 2500);
    CanopyHit fang("bud_5_2");
    CHECK(fang.status() && fang.status()->noHealUntilMillis == 3000);
    CHECK(fang.world.get<Health>(fang.player).current > 50);
    CanopyHit syrup("bud_3_4");
    CHECK(syrup.world.get<Health>(syrup.player).current > 50);
}

TEST(canopy_effects_shred_and_piercing_contacts) {
    for (const char* id : {"bud_3_3","bud_4_4"}) {
        CanopyHit h(id,3);
        CHECK(h.status() && h.status()->armorShred > 0);
        if (std::string(id)=="bud_4_4") CHECK(h.impulse() > 0);
    }
    for (const char* id : {"bud_4_3","bud_5_4"}) {
        CanopyHit plain(id);
        CanopyHit armored(id,10000);
        CHECK_NEAR(plain.world.get<Health>(plain.victim).current,
                   armored.world.get<Health>(armored.victim).current, 1e-6);
    }
}

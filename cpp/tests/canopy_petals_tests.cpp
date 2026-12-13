#include "test.h"
#include "shared/game/canopy_paths.h"
#include "test_data.h"
#include "server/systems/petals.h"
#include <cmath>

using namespace flix;

namespace {
struct CanopyBar {
    const ContentRegistry& catalog = testsupport::shippedContent();
    World world;
    Entity player = world.create();
    CommandBuffer commands{world};
    PetalSystem petals;
    double now = 0;
    CanopyBar() {
        world.add<PlayerTag>(player);
        world.add<Transform>(player, Transform{{5000,5000},0});
        world.add<Health>(player, Health{1000,1000});
        world.add<Body>(player, Body{25,1});
        world.add<Faction>(player, Faction{Team::Players,false});
        world.add<PlayerModifiers>(player);
        world.add<PetalRing>(player);
        world.add<Loadout>(player);
        world.add<PlayerInput>(player);
        world.add<Motion>(player);
    }
    void wear(int slot, int region, int piece) {
        const std::string id = "bud_" + std::to_string(region) + "_" + std::to_string(piece);
        const auto index = catalog.petalIndex(id);
        CHECK(index != kInvalidIndex);
        world.get<Loadout>(player).slots[slot] = {index, Rarity::Common};
    }
    void tick() {
        petals.run(world,catalog,now,net::kTickSeconds,commands);
        commands.flush();
        now += net::kTickSeconds * 1000;
    }
    const PlayerModifiers& buffs() { return world.get<PlayerModifiers>(player); }
};
}

TEST(grove_passes_require_active_slots_and_clear_on_swap) {
    CanopyBar bar;
    auto& slots = bar.world.get<Loadout>(bar.player).slots;
    slots[0] = {bar.catalog.petalIndex("grove_wax"), Rarity::Common};
    slots[1] = {bar.catalog.petalIndex("grove_reed"), Rarity::Common};
    slots[kLoadoutActiveSlots] = {bar.catalog.petalIndex("grove_silk"), Rarity::Common};
    bar.tick();
    CHECK_EQ(int(bar.buffs().grovePass), 3);
    // The ECS can move the loadout while spawning the first ring.
    auto& current = bar.world.get<Loadout>(bar.player).slots;
    std::swap(current[0],current[kLoadoutActiveSlots]);
    bar.tick();
    CHECK_EQ(int(bar.buffs().grovePass), 6);
}

TEST(canopy_petals_all_twenty_four_have_own_drops_and_grow) {
    const auto& catalog = testsupport::shippedContent();
    std::uint32_t seen = 0;
    for (std::uint16_t i=0; i<catalog.petalCount(); ++i) {
        const auto& petal = catalog.petal(i);
        if (!petal.canopyBit) continue;
        CHECK((seen & petal.canopyBit) == 0);
        seen |= petal.canopyBit;
        CHECK(petalHasOwnSource(petal));
        CHECK(!petal.image.empty());
        CHECK(!petal.description.empty());
        CHECK(petal.count > 0 && petal.count <= 3);
        const auto common = catalog.petalStats(i, Rarity::Common);
        const auto mythic = catalog.petalStats(i, Rarity::Mythic);
        CHECK(common.damage > 0 && common.health > 0);
        CHECK(mythic.damage > common.damage && mythic.health > common.health);
        for (int tier=0; tier<kLadderRarityCount; ++tier) {
            const auto stats = catalog.petalStats(i, static_cast<Rarity>(tier));
            CHECK(std::isfinite(stats.damage) && std::isfinite(stats.health));
            CHECK(stats.reloadMillis > 0);
        }
    }
    CHECK_EQ(seen, 0xffffffu);
}

TEST(tree_sea_boost_precedes_rarity_scaling_and_preserves_set_rules) {
    const auto& catalog = testsupport::shippedContent();
    int count = 0;
    for (std::uint16_t i = 0; i < catalog.petalCount(); ++i) {
        const auto& config = catalog.petal(i);
        if (!petalIsCanopyReward(config)) continue;
        ++count;
        const auto& common = catalog.petalStats(i, Rarity::Common);
        CHECK_NEAR(common.damage, config.damage, 1e-8);
        CHECK_NEAR(common.health, config.health, 1e-8);
        const auto& apex = catalog.petalStats(i, Rarity::Ascendant);
        const auto& unique = catalog.petalStats(i, Rarity::Zenith);
        CHECK_NEAR(unique.damage, apex.damage * kZenithCombatScale, 1e-6);
        CHECK_NEAR(unique.health, apex.health * kZenithCombatScale, 1e-6);
        CHECK_NEAR(unique.reloadMillis, apex.reloadMillis, 1e-8);
    }
    CHECK_EQ(count, 142);
    const auto& needle = catalog.petalStats(catalog.petalIndex("bud_1_1"), Rarity::Common);
    CHECK_NEAR(needle.damage, 15, 1e-8);
    CHECK_NEAR(needle.health, 9.45, 1e-8);
    CHECK_NEAR(needle.poisonPerSecond, 7.8, 1e-8);
    const auto& sun = catalog.petalStats(catalog.petalIndex("bud_6_4"), Rarity::Common);
    CHECK_NEAR(sun.heal, 10, 1e-8);
    CHECK_NEAR(sun.shield, 13.75, 1e-8);
}

TEST(canopy_petals_resonance_counts_only_distinct_active_species) {
    CanopyBar bar;
    bar.wear(0,1,1);
    bar.wear(1,1,1);
    bar.wear(kLoadoutActiveSlots,1,2);
    bar.tick();
    CHECK_NEAR(bar.buffs().maxHealthScale,1,1e-8);
    bar.wear(1,1,2);
    bar.tick();
    CHECK_NEAR(bar.buffs().maxHealthScale,1.05,1e-8);
    bar.wear(2,1,3);
    bar.wear(3,1,4);
    bar.tick();
    CHECK_NEAR(bar.buffs().maxHealthScale,1.12,1e-8);
    bar.world.get<Loadout>(bar.player).slots[3] = {};
    bar.tick();
    CHECK_NEAR(bar.buffs().maxHealthScale,1.05,1e-8);
}

TEST(canopy_petals_six_regions_reward_mixed_equipment_without_duplicates) {
    CanopyBar bar;
    for (int i=1; i<=6; ++i) {
        bar.wear(i-1,i,1);
        bar.tick();
        CHECK_NEAR(bar.buffs().petalDamageScale, i>=3 ? 1.04 : 1.0, 1e-8);
        CHECK_NEAR(bar.buffs().maxHealthScale, i==6 ? 1.08 : 1.0, 1e-8);
    }
    bar.wear(6,6,2);
    bar.tick();
    CHECK_NEAR(bar.buffs().petalDamageScale, 1.04 * 1.04, 1e-8);
    bar.wear(7,6,3);
    bar.wear(8,6,4);
    bar.tick();
    CHECK_NEAR(bar.buffs().petalDamageScale, 1.04 * 1.10, 1e-8);
}

TEST(canopy_petals_fen_ridge_reef_hollow_pair_bonuses_apply_on_ring) {
    CanopyBar bar;
    for (int i=2; i<=5; ++i) {
        bar.wear(2*(i-2),i,1);
        bar.wear(2*(i-2)+1,i,i==3 ? 3 : 2);
    }
    bar.tick();
    CHECK_NEAR(bar.buffs().speedScale,1.03,1e-8);
    CHECK_NEAR(bar.world.get<PetalRing>(bar.player).spin,1.09*kPetalSpinRate*net::kTickSeconds,1e-8);
    CHECK_NEAR(bar.buffs().magnetism,kBaseMagnetism+40,1e-8);
    CHECK_NEAR(bar.buffs().magicRegenScale,1.10,1e-8);
}

TEST(canopy_petals_sun_canopy_returns_health_and_shield_together) {
    CanopyBar bar;
    bar.wear(0,6,4);
    bar.tick();
    bar.world.get<Health>(bar.player).current = 1;
    for (int step = 0; step < 140; ++step) bar.tick();
    CHECK_NEAR(bar.world.get<ShieldState>(bar.player).amount, 0, 1e-8);
    bar.world.get<Health>(bar.player).current = 1;
    bar.world.get<PlayerInput>(bar.player).current.flags = net::InputDefend;
    for (int step = 0; step < 180; ++step) {
        bar.tick();
        const auto* shield = bar.world.tryGet<ShieldState>(bar.player);
        if (shield && shield->amount > 0) {
            const double passiveOnly = 1.0 + net::kTickSeconds * (step + 1);
            CHECK(bar.world.get<Health>(bar.player).current > passiveOnly + 2);
            return;
        }
    }
    CHECK(false);
}

TEST(canopy_currents_and_gear_cover_all_eighteen_surfaces) {
    constexpr double pi = 3.141592653589793;
    const auto& catalog = testsupport::shippedContent();
    unsigned seen = 0;
    for (int i=0; i<catalog.petalCount(); ++i) {
        const auto mask = catalog.petal(i).grovePass;
        if (!mask) continue;
        CHECK(!(seen & mask));
        seen |= mask;
        CHECK_NEAR(canopy::traversal(mask,mask,0,false),1.,1e-8);
        CHECK(canopy::traversal(mask,0,.7,false)<1.);
    }
    CHECK_EQ(seen,(1u<<18)-1);
    CHECK_NEAR(canopy::traversal(1<<4,0,0,false),1.,1e-8);
    CHECK_NEAR(canopy::traversal(1<<7,0,pi,false),1.,1e-8);
    CHECK_NEAR(canopy::traversal(1<<10,0,-pi/2,false),1.,1e-8);
    CHECK_NEAR(canopy::traversal(1<<13,0,pi/2,false),1.,1e-8);
    CHECK_NEAR(canopy::traversal(1<<17,0,0,true),.82,1e-8);
}

#include "test.h"

#include "client/interpolation.h"
#include "client/ui/draw.h"
#include "client/render/world_renderer.h"
#include "client/ui/content_i18n.h"
#include "client/ui/i18n.h"
#include "client/world_view.h"
#include "server/replication.h"
#include "server/systems/loot.h"
#include "server/systems/petals.h"
#include "shared/game/components.h"
#include "shared/game/terrain.h"

#include <cmath>
#include <string>
#include <vector>

#include "fixture_content.h"
#include "render_rig.h"
#include "test_data.h"

using namespace flix;

namespace {

/// A world with one player and a way to add mobs, so each test starts from the
/// same known shape instead of repeating twenty lines of setup.
struct Fixture {
    World world;
    NetIdAllocator ids;
    Replicator replicator;
    ClientView view;
    EventQueue events;
    Entity viewer = NULL_ENTITY;
    Entity splitOther = NULL_ENTITY;
    bool loadShedding = false;
    bool showAllVisibleLoot = false;
    std::uint8_t visibility = 0;
    bool keepTransientEffects = true;
    const Terrain* terrain = nullptr;
    net::WaveHud wave;
    /// The viewer's squadmates (Replicator::Frame::alwaysVisible), if any.
    std::vector<Entity> squad;

    Fixture() { viewer = addPlayer("bob", {1000, 1000}); }

    Entity addPlayer(const std::string& name, Vec2 at) {
        const Entity e = world.create();
        world.add<PlayerTag>(e);
        world.add<Transform>(e, Transform{at, 0.0});
        world.add<Motion>(e);
        world.add<Body>(e, Body{kPlayerBaseRadius, 1.0});
        world.add<Health>(e, Health{100, 100, 0, 0});
        world.add<PlayerInput>(e);
        world.add<PlayerProgress>(e, PlayerProgress{500, 5, 3});
        world.add<PlayerLocation>(e);
        world.add<PlayerAccount>(e, PlayerAccount{"u-" + name, name, 1, false});
        world.add<NetId>(e, NetId{ids.next()});
        Replicated rep;
        rep.kind = net::EntityKind::Player;
        world.add<Replicated>(e, rep);
        return e;
    }

    Entity addMob(Vec2 at, Rarity rarity = Rarity::Rare, double radius = 30) {
        const Entity e = world.create();
        world.add<MobTag>(e);
        world.add<Transform>(e, Transform{at, 0.5});
        world.add<Body>(e, Body{radius, radius * radius});
        world.add<Health>(e, Health{50, 100, 0, 0});
        world.add<NetId>(e, NetId{ids.next()});
        Replicated rep;
        rep.kind = net::EntityKind::Mob;
        rep.typeIndex = 7;
        rep.rarity = rarity;
        world.add<Replicated>(e, rep);
        return e;
    }

    /// Builds one snapshot and feeds it to `into`, returning the payload size.
    std::size_t tick(WorldView& into, std::uint32_t tickNumber, double nowMillis,
                     double receivedMillis = renderClockMillis()) {
        ByteWriter out;
        Replicator::Frame frame;
        frame.tick = tickNumber;
        frame.nowMillis = nowMillis;
        frame.events = &events;
        frame.terrain = terrain;
        frame.splitOther = splitOther;
        frame.loadShedding = loadShedding;
        frame.showAllVisibleLoot = showAllVisibleLoot;
        frame.visibility = visibility;
        frame.wave = wave;
        frame.alwaysVisible = squad.empty() ? nullptr : &squad;
        replicator.build(world, viewer, view, frame, out);

        ByteReader reader(out.data(), out.size());
        const std::uint8_t id = reader.u8();
        CHECK_EQ(id, static_cast<std::uint8_t>(net::ServerMessage::Snapshot));
        CHECK(into.applySnapshot(reader, receivedMillis, keepTransientEffects));
        CHECK(reader.ok());
        return out.size();
    }
};

std::uint32_t netIdOf(World& w, Entity e) { return w.get<NetId>(e).value; }

} // namespace

TEST(snapshot_ignores_invalid_pickup_cues_and_keeps_valid_stacks) {
    Fixture f;
    const auto player = netIdOf(f.world, f.viewer);
    f.events.pickedUp(100, player, {1000, 1000}, Realm::Overworld, 2, Rarity::Ultra, 4100000000u, 1);
    f.events.pickedUp(101, player, {1000, 1000}, Realm::Overworld, 3, Rarity::Ultra, 2200000000u, 1);
    f.events.pickedUp(102, player, {1000, 1000}, Realm::Overworld, 4, Rarity::Ultra, 7u, 1);

    WorldView view;
    f.tick(view, 1, 1000);
    CHECK_EQ(view.events().size(), 1u);
    if (view.events().size() != 1u) return;
    CHECK_EQ(view.events().front().pickupQuantity, 7u);
    CHECK_NEAR(view.events().front().amount, 4.0, 1e-9);
    CHECK(view.events().front().pickupByAccount);
}

TEST(invalid_ground_stack_never_reaches_pickup_accounting) {
    Fixture f;
    f.world.add<PlayerModifiers>(f.viewer);
    LootSystem loot;
    SpatialGrid grid;
    const auto drop = [&](std::uint16_t petal, std::uint32_t quantity) {
        const Vec2 at{1000, 1000};
        const auto entity = loot.spawnDrop(f.world, petal, Rarity::Ultra, at, Realm::Overworld, {f.viewer});
        f.world.add<NetId>(entity, NetId{f.ids.next()});
        f.world.get<DropItem>(entity).quantity = quantity;
        grid.insert(entity, Realm::Overworld, at, f.world.get<Body>(entity).radius);
        return entity;
    };
    const auto corrupt = drop(2, 4100000000u);
    const auto valid = drop(3, 7u);
    CommandBuffer commands{f.world};
    Rng rng{42};
    loot.run(f.world, grid, testsupport::shippedContent(), rng, 1000.0, .05, commands, f.events);
    commands.flush();

    CHECK(!f.world.isAlive(corrupt));
    CHECK(!f.world.isAlive(valid));
    CHECK_EQ(loot.pickups().size(), 1u);
    if (loot.pickups().size() == 1u) CHECK_EQ(loot.pickups().front().quantity, 7u);
    CHECK_EQ(f.events.events().size(), 1u);
    if (f.events.events().size() == 1u) CHECK_EQ(f.events.events().front().pickupQuantity, 7u);
}

TEST(remote_level_theme_unique_beats_apex_in_both_orders_and_reverts_on_removal) {
    Fixture f;
    const auto other = f.addPlayer("mixed", {1100, 1000});
    auto& slots = f.world.add<Loadout>(other).slots;
    slots[0] = {0, Rarity::Ascendant};
    slots[1] = {0, Rarity::Zenith};
    WorldView view;
    const auto id = netIdOf(f.world, other);
    const auto check = [&](int tick, Rarity expected) {
        f.tick(view, tick, 950 + tick * 50);
        const auto best = view.entities().at(id).bestRarity;
        CHECK(best == expected);
        const auto style = ui::playerLabelStyle({}, best);
        CHECK_EQ(style.fill, expected == Rarity::Zenith ? rarityColor(Rarity::Zenith) : ui::kPaper);
        CHECK_EQ(style.stroke, expected == Rarity::Zenith ? ui::kPaper : ui::kInk);
    };
    check(1, Rarity::Zenith);
    slots[1] = {};
    check(2, Rarity::Ascendant);
    slots[1] = {0, Rarity::Zenith};
    check(3, Rarity::Zenith);
    std::swap(slots[0], slots[1]);
    check(4, Rarity::Zenith);
    slots[0] = {};
    check(5, Rarity::Ascendant);
}

TEST(remote_level_theme_prefers_permanent_hyper_over_contested_at_the_same_rank) {
    Fixture f;
    const auto other = f.addPlayer("gold", {1100, 1000});
    auto& loadout = f.world.add<Loadout>(other);
    loadout.slots[0] = {0, Rarity::Apex};
    loadout.slots[1] = {0, Rarity::PermanentHyper};
    WorldView view;
    f.tick(view, 1, 1000);
    const auto id = netIdOf(f.world, other);
    CHECK(view.entities().count(id));
    if (!view.entities().count(id)) return;
    CHECK(view.entities().at(id).bestRarity == Rarity::PermanentHyper);
    CHECK(rarityColor(view.entities().at(id).bestRarity) != rarityColor(Rarity::Apex));
    loadout.slots[2] = {0, Rarity::Universal};
    f.tick(view, 2, 1050);
    CHECK(view.entities().at(id).bestRarity == Rarity::Universal);
    loadout.slots[2] = {};
    loadout.slots[1] = {};
    f.tick(view, 3, 1100);
    CHECK(view.entities().at(id).bestRarity == Rarity::Apex);
}

TEST(split_mana_updates_privately_and_clears_on_merge) {
    Fixture fixture;
    const Entity main = fixture.viewer;
    const Entity parked = fixture.addPlayer("bob", {1100, 1000});
    fixture.world.add<ManaPool>(main, ManaPool{75, 100});
    fixture.world.get<Transform>(parked).realm = Realm::Maze;
    fixture.world.get<Health>(parked).current = 23;
    fixture.splitOther = parked;
    WorldView owner;
    fixture.tick(owner, 1, 1000);
    CHECK_EQ(owner.self().splitNetId, netIdOf(fixture.world, parked));
    CHECK_NEAR(owner.self().splitHealthRatio, .23, 1e-6);
    CHECK_EQ(owner.self().splitRealm, 2);
    CHECK_NEAR(owner.self().splitMaxMana, 0, 1e-6);
    CHECK_NEAR(owner.self().mana, 75, 1e-6);

    fixture.world.add<ManaPool>(parked, ManaPool{49, 100});
    fixture.tick(owner, 2, 1050);
    CHECK_NEAR(owner.self().splitMana, 49, 1e-6);

    fixture.viewer = parked;
    fixture.splitOther = main;
    fixture.view.reset();
    owner.clear();
    fixture.tick(owner, 3, 1100);
    CHECK_EQ(owner.self().splitNetId, netIdOf(fixture.world, main));
    CHECK_NEAR(owner.self().mana, 49, 1e-6);
    CHECK_NEAR(owner.self().splitMana, 75, 1e-6);
    CHECK_NEAR(owner.self().splitHealthRatio, 1, 1e-6);
    CHECK_EQ(owner.self().splitRealm, 0);

    fixture.splitOther = NULL_ENTITY;
    fixture.tick(owner, 4, 1150);
    CHECK_EQ(owner.self().splitNetId, 0u);
    CHECK_NEAR(owner.self().splitHealthRatio, 0, 1e-6);
    CHECK_NEAR(owner.self().splitMaxMana, 0, 1e-6);

    fixture.viewer = fixture.addPlayer("carol", {1200, 1000});
    fixture.view.reset();
    WorldView other;
    fixture.tick(other, 5, 1200);
    CHECK_EQ(other.self().splitNetId, 0u);
    CHECK_NEAR(other.self().splitMaxMana, 0, 1e-6);
}

TEST(personal_combat_timers_replicate_count_down_and_clear) {
    Fixture fixture;
    const Entity player = fixture.viewer;
    fixture.world.add<SecondChance>(player, SecondChance{31000.0, 2500.0});
    fixture.world.add<Undead>(player, Undead{4500.0});
    WorldView client;
    fixture.tick(client, 1, 1000);
    CHECK_NEAR(client.self().secondChanceMillis, 1500.0, 1e-6);
    CHECK_NEAR(client.self().secondChanceCooldownMillis, 30000.0, 1e-6);
    CHECK_NEAR(client.self().bandageMillis, 3500.0, 1e-6);
    client.interpolate(1100, 0.1);
    CHECK_NEAR(client.self().bandageMillis, 3400.0, 1e-6);
    fixture.world.remove<Undead>(player);
    fixture.tick(client, 2, 2500);
    CHECK_EQ(client.self().secondChanceMillis, 0.0);
    CHECK_EQ(client.self().bandageMillis, 0.0);
    CHECK_NEAR(client.self().secondChanceCooldownMillis, 28500.0, 1e-6);
    fixture.tick(client, 3, 31000);
    CHECK_EQ(client.self().secondChanceCooldownMillis, 0.0);
}

TEST(wave_hud_replicates_lobby_theme_and_exit) {
    Fixture fixture;
    WorldView client;
    fixture.wave = {0, 28500, 30000, net::WaveTheme::Normal};
    fixture.tick(client, 1, 1000);
    CHECK_EQ(client.self().wave.round, 0u);
    CHECK_EQ(client.self().wave.durationMillis, 30000u);
    client.interpolate(1100, 0.1);
    CHECK_NEAR(client.self().waveRemainingMillis, 28400.0, 1e-6);
    fixture.wave = {167, 140000, 150000, net::WaveTheme::Bubble};
    fixture.tick(client, 2, 1150);
    CHECK_EQ(client.self().wave.round, 167u);
    CHECK_EQ(client.self().wave.durationMillis, 150000u);
    CHECK_NEAR(client.self().waveRemainingMillis, 140000.0, 1e-6);
    CHECK(client.self().wave.theme == net::WaveTheme::Bubble);
    fixture.wave = {};
    fixture.tick(client, 3, 1200);
    CHECK_EQ(client.self().wave.durationMillis, 0u);
    CHECK_EQ(client.self().waveRemainingMillis, 0.0);
}

TEST(snapshot_ghost_ring_has_the_same_visibility_as_its_owner) {
    Fixture f;
    const auto ghost = f.addMob({1100, 1000}, Rarity::Super);
    f.world.add<GhostTag>(ghost);
    f.world.add<MobType>(ghost, MobType{7, Rarity::Super, 1});
    const auto petal = f.world.create();
    f.world.add<MobRingPetal>(petal, MobRingPetal{ghost, 0, 0});
    f.world.add<Transform>(petal, Transform{{1148, 1000}, 0});
    f.world.add<NetId>(petal, NetId{f.ids.next()});
    auto& rep = f.world.add<Replicated>(petal);
    rep.kind = net::EntityKind::Petal;
    rep.rarity = Rarity::Super;
    rep.spawnFlags = net::SpawnRingPetal;
    const auto ghostId = netIdOf(f.world, ghost);
    const auto petalId = netIdOf(f.world, petal);
    WorldView client;
    f.tick(client, 1, 1000);
    CHECK(client.entities().find(ghostId) == client.entities().end());
    CHECK(client.entities().find(petalId) == client.entities().end());
    f.world.add<PlayerVisuals>(f.viewer).ghostSightTier = petalTier(Rarity::Super);
    f.tick(client, 2, 1050);
    CHECK(client.entities().find(ghostId) != client.entities().end());
    CHECK(client.entities().find(petalId) != client.entities().end());
}
TEST(compass_visual_follows_snapshot_bearing_with_stationary_orbit) {
    Fixture fixture;
    const auto& registry = testsupport::shippedContent();
    const auto compassIndex = registry.petalIndex("compass");
    const Vec2 position{1080, 1000};
    const Entity compass = fixture.world.create();
    fixture.world.add<Transform>(compass, Transform{position, 0});
    fixture.world.add<NetId>(compass, NetId{fixture.ids.next()});
    auto& rep = fixture.world.add<Replicated>(compass);
    rep.kind = net::EntityKind::Petal;
    rep.typeIndex = compassIndex;
    auto& instance = fixture.world.add<PetalInstance>(compass);
    instance.configIndex = compassIndex;
    instance.owner = fixture.viewer;

    SpriteCache sprites;
    CHECK(sprites.build(registry));
    WorldRenderer renderer;
    renderer.setContent(&registry);
    renderer.setSprites(&sprites);
    auto camera = testsupport::frameCamera(160, position);
    camera.userZoom = 3;
    WorldView client;
    const auto redNeedle = [&](unsigned tick, double bearing) {
        instance.facingAngle = bearing;
        fixture.tick(client, tick, 1000.0 + tick * 50.0);
        client.snapAll();
        client.interpolate(1000.0 + tick * 50.0, 0.05);
        Canvas canvas = Canvas::createVirtual(160, 160);
        renderer.draw(canvas, client, camera, {1000, 1000}, 1.0);
        const auto pixels = canvas.getImageData(55, 55, 50, 50);
        Vec2 sum{};
        int count = 0;
        for (int y = 0; y < 50; ++y) {
            for (int x = 0; x < 50; ++x) {
                const auto* rgba = &pixels[4 * (50 * y + x)];
                if (rgba[0] > 185 && rgba[1] < 120 && rgba[2] < 120 && rgba[3] > 200) {
                    sum += Vec2{x - 24.5, y - 24.5};
                    ++count;
                }
            }
        }
        CHECK(count > 10);
        return count ? sum * (1.0 / count) : Vec2{};
    };
    // The wire carries only the new bearing when the quarry changes.
    const Vec2 east = redNeedle(1, 0);
    CHECK(east.x > 4 && std::abs(east.y) < 2);
    const Vec2 north = redNeedle(2, -kPi / 2);
    CHECK(north.y < -4 && std::abs(north.x) < 2);
}

TEST(attached_mark_snapshot_anchors_to_target_and_leaves_orbit) {
    Fixture f;
    const Entity petal = f.world.create();
    f.world.add<Transform>(petal, Transform{{1020, 1000}, 0});
    f.world.add<NetId>(petal, NetId{f.ids.next()});
    auto& rep = f.world.add<Replicated>(petal);
    rep.kind = net::EntityKind::Petal;
    rep.spawnFlags = net::SpawnRingPetal;
    auto& mark = f.world.add<PetalInstance>(petal);
    mark.owner = f.viewer;
    const auto id = netIdOf(f.world, petal);
    WorldView client;
    f.tick(client, 1, 1000);
    CHECK(client.entities().at(id).isRingPetal());
    mark.markTarget = f.viewer;
    f.tick(client, 2, 1050);
    CHECK(!client.entities().at(id).isRingPetal());
    CHECK_EQ(client.entities().at(id).ownerNetId, netIdOf(f.world, f.viewer));
    CHECK_EQ(client.entities().at(id).petalVariant, net::kAttachedMarkVariant);
}

TEST(equipped_dice_replicates_a_new_face_without_respawning) {
    Fixture fixture;
    const Entity petal = fixture.world.create();
    fixture.world.add<Transform>(petal, Transform{{1020, 1000}, 0.0});
    fixture.world.add<NetId>(petal, NetId{fixture.ids.next()});
    auto& rep = fixture.world.add<Replicated>(petal);
    rep.kind = net::EntityKind::Petal;
    auto& die = fixture.world.add<PetalInstance>(petal);
    die.owner = fixture.viewer;
    die.diceFace = 2;
    const auto id = netIdOf(fixture.world, petal);
    WorldView client;
    fixture.tick(client, 1, 1000);
    CHECK_EQ(client.entities().at(id).petalVariant, 2);
    client.interpolate(1100, 0.1);
    CHECK(client.entities().at(id).petalAgeSeconds > 0.0);
    die.diceFace = 6;
    fixture.tick(client, 2, 1150);
    CHECK_EQ(client.entities().at(id).petalVariant, 6);
    CHECK_EQ(client.entities().at(id).petalAgeSeconds, 0.0);
}

// ---------------------------------------------------------------------------

TEST(removed_petal_and_projectile_cloud_leaves_no_live_client_sprites) {
    Fixture f;
    WorldView client;
    std::vector<Entity> cloud;
    std::vector<std::uint32_t> ids;
    for(int i=0;i<200;++i) {
        const auto e=f.addMob({1000.0+i%20,1000.0+i/20},Rarity::Rare,5);
        f.world.remove<MobTag>(e);
        f.world.get<Replicated>(e).kind=i%2?net::EntityKind::Petal:net::EntityKind::Projectile;
        cloud.push_back(e);ids.push_back(netIdOf(f.world,e));
    }
    f.tick(client,1,1000);
    for(auto id:ids)CHECK(client.entities().count(id)==1);
    for(auto e:cloud)f.world.destroy(e);
    f.tick(client,2,1050);
    for(auto id:ids)CHECK(client.entities().count(id)==0);
    f.tick(client,3,1100);
    CHECK_EQ(client.entities().size(),std::size_t(1));
}

TEST(snapshot_round_trips_a_spawn) {
    Fixture f;
    const Entity mob = f.addMob({1100, 1000});
    WorldView client;
    f.tick(client, 1, 1000);

    // The viewer and the mob both arrive.
    CHECK_EQ(client.entities().size(), std::size_t(2));
    const auto& e = client.entities().at(netIdOf(f.world, mob));
    CHECK_EQ(static_cast<int>(e.kind), static_cast<int>(net::EntityKind::Mob));
    CHECK_EQ(static_cast<int>(e.rarity), static_cast<int>(Rarity::Rare));
    CHECK_EQ(e.typeIndex, std::uint16_t(7));
    CHECK_NEAR(e.targetPosition.x, 1100, 0.05);
    CHECK_NEAR(e.radius, 30.0, 0.05);

    // The viewer's own record is flagged, named, and drives SelfState.
    const auto& me = client.entities().at(netIdOf(f.world, f.viewer));
    CHECK(me.isSelf());
    CHECK_EQ(me.name, std::string("bob"));
    CHECK_EQ(client.self().netId, netIdOf(f.world, f.viewer));
    CHECK_NEAR(client.self().health, 100.0, 1e-3);
    CHECK_EQ(client.self().level, 5);
    CHECK_EQ(client.self().stars, 3);
}

TEST(spawn_is_sent_once_and_not_repeated) {
    Fixture f;
    f.addMob({1100, 1000});
    WorldView client;
    const std::size_t first = f.tick(client, 1, 1000);
    const std::size_t second = f.tick(client, 2, 1040);
    // Nothing moved, so the second snapshot carries no spawns and no updates
    // -- only the fixed header. It must be markedly smaller.
    CHECK(second < first);
    CHECK_EQ(client.entities().size(), std::size_t(2));
}

TEST(only_changed_fields_are_sent) {
    Fixture f;
    const Entity mob = f.addMob({1100, 1000});
    WorldView client;
    f.tick(client, 1, 1000);
    const std::size_t idle = f.tick(client, 2, 1040);

    f.world.get<Transform>(mob).position.x += 25;
    const std::size_t moved = f.tick(client, 3, 1080);
    CHECK(moved > idle);
    CHECK_NEAR(client.entities().at(netIdOf(f.world, mob)).targetPosition.x, 1125, 0.05);

    // A sub-tolerance nudge is not worth bytes and must be suppressed.
    f.world.get<Transform>(mob).position.x += 0.001;
    const std::size_t nudged = f.tick(client, 4, 1120);
    CHECK_EQ(nudged, idle);
}

TEST(health_and_state_changes_replicate) {
    Fixture f;
    const Entity mob = f.addMob({1100, 1000});
    WorldView client;
    f.tick(client, 1, 1000);
    CHECK_NEAR(client.entities().at(netIdOf(f.world, mob)).healthFraction, 0.5, 0.01);

    Health& health = f.world.get<Health>(mob);
    health.current = 25;
    health.flashUntilMillis = 1200;
    health.invulnerableUntilMillis = 1200;
    f.tick(client, 2, 1040);

    const auto& e = client.entities().at(netIdOf(f.world, mob));
    CHECK_NEAR(e.healthFraction, 0.25, 0.01);
    CHECK((e.state & net::StateInvulnerable) != 0);
    // The hurt flash is the server's own business: no client draws from it,
    // so it is computed and kept off the wire.
    CHECK((computeEntityState(f.world, mob, 1040) & net::StateHurt) != 0);
    CHECK((e.state & net::StateHurt) == 0);

    // The window expires on its own once the deadline passes.
    f.tick(client, 3, 1300);
    CHECK((client.entities().at(netIdOf(f.world, mob)).state & net::StateInvulnerable) == 0);
}

TEST(a_small_bite_out_of_a_huge_pool_still_reaches_the_client) {
    // The tier ladder multiplies mob health by 2e8 between common and apex, so
    // a single petal takes a millionth of a top-tier mob's pool. Judged against
    // any fixed fraction that reads as "unchanged", and the bar sits still
    // while the damage numbers pile up. Every step the wire can represent has
    // to be sent.
    Fixture f;
    const Entity mob = f.addMob({1100, 1000});
    Health& health = f.world.get<Health>(mob);
    health.max = 4'000'000.0;
    health.current = health.max;

    WorldView client;
    f.tick(client, 1, 1000);
    const std::uint32_t id = netIdOf(f.world, mob);
    CHECK_NEAR(client.entities().at(id).healthFraction, 1.0, 1e-4);

    // 200 damage: a thousandth of a percent short of what a 1/255 tolerance
    // demanded before it would spend three bytes.
    health.current -= 200.0;
    f.tick(client, 2, 1040);
    CHECK_NEAR(client.entities().at(id).healthFraction, 0.99995, 2e-5);

    // And it keeps arriving hit after hit rather than accumulating server-side
    // until some threshold trips.
    for (int i = 0; i < 5; ++i) {
        health.current -= 200.0;
        f.tick(client, static_cast<std::uint32_t>(3 + i), 1080.0 + 40.0 * i);
    }
    CHECK_NEAR(client.entities().at(id).healthFraction, health.current / health.max, 2e-5);

    // The far end of the scale: the target dummy's pool is a billion and one
    // basic petal takes TEN of it -- a hundred-millionth of the bar. Read back
    // as health rather than as a ratio, because health is what the boss bar
    // prints and a ratio that small is all mantissa.
    health.max = 1'000'000'000.0;
    health.current = health.max;
    f.tick(client, 20, 2000);
    CHECK_EQ(client.entities().at(id).healthFraction, 1.0);

    health.current -= 10.0;
    f.tick(client, 21, 2040);
    // Within a thousandth of a point, on a pool of a billion. Through a
    // quantised fraction -- a byte's 1/255, a short's 1/65535, or an f32 of
    // the fraction itself -- this hit is not a small change, it is no change
    // at all, and the bar never moves however long you stand there hitting it.
    CHECK_NEAR(client.entities().at(id).healthFraction * health.max, health.current, 1e-3);
}

TEST(the_health_field_widens_with_the_pool_and_not_before) {
    // A pool of 65535 or fewer points is exact to the POINT through a u16, so
    // the overwhelming majority of what is on screen -- every flower, every
    // petal, every mob up to legendary -- pays two bytes and loses nothing.
    // The f32 is reserved for the pools a u16 would start swallowing whole
    // hits from, and its precision sits where a huge pool needs it: at the top
    // of the bar, where the first hits land.
    struct Case {
        double pool;
        double damage;
        bool wide;
    };
    // A bee at common, at legendary (324x), and at mythic (3159x) and apex
    // (2e8), against a matched petal hit at each.
    const Case cases[] = {
        {35.0, 1.0, false},
        {11'340.0, 30.0, false},
        {110'565.0, 2'430.0, true},
        {7'000'000'000.0, 196'830.0, true},
        {1'000'000'000.0, 10.0, true},   // the target dummy, hit by a basic
    };

    for (const Case& c : cases) {
        CHECK_EQ(net::healthFieldIsWide(c.pool), c.wide);

        Fixture f;
        const Entity mob = f.addMob({1100, 1000});
        Health& health = f.world.get<Health>(mob);
        health.max = c.pool;
        health.current = c.pool;

        WorldView client;
        f.tick(client, 1, 1000);
        const std::uint32_t id = netIdOf(f.world, mob);

        // One hit has to move the bar, and to move it by what it took.
        health.current -= c.damage;
        const std::size_t bytes = f.tick(client, 2, 1040);
        const double shown = client.entities().at(id).healthFraction * health.max;
        CHECK_NEAR(shown, health.current, std::max(1e-3, c.damage * 0.01));

        // ...and a snapshot in which nothing was hurt says nothing about it.
        CHECK(f.tick(client, 3, 1080) < bytes);
    }
}

TEST(unchanged_health_is_not_resent) {
    // The flip side: precision at the wire's own step, not below it. A pool
    // nothing has touched must not put a health field in every snapshot.
    Fixture f;
    f.addMob({1100, 1000});
    WorldView client;
    f.tick(client, 1, 1000);
    const std::size_t idle = f.tick(client, 2, 1040);
    CHECK_EQ(f.tick(client, 3, 1080), idle);
}

TEST(attack_and_defend_reach_the_client) {
    Fixture f;
    WorldView client;
    f.tick(client, 1, 1000);

    f.world.get<PlayerInput>(f.viewer).current.flags = net::InputAttack;
    f.tick(client, 2, 1040);
    CHECK((client.entities().at(client.self().netId).state & net::StateAttacking) != 0);

    f.world.get<PlayerInput>(f.viewer).current.flags = net::InputDefend;
    f.tick(client, 3, 1080);
    const std::uint8_t state = client.entities().at(client.self().netId).state;
    CHECK((state & net::StateDefending) != 0);
    CHECK((state & net::StateAttacking) == 0);
}

TEST(player_visual_flags_round_trip_and_update_independently) {
    Fixture f;
    f.world.add<PlayerVisuals>(f.viewer, PlayerVisuals{
        static_cast<std::uint8_t>(FaceDandelioned | FaceSquareEyes | FaceHasCorruption),
        static_cast<std::uint16_t>(EquipCutter | EquipThirdEye | EquipObserver |
                                  EquipAntennae | EquipTest1),
        static_cast<std::uint32_t>(PlayerRenderPumpkin | PlayerRenderRobot),
        "",     // no custom skin: this case is about the built-in flag bits
        true,   // glitched
    });
    Afflictions poisoned;
    poisoned.poisonPerSecond = 1;
    poisoned.poisonUntilMillis = 2000;
    f.world.add<Afflictions>(f.viewer, poisoned);
    f.world.add<Dead>(f.viewer);
    f.world.get<PlayerInput>(f.viewer).current.flags = net::InputDefend;

    WorldView client;
    f.tick(client, 1, 1000);
    const RemoteEntity& first = client.entities().at(client.self().netId);
    // Face flags combine stored effects with live poison, death and action.
    CHECK((first.faceFlags & FacePoisoned) != 0);
    CHECK((first.faceFlags & FaceDandelioned) != 0);
    CHECK((first.faceFlags & FaceDeadEyes) != 0);
    CHECK((first.faceFlags & FaceSquareEyes) != 0);
    CHECK((first.faceFlags & FaceDefending) != 0);
    CHECK((first.faceFlags & FaceHasCorruption) != 0);
    CHECK_EQ(first.equipFlags, static_cast<std::uint16_t>(EquipCutter | EquipThirdEye |
                                                          EquipObserver | EquipAntennae |
                                                          EquipTest1));
    CHECK_EQ(first.renderFlags, static_cast<std::uint32_t>(PlayerRenderPumpkin |
                                                            PlayerRenderRobot |
                                                            PlayerRenderGlitch));

    // Visual updates use their own snapshot field: movement and health can
    // remain unchanged while the renderer receives a new face/skin state.
    PlayerVisuals& visuals = f.world.get<PlayerVisuals>(f.viewer);
    visuals.faceFlags = FaceNone;
    visuals.equipFlags = EquipNone;
    visuals.renderFlags = PlayerRenderRobot;
    visuals.glitched = false;
    f.world.get<Afflictions>(f.viewer).poisonUntilMillis = 0;
    f.world.get<PlayerInput>(f.viewer).current.flags = net::InputAttack;
    f.world.remove<Dead>(f.viewer);
    f.tick(client, 2, 1040);
    const RemoteEntity& second = client.entities().at(client.self().netId);
    CHECK((second.faceFlags & FaceAttacking) != 0);
    CHECK((second.faceFlags & FaceDefending) == 0);
    CHECK((second.faceFlags & (FacePoisoned | FaceDeadEyes | FaceDandelioned |
                               FaceSquareEyes | FaceHasCorruption)) == 0);
    CHECK_EQ(second.equipFlags, std::uint16_t(EquipNone));
    CHECK_EQ(second.renderFlags, std::uint32_t(PlayerRenderRobot));
}

TEST(equipped_custom_skin_id_reaches_the_client) {
    Fixture f;
    f.world.add<PlayerVisuals>(f.viewer, PlayerVisuals{});
    f.world.get<PlayerVisuals>(f.viewer).equippedSkinId = "sk_abc_123";

    // On the SPAWN record: a flower that walks into view already wearing a
    // skin has to arrive wearing it, or it draws plain until it next changes.
    WorldView client;
    f.tick(client, 1, 1000);
    CHECK_EQ(client.entities().at(client.self().netId).equippedSkinId, std::string("sk_abc_123"));

    // And as a delta, with nothing else about the body moving.
    f.world.get<PlayerVisuals>(f.viewer).equippedSkinId = "sk_def_456";
    f.tick(client, 2, 1040);
    CHECK_EQ(client.entities().at(client.self().netId).equippedSkinId, std::string("sk_def_456"));

    // Taking it off is a change like any other; the empty string must not be
    // read as "unchanged".
    f.world.get<PlayerVisuals>(f.viewer).equippedSkinId.clear();
    f.tick(client, 3, 1080);
    CHECK(client.entities().at(client.self().netId).equippedSkinId.empty());
}

TEST(display_lists_follow_spawns_updates_removals_and_copies) {
    Fixture f;
    WorldView view;
    CHECK(view.displayLists().players.empty());
    const Entity boss = f.addMob({1050, 1000}, Rarity::Apex);
    const auto id = netIdOf(f.world, boss);
    f.tick(view, 1, 1000);
    CHECK_EQ(view.displayLists().mobCount, std::size_t(1));
    CHECK_EQ(view.displayLists().players.size(), std::size_t(1));
    CHECK_EQ(view.displayLists().bosses.size(), std::size_t(1));
    f.world.get<Transform>(boss).position.x += 50;
    f.tick(view, 2, 1050);
    CHECK_EQ(view.displayLists().bosses.at(0)->targetPosition.x, 1100.0);

    WorldView copy = view;
    CHECK(copy.displayLists().bosses.at(0) == &copy.entities().at(id));
    f.world.destroy(boss);
    f.tick(view, 3, 1100);
    CHECK(view.displayLists().bosses.empty());
    CHECK_EQ(view.displayLists().mobCount, std::size_t(0));

    RemoteEntity replacement;
    replacement.netId = id;
    replacement.kind = net::EntityKind::Npc;
    copy.seedForTest(replacement);
    CHECK(copy.displayLists().bosses.empty());
    CHECK_EQ(copy.displayLists().npcs.size(), std::size_t(1));
    view = copy;
    copy.clear();
    CHECK(copy.displayLists().npcs.empty());
    CHECK(view.displayLists().npcs.at(0) == &view.entities().at(id));
}

TEST(display_lists_preserve_particle_order_and_exclude_low_rarities) {
    WorldView view;
    for (unsigned i = 1; i <= 96; ++i) {
        RemoteEntity entity;
        entity.netId = i;
        entity.kind = i % 2 ? net::EntityKind::Petal : net::EntityKind::Drop;
        entity.rarity = i % 3 ? Rarity::Ultra : Rarity::Common;
        view.seedForTest(entity);
    }
    const auto& lists = view.displayLists();
    std::size_t drops = 0, shimmering = 0;
    for (const auto& entry : view.entities()) {
        if (entry.first % 2 == 0) CHECK(lists.drops.at(drops++) == &entry.second);
        if (entry.first % 3 != 0) CHECK(lists.shimmering.at(shimmering++) == &entry.second);
    }
    CHECK_EQ(drops, lists.drops.size());
    CHECK_EQ(shimmering, lists.shimmering.size());
}

TEST(entities_leaving_view_are_removed) {
    Fixture f;
    const Entity mob = f.addMob({1100, 1000});
    WorldView client;
    f.tick(client, 1, 1000);
    CHECK_EQ(client.entities().size(), std::size_t(2));

    // Well beyond the viewport plus margin.
    f.world.get<Transform>(mob).position = {40000, 40000};
    f.tick(client, 2, 1040);
    CHECK_EQ(client.entities().size(), std::size_t(1));
    CHECK(client.entities().count(netIdOf(f.world, mob)) == 0);

    // Coming back re-spawns it, with its immutable data intact.
    f.world.get<Transform>(mob).position = {1100, 1000};
    f.tick(client, 3, 1080);
    CHECK_EQ(client.entities().size(), std::size_t(2));
    CHECK_EQ(client.entities().at(netIdOf(f.world, mob)).typeIndex, std::uint16_t(7));
}

TEST(a_camera_petals_view_is_streamed_edge_to_edge_and_only_a_screen_past_it) {
    // Hyper antennae draws eleven default screens of world. Everything on that
    // screen has to be streamed, and current every snapshot, or mobs vanish
    // and stutter in plain view. The margin PAST it stays the default
    // screen's: things move at the same speed however far out the camera is,
    // and a margin ten screens wide would be the whole map.
    Fixture f;
    const Vec2 drawn{kViewportWidth * 11.0, kViewportHeight * 11.0};
    f.world.get<PlayerLocation>(f.viewer).viewport = drawn;
    const Vec2 centre = f.world.get<Transform>(f.viewer).position;
    const Entity corner = f.addMob(centre + drawn * 0.5 - Vec2{50.0, 50.0});
    const Entity approaching = f.addMob(centre + Vec2{drawn.x * 0.5 + kViewportWidth * 0.6, 0.0});
    const Entity beyond = f.addMob(centre + Vec2{drawn.x * 0.5 + kViewportWidth * 0.7 + 100.0, 0.0});
    WorldView client;
    f.tick(client, 1, 1000);
    CHECK(client.entities().count(netIdOf(f.world, corner)) == 1);
    CHECK(client.entities().count(netIdOf(f.world, approaching)) == 1);
    CHECK(client.entities().count(netIdOf(f.world, beyond)) == 0);

    // Current every snapshot, not one in farSnapshotStride: it is on screen.
    // (The fixture's snapshot index never moves, so a far-band entity whose
    // id is not a multiple of the stride would never be described again.)
    CHECK(netIdOf(f.world, corner) % static_cast<std::uint32_t>(f.replicator.farSnapshotStride) != 0);
    for (int i = 0; i < 4; ++i) {
        const Vec2 moved = centre + drawn * 0.5 - Vec2{60.0 + 10.0 * i, 50.0};
        f.world.get<Transform>(corner).position = moved;
        f.tick(client, static_cast<std::uint32_t>(2 + i), 1040.0 + 40.0 * i);
        CHECK_NEAR(client.entities().at(netIdOf(f.world, corner)).targetPosition.x, moved.x, 0.05);
    }
}

TEST(map_edge_camera_streams_the_map_side_of_a_wide_view_under_load) {
    Fixture f;
    Terrain terrain;
    const int cols = 40, rows = 30;
    CHECK(terrain.setTiles(std::vector<std::uint8_t>(cols * rows, static_cast<std::uint8_t>(Tile::Open)),
                           cols, rows));
    f.loadShedding = true;
    f.world.get<Transform>(f.viewer).position = {25, 500};
    f.world.get<PlayerLocation>(f.viewer).viewport = {4000, 900};
    const Entity mob = f.addMob({3900, 500});
    const auto id = netIdOf(f.world, mob);
    WorldView unbounded;
    f.tick(unbounded, 1, 1000);
    CHECK_EQ(unbounded.entities().count(id), 0u);

    f.terrain = &terrain;
    WorldView bounded;
    f.tick(bounded, 2, 1050);
    CHECK_EQ(bounded.entities().count(id), 1u);
    if (bounded.entities().count(id) == 0) return;
    f.world.get<Transform>(mob).position.x -= 25;
    f.tick(bounded, 3, 1100);
    CHECK_NEAR(bounded.entities().at(id).targetPosition.x, 3875.0, 0.05);
}

TEST(todo1107_manual_wide_view_keeps_distant_mobs_visible_under_load) {
    Fixture f;
    f.loadShedding = true;
    const Vec2 drawn = Vec2{kViewportWidth, kViewportHeight} / kMinimumUserCameraZoom;
    f.world.get<PlayerLocation>(f.viewer).viewport = drawn;
    const Vec2 centre = f.world.get<Transform>(f.viewer).position;
    const auto mob = f.addMob(centre + drawn * 0.5 - Vec2{50, 50});
    const auto id = netIdOf(f.world, mob);
    CHECK(id % 6 != 0);
    WorldView client;
    f.tick(client, 1, 1000);
    CHECK(client.entities().count(id));
    if (!client.entities().count(id)) return;
    f.world.get<Transform>(mob).position.x -= 25;
    f.tick(client, 2, 1050);
    CHECK_NEAR(client.entities().at(id).targetPosition.x,
               f.world.get<Transform>(mob).position.x, 0.05);
}

TEST(a_large_mob_is_preloaded_by_its_body_edge_under_load) {
    Fixture f;
    f.loadShedding = true;
    const Vec2 centre = f.world.get<Transform>(f.viewer).position;
    const Entity mob = f.addMob(centre + Vec2{0, kViewportHeight * 1.2 + 120},
                                Rarity::Super, 320.0);
    const Entity outside = f.addMob(centre + Vec2{0, kViewportHeight * 1.2 + 120},
                                    Rarity::Common, 30.0);
    WorldView client;
    f.tick(client, 1, 1000);
    CHECK(client.entities().count(netIdOf(f.world, mob)) == 1);
    CHECK(client.entities().count(netIdOf(f.world, outside)) == 0);
}

TEST(a_big_mob_half_on_screen_is_current_every_snapshot) {
    // The near box is a quarter screen past the drawn edge, 270 units top and
    // bottom -- less than an ultra's radius. Tested on the centre, an ultra
    // standing half on screen was in the far band and stepped at a quarter
    // rate right at the edge of the view. A small mob at the same distance
    // is wholly off screen and stays in the far band.
    Fixture f;
    const Vec2 centre = f.world.get<Transform>(f.viewer).position;
    const double dy = kViewportHeight * 0.5 + 360.0;   // centre past the near box
    const Entity big = f.addMob(centre + Vec2{0.0, dy}, Rarity::Ultra, 320.0);
    const Entity small = f.addMob(centre + Vec2{100.0, dy}, Rarity::Common, 30.0);
    WorldView client;
    f.tick(client, 1, 1000);

    // The fixture's snapshot index never moves, so a far-band entity whose id
    // is not a multiple of the stride is never described again.
    const auto stride = static_cast<std::uint32_t>(f.replicator.farSnapshotStride);
    CHECK(netIdOf(f.world, big) % stride != 0);
    CHECK(netIdOf(f.world, small) % stride != 0);
    for (int i = 1; i <= 3; ++i) {
        f.world.get<Transform>(big).position.x = centre.x + 10.0 * i;
        f.world.get<Transform>(small).position.x = centre.x + 100.0 + 10.0 * i;
        f.tick(client, static_cast<std::uint32_t>(1 + i), 1000.0 + 50.0 * i);
        CHECK_NEAR(client.entities().at(netIdOf(f.world, big)).targetPosition.x,
                   centre.x + 10.0 * i, 0.05);
        CHECK_NEAR(client.entities().at(netIdOf(f.world, small)).targetPosition.x,
                   centre.x + 100.0, 0.05);
    }
}

TEST(destroyed_entities_are_removed) {
    Fixture f;
    const Entity mob = f.addMob({1100, 1000});
    const std::uint32_t id = netIdOf(f.world, mob);
    WorldView client;
    f.tick(client, 1, 1000);

    f.world.destroy(mob);
    f.tick(client, 2, 1040);
    CHECK(client.entities().count(id) == 0);
}

/// A petal the server destroys is set aside as it was last drawn, beside the
/// Killed cue that names it, so the renderer can play its death from it. A
/// mob is not: its death replays the renderer's own shadow of it.
TEST(a_destroyed_petal_is_set_aside_beside_its_death_cue) {
    Fixture f;
    const Entity petal = f.world.create();
    f.world.add<Transform>(petal, Transform{{1050, 1000}, 0.0});
    f.world.add<Body>(petal, Body{10, 1});
    f.world.add<NetId>(petal, NetId{f.ids.next()});
    Replicated rep;
    rep.kind = net::EntityKind::Petal;
    f.world.add<Replicated>(petal, rep);
    const std::uint32_t petalId = netIdOf(f.world, petal);
    const Entity mob = f.addMob({1100, 1000});
    WorldView client;
    f.tick(client, 1, 1000);
    CHECK(client.removedPetals().empty());

    f.events.killed(petalId, {1050, 1000}, Realm::Overworld);
    f.world.destroy(petal);
    f.world.destroy(mob);
    f.tick(client, 2, 1040);
    CHECK(client.entities().count(petalId) == 0);
    CHECK_EQ(client.removedPetals().size(), std::size_t(1));
    if (!client.removedPetals().empty()) {
        CHECK_EQ(client.removedPetals().front().netId, petalId);
        CHECK_EQ(client.removedPetals().front().kind, net::EntityKind::Petal);
    }
    bool cued = false;
    for (const ViewEvent& e : client.events()) {
        cued = cued || (e.kind == net::EventKind::Killed && e.netId == petalId);
    }
    CHECK(cued);
}

TEST(net_ids_are_never_reused) {
    Fixture f;
    const Entity first = f.addMob({1100, 1000});
    const std::uint32_t firstId = netIdOf(f.world, first);
    f.world.destroy(first);
    const Entity second = f.addMob({1100, 1000});
    // The ECS slot is recycled, but the wire id must not be, or a client that
    // has not yet processed the removal would update the wrong entity.
    CHECK(netIdOf(f.world, second) != firstId);
}

TEST(chained_position_deltas_land_where_the_server_thinks_they_did) {
    Fixture f;
    const Entity mob = f.addMob({1100.3, 1000.7});
    WorldView client;
    f.tick(client, 1, 1000);
    const std::uint32_t id = netIdOf(f.world, mob);

    // Hundreds of awkward little moves, every one rounded to the delta step.
    // The client adds each to what it holds and the server advances its
    // belief by the same rounded step, so the two never part -- exactly, not
    // to a tolerance -- and neither strays from the truth by more than half
    // of the coarser step, the short move's.
    Transform& transform = f.world.get<Transform>(mob);
    for (std::uint32_t t = 2; t < 400; ++t) {
        transform.position.x = 1100.3 + 300.0 * std::sin(0.1 * t) + 0.0137 * t;
        transform.position.y = 1000.7 + 200.0 * std::cos(0.07 * t) - t / 3.0;
        f.tick(client, t, 1000 + 40.0 * t);
        const Vec2 held = client.entities().at(id).targetPosition;
        const auto* tracked = f.view.trackedEntity(id);
        CHECK(tracked != nullptr);
        if (tracked) {
            CHECK(held.x == tracked->position.x);
            CHECK(held.y == tracked->position.y);
        }
        CHECK_NEAR(held.x, transform.position.x, 0.5 / net::kPositionShortDeltaScale + 1e-9);
        CHECK_NEAR(held.y, transform.position.y, 0.5 / net::kPositionShortDeltaScale + 1e-9);
    }
}

TEST(a_move_too_long_for_a_delta_goes_out_absolute) {
    Fixture f;
    const Entity mob = f.addMob({300, 1000});
    WorldView client;
    f.tick(client, 1, 1000);

    // Past the 1024 units an i16 of 1/32 steps reaches, from one side of the
    // viewer to the other -- inside the near box both times, so it is
    // described on every snapshot rather than on the far band's stride.
    f.world.get<Transform>(mob).position = {1700.25, 999.5};
    f.tick(client, 2, 1040);
    const Vec2 held = client.entities().at(netIdOf(f.world, mob)).targetPosition;
    CHECK_NEAR(held.x, 1700.25, 1e-3);
    CHECK_NEAR(held.y, 999.5, 1e-3);

    // And the next small move chains off the absolute one.
    f.world.get<Transform>(mob).position.x += 2;
    f.tick(client, 3, 1080);
    CHECK_NEAR(client.entities().at(netIdOf(f.world, mob)).targetPosition.x, 1702.25, 1e-3);
}

TEST(net_ids_in_the_millions_cost_a_gap_not_four_bytes) {
    Fixture f;
    // A server up for days: ids far apart and nowhere near zero, created out
    // of order so the snapshot has to sort them to gap-code them.
    const std::uint32_t ids[] = {9000003, 4000000, 9000001, 4000002};
    std::vector<Entity> mobs;
    for (const std::uint32_t id : ids) {
        const Entity e = f.addMob({1100, 1000});
        f.world.get<NetId>(e).value = id;
        mobs.push_back(e);
    }
    WorldView client;
    f.tick(client, 1, 1000);
    for (const std::uint32_t id : ids) CHECK(client.entities().count(id) == 1);

    for (std::size_t i = 0; i < mobs.size(); ++i) {
        f.world.get<Transform>(mobs[i]).position.x += 10.0 * static_cast<double>(i + 1);
    }
    f.tick(client, 2, 1040);
    CHECK_NEAR(client.entities().at(9000003).targetPosition.x, 1110, 0.05);
    CHECK_NEAR(client.entities().at(4000000).targetPosition.x, 1120, 0.05);
    CHECK_NEAR(client.entities().at(9000001).targetPosition.x, 1130, 0.05);
    CHECK_NEAR(client.entities().at(4000002).targetPosition.x, 1140, 0.05);

    f.world.destroy(mobs[0]);
    f.world.destroy(mobs[3]);
    f.tick(client, 3, 1080);
    CHECK(client.entities().count(9000003) == 0);
    CHECK(client.entities().count(4000002) == 0);
    CHECK(client.entities().count(4000000) == 1);
    CHECK(client.entities().count(9000001) == 1);
}

TEST(the_viewers_own_figures_ride_only_when_they_change) {
    Fixture f;
    WorldView client;
    f.tick(client, 1, 1000);
    const std::size_t idle = f.tick(client, 2, 1040);
    CHECK_NEAR(client.self().health, 100.0, 1e-3);
    CHECK_EQ(client.self().level, 5);
    CHECK_EQ(client.self().stars, 3);

    // A hit: the health pair rides, and the rest is held from before. The
    // other four bytes are the flower's own entity record carrying its bar
    // (a one-byte id gap, the mask, the u16 fraction).
    f.world.get<Health>(f.viewer).current = 60;
    const std::size_t hurt = f.tick(client, 3, 1080);
    CHECK_EQ(hurt, idle + 8 + 4);
    CHECK_NEAR(client.self().health, 60.0, 1e-3);
    CHECK_NEAR(client.self().maxHealth, 100.0, 1e-3);
    CHECK_EQ(client.self().level, 5);
    CHECK_EQ(client.self().stars, 3);
    CHECK_EQ(f.tick(client, 4, 1120), idle);

    f.world.get<PlayerProgress>(f.viewer).stars = 9;
    f.tick(client, 5, 1160);
    CHECK_EQ(client.self().stars, 9);
    CHECK_NEAR(client.self().health, 60.0, 1e-3);

    // A view reset -- a re-join, a realm change -- restates every figure,
    // which is what a client that has just cleared its own needs.
    f.view.reset();
    WorldView fresh;
    f.tick(fresh, 6, 1200);
    CHECK_NEAR(fresh.self().health, 60.0, 1e-3);
    CHECK_NEAR(fresh.self().maxHealth, 100.0, 1e-3);
    CHECK_EQ(fresh.self().level, 5);
    CHECK_EQ(fresh.self().stars, 9);
}

TEST(snapshot_is_capped_and_keeps_the_nearest) {
    Fixture f;
    f.replicator.maxEntities = 10;
    for (int i = 0; i < 60; ++i) {
        f.addMob({1000 + static_cast<double>(i) * 5.0, 1000});
    }
    WorldView client;
    f.tick(client, 1, 1000);
    CHECK(client.entities().size() <= std::size_t(10));

    // The nearest mob must have survived the cull; the furthest must not.
    bool sawNear = false;
    for (const auto& entry : client.entities()) {
        if (entry.second.kind != net::EntityKind::Mob) continue;
        CHECK(entry.second.targetPosition.x < 1000 + 60 * 5.0);
        if (entry.second.targetPosition.x < 1020) sawNear = true;
    }
    CHECK(sawNear);
}

TEST(claimable_loot_stays_visible_when_snapshot_entity_budget_is_full) {
    Fixture f;
    f.replicator.maxEntities = 10;
    for (int i = 0; i < 30; ++i) f.addMob({1005.0 + i, 1000.0});
    const Entity drop = f.world.create();
    f.world.add<Transform>(drop, Transform{{1100,1000},0});
    f.world.add<NetId>(drop, NetId{f.ids.next()});
    f.world.add<DropItem>(drop);
    f.world.add<Replicated>(drop, Replicated{net::EntityKind::Drop,0,2,Rarity::Super,0});
    WorldView client;
    f.tick(client, 1, 1000);
    CHECK_EQ(client.entities().size(), std::size_t(10));
    CHECK(client.entities().count(netIdOf(f.world, f.viewer)) == 1);
    CHECK(client.entities().count(netIdOf(f.world, drop)) == 1);
}

TEST(crowded_snapshot_reserves_one_claimable_high_drop_after_squad) {
    Fixture f;
    f.replicator.maxEntities = 4;
    const Entity mate = f.addPlayer("mate", {50000, 50000});
    f.world.get<PlayerAccount>(mate).connection = 2;
    f.squad.push_back(mate);
    const Entity mob = f.addMob({1001, 1000});
    LootSystem loot;
    const auto add = [&](double x, std::vector<Entity> eligible) {
        const Entity drop = loot.spawnDrop(f.world, 2, Rarity::Super, {x, 1000},
                                           Realm::Overworld, eligible);
        f.world.add<NetId>(drop, NetId{f.ids.next()});
        return netIdOf(f.world, drop);
    };
    const auto reserved = add(1010, {mate});
    const auto far = add(1200, {});
    const auto near = add(1100, {f.viewer});
    f.addMob({1002, 1000});
    WorldView client;
    f.tick(client, 1, 1000);
    const auto& entities = client.entities();
    CHECK_EQ(entities.size(), std::size_t(4));
    CHECK(entities.count(netIdOf(f.world, f.viewer)));
    CHECK(entities.count(netIdOf(f.world, mate)));
    CHECK(entities.count(netIdOf(f.world, mob)));
    CHECK(entities.count(near));
    CHECK(!entities.count(reserved));
    CHECK(!entities.count(far));
}

TEST(nearby_low_tier_ground_loot_is_bounded_and_keeps_claims) {
    Fixture f;
    LootSystem loot;
    const auto addDrop = [&](double x, Rarity rarity, std::vector<Entity> eligible = {}) {
        const Entity entity = loot.spawnDrop(f.world, 2, rarity, {x, 1000},
                                             Realm::Overworld, eligible);
        f.world.add<NetId>(entity, NetId{f.ids.next()});
        return netIdOf(f.world, entity);
    };
    const Entity other = f.addPlayer("other", {1001, 1000});
    f.world.get<PlayerAccount>(other).connection = 2;
    const auto reserved = addDrop(1001, Rarity::Rare, {other});
    const auto farLow = addDrop(1800, Rarity::Rare);
    const auto farUltra = addDrop(1800, Rarity::Ultra);
    std::vector<std::uint32_t> nearby;
    for (int i = 60; i > 0; --i) nearby.push_back(addDrop(1001 + i, Rarity::Rare));

    WorldView client;
    f.tick(client, 1, 1000);
    const auto& entities = client.entities();
    CHECK_EQ(entities.count(reserved), std::size_t(0));
    CHECK_EQ(entities.count(farLow), std::size_t(0));
    CHECK_EQ(entities.count(farUltra), std::size_t(1));
    for (std::size_t i = 0; i < nearby.size(); ++i)
        CHECK_EQ(entities.count(nearby[i]), static_cast<std::size_t>(i >= 12));
    f.showAllVisibleLoot = true;
    f.tick(client, 2, 1050);
    CHECK_EQ(entities.count(reserved), std::size_t(0));
    CHECK_EQ(entities.count(farLow), std::size_t(1));
    CHECK_EQ(entities.count(farUltra), std::size_t(1));
    for (const auto id : nearby) CHECK_EQ(entities.count(id), std::size_t(1));
}

TEST(events_are_scoped_to_what_the_client_can_see) {
    Fixture f;
    const Entity mob = f.addMob({1100, 1000});
    WorldView client;
    f.tick(client, 1, 1000);
    client.events().clear();

    f.events.damage(netIdOf(f.world, mob), 37, {1100, 1000}, Realm::Overworld);
    f.events.damage(999, 12, {50000, 50000}, Realm::Overworld);   // far away
    f.tick(client, 2, 1040);

    CHECK_EQ(client.events().size(), std::size_t(1));
    CHECK_EQ(static_cast<int>(client.events()[0].kind), static_cast<int>(net::EventKind::Damage));
    CHECK_NEAR(client.events()[0].amount, 37.0, 0.01);
}

TEST(a_squadmates_hit_reaches_the_viewer_however_far_away_it_lands) {
    Fixture f;
    const Entity mate = f.addPlayer("amy", {50000, 50000});
    const Entity stranger = f.addPlayer("cal", {50000, 51000});
    f.squad.push_back(mate);
    WorldView client;
    f.tick(client, 1, 1000);
    client.events().clear();

    const std::uint32_t mateId = netIdOf(f.world, mate);
    f.events.damage(mateId, 12, {50000, 50000}, Realm::Overworld, 0, NULL_ENTITY, 0, 0.1, mate);
    f.events.damage(netIdOf(f.world, stranger), 9, {50000, 51000}, Realm::Overworld, 0,
                    NULL_ENTITY, 0, 0.1, stranger);
    // In the maze, a squadmate's hit means nothing on an overworld screen.
    f.events.damage(mateId, 7, {50000, 50000}, Realm::Maze, 0, NULL_ENTITY, 0, 0.1, mate);
    // On screen, it is an ordinary hit.
    f.events.damage(netIdOf(f.world, f.viewer), 5, {1000, 1000}, Realm::Overworld, 0,
                    NULL_ENTITY, 0, 0.1, f.viewer);
    f.tick(client, 2, 1040);

    CHECK_EQ(client.events().size(), std::size_t(2));
    const ViewEvent& far = client.events()[0];
    CHECK_EQ(far.netId, mateId);
    CHECK_NEAR(far.radius, 0.1, 1e-6);
    // Flashed on the party HUD, numbered nowhere.
    CHECK((far.flag & net::DamageOffView) != 0);
    CHECK((client.events()[1].flag & net::DamageOffView) == 0);
}

TEST(a_hit_on_your_own_worn_petal_names_its_slot_and_reaches_you_wherever_it_is) {
    Fixture f;
    const Entity stranger = f.addPlayer("cal", {1100, 1000});
    WorldView client;
    f.tick(client, 1, 1000);
    client.events().clear();

    const auto petalHit = [&](std::uint32_t netId, Vec2 at, Entity wearer, bool fatal) {
        WireEvent& hit = f.events.damage(netId, 3, at, Realm::Overworld, net::DamageFlashOnly,
                                         NULL_ENTITY, 0, 0.1);
        hit.wornBy = wearer;
        hit.wornSlot = 4;
        hit.wearerOnly = fatal;
    };
    petalHit(501, {1010, 1000}, f.viewer, false);   // ours, on screen
    petalHit(502, {1110, 1000}, stranger, false);   // theirs, on screen
    petalHit(503, {60000, 1000}, f.viewer, false);  // ours, left far behind
    petalHit(504, {1010, 1000}, f.viewer, true);    // ours, broken
    petalHit(505, {1110, 1000}, stranger, true);    // theirs, broken: not ours to see
    f.tick(client, 2, 1040);

    CHECK_EQ(client.events().size(), std::size_t(4));
    if (client.events().size() != 4) return;
    // Slot 4 is written as 5: 0 is "no tile of yours".
    CHECK_EQ(client.events()[0].netId, std::uint32_t(501));
    CHECK_EQ(client.events()[0].otherNetId, std::uint32_t(5));
    CHECK_EQ(client.events()[1].netId, std::uint32_t(502));
    CHECK_EQ(client.events()[1].otherNetId, std::uint32_t(0));
    CHECK_EQ(client.events()[2].netId, std::uint32_t(503));
    CHECK_EQ(client.events()[2].otherNetId, std::uint32_t(5));
    CHECK_EQ(client.events()[3].netId, std::uint32_t(504));
    CHECK_EQ(client.events()[3].otherNetId, std::uint32_t(5));
}

TEST(a_lightning_strike_carries_its_bolts_and_the_next_event_still_decodes) {
    Fixture f;
    WorldView client;
    f.tick(client, 1, 1000);
    client.events().clear();

    // A strike, then an ordinary event behind it. The second one is the point:
    // Lightning is the only kind with a variable tail, and a reader that does
    // not consume it reads the tail as the next event's header.
    f.events.lightning({1000, 1000}, 1000.0, Realm::Overworld,
                       {{1100, 1000}, {900, 1050}, {1000, 1200}});
    f.events.damage(4242, 9, {1010, 1010}, Realm::Overworld);
    f.tick(client, 2, 1040);

    CHECK_EQ(client.events().size(), std::size_t(2));
    const ViewEvent& strike = client.events()[0];
    CHECK_EQ(static_cast<int>(strike.kind), static_cast<int>(net::EventKind::Lightning));
    CHECK_NEAR(strike.position.x, 1000.0, 0.05);
    CHECK_NEAR(strike.radius, 1000.0, 0.05);
    CHECK_EQ(strike.points.size(), std::size_t(3));
    CHECK_NEAR(strike.points[0].x, 1100.0, 0.05);
    CHECK_NEAR(strike.points[2].y, 1200.0, 0.05);

    CHECK_EQ(static_cast<int>(client.events()[1].kind), static_cast<int>(net::EventKind::Damage));
    CHECK_EQ(client.events()[1].netId, std::uint32_t(4242));
    CHECK(client.events()[1].points.empty());
}

TEST(a_strike_reports_no_more_bolts_than_the_wire_cap) {
    Fixture f;
    WorldView client;
    f.tick(client, 1, 1000);
    client.events().clear();

    std::vector<Vec2> targets;
    for (std::size_t i = 0; i < net::kMaxLightningTargets + 8; ++i) {
        targets.push_back({1000.0 + static_cast<double>(i), 1000.0});
    }
    f.events.lightning({1000, 1000}, 1000.0, Realm::Overworld, targets);
    f.tick(client, 2, 1040);

    CHECK_EQ(client.events().size(), std::size_t(1));
    CHECK_EQ(client.events()[0].points.size(), net::kMaxLightningTargets);
}

TEST(truncated_snapshot_is_rejected_wholesale) {
    Fixture f;
    f.addMob({1100, 1000});
    ByteWriter out;
    Replicator::Frame frame;
    frame.tick = 1;
    frame.nowMillis = 1000;
    f.replicator.build(f.world, f.viewer, f.view, frame, out);

    WorldView client;
    // Chop the payload short: the decoder must apply nothing rather than
    // leaving the view half-populated.
    ByteReader reader(out.data(), out.size() - 12);
    reader.u8();
    CHECK(!client.applySnapshot(reader));
    CHECK_EQ(client.entities().size(), std::size_t(0));
}

TEST(stale_snapshots_are_ignored) {
    Fixture f;
    const Entity mob = f.addMob({1100, 1000});
    WorldView client;
    f.tick(client, 5, 1000);

    f.world.get<Transform>(mob).position.x = 1300;
    f.tick(client, 6, 1040);
    CHECK_NEAR(client.entities().at(netIdOf(f.world, mob)).targetPosition.x, 1300, 0.05);

    // Replaying an older tick must not rewind the world.
    ByteWriter out;
    Replicator::Frame frame;
    frame.tick = 3;
    frame.nowMillis = 900;
    ClientView fresh;
    f.replicator.build(f.world, f.viewer, fresh, frame, out);
    ByteReader reader(out.data(), out.size());
    reader.u8();
    client.applySnapshot(reader);
    CHECK_EQ(client.tick(), std::uint32_t(6));
}

// ---------------------------------------------------------------------------
// Interpolation
// ---------------------------------------------------------------------------

namespace {

/// A view holding one flower at the origin whose server position is `target`.
/// Built by hand rather than through the replicator: these tests are about the
/// ease law, and seeding it directly is what lets them assert exact numbers.
RemoteEntity easedFlower(Vec2 drawn, Vec2 target) {
    RemoteEntity e;
    e.netId = 1;
    e.kind = net::EntityKind::Player;
    e.position = drawn;
    e.targetPosition = target;
    e.needsSnap = false;
    return e;
}

} // namespace

TEST(the_ease_rate_is_frame_rate_independent) {
    // Two frames of half the step must land where one whole one does, or the
    // flower's speed would depend on the frame rate.
    const double tau = easeTimeConstant(kDefaultInterpolationAmount);
    const double whole = easeFraction(tau, 1.0 / 30.0);
    const double half = easeFraction(tau, 1.0 / 60.0);
    CHECK_NEAR(1.0 - (1.0 - half) * (1.0 - half), whole, 1e-12);

    // And the amount is the TypeScript client's definition: the fraction of
    // the gap closed in one 60 fps frame.
    CHECK_NEAR(easeFraction(easeTimeConstant(0.3), 1.0 / 60.0), 0.3, 1e-12);
}

TEST(a_stalled_frame_does_not_become_a_snap) {
    // A resize or a breakpoint hands back a dt of seconds. Easing the whole
    // gap on the frame the window resumes is a teleport on screen.
    const double tau = easeTimeConstant(kDefaultInterpolationAmount);
    CHECK(easeFraction(tau, 30.0) < 0.999);
    CHECK_NEAR(easeFraction(tau, 30.0), easeFraction(tau, kMaxEaseStepSeconds), 1e-12);
}

TEST(the_ease_step_ignores_frame_timing_noise) {
    // A 60 Hz display measured a few ms either side of each vblank. The step
    // every ease takes has to come out even, or a constant-rate ease takes
    // uneven steps across evenly spaced presents.
    FramePeriod period;
    const double jitter[] = {0.0187, 0.0146, 0.0171, 0.0159, 0.0192, 0.0141};
    for (int i = 0; i < 600; ++i) period.advance(jitter[i % 6]);
    double low = 1.0, high = 0.0;
    for (int i = 0; i < 60; ++i) {
        const double step = period.advance(jitter[i % 6]);
        low = std::min(low, step);
        high = std::max(high, step);
    }
    CHECK_NEAR(low, 1.0 / 60.0, 0.0005);
    CHECK(high - low < 0.0005);
}

TEST(the_ease_step_follows_a_new_refresh_rate_but_not_a_hitch) {
    FramePeriod period;
    for (int i = 0; i < 200; ++i) period.advance(1.0 / 60.0);

    // One dropped frame is not a new refresh rate.
    CHECK(period.advance(0.25) < 1.0 / 60.0 * 1.06);

    // A window dragged onto a 144 Hz monitor is, within a second.
    for (int i = 0; i < 144; ++i) period.advance(1.0 / 144.0);
    CHECK_NEAR(period.seconds(), 1.0 / 144.0, 0.0002);
}

TEST(a_flower_eases_toward_the_server_and_never_past_it) {
    WorldView view;
    view.seedForTest(easedFlower({0, 0}, {100, 0}));
    const double tau = view.easeTimeConstantSeconds;

    view.interpolate(1000, 1.0 / 60.0);
    const double afterOne = view.entities().at(1).position.x;
    const double step = 2.0 / (60.0 * tau);
    CHECK_NEAR(afterOne, 100.0 * (1.0 - (1.0 + step) * std::exp(-step)), 1e-9);

    // Asymptotic, so it approaches without ever overshooting -- an overshoot
    // is what makes a corrected position visibly spring.
    for (int i = 0; i < 600; ++i) view.interpolate(1000, 1.0 / 60.0);
    CHECK(view.entities().at(1).position.x <= 100.0);
    CHECK_NEAR(view.entities().at(1).position.x, 100.0, 0.01);
}

TEST(a_flower_cuts_rather_than_glides_across_a_teleport) {
    WorldView view;
    view.seedForTest(easedFlower({0, 0}, {0, kTeleportSnapDistance + 1}));
    view.interpolate(1000, 1.0 / 60.0);
    // A portal, a respawn or a realm change: easing would drag the flower
    // across every screen in between.
    CHECK_NEAR(view.entities().at(1).position.y, kTeleportSnapDistance + 1, 1e-9);
}

TEST(a_flower_settles_exactly_instead_of_asymptoting) {
    WorldView view;
    view.seedForTest(easedFlower({0, 0}, {kSettleEpsilon / 2, 0}));
    view.interpolate(1000, 1.0 / 60.0);
    CHECK_NEAR(view.entities().at(1).position.x, kSettleEpsilon / 2, 1e-12);
}

TEST(a_flowers_facing_comes_straight_off_the_wire) {
    // It drives the eyes. Easing it makes the pupils swim behind the cursor.
    WorldView view;
    RemoteEntity e = easedFlower({0, 0}, {0, 0});
    e.angle = 0;
    e.targetAngle = kPi / 2;
    view.seedForTest(e);
    view.interpolate(1000, 1.0 / 60.0);
    CHECK_NEAR(view.entities().at(1).angle, kPi / 2, 1e-12);
}

TEST(a_mobs_facing_eases_instead_of_snapping) {
    // Passive AI turns up to 180 degrees in one server step.
    WorldView view;
    RemoteEntity e;
    e.netId = 2;
    e.kind = net::EntityKind::Mob;
    e.needsSnap = false;
    e.angle = 0;
    e.targetAngle = kPi / 2;
    view.seedForTest(e);
    view.interpolate(1000, 1.0 / 60.0);
    const double after = view.entities().at(2).angle;
    CHECK(after > 0.0);
    CHECK(after < kPi / 2);
}

TEST(mob_playback_runs_behind_the_render_clock) {
    WorldView view;
    RemoteEntity e;
    e.netId = 3;
    e.kind = net::EntityKind::Mob;
    e.needsSnap = false;
    e.targetPosition = {100, 0};
    // Two samples 50 ms apart, so the midpoint of the pair is at t = 1025.
    e.samples.push_back({1000, {0, 0}});
    e.samples.push_back({1050, {100, 0}});
    view.seedForTest(e);

    // Render at 1025 + the delay: playback lands on the midpoint.
    view.interpolate(1025 + kMobRenderDelayMillis, 1.0 / 60.0);
    CHECK_NEAR(view.entities().at(3).position.x, 50.0, 1e-9);
}

TEST(mob_playback_extrapolates_at_most_one_sample_when_starved) {
    WorldView view;
    RemoteEntity e;
    e.netId = 4;
    e.kind = net::EntityKind::Mob;
    e.needsSnap = false;
    e.samples.push_back({1000, {0, 0}});
    e.samples.push_back({1050, {100, 0}});
    view.seedForTest(e);

    // Far past the newest sample: it guesses one span forward and stops, which
    // rides out a late packet without sending the mob through a wall.
    view.interpolate(9000 + kMobRenderDelayMillis, 1.0 / 60.0);
    CHECK_NEAR(view.entities().at(4).position.x, 200.0, 1e-9);
}

TEST(mob_playback_covers_slow_server_snapshots_without_stopping_or_snapping_back) {
    Fixture f;
    const Entity mob = f.addMob({1100, 1000});
    const auto id = netIdOf(f.world, mob);
    WorldView client;
    std::uint32_t tick = 1;
    constexpr int gaps[] = {90, 110, 190, 90, 130, 110};
    int nextSnapshot = 0;
    double minStep = 3.0;
    double maxStep = 0.0;
    double previous = 0.0;
    for (int elapsed = 0; elapsed <= 6000; elapsed += 10) {
        const double now = 1000.0 + elapsed;
        if (elapsed == nextSnapshot) {
            // A constant displacement per server tick, with no network jitter.
            f.world.get<Transform>(mob).position.x += 20.0;
            f.tick(client, tick, now + 5000.0, now);
            nextSnapshot += gaps[(tick - 1) % 6];
            ++tick;
        }
        client.interpolate(now, 0.01);
        const double position = client.entities().at(id).position.x;
        if (elapsed >= 2000) {
            minStep = std::min(minStep, position - previous);
            maxStep = std::max(maxStep, position - previous);
        }
        previous = position;
    }
    CHECK(minStep > 0.5);
    CHECK(maxStep < 3.0);
    CHECK(client.interpolationDelayMillis > 190.0);

    // Recover the usual small buffer once the server is back at 20 Hz.
    for (int elapsed = 6010; elapsed <= 15010; elapsed += 10) {
        const double now = 1000.0 + elapsed;
        if ((elapsed - 6010) % 50 == 0) f.tick(client, tick++, now + 5000.0, now);
        client.interpolate(now, 0.01);
    }
    CHECK_NEAR(client.interpolationDelayMillis, kMobRenderDelayMillis, 1e-7);
}

TEST(a_mob_that_stops_is_drawn_where_it_stopped) {
    // A mob that stops moving drops out of the snapshot: nothing about it
    // changed. Its history must still advance, or playback runs off the end of
    // it and extrapolates the last step -- the mob drawn a whole step past
    // where it stopped, and held there until it moves again.
    Fixture f;
    const Entity mob = f.addMob({1100, 1000});
    WorldView client;
    f.tick(client, 1, 1000);
    client.interpolate(1000, 1.0 / 60.0);   // the spawn snap

    std::uint32_t tick = 2;
    for (int step = 0; step < 3; ++step) {
        f.world.get<Transform>(mob).position.x += 20.0;
        f.tick(client, tick, 1000 + 50.0 * tick);
        ++tick;
    }
    for (int silent = 0; silent < 3; ++silent, ++tick) f.tick(client, tick, 1000 + 50.0 * tick);

    // Long after the last snapshot: the whole history has been played.
    client.interpolate(1e9, 1.0 / 60.0);
    CHECK_NEAR(client.entities().at(netIdOf(f.world, mob)).position.x, 1160.0, 1e-9);
}

TEST(mob_playback_preserves_stops_turns_and_the_first_step_after_a_long_pause) {
    Fixture f;
    const Entity mob = f.addMob({1100, 1000});
    const auto id = netIdOf(f.world, mob);
    WorldView client;
    int tick = 0;
    double now = 1000.0;
    const auto sample = [&](double x) {
        f.world.get<Transform>(mob).position.x = x;
        now += 50;
        f.tick(client, ++tick, now, now);
        client.interpolate(now, 1.0 / 60);
    };
    const auto drawnAt = [&](double sampleTime) {
        client.interpolate(sampleTime + kMobRenderDelayMillis, 1.0 / 60);
        return client.entities().at(id).position.x;
    };
    for (int i = 0; i < 20; ++i) sample(1100);
    CHECK_EQ(client.entities().at(id).samples.size(), 2u);
    sample(1120);
    CHECK_NEAR(drawnAt(now - 51), 1100, 1e-9);
    CHECK_NEAR(drawnAt(now - 25), 1110, 1e-9);
    // Return to the original point. Matching endpoints must not erase the
    // excursion while it is still in the ten-snapshot playback window.
    sample(1100);
    for (int i = 0; i < 5; ++i) sample(1100);
    CHECK_NEAR(drawnAt(now - 300), 1120, 1e-9);
    for (int i = 0; i < 16; ++i) sample(1100);
    CHECK_EQ(client.entities().at(id).samples.size(), 2u);
    sample(1060);
    CHECK_NEAR(drawnAt(now - 25), 1080, 1e-9);
    CHECK_NEAR(drawnAt(now + 400), 1020, 1e-9);
}

TEST(a_mob_with_no_history_eases_rather_than_freezing) {
    // One sample cannot bracket anything. Freezing on it would stall every mob
    // for the whole playback delay after it comes into view.
    WorldView view;
    RemoteEntity e;
    e.netId = 5;
    e.kind = net::EntityKind::Mob;
    e.needsSnap = false;
    e.targetPosition = {100, 0};
    e.samples.push_back({1000, {0, 0}});
    view.seedForTest(e);
    view.interpolate(1000, 1.0 / 60.0);
    CHECK(view.entities().at(5).position.x > 0.0);
}

TEST(a_freshly_spawned_entity_does_not_slide_in) {
    Fixture f;
    const Entity mob = f.addMob({1200, 1000});
    WorldView client;
    f.tick(client, 1, 1000);
    client.interpolate(99999, 1.0 / 60.0);
    // Drawn where it spawned rather than sliding in from wherever a recycled
    // record left the slot.
    CHECK_NEAR(client.entities().at(netIdOf(f.world, mob)).position.x, 1200, 0.05);
}

TEST(the_viewers_flower_eases_and_the_camera_gets_one_answer) {
    Fixture f;
    WorldView client;
    f.tick(client, 1, 1000);
    // The join snaps: there is no continuity to preserve.
    client.interpolate(1000, 1.0 / 60.0);
    const Vec2 spawned = client.selfDrawnPosition();
    CHECK_NEAR(spawned.x, client.self().position.x, 1e-9);

    f.world.get<Transform>(f.viewer).position.x += 100;
    f.tick(client, 2, 1040);
    client.interpolate(1040, 1.0 / 60.0);

    // Eased, not cut: the camera is pinned to this, so anything that jumped
    // here would jolt the whole world.
    const Vec2 drawn = client.selfDrawnPosition();
    CHECK(drawn.x > spawned.x);
    CHECK(drawn.x < client.self().position.x);
    // And the self ENTITY reads the same, so the petal ring anchored to it
    // cannot drift off the body by a fraction of a pixel.
    CHECK_NEAR(client.entities().at(client.self().netId).position.x, drawn.x, 1e-12);
}

TEST(slow_tick_camera_preview_stays_steady_when_held_against_a_wall) {
    Fixture f;
    Terrain terrain;
    terrain.setTile(10, 10, Tile::Solid);
    const Rect wall = Terrain::tileRect(10, 10);
    const Vec2 start{wall.left() - kPlayerBaseRadius - 6.0, wall.top() + kTileSize * 0.5};
    f.world.get<Transform>(f.viewer).position = start;
    WorldView client;
    client.setSimulationPace(10);
    net::InputFrame input;
    input.moveStrength = 1.0;
    constexpr double dt = 1.0 / 60;
    double previousX = start.x;
    for (int frame = 0; frame < 60; ++frame) {
        const double now = 1000.0 + frame * dt * 1000;
        if (frame % 6 == 0) f.tick(client, frame / 6 + 1, now, now);
        client.interpolate(now, dt);
        client.previewLocalControl(input, terrain, now, dt);
        const Vec2 drawn = client.selfDrawnPosition();
        CHECK(!terrain.resolveWall(drawn, kPlayerBaseRadius, Realm::Overworld).collided);
        CHECK(drawn.x >= previousX - 1e-9);
        previousX = drawn.x;
    }
    CHECK(previousX > start.x + 1.0);
    input.moveStrength = 0.0;
    for (int frame = 0; frame < 20; ++frame) {
        const double now = 2000.0 + frame * dt * 1000;
        client.interpolate(now, dt);
        client.previewLocalControl(input, terrain, now, dt);
    }
    CHECK_NEAR(client.selfDrawnPosition().x, start.x, 1e-6);
}

TEST(slow_tick_camera_preview_has_the_same_response_at_each_frame_rate) {
    Terrain terrain;
    net::InputFrame input;
    input.moveStrength = 1.0;
    double reference = 0;
    for (int fps : {60, 30, 120}) {
        Fixture f;
        WorldView client;
        f.tick(client, 1, 1000, 1000);
        const double dt = 1.0 / fps;
        client.setSimulationPace(10);
        for (int frame = 1; frame <= fps / 30; ++frame) {
            const double now = 1000.0 + frame * dt * 1000;
            client.interpolate(now, dt);
            client.previewLocalControl(input, terrain, now, dt);
        }
        const double lead = client.selfDrawnPosition().x - client.self().position.x;
        CHECK(lead > 0 && lead < 8.0);
        if (fps == 60) reference = lead;
        else CHECK_NEAR(lead, reference, 1e-9);
    }
}

TEST(slow_tick_camera_preview_rechecks_the_wall_after_a_position_correction) {
    Terrain terrain;
    terrain.setTile(10, 10, Tile::Solid);
    const Rect wall = Terrain::tileRect(10, 10);
    Fixture f;
    Vec2& position = f.world.get<Transform>(f.viewer).position;
    position = {wall.left() - kPlayerBaseRadius - 6.0, wall.top() + kTileSize * 0.5};
    WorldView client;
    client.setSimulationPace(10);
    net::InputFrame input;
    input.moveStrength = 1.0;
    input.moveAngle = kPi / 6;  // approach the wall obliquely
    int frame = 0;
    const auto step = [&] {
        constexpr double dt = 1.0 / 60.0;
        const double now = 1000 + frame * dt * 1000;
        if (frame % 6 == 0) f.tick(client, frame / 6 + 1, now, now);
        client.interpolate(now, dt);
        client.previewLocalControl(input, terrain, now, dt);
        ++frame;
        const Vec2 drawn = client.selfDrawnPosition();
        CHECK(!terrain.resolveWall(drawn, kPlayerBaseRadius, Realm::Overworld).collided);
        return drawn;
    };
    for (int i = 0; i < 6; ++i) step();
    const Vec2 held = client.selfDrawnPosition();
    CHECK(held.x > position.x && held.y > position.y);
    for (int i = 0; i < 6; ++i) CHECK(step() == held);

    // The next snapshot puts the body closer to the wall. Holding the old
    // offset without testing it again would now draw the body in the wall.
    position.x += 5.0;
    for (int i = 0; i < 60; ++i) step();
    CHECK_NEAR(client.selfDrawnPosition().x, position.x, 1e-6);
    input.moveAngle = kPi;  // reverse and walk away
    Vec2 last = client.selfDrawnPosition();
    for (int i = 0; i < 12; ++i) {
        const Vec2 drawn = step();
        CHECK(drawn.x <= last.x);
        last = drawn;
    }
    CHECK(last.x < position.x - 7.9);
}

TEST(fast_flower_motion_stays_smooth_across_snapshots) {
    constexpr double travelPerSnapshot = 320.0;
    constexpr int framesPerSnapshot = 6;
    constexpr double frameSeconds = net::kSnapshotMillis / (1000.0 * framesPerSnapshot);
    constexpr double frameTravel = travelPerSnapshot / framesPerSnapshot;
    Fixture f;
    WorldView client;
    const Entity other = f.addPlayer("alice", {1000, 1040});
    const auto otherId = netIdOf(f.world, other);
    f.tick(client, 1, 1000, 1000);
    client.interpolate(1000, frameSeconds);

    for (std::uint32_t tick = 2; tick <= 40; ++tick) {
        f.world.get<Transform>(f.viewer).position.x += travelPerSnapshot;
        f.world.get<Transform>(other).position.x += travelPerSnapshot;
        const double time = 1000 + (tick - 1) * net::kSnapshotMillis;
        f.tick(client, tick, time, time);
        for (int frame = 0; frame < framesPerSnapshot; ++frame) {
            const double before = client.selfDrawnPosition().x;
            client.interpolate(time + frame * frameSeconds * 1000.0, frameSeconds);
            const double drawn = client.selfDrawnPosition().x;
            CHECK(drawn >= before);
            CHECK(drawn < client.self().position.x);
            CHECK_NEAR(client.entities().at(otherId).position.x, drawn, 0.2);
            if (tick > 20) {
                // Once up to speed, each frame advances within 6% of the mean.
                // This catches both tick-rate speed pulses and false teleport cuts.
                CHECK_NEAR(drawn - before, frameTravel, frameTravel * 0.06);
            }
        }
    }

    // A real position jump still cuts immediately, even during fast travel.
    f.world.get<Transform>(f.viewer).position.x += 900;
    f.world.get<Transform>(other).position.x += 900;
    f.tick(client, 41, 3000, 3000);
    client.interpolate(3000, frameSeconds);
    CHECK_NEAR(client.selfDrawnPosition().x, client.self().position.x, 1e-9);
    const auto& remote = client.entities().at(otherId);
    CHECK_NEAR(remote.position.x, remote.targetPosition.x, 1e-9);
}

TEST(snapAll_cuts_every_entity_onto_the_server_position) {
    WorldView view;
    view.seedForTest(easedFlower({0, 0}, {100, 0}));
    view.snapAll();
    view.interpolate(1000, 1.0 / 60.0);
    CHECK_NEAR(view.entities().at(1).position.x, 100.0, 1e-12);
}

TEST(a_rigid_ring_stays_rigid_while_its_flower_walks) {
    // THE petal-jitter regression. A petal's drawn place in its flower's ring
    // must depend only on where the server put it relative to that flower --
    // never on the flower's own interpolation state.
    //
    // Snapshots arrive at 20 Hz and frames are drawn faster, so anything
    // derived from a raw authoritative position is a staircase. The renderer
    // used to add `owner.position - owner.targetPosition` to every petal to
    // re-anchor the ring; that is a smooth value minus a staircase, i.e. a
    // sawtooth, and it shook every petal at the beat between the two rates.
    //
    // Here the ring is deliberately RIGID -- the offset never changes -- while
    // the flower walks in snapshot-sized steps. Any motion in the drawn offset
    // is manufactured by the client.
    WorldView view;

    RemoteEntity owner;
    owner.netId = 1;
    owner.kind = net::EntityKind::Player;
    owner.position = owner.targetPosition = {1000, 1000};
    owner.needsSnap = false;
    view.seedForTest(owner);

    const Vec2 ring{60, 0};
    RemoteEntity petal;
    petal.netId = 2;
    petal.kind = net::EntityKind::Petal;
    petal.ownerNetId = 1;
    petal.position = petal.targetPosition = owner.targetPosition + ring;
    petal.ownerOffset = ring;
    petal.needsSnap = false;
    view.seedForTest(petal);

    // Three frames per snapshot, which is the ratio that produced the visible
    // shake: the staircase and the frame clock do not divide evenly.
    Vec2 walked = owner.targetPosition;
    double worstDrift = 0;
    for (int snapshot = 0; snapshot < 40; ++snapshot) {
        walked += {5.0, 0};                       // one 20 Hz step of travel
        view.setTargetForTest(1, walked);
        view.setTargetForTest(2, walked + ring);
        for (int frame = 0; frame < 3; ++frame) {
            view.interpolate(1000 + snapshot * 50.0 + frame * 16.7, 1.0 / 60.0);
            const Vec2 drawn = view.entities().at(2).position - view.entities().at(1).position;
            // Skip the first snapshot: the ease is still settling from the seed.
            if (snapshot > 0) worstDrift = std::max(worstDrift, distance(drawn, ring));
        }
    }
    CHECK_NEAR(worstDrift, 0.0, 1e-9);
}

TEST(a_petal_ring_is_smoothed_in_its_flowers_frame_not_in_the_world) {
    // The ring's own motion still has to be interpolated -- it arrives at the
    // snapshot rate like everything else -- but in the flower's frame, so
    // smoothing a rotation cannot also smear the flower's translation into it.
    WorldView view;

    RemoteEntity owner;
    owner.netId = 1;
    owner.kind = net::EntityKind::Player;
    owner.position = owner.targetPosition = {1000, 1000};
    owner.needsSnap = false;
    view.seedForTest(owner);

    RemoteEntity petal;
    petal.netId = 2;
    petal.kind = net::EntityKind::Petal;
    petal.ownerNetId = 1;
    petal.position = petal.targetPosition = {1060, 1000};
    petal.ownerOffset = {60, 0};
    petal.needsSnap = false;
    view.seedForTest(petal);

    // The ring swings a quarter turn in one step while the flower stands still.
    view.setTargetForTest(2, {1000, 1060});
    view.interpolate(1000, 1.0 / 60.0);

    const Vec2 drawn = view.entities().at(2).position - view.entities().at(1).position;
    // Part of the way round, not all of it and not none of it.
    CHECK(drawn.y > 0.0);
    CHECK(drawn.y < 60.0);
    CHECK(drawn.x < 60.0);
    CHECK(drawn.x > 0.0);
}

namespace {

/// A registry holding a moon, a basic and a worn eye, for the smoothing tests
/// below: WorldView asks the configs whether a ring orbits a petal.
const ContentRegistry& moonContent() {
    static const ContentRegistry registry = [] {
        ContentRegistry r;
        std::string error;
        if (!test::loadFixtureContent(r, testsupport::tempDir("flix_moon_view"), R"JSON({
  "critter": {"name":"Critter","health":10,"damage":1,"size":1,"speed":0.2,"range":300,"cooldown":500,"color":"#FF0000","section":[0],"ai_type":"hostile"}
})JSON",
                                      R"JSON({
  "basic": {"name":"Basic","damage":10,"health":10,"size":1,"cooldown":1000,"count":1,"color":"#FFFFFF"},
  "moon":  {"name":"Moon","damage":1,"health":1000,"size":2.6,"cooldown":10000,"count":1,"color":"#878787"},
  "gazer": {"name":"Gazer","damage":0,"health":null,"size":1,"cooldown":1,"count":1,"range":0,"fixedDirection":0,"noPhysics":true,"color":"#000000"}
})JSON",
                                      error)) {
            ::testing::reportFailure(__FILE__, __LINE__, "moon fixture failed: " + error);
        }
        return r;
    }();
    return registry;
}

/// A flower at `at`, its moon at `moonAt` and a petal on the moon's ring
/// `ring` off it, already settled -- seeded into `view`.
void seedMoonRing(WorldView& view, Vec2 at, Vec2 moonAt, Vec2 ring, const char* petalId = "basic") {
    view.setContent(&moonContent());
    RemoteEntity owner;
    owner.netId = 1;
    owner.kind = net::EntityKind::Player;
    owner.position = owner.targetPosition = at;
    owner.needsSnap = false;
    view.seedForTest(owner);

    RemoteEntity moon;
    moon.netId = 3;
    moon.kind = net::EntityKind::Petal;
    moon.typeIndex = moonContent().petalIndex("moon");
    moon.spawnFlags = net::SpawnLoosePetal;
    moon.ownerNetId = 1;
    moon.position = moon.targetPosition = moonAt;
    moon.needsSnap = false;
    view.seedForTest(moon);

    RemoteEntity petal;
    petal.netId = 2;
    petal.kind = net::EntityKind::Petal;
    petal.typeIndex = moonContent().petalIndex(petalId);
    petal.ownerNetId = 1;
    petal.position = petal.targetPosition = moonAt + ring;
    petal.ownerOffset = ring;
    petal.needsSnap = false;
    view.seedForTest(petal);
}

} // namespace

TEST(a_ring_laid_out_around_a_moon_is_smoothed_in_the_moons_frame) {
    // The server lays the ring out around the moon, which stands still while
    // the flower walks away. Smoothed in the FLOWER's frame -- an offset that
    // changes every snapshot by the flower's own step -- the ring would be
    // dragged after the flower by the ease and wobble off the moon.
    WorldView view;
    const Vec2 ring{65, 0};
    seedMoonRing(view, {1000, 1000}, {900, 1000}, ring);

    Vec2 walked{1000, 1000};
    double worstDrift = 0;
    for (int snapshot = 0; snapshot < 40; ++snapshot) {
        walked += {5.0, 0};
        view.setTargetForTest(1, walked);
        for (int frame = 0; frame < 3; ++frame) {
            view.interpolate(1000 + snapshot * 50.0 + frame * 16.7, 1.0 / 60.0);
            const Vec2 drawn = view.entities().at(2).position - view.entities().at(3).position;
            worstDrift = std::max(worstDrift, distance(drawn, ring));
        }
    }
    CHECK_NEAR(worstDrift, 0.0, 1e-9);

    // And the moon moving -- a bubble threw it -- carries the ring rigidly.
    Vec2 thrown{900, 1000};
    for (int snapshot = 0; snapshot < 20; ++snapshot) {
        thrown += {0, 7.0};
        view.setTargetForTest(3, thrown);
        view.setTargetForTest(2, thrown + ring);
        for (int frame = 0; frame < 3; ++frame) {
            view.interpolate(4000 + snapshot * 50.0 + frame * 16.7, 1.0 / 60.0);
            const Vec2 drawn = view.entities().at(2).position - view.entities().at(3).position;
            worstDrift = std::max(worstDrift, distance(drawn, ring));
        }
    }
    CHECK_NEAR(worstDrift, 0.0, 1e-9);
}

TEST(a_worn_petal_stays_in_its_flowers_frame_while_the_ring_orbits_a_moon) {
    WorldView view;
    seedMoonRing(view, {1000, 1000}, {900, 1000}, {0, 0}, "gazer");
    // Worn on the flower: the server puts it there, and that is the frame.
    view.setTargetForTest(2, {1000, 1000});
    RemoteEntity& eye = const_cast<RemoteEntity&>(view.entities().at(2));
    eye.position = {1000, 1000};
    eye.ownerOffset = {0, 0};

    Vec2 walked{1000, 1000};
    for (int snapshot = 0; snapshot < 20; ++snapshot) {
        walked += {5.0, 0};
        view.setTargetForTest(1, walked);
        view.setTargetForTest(2, walked);
        view.interpolate(1000 + snapshot * 50.0, 1.0 / 60.0);
        CHECK_NEAR(distance(view.entities().at(2).position, view.entities().at(1).position), 0.0,
                   1e-9);
    }
}

TEST(a_ring_changing_hands_flies_across_instead_of_jumping) {
    // The moon breaks and the server hands the ring back to the flower. The
    // petal's offset is rebased onto the new frame from where it is DRAWN, so
    // the frame changing moves it nowhere; only the ease toward its new place
    // does.
    WorldView view;
    seedMoonRing(view, {1000, 1000}, {700, 1000}, {65, 0});
    view.interpolate(1000, 1.0 / 60.0);
    const Vec2 before = view.entities().at(2).position;

    // The moon gone from the snapshot, the petal's place now on the flower's
    // ring, 300 units away.
    RemoteEntity gone = view.entities().at(3);
    gone.state = net::StateDead;
    view.seedForTest(gone);
    view.setTargetForTest(2, {1060, 1000});
    view.interpolate(1016.7, 1.0 / 60.0);
    const Vec2 after = view.entities().at(2).position;
    // Under way toward it, and nowhere near all the way in one frame.
    CHECK(after.x > before.x);
    CHECK(after.x - before.x < 0.5 * (1060.0 - before.x));
}

TEST(a_petal_with_no_owner_on_screen_still_interpolates) {
    // The frame or two before an owner's spawn record lands. Anchoring is not
    // possible; drawing the petal at a stale position is worse than easing it.
    WorldView view;
    RemoteEntity petal;
    petal.netId = 7;
    petal.kind = net::EntityKind::Petal;
    petal.ownerNetId = 999;            // nothing under this id
    petal.position = {0, 0};
    petal.targetPosition = {100, 0};
    petal.needsSnap = false;
    view.seedForTest(petal);
    view.interpolate(1000, 1.0 / 60.0);
    CHECK(view.entities().at(7).position.x > 0.0);
    CHECK(view.entities().at(7).position.x < 100.0);
}

TEST(snapshot_reports_the_viewers_reloading_slots) {
    Fixture f;
    Loadout loadout;
    loadout.slots[0] = LoadoutSlot{0, Rarity::Common, 0.0, false};
    loadout.slots[2] = LoadoutSlot{0, Rarity::Common, 3200.0, true};
    f.world.add<Loadout>(f.viewer, loadout);

    WorldView client;
    f.tick(client, 1, 2000);

    // What is LEFT of the reload, not when it ends: the bar counts down from
    // it on its own clock between snapshots.
    CHECK_NEAR(client.self().slotReloadRemainingMillis[2], 1200.0, 1.0);
    CHECK_EQ(client.self().slotReloadRemainingMillis[0], 0.0);
    CHECK_EQ(client.self().slotReloadRemainingMillis[1], 0.0);

    // The frame clock carries it forward, so the wedge sweeps at display rate
    // rather than in twenty steps a second.
    client.interpolate(2000, 0.2);
    CHECK_NEAR(client.self().slotReloadRemainingMillis[2], 1000.0, 1.0);
}

TEST(snapshot_reports_the_equipped_eggs_hatching_timer) {
    std::string error;
    if (!loadContent(testsupport::dataDir(), error)) {
        CHECK(error.empty());
        return;
    }
    Fixture f;
    const auto eggIndex = content().petalIndex("arctic_spider_cave_egg");
    CHECK(eggIndex != kNoPetal);
    Loadout loadout;
    loadout.slots[2] = LoadoutSlot{eggIndex, Rarity::Common, 0.0, false};
    const Entity egg = f.world.create();
    PetalInstance instance;
    instance.slot = 2;
    instance.configIndex = eggIndex;
    instance.nextActionMillis = 3200.0;
    instance.nextActionIntervalMillis = 2400.0;
    f.world.add<PetalInstance>(egg, instance);
    loadout.spawned.push_back(egg);
    f.world.add<Loadout>(f.viewer, loadout);
    f.world.add<PetalSlotState>(f.viewer, PetalSlotState{});

    WorldView client;
    f.tick(client, 1, 2000);
    CHECK_NEAR(client.self().slotReloadRemainingMillis[2], 1200.0, 1.0);

    auto& skills = f.world.add<PlayerSkillTree>(f.viewer).skills;
    skills.set(SkillId::Reload, 5);
    skills.set(SkillId::SecondaryReload, 1);
    const double rate = skills.effectScale(SkillId::SecondaryReload);
    CHECK(rate > 1.0);
    f.tick(client, 2, 2000);
    CHECK_NEAR(client.self().slotReloadRemainingMillis[2], 2400.0 / rate - 1200.0, 1.0);

    const Entity spider = f.world.create();
    f.world.add<MobType>(spider, MobType{content().petal(eggIndex).petMobIndex, Rarity::Common});
    f.world.get<PetalSlotState>(f.viewer).slots[2].pets.push_back(spider);
    f.tick(client, 3, 2100);
    CHECK_EQ(client.self().slotReloadRemainingMillis[2], 0.0);
}

TEST(arctic_stick_snapshot_reports_its_live_storms_and_next_summon) {
    std::string error;
    if (!loadContent(testsupport::dataDir(), error)) { CHECK(false); return; }
    Fixture f;
    auto& world = f.world;
    world.add<Faction>(f.viewer, Faction{Team::Players, false});
    world.add<PetalRing>(f.viewer);
    world.add<PlayerModifiers>(f.viewer);
    const auto branch = content().petalIndex("arctic_stick");
    const auto snowStick = content().petalIndex("arctic_snow_stick");
    auto& loadout = world.add<Loadout>(f.viewer);
    loadout.slots[0] = {branch, Rarity::Common};
    loadout.slots[1] = {snowStick, Rarity::Common};

    CommandBuffer commands{world};
    PetalSystem petals;
    WorldView client;
    auto step = [&](double now) {
        petals.run(world, content(), now, net::kTickSeconds, commands);
        commands.flush();
    };
    step(1000);
    f.tick(client, 1, 1000);
    CHECK_EQ(client.self().slotCounter[0], 0);
    CHECK_EQ(client.self().slotCounter[1], 0);
    CHECK(client.self().slotReloadRemainingMillis[0] > 0);
    for (int now = 1050; now <= 12000; now += 50) step(now);
    f.tick(client, 2, 12000);
    CHECK_EQ(client.self().slotCounter[0], 2);
    CHECK_EQ(client.self().slotCounter[1], 3);
    CHECK_EQ(client.self().slotReloadRemainingMillis[0], 0);
    const auto storms = world.get<PetalSlotState>(f.viewer).slots[0].pets;
    CHECK_EQ(storms.size(), 2u);
    if (storms.size() != 2) return;
    for (Entity storm : storms)
        CHECK_EQ(world.get<MobType>(storm).configIndex, content().mobIndex("sandstorm"));
    world.add<Dead>(storms.front());
    f.tick(client, 3, 12050);
    CHECK_EQ(client.self().slotCounter[0], 1);
    CHECK(client.self().slotReloadRemainingMillis[0] > 0);
    CHECK_EQ(client.self().slotCounter[1], 3);

    const Realm nextMap = worldRealm(1);
    world.get<Transform>(f.viewer).realm = nextMap;
    f.tick(client, 4, 12100);
    CHECK_EQ(client.self().slotCounter[0], 0);
    CHECK_EQ(client.self().slotCounter[1], 0);
    for (int now = 12100; now <= 16000; now += 50) step(now);
    f.tick(client, 5, 16000);
    CHECK_EQ(client.self().slotCounter[0], 2);
    CHECK_EQ(client.self().slotCounter[1], 3);
    CHECK(world.isAlive(storms.back()));
    CHECK(world.get<Transform>(storms.back()).realm == nextMap);

    world.get<Loadout>(f.viewer).slots[0] = {};
    step(16050);
    f.tick(client, 6, 16050);
    CHECK_EQ(client.self().slotCounter[0], -1);
    CHECK_EQ(client.self().slotCounter[1], 3);
}

TEST(a_slot_that_finished_reloading_drops_off_the_wire) {
    // Streamed state, not a one-shot event: the wedge clears because the slot
    // stops being reported, so a client that missed a frame is not left with a
    // petal that sweeps forever.
    Fixture f;
    Loadout loadout;
    loadout.slots[2] = LoadoutSlot{0, Rarity::Common, 3200.0, true};
    f.world.add<Loadout>(f.viewer, loadout);

    WorldView client;
    f.tick(client, 1, 2000);
    CHECK(client.self().slotReloadRemainingMillis[2] > 0.0);

    LoadoutSlot& slot = f.world.get<Loadout>(f.viewer).slots[2];
    slot.broken = false;
    slot.reloadReadyAtMillis = 0;
    f.tick(client, 2, 3300);
    CHECK_EQ(client.self().slotReloadRemainingMillis[2], 0.0);
}

TEST(an_untouched_loadout_costs_the_snapshot_one_byte) {
    // The list leads with a count so the overwhelmingly common case -- nothing
    // broken and nothing hurt -- is a single zero rather than an entry per slot.
    Fixture f;
    WorldView client;
    const std::size_t bare = f.tick(client, 1, 1000);

    Fixture g;
    Loadout loadout;
    loadout.slots[1] = LoadoutSlot{0, Rarity::Common, 2000.0, true};
    g.world.add<Loadout>(g.viewer, loadout);
    WorldView other;
    const std::size_t withOne = g.tick(other, 1, 1000);

    // slot, reload, health, counter.
    CHECK_EQ(withOne - bare, std::size_t(6));
}

TEST(magic_bone_owner_snapshot_tracks_ready_slots_and_resolved_mimics) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    Fixture f;
    const auto bone = content().petalIndex("magic_bone");
    const auto mimic = content().petalIndex("mimic");
    const auto orb = content().petalIndex("mana_orb");
    f.world.add<Faction>(f.viewer, Faction{Team::Players, true});
    f.world.add<PetalRing>(f.viewer);
    f.world.add<PlayerModifiers>(f.viewer);
    auto& slots = f.world.add<Loadout>(f.viewer).slots;
    slots[0] = {orb, Rarity::Apex};
    for (int i = 1; i <= 6; ++i) slots[i] = {bone, Rarity::Common};
    slots[7] = {mimic, Rarity::Common};
    slots[kLoadoutActiveSlots] = {bone, Rarity::Common};

    CommandBuffer commands{f.world};
    PetalSystem petals;
    WorldView client;
    const auto step = [&](double now) {
        petals.run(f.world, content(), now, net::kTickSeconds, commands);
        commands.flush();
    };
    step(1000);
    f.tick(client, 1, 1000);
    CHECK_EQ(client.self().slotCounter[1], -1);
    for (int tick = 1; tick <= 160; ++tick) {
        auto& mana = f.world.get<ManaPool>(f.viewer);
        mana.current = mana.max;
        step(1000 + tick * 50);
    }
    f.tick(client, 2, 9000);
    for (int i = 1; i <= 7; ++i) CHECK_EQ(client.self().slotCounter[i], 300);
    CHECK_EQ(client.self().slotCounter[0], -1);
    const auto& state = f.world.get<PetalSlotState>(f.viewer);
    CHECK_EQ(state.slots[7].configIndex, bone);
    Query<PetalInstance, Health>{f.world}.each([&](Entity, PetalInstance& p, Health& hp) {
        if (p.owner == f.viewer && p.slot == 1) hp.current = 0;
    });
    step(9050);
    f.tick(client, 3, 9050);
    CHECK_EQ(client.self().slotCounter[1], -1);
    CHECK_EQ(client.self().slotCounter[7], 250);
    for (int i = 2; i < 7; ++i) f.world.get<Loadout>(f.viewer).slots[i] = {};
    f.world.get<Loadout>(f.viewer).slots[7] = {bone, Rarity::Common};
    // Let just the last actual bone form.
    f.world.get<Loadout>(f.viewer).slots[1] = {};
    for (int tick = 1; tick <= 160; ++tick) {
        auto& mana = f.world.get<ManaPool>(f.viewer);
        mana.current = mana.max;
        step(9050 + tick * 50);
    }
    f.tick(client, 4, 17050);
    CHECK_EQ(client.self().slotCounter[7], 0);
    CHECK_EQ(client.self().slotCounter[1], -1);
}

TEST(a_sponge_reports_the_damage_it_is_still_holding) {
    // The number the bar prints inside the slot's top border. The petal system
    // derives it; the snapshot only carries it, rounded UP so a sliver of a
    // stored hit still reads as 1 rather than vanishing early.
    Fixture f;
    Loadout loadout;
    loadout.slots[1] = LoadoutSlot{0, Rarity::Common, 0.0, false};
    f.world.add<Loadout>(f.viewer, loadout);

    PetalSlotState slotState;
    slotState.slots[1].counter = 7.2;
    f.world.add<PetalSlotState>(f.viewer, slotState);

    WorldView client;
    f.tick(client, 1, 2000);

    CHECK_EQ(client.self().slotCounter[1], 8);
    // A petal with no number of its own is not reported, and reads as none --
    // which is -1, not 0: zero is a reading, not an absence.
    CHECK_EQ(client.self().slotCounter[0], -1);

    auto& counter = f.world.get<PetalSlotState>(f.viewer).slots[1].counter;
    f.world.get<Loadout>(f.viewer).slots[2] = LoadoutSlot{0, Rarity::Common, 0.0, false};
    f.world.get<PetalSlotState>(f.viewer).slots[2].counter = 19;
    const double amounts[] = {65533, 65534, 65535, 3200000000.25, 0};
    for (unsigned i = 0; i < sizeof(amounts) / sizeof(amounts[0]); ++i) {
        counter = amounts[i];
        f.tick(client, i + 2, 2050 + 50 * i);
        CHECK_EQ(client.self().slotCounter[1], std::ceil(counter));
        CHECK_EQ(client.self().slotCounter[0], -1);
        CHECK_EQ(client.self().slotCounter[2], 19);
    }
}

TEST(an_emptied_sponge_prints_a_standing_zero) {
    // An idle gauge still reports. The slot stays in the list holding 0 rather
    // than dropping out of it, because a number that vanished whenever it read
    // empty is indistinguishable from a petal that never had one.
    Fixture f;
    Loadout loadout;
    loadout.slots[1] = LoadoutSlot{0, Rarity::Common, 0.0, false};
    f.world.add<Loadout>(f.viewer, loadout);

    PetalSlotState slotState;
    slotState.slots[1].counter = 12.0;
    f.world.add<PetalSlotState>(f.viewer, slotState);

    WorldView client;
    f.tick(client, 1, 2000);
    CHECK_EQ(client.self().slotCounter[1], 12);

    f.world.get<PetalSlotState>(f.viewer).slots[1].counter = 0.0;
    f.tick(client, 2, 2050);
    CHECK_EQ(client.self().slotCounter[1], 0);

    // Only the petal disowning the number takes it off the bar.
    f.world.get<PetalSlotState>(f.viewer).slots[1].counter = -1.0;
    f.tick(client, 3, 2100);
    CHECK_EQ(client.self().slotCounter[1], -1);
}

TEST(a_clump_reports_a_reload_while_any_grain_is_missing) {
    // Sand, light and dahlia break one grain at a time, so `LoadoutSlot::broken`
    // -- which only goes up once the LAST one is gone -- is the wrong signal for
    // the bar. One missing grain is a reload the wedge should be sweeping.
    Fixture f;
    Loadout loadout;
    loadout.slots[3] = LoadoutSlot{0, Rarity::Common, 0.0, false};
    f.world.add<Loadout>(f.viewer, loadout);

    PetalSlotState slotState;
    PetalSlotState::Slot& clump = slotState.slots[3];
    clump.independent = true;
    clump.populated = true;
    // Four grains: two out, two still orbiting.
    clump.instanceReadyAtMillis = {2600.0, 0.0, 2200.0, 0.0};
    f.world.add<PetalSlotState>(f.viewer, slotState);

    WorldView client;
    f.tick(client, 1, 2000);

    // Sized by the grain that comes back LAST. The soonest would finish the
    // sweep with a grain still missing and then snap it backwards.
    CHECK_NEAR(client.self().slotReloadRemainingMillis[3], 600.0, 1.0);
}

TEST(a_whole_clump_back_on_the_field_clears_the_wedge) {
    Fixture f;
    Loadout loadout;
    loadout.slots[3] = LoadoutSlot{0, Rarity::Common, 0.0, false};
    f.world.add<Loadout>(f.viewer, loadout);

    PetalSlotState slotState;
    PetalSlotState::Slot& clump = slotState.slots[3];
    clump.independent = true;
    clump.populated = true;
    clump.instanceReadyAtMillis = {2600.0, 0.0, 2200.0, 0.0};
    f.world.add<PetalSlotState>(f.viewer, slotState);

    WorldView client;
    f.tick(client, 1, 2000);
    CHECK(client.self().slotReloadRemainingMillis[3] > 0.0);

    // Respawning a grain zeroes its entry, which is what ends the sweep.
    for (double& ready : f.world.get<PetalSlotState>(f.viewer).slots[3].instanceReadyAtMillis) {
        ready = 0.0;
    }
    f.tick(client, 2, 2700);
    CHECK_EQ(client.self().slotReloadRemainingMillis[3], 0.0);
}

TEST(a_hurt_slot_reaches_the_client_without_being_broken) {
    // Damage and reload travel in one entry, so a petal that is merely hurt is
    // reported even though nothing about it is on cooldown.
    Fixture f;
    Loadout loadout;
    loadout.slots[1] = LoadoutSlot{0, Rarity::Common, 0.0, false};
    f.world.add<Loadout>(f.viewer, loadout);

    PetalSlotState slotState;
    slotState.slots[1].healthFraction = 0.4;
    f.world.add<PetalSlotState>(f.viewer, slotState);

    WorldView client;
    f.tick(client, 1, 2000);

    // A byte of ratio, so a step of 1/255 is the most it can be out.
    CHECK_NEAR(client.self().slotHealthFraction[1], 0.4, 1.0 / 255.0);
    CHECK_EQ(client.self().slotReloadRemainingMillis[1], 0.0);
    // Everything else reads as untouched rather than as empty.
    CHECK_EQ(client.self().slotHealthFraction[0], 1.0);
}

TEST(a_healed_slot_stops_being_reported_and_reads_full_again) {
    Fixture f;
    Loadout loadout;
    loadout.slots[1] = LoadoutSlot{0, Rarity::Common, 0.0, false};
    f.world.add<Loadout>(f.viewer, loadout);

    PetalSlotState slotState;
    slotState.slots[1].healthFraction = 0.4;
    f.world.add<PetalSlotState>(f.viewer, slotState);

    WorldView client;
    f.tick(client, 1, 2000);
    CHECK(client.self().slotHealthFraction[1] < 1.0);

    f.world.get<PetalSlotState>(f.viewer).slots[1].healthFraction = 1.0;
    f.tick(client, 2, 2050);
    CHECK_EQ(client.self().slotHealthFraction[1], 1.0);
}

TEST(a_mobs_ring_seed_is_replicated_as_a_petal_anchored_to_it) {
    Fixture f;
    WorldView client;
    const Entity mob = f.addMob({1020, 1000});

    // A seat, built the way the spawner builds one: its own body, and a Petal
    // record that names the mob rather than a flower.
    const Entity seed = f.world.create();
    f.world.add<MobRingPetal>(seed, MobRingPetal{mob, 0, 0.0});
    f.world.add<Transform>(seed, Transform{{1060, 1000}, 0.0});
    f.world.add<Body>(seed, Body{8.0, 1.0});
    f.world.add<Health>(seed, Health{20, 20, 0, 0});
    f.world.add<NetId>(seed, NetId{f.ids.next()});
    Replicated replicated;
    replicated.kind = net::EntityKind::Petal;
    replicated.typeIndex = 3;
    replicated.spawnFlags = net::SpawnRingPetal;
    f.world.add<Replicated>(seed, replicated);

    f.tick(client, 1, 1000.0);
    const RemoteEntity& seen = client.entities().at(netIdOf(f.world, seed));
    CHECK_EQ(static_cast<int>(seen.kind), static_cast<int>(net::EntityKind::Petal));
    // The flag is what tells the client to turn it outward and to size it from
    // the radius below rather than from its petal config.
    CHECK(seen.isRingPetal());
    CHECK_NEAR(seen.radius, 8.0, 1e-4);
    // Anchored to the MOB, which is what lets the ring ride the drawn body
    // rather than a snapshot-old position.
    CHECK_EQ(seen.ownerNetId, netIdOf(f.world, mob));

    // And a broken seat leaves: the client is told, as it is for any entity,
    // and the mob it sat on stays.
    const std::uint32_t seedId = netIdOf(f.world, seed);
    f.world.destroy(seed);
    f.tick(client, 2, 1033.0);
    CHECK(client.entities().count(seedId) == 0);
    CHECK(client.entities().count(netIdOf(f.world, mob)) == 1);
}

TEST(a_clump_grain_is_replicated_at_its_own_facing_not_the_clump_bearing) {
    // Every grain of a clump holds the clump's one ring bearing in its
    // transform. What the client needs to point a stinger's grains in towards
    // their centre is the way each grain FACES, so that is what goes out.
    Fixture f;
    WorldView client;

    const Entity grain = f.world.create();
    PetalInstance instance;
    instance.owner = f.viewer;
    instance.subIndex = 1;
    instance.subCount = 3;
    instance.facingAngle = 0.3 + kTau / 3.0;
    f.world.add<PetalInstance>(grain, instance);
    f.world.add<Transform>(grain, Transform{{1060, 1000}, 0.3});
    f.world.add<Body>(grain, Body{10.0, 1.0});
    f.world.add<NetId>(grain, NetId{f.ids.next()});
    Replicated replicated;
    replicated.kind = net::EntityKind::Petal;
    f.world.add<Replicated>(grain, replicated);

    f.tick(client, 1, 1000.0);
    const std::uint32_t id = netIdOf(f.world, grain);
    CHECK_NEAR(client.entities().at(id).targetAngle, 0.3 + kTau / 3.0, 1e-3);

    // And it is the facing the update pass diffs against: the clump turning
    // while the transform stands still still reaches the client.
    f.world.get<PetalInstance>(grain).facingAngle = 0.5 + kTau / 3.0;
    f.tick(client, 2, 1033.0);
    CHECK_NEAR(client.entities().at(id).targetAngle, 0.5 + kTau / 3.0, 1e-3);
}

namespace {

/// Something a flower or a pet owns, replicated the way the petal and pet
/// systems replicate theirs. Only what ownershipFlags reads is filled in.
Entity addOwnedPetal(Fixture& f, Entity owner, Vec2 at) {
    const Entity petal = f.world.create();
    PetalInstance instance;
    instance.owner = owner;
    f.world.add<PetalInstance>(petal, instance);
    f.world.add<Transform>(petal, Transform{at, 0.0});
    f.world.add<Body>(petal, Body{10.0, 1.0});
    f.world.add<NetId>(petal, NetId{f.ids.next()});
    Replicated replicated;
    replicated.kind = net::EntityKind::Petal;
    f.world.add<Replicated>(petal, replicated);
    return petal;
}

Entity addPet(Fixture& f, Entity owner, Vec2 at) {
    const Entity pet = f.addMob(at);
    f.world.add<Pet>(pet, Pet{owner, 0});
    f.world.add<Faction>(pet, Faction{Team::Players, false});
    f.world.get<Replicated>(pet).spawnFlags = net::SpawnIsPet;
    return pet;
}

Entity addShot(Fixture& f, Entity shooter, Entity creditTo, Team team, Vec2 at) {
    const Entity shot = f.world.create();
    f.world.add<ProjectileTag>(shot);
    f.world.add<Transform>(shot, Transform{at, 0.0});
    f.world.add<Body>(shot, Body{5.0, 1.0});
    f.world.add<Faction>(shot, Faction{team, false});
    Projectile projectile;
    projectile.owner = shooter;
    projectile.creditTo = creditTo;
    f.world.add<Projectile>(shot, projectile);
    f.world.add<NetId>(shot, NetId{f.ids.next()});
    Replicated replicated;
    replicated.kind = net::EntityKind::Projectile;
    f.world.add<Replicated>(shot, replicated);
    return shot;
}

std::uint8_t flagsOf(const WorldView& client, World& world, Entity e) {
    return client.entities().at(netIdOf(world, e)).spawnFlags;
}

bool foreign(const WorldView& client, World& world, Entity e) {
    return (flagsOf(client, world, e) & net::SpawnForeign) != 0;
}

bool petFlagged(const WorldView& client, World& world, Entity e) {
    return (flagsOf(client, world, e) & net::SpawnIsPet) != 0;
}

} // namespace

TEST(summon_owner_name_renders_in_the_summon_plate) {
    CHECK(testsupport::fontsReady());
    const auto previousLanguage = ui::language();
    ui::setLanguage(ui::Language::Zh);
    CHECK_EQ(ui::tipSummon("AKING"), "由 AKING 召唤");
    CHECK_EQ(ui::tipSummon(""), "召唤");
    ui::setLanguage(ui::Language::En);
    CHECK_EQ(ui::tipSummon("AKING"), "Summoned by AKING");

    RemoteEntity pet;
    pet.netId = 1;
    pet.kind = net::EntityKind::Mob;
    pet.rarity = Rarity::Rare;
    pet.radius = 28;
    pet.healthFraction = 0.5;
    pet.spawnFlags = net::SpawnIsPet;
    constexpr int size = 384;
    const auto render = [&](const char* name, bool showNames) {
        pet.name = name;
        WorldView view;
        view.seedForTest(pet);
        WorldRenderer renderer;
        renderer.options.names = showNames;
        Canvas canvas = Canvas::createVirtual(size, size);
        renderer.draw(canvas, view, testsupport::frameCamera(size, {}), {}, 0);
        return canvas.getImageData(0, 0, size, size);
    };
    const auto generic = render("", true);
    const auto named = render("AKING", true);
    const auto otherName = render("BOB", true);
    CHECK(testsupport::differingPixels(generic, named) > 10);
    CHECK(testsupport::differingPixels(named, otherName) > 10);
    CHECK_EQ(testsupport::differingPixels(render("", false), render("AKING", false)), 0);
    ui::setLanguage(previousLanguage);
}

TEST(summon_owner_name_survives_offscreen_owner_and_snapshot_updates) {
    Fixture f;
    WorldView client;
    const Entity owner = f.addPlayer("AKING", {100000, 100000});
    f.world.get<PlayerAccount>(owner).connection = 2;
    const Entity foreignPet = addPet(f, owner, {1050, 1000});
    const Entity ownPet = addPet(f, f.viewer, {950, 1000});
    const Entity wild = f.addMob({1000, 1050});
    const Entity ownerless = addPet(f, NULL_ENTITY, {1000, 950});
    const Entity shot = addShot(f, foreignPet, owner, Team::Players, {1050, 1050});
    const auto id = [&](Entity e) { return netIdOf(f.world, e); };
    client.setGuildNames({{"AKING", "Guild"}});
    f.tick(client, 1, 1000);

    CHECK(client.entities().count(id(owner)) == 0);
    CHECK(foreign(client, f.world, foreignPet));
    CHECK(!foreign(client, f.world, ownPet));
    CHECK_EQ(client.entities().at(id(foreignPet)).name, "AKING");
    CHECK_EQ(client.entities().at(id(ownPet)).name, "bob");
    CHECK(client.entities().at(id(foreignPet)).guildName.empty());
    CHECK(client.entities().at(id(wild)).name.empty());
    CHECK(client.entities().at(id(ownerless)).name.empty());
    CHECK(petFlagged(client, f.world, shot));
    CHECK(client.entities().at(id(shot)).name.empty());

    f.world.get<Health>(foreignPet).current = 30;
    f.tick(client, 2, 1050);
    CHECK_EQ(client.entities().at(id(foreignPet)).name, "AKING");
    f.visibility = net::InputHideForeignPets;
    f.tick(client, 3, 1100);
    CHECK(client.entities().count(id(foreignPet)) == 0);
    CHECK_EQ(client.entities().at(id(ownPet)).name, "bob");
    f.visibility = 0;
    f.tick(client, 4, 1150);
    CHECK_EQ(client.entities().at(id(foreignPet)).name, "AKING");
}


TEST(foreign_equipped_petal_privacy_replaces_visible_types_and_keeps_laser_cues) {
    std::string error;
    if (!loadContent(testsupport::dataDir(), error)) { CHECK(false); return; }
    Fixture f;
    WorldView client;
    const Entity alice = f.addPlayer("alice", {1100, 1000});
    auto& owner = f.world.get<PlayerAccount>(alice);
    owner.connection = 2;
    const auto laser = content().petalIndex("laser");
    const auto leaf = content().petalIndex("leaf");
    CHECK(laser != kNoPetal);
    CHECK(leaf != kNoPetal);

    const Entity ringLaser = addOwnedPetal(f, alice, {1120, 1000});
    const Entity ringLeaf = addOwnedPetal(f, alice, {1130, 1000});
    const Entity myPetal = addOwnedPetal(f, f.viewer, {1020, 1000});
    f.world.get<Replicated>(ringLaser).typeIndex = laser;
    f.world.get<Replicated>(ringLeaf).typeIndex = leaf;
    f.world.get<Replicated>(myPetal).typeIndex = leaf;
    f.world.get<PlayerAccount>(f.viewer).hidePetalTypes = true;
    const auto seen = [&](Entity entity) -> const RemoteEntity& {
        return client.entities().at(netIdOf(f.world, entity));
    };

    f.tick(client, 1, 1000.0);
    CHECK_EQ(seen(ringLaser).typeIndex, laser);
    CHECK_EQ(seen(ringLeaf).typeIndex, leaf);

    owner.hidePetalTypes = true;
    f.tick(client, 2, 1050.0);
    CHECK_EQ(seen(ringLaser).typeIndex, kNoPetal);
    CHECK_EQ(seen(ringLeaf).typeIndex, kNoPetal);
    CHECK_EQ(seen(ringLaser).petalVariant, net::PrivatePetalBeam);
    CHECK_EQ(seen(ringLeaf).petalVariant, 0u);
    CHECK_EQ(seen(ringLaser).ownerNetId, netIdOf(f.world, alice));
    CHECK_NEAR(seen(ringLaser).radius, 10.0, 1e-3);
    CHECK_EQ(seen(myPetal).typeIndex, leaf);

    owner.hidePetalTypes = false;
    f.tick(client, 3, 1100.0);
    CHECK_EQ(seen(ringLaser).typeIndex, laser);
    CHECK_EQ(seen(ringLeaf).typeIndex, leaf);
}

TEST(another_players_petals_pets_and_shots_are_marked_as_theirs) {
    Fixture f;
    WorldView client;
    const Entity alice = f.addPlayer("alice", {1100, 1000});
    f.world.get<PlayerAccount>(alice).connection = 2;

    const Entity herPetal = addOwnedPetal(f, alice, {1120, 1000});
    const Entity myPetal = addOwnedPetal(f, f.viewer, {1020, 1000});
    const Entity herPet = addPet(f, alice, {1100, 1060});
    const Entity myPet = addPet(f, f.viewer, {1000, 1060});
    const Entity myDirect = addShot(f, f.viewer, f.viewer, Team::Players, {1100, 1080});
    const Entity herShot = addShot(f, alice, alice, Team::Players, {1150, 1000});
    const Entity herPetsShot = addShot(f, herPet, alice, Team::Players, {1150, 1040});
    const Entity myPetsShot = addShot(f, myPet, f.viewer, Team::Players, {1050, 1040});
    const Entity wild = f.addMob({900, 1000});
    const Entity wildShot = addShot(f, wild, wild, Team::Hostiles, {950, 1000});
    f.tick(client, 1, 1000.0);

    // Hers, each filed under the switch that hides it: a pet's shot goes with
    // the pets, a flower's with the petals.
    CHECK(foreign(client, f.world, herPetal));
    CHECK(!petFlagged(client, f.world, herPetal));
    CHECK(foreign(client, f.world, herPet));
    CHECK(petFlagged(client, f.world, herPet));
    CHECK(foreign(client, f.world, herShot));
    CHECK(!petFlagged(client, f.world, herShot));
    CHECK(foreign(client, f.world, herPetsShot));
    CHECK(petFlagged(client, f.world, herPetsShot));

    // My summons are marked as pets without the foreign bit.
    CHECK(!foreign(client, f.world, myPetal));
    CHECK(!foreign(client, f.world, myPet));
    CHECK(!foreign(client, f.world, myPetsShot));
    CHECK(petFlagged(client, f.world, myPetsShot));
    CHECK(!foreign(client, f.world, alice));
    CHECK(!foreign(client, f.world, wild));
    CHECK(!foreign(client, f.world, wildShot));

    // And the renderer reads the flags the way the two switches say.
    WorldRenderer renderer;
    const auto hidden = [&](Entity e) {
        return renderer.hiddenByOptions(client.entities().at(netIdOf(f.world, e)));
    };
    CHECK(!hidden(herShot) && !hidden(herPetsShot));
    CHECK(!hidden(myDirect));
    renderer.options.hideOwnProjectiles = true;
    CHECK(hidden(myDirect));
    CHECK(!hidden(myPetsShot) && !hidden(myPetal) && !hidden(wildShot));
    CHECK(!hidden(herShot) && !hidden(herPetsShot));
    renderer.options.hideOtherProjectiles = true;
    CHECK(hidden(myDirect) && hidden(herShot) && hidden(herPetsShot));
    CHECK(!hidden(myPetsShot) && !hidden(wildShot) && !hidden(myPetal));
    CHECK(!client.entities().at(netIdOf(f.world, myDirect)).isLoosePetal());
    renderer.options.hideOwnProjectiles = false;
    CHECK(!hidden(myDirect));
    renderer.options.hideOtherProjectiles = true;
    CHECK(hidden(herShot) && hidden(herPetsShot));
    CHECK(!hidden(herPetal) && !hidden(herPet));
    CHECK(!hidden(wildShot) && !hidden(myPetsShot));
    renderer.options.hideOtherProjectiles = false;
    CHECK(!hidden(herPetal) && !hidden(herPet));

    renderer.options.hideOtherPetals = true;
    CHECK(hidden(herPetal));
    CHECK(hidden(herShot));
    CHECK(!hidden(herPet));
    CHECK(!hidden(herPetsShot));
    CHECK(!hidden(myPetal));

    renderer.options.hideOtherPetals = false;
    renderer.options.hideOtherPets = true;
    CHECK(hidden(herPet));
    CHECK(hidden(herPetsShot));
    CHECK(!hidden(herPetal));
    CHECK(!hidden(myPet));
    CHECK(!hidden(myPetsShot));
    CHECK(!hidden(alice));
    CHECK(!hidden(wild));

    renderer.options.hideOtherPets = false;
    renderer.options.hideOwnPets = true;
    CHECK(hidden(myPet));
    CHECK(hidden(myPetsShot));
    CHECK(!hidden(herPet));
    CHECK(!hidden(herPetsShot));
    CHECK(!hidden(myPetal));
    CHECK(!hidden(wild));
    CHECK(!hidden(wildShot));
}

TEST(todo1106_hide_other_petals_covers_ground_fields_and_lightning_but_not_wild_attacks) {
    Fixture f;WorldView client;const auto alice=f.addPlayer("alice",{1100,1000});
    f.world.get<PlayerAccount>(alice).connection=2;
    const auto wild=f.addMob({950,1000});
    const auto field=[&](Entity owner){
        const auto e=f.world.create();f.world.add<Transform>(e,Transform{{1050,1000},0});
        f.world.add<GroundEffect>(e,GroundEffect{GroundEffectKind::ElectricWeb,owner,90});
        f.world.add<NetId>(e,NetId{f.ids.next()});Replicated rep;rep.kind=net::EntityKind::Effect;
        rep.typeIndex=static_cast<std::uint16_t>(GroundEffectKind::ElectricWeb);f.world.add<Replicated>(e,rep);return e;
    };
    const auto theirs=field(alice),mine=field(f.viewer),hostile=field(wild);
    f.events.lightning({1050,1000},100,Realm::Overworld,{{1060,1000}},false,alice);
    f.events.lightning({1050,1000},100,Realm::Overworld,{{1060,1000}},false,wild);
    f.tick(client,1,1000);
    WorldRenderer renderer;renderer.options.hideOtherPetals=true;
    CHECK(renderer.hiddenByOptions(client.entities().at(netIdOf(f.world,theirs))));
    CHECK(!renderer.hiddenByOptions(client.entities().at(netIdOf(f.world,mine))));
    CHECK(!renderer.hiddenByOptions(client.entities().at(netIdOf(f.world,hostile))));
    CHECK(foreign(client,f.world,theirs));CHECK(!foreign(client,f.world,hostile));
}

TEST(champion_crown_loan_visibility_follows_borrower_and_current_lender) {
    for (int perspective = 0; perspective < 4; ++perspective) {
        Fixture f;
        WorldView client;
        const Entity lender = f.viewer;
        const Entity borrower = f.addPlayer("borrower", {1080, 1000});
        const Entity bystander = f.addPlayer("bystander", {950, 1000});
        const Entity half = f.addPlayer("half", {980, 1000});
        f.world.get<PlayerAccount>(borrower).connection = 2;
        f.world.get<PlayerAccount>(bystander).connection = 3;
        const Entity viewers[] = {lender, borrower, bystander, half};
        f.viewer = viewers[perspective];

        const Entity loan = addOwnedPetal(f, borrower, {1090, 1000});
        auto& instance = f.world.get<PetalInstance>(loan);
        instance.slot = kLentPetalSlot;
        instance.creditTo = lender;
        const Entity ordinary = addOwnedPetal(f, borrower, {1100, 1000});
        const auto loanId = netIdOf(f.world, loan);
        const auto ordinaryId = netIdOf(f.world, ordinary);
        WorldRenderer renderer;
        renderer.options.hideOtherPetals = true;

        f.tick(client, 1, 1000);
        CHECK(client.entities().count(loanId) == 1);
        if (client.entities().count(loanId) == 0) continue;
        CHECK_EQ(renderer.hiddenByOptions(client.entities().at(loanId)), perspective == 2);

        f.visibility = net::InputHideForeignPetals;
        f.tick(client, 2, 1050);
        CHECK_EQ(client.entities().count(loanId) == 1, perspective != 2);
        CHECK_EQ(client.entities().count(ordinaryId) == 1, perspective == 1);

        f.visibility = 0;
        f.tick(client, 3, 1100);
        f.world.get<PetalInstance>(loan).creditTo = bystander;
        f.tick(client, 4, 1150);
        CHECK(client.entities().count(loanId) == 1);
        if (client.entities().count(loanId) == 0) continue;
        CHECK_EQ(renderer.hiddenByOptions(client.entities().at(loanId)),
                 perspective == 0 || perspective == 3);

        f.visibility = net::InputHideForeignPetals;
        f.tick(client, 5, 1200);
        CHECK_EQ(client.entities().count(loanId) == 1, perspective == 1 || perspective == 2);
    }
}

TEST(visibility_settings_omit_foreign_equipment_and_restore_it_as_new_state) {
    Fixture f;
    WorldView client;
    const auto other = f.addPlayer("alice", {1100, 1000});
    f.world.get<PlayerAccount>(other).connection = 2;
    const auto petal = addOwnedPetal(f, other, {1120, 1000});
    const auto pet = addPet(f, other, {1100, 1060});
    const auto shot = addShot(f, pet, other, Team::Players, {1150, 1040});
    const auto own = addOwnedPetal(f, f.viewer, {1020, 1000});
    const auto wild = f.addMob({900, 1000});
    for (int i = 0; i < 30; ++i) {
        addPet(f, other, {1100.0, 1060.0 + i});
        addOwnedPetal(f, other, {1120.0, 1000.0 + i});
    }
    const auto present = [&](Entity e) { return client.entities().count(netIdOf(f.world, e)) == 1; };
    const auto fullBytes = f.tick(client, 1, 1000);
    CHECK(present(petal) && present(pet) && present(shot));
    f.visibility = net::InputHideForeignPetals;
    f.tick(client, 2, 1050);
    CHECK(!present(petal) && present(pet) && present(shot));
    f.visibility = net::InputHideForeignPets;
    f.tick(client, 3, 1100);
    CHECK(present(petal) && !present(pet) && !present(shot));
    f.visibility = net::kInputVisibilityMask;
    f.events.lightning({1050, 1000}, 100, Realm::Overworld, {{1060, 1000}}, false, pet);
    f.events.lightning({1050, 1000}, 100, Realm::Overworld, {{1060, 1000}}, false, wild);
    f.tick(client, 4, 1150);
    CHECK(!present(petal) && !present(pet) && !present(shot));
    CHECK(present(other) && present(own) && present(wild));
    CHECK_EQ(client.events().size(), 1u);

    f.view = ClientView{};
    WorldView fresh;
    f.events.clear();
    const auto hiddenBytes = f.tick(fresh, 5, 1200);
    CHECK(hiddenBytes * 2 < fullBytes);
    std::printf("visibility fixture initial snapshot: %zu -> %zu bytes\n", fullBytes, hiddenBytes);
    f.world.get<Transform>(pet).position.x = 1200;
    f.visibility = 0;
    f.tick(fresh, 6, 1250);
    CHECK_NEAR(fresh.entities().at(netIdOf(f.world, pet)).targetPosition.x, 1200, 1e-3);
}

TEST(catching_up_keeps_delta_pickup_and_damage_but_omits_old_lightning) {
    Fixture f;
    WorldView client;
    f.tick(client, 1, 1000);
    const auto mob = f.addMob({1100, 1000});
    const auto id = netIdOf(f.world, mob);
    f.keepTransientEffects = false;
    f.events.lightning({1100, 1000}, 80, Realm::Overworld, {{1110, 1000}});
    f.events.damage(id, 10, {1100, 1000}, Realm::Overworld, 0, f.viewer, 1);
    f.events.pickedUp(90000, netIdOf(f.world, f.viewer), {1100, 1000}, Realm::Overworld,
                      0, Rarity::Rare, 2, 1);
    f.tick(client, 2, 1050);
    CHECK_EQ(client.events().size(), 2u);
    CHECK(client.entities().count(id) == 1);
    CHECK(std::any_of(client.events().begin(), client.events().end(), [](const ViewEvent& event) {
        return event.kind == net::EventKind::PickedUp && event.pickupQuantity == 2;
    }));
    CHECK(std::any_of(client.events().begin(), client.events().end(), [](const ViewEvent& event) {
        return event.kind == net::EventKind::Damage && (event.flag & net::DamageByViewer);
    }));
}

TEST(a_splitter_halfs_petals_and_pets_are_the_viewers_own) {
    // The parked half is a second body on the viewer's connection. It is not
    // `viewer`, and what it owns must still never read as somebody else's.
    Fixture f;
    WorldView client;
    const Entity parked = f.addPlayer("bob", {1100, 1000});
    CHECK_EQ(f.world.get<PlayerAccount>(parked).connection,
             f.world.get<PlayerAccount>(f.viewer).connection);

    const Entity petal = addOwnedPetal(f, parked, {1120, 1000});
    const Entity pet = addPet(f, parked, {1100, 1060});
    const Entity shot = addShot(f, parked, parked, Team::Players, {1150, 1000});
    f.tick(client, 1, 1000.0);

    CHECK(!foreign(client, f.world, petal));
    CHECK(!foreign(client, f.world, pet));
    CHECK(!foreign(client, f.world, shot));
}

TEST(a_pets_shot_still_files_with_the_pets_after_the_pet_is_gone) {
    // A volley outlives the body that fired it. The player it credits is what
    // makes it somebody else's, and the shooter's handle alone -- dead or not
    // -- is what makes it a pet's.
    Fixture f;
    WorldView client;
    const Entity alice = f.addPlayer("alice", {1100, 1000});
    f.world.get<PlayerAccount>(alice).connection = 2;
    const Entity pet = addPet(f, alice, {1100, 1060});
    const Entity shot = addShot(f, pet, alice, Team::Players, {1150, 1040});
    f.world.destroy(pet);
    f.tick(client, 1, 1000.0);

    CHECK(foreign(client, f.world, shot));
    CHECK(petFlagged(client, f.world, shot));
}
TEST(drop_stack_quantity_round_trips_without_corrupting_following_entities) {
    Fixture f;
    const Entity drop=f.world.create();
    f.world.add<Transform>(drop,Transform{{1100,1000},0});
    f.world.add<NetId>(drop,NetId{f.ids.next()});
    f.world.add<DropItem>(drop);f.world.get<DropItem>(drop).quantity=300;
    f.world.add<Replicated>(drop,Replicated{net::EntityKind::Drop,0,2,Rarity::Super,0});
    const Entity mob=f.addMob({1200,1000});WorldView client;
    f.tick(client,1,1000);
    CHECK_EQ(client.entities().at(netIdOf(f.world,drop)).dropQuantity,std::uint32_t(300));
    CHECK_EQ(client.entities().at(netIdOf(f.world,mob)).typeIndex,std::uint16_t(7));
    f.world.get<DropItem>(drop).quantity=600;
    f.tick(client,2,1050);
    CHECK_EQ(client.entities().at(netIdOf(f.world,drop)).dropQuantity,std::uint32_t(600));
}
#include "client/net_client.h"
TEST(current_squad_updates_do_not_dismiss_another_squads_invite) {
    NetClient client;net::Connection connection(-1,1,"test");
    const auto deliver=[&](ByteWriter& w){ByteReader r(w.data(),w.size());client.onMessage(connection,r);CHECK(r.ok());};
    ByteWriter auth;auth.u8(static_cast<std::uint8_t>(net::ServerMessage::AuthResult));
    auth.u8(static_cast<std::uint8_t>(net::AuthStatus::Ok));auth.str("test-token");auth.str("player");auth.str("");deliver(auth);
    const auto squad=[&](const char* id){ByteWriter w;w.u8(static_cast<std::uint8_t>(net::ServerMessage::SquadUpdate));w.boolean(true);w.str(id);w.str("007");w.boolean(false);w.u8(0);deliver(w);};
    squad("old");
    ByteWriter invite;invite.u8(static_cast<std::uint8_t>(net::ServerMessage::SquadInviteReceived));invite.str("new-member");invite.u8(0);deliver(invite);
    CHECK(client.squadInvite().waiting);CHECK(client.squadInvite().justArrived);
    squad("old");CHECK(client.squadInvite().waiting);
    squad("new");CHECK(!client.squadInvite().waiting);
}
#include "client/ui/content_i18n.h"
#include "client/ui/i18n.h"
TEST(craft_attempts_and_material_cost_decode_and_accumulate) {
    NetClient client;net::Connection connection(-1,1,"test");
    const auto deliver=[&](ByteWriter& w){ByteReader r(w.data(),w.size());client.onMessage(connection,r);CHECK(r.ok());};
    ByteWriter auth;auth.u8(static_cast<std::uint8_t>(net::ServerMessage::AuthResult));auth.u8(0);auth.str("test-token");auth.str("player");auth.str("");deliver(auth);
    const auto craft = [&](bool success, std::uint16_t petal, Rarity resultRarity,
                           std::uint32_t tries, std::uint32_t spent) {
        ByteWriter w;
        w.u8(static_cast<std::uint8_t>(net::ServerMessage::CraftResult));
        w.boolean(success);
        w.u16(petal);
        w.u8(static_cast<std::uint8_t>(resultRarity));
        w.u32(success ? 2 : 0);
        w.u8(3);
        w.str("");
        w.u32(tries);
        w.u32(spent);
        deliver(w);
    };
    craft(true, 2, Rarity::Rare, 13, 37);
    CHECK_EQ(client.craftOutcome().crafted, 2);
    CHECK_EQ(client.craftOutcome().consumed, std::uint32_t(37));
    CHECK_EQ(client.craftAttemptCount(2, Rarity::Uncommon), std::uint64_t(13));
    craft(false, 2, Rarity::Uncommon, 7, 20);
    craft(true, 3, Rarity::Rare, 5, 15);
    craft(false, 2, Rarity::Rare, 3, 8);
    craft(false, 2, Rarity::Epic, 0, 0);
    CHECK_EQ(client.craftAttemptCount(2, Rarity::Uncommon), std::uint64_t(20));
    CHECK_EQ(client.craftAttemptCount(3, Rarity::Uncommon), std::uint64_t(5));
    CHECK_EQ(client.craftAttemptCount(2, Rarity::Rare), std::uint64_t(3));
    CHECK_EQ(client.craftAttemptCount(2, Rarity::Epic), std::uint64_t(0));
}
TEST(ported_petal_names_are_translated_in_inventory) {
    const auto old=ui::language();ui::setLanguage(ui::Language::Zh);
    CHECK_EQ(std::string(ui::petalNameTr("domino","Domino")),std::string("多米诺骨牌"));
    CHECK_EQ(std::string(ui::petalNameTr("nazar_amulet","Nazar Amulet")),std::string("纳扎尔护符"));
    ui::setLanguage(old);
}
#include "client/ui/chat_i18n.h"
TEST(petal_catalog_chinese_names_and_pterodactyl_copy_agree) {
    std::string error;
    if (!loadContent(testsupport::dataDir(), error)) { CHECK(false); return; }
    const auto old = ui::language();
    ui::setLanguage(ui::Language::Zh);
    for (std::uint16_t i = 0; i < content().petalCount(); ++i) {
        const auto& petal = content().petal(i);
        const std::string name = ui::petalNameZh(petal.id);
        CHECK(!name.empty());
        CHECK_EQ(ui::petalNameTr(petal.id, petal.name.c_str()), name);
    }
    const std::string id = "jurassic_pteranodon_egg";
    CHECK_EQ(std::string(ui::petalNameZh(id)), "赤帆翼龙蛋");
    CHECK_EQ(std::string(ui::petalDescTr(id, "")), "孵化出赤帆翼龙协助战斗。");
    CHECK_EQ(std::string(ui::mobNameTr("jurassic_pteranodon", "")), "赤帆翼龙");
    CHECK(std::string(ui::petalSearchAliases(id)).find("翼手龙蛋") != std::string::npos);
    CHECK_EQ(std::string(ui::petalNameZh("waterspout_spray")), "水雾弹");
    CHECK(ui::localizeChatText(
        "<b data-pickup='jurassic_pteranodon_egg' style=\"color: #ff00ff;\">An Apex Cindersail Pteranodon Egg has been collected by <span style=\"color: #00ff00;\">@tester</span>!</b>")
        .find("Apex 赤帆翼龙蛋") != std::string::npos);
    CHECK_EQ(std::string(ui::petalNameZh("amethyst")), "熔洞紫晶");
    CHECK_EQ(std::string(ui::petalNameZh("arctic_amethyst")), "霜脉紫晶");
    ui::setLanguage(ui::Language::En);
    CHECK_EQ(std::string(ui::petalNameTr(id, "Cindersail Pteranodon Egg")), "Cindersail Pteranodon Egg");
    for (const auto* key : {"amethyst", "arctic_amethyst"}) {
        const auto& cfg = content().petal(content().petalIndex(key));
        const std::string expected = cfg.id == "amethyst" ? "Cavern Amethyst" : "Frost Amethyst";
        CHECK_EQ(std::string(ui::petalNameTr(cfg.id, cfg.name.c_str())), expected);
    }
    ui::setLanguage(old);
}

TEST(craft_quantity_and_cost_are_translated_in_replayed_system_messages) {
    const auto old=ui::language();ui::setLanguage(ui::Language::Zh);
    const auto text=ui::localizeChatText("<b style=\"color: #2bffa3;\">A Super Rose has been crafted by <b style=\"color: #00ff00;\">@smith</b> [<b style=\"color: yellow;\">smith</b>]</b> (crafted x85, consumed x19996)");
    CHECK(text.find("crafted")==std::string::npos);CHECK(text.find("合成 ×85")!=std::string::npos);CHECK(text.find("消耗 ×19996")!=std::string::npos);
    ui::setLanguage(old);
}

TEST(magic_petal_names_are_localized_in_system_broadcasts_and_notifications) {
    std::string error;
    if (!loadContent(testsupport::dataDir(), error)) { CHECK(false); return; }
    const auto old = ui::language();
    ui::setLanguage(ui::Language::Zh);
    std::size_t checked = 0;
    for (std::uint16_t i = 0; i < content().petalCount(); ++i) {
        const auto& petal = content().petal(i);
        if (petal.id.rfind("magic_", 0) != 0) continue;
        ++checked;
        const std::string name = ui::petalNameTr(petal.id, petal.name.c_str());
        CHECK(name != petal.name);
        const std::string tag = "<b data-petal='" + petal.id + "'";
        const std::string subject = "Apex " + petal.name;
        for (const std::string_view verb : {" has been collected by ", " has been crafted by ", " has been forged by "}) {
            const std::string opening = verb == " has been collected by " ? "<b data-pickup='" + petal.id + "'" : tag;
            const auto message = opening + " style=\"color: #ff00ff;\">An " + subject +
                std::string(verb) + "<span style=\"color: #00ff00;\">@tester</span>!</b>";
            const auto shown = ui::localizeChatText(message);
            CHECK(shown.find("Apex " + name) != std::string::npos);
            CHECK(shown.find("@tester") != std::string::npos);
        }
        const std::string trader = "测试 在沙漠商人处抽到了 " + tag + ">" + subject + "</b>。";
        CHECK_EQ(ui::localizeChatText(trader), "测试 在沙漠商人处抽到了 " + tag + ">Apex " + name + "</b>。");
        const auto feed = ui::localizeNotificationText(
            "An " + subject + " has been crafted by @tester (crafted x1)", petal.id);
        CHECK(feed.find("Apex " + name) != std::string::npos);
    }
    CHECK(checked >= 123);
    CHECK_EQ(std::string(ui::petalNameTr("magic_void_zodiac", "Magic Zodiac")), std::string("星宿轮"));
    const std::string oldPickup = "<b style=\"color: #ff00ff;\">An Apex Ether Wisp has been collected by @tester!</b>";
    CHECK(ui::localizeChatText(oldPickup).find("Apex 空灵气缕") != std::string::npos);
    CHECK(ui::localizeChatText(
        "<b data-pickup='magic_air' style=\"color: #29292f;\">The Devine Ether Wisp has been collected by @tester!</b>")
        .find("宇宙 空灵气缕") != std::string::npos);
    ui::setLanguage(ui::Language::En);
    CHECK_EQ(ui::localizeChatText(oldPickup), oldPickup);
    ui::setLanguage(old);
}

TEST(wild_lightning_visible_endpoint_survives_offscreen_source) {
    Fixture f;
    WorldView client;
    const auto wild = f.addMob({10000, 1000}, Rarity::Apex, 9000);
    f.events.lightning({10000,1000}, 9300, Realm::Overworld, {{1000,1000}}, false, wild);
    f.tick(client, 1, 1000);
    CHECK_EQ(client.events().size(), 1u);
    if (client.events().empty()) return;
    CHECK_EQ(client.events()[0].points.size(), 1u);
    CHECK_EQ(client.events()[0].flag & net::LightningForeign, 0);
    CHECK_EQ(client.events()[0].flag & net::LightningFromPet, 0);
}

TEST(fluid_motion_bodyless_radius_delta_updates_same_network_entity) {
 Fixture f;WorldView client;
 const Entity e=f.world.create();f.world.add<Transform>(e,Transform{{1050,1000},0});
 GroundEffect field{GroundEffectKind::AcidSpill,f.viewer,24,10};f.world.add<GroundEffect>(e,field);
 f.world.add<NetId>(e,NetId{f.ids.next()});Replicated rep;rep.kind=net::EntityKind::Effect;rep.typeIndex=static_cast<std::uint16_t>(GroundEffectKind::AcidSpill);f.world.add<Replicated>(e,rep);
 const auto id=netIdOf(f.world,e);f.tick(client,1,1000);CHECK_NEAR(client.entities().at(id).radius,24,.05);
 for(int tick=2;tick<=6;++tick){const double radius=24+16*(tick-1);f.world.get<GroundEffect>(e).radius=radius;f.tick(client,tick,1000+tick*50);CHECK_NEAR(client.entities().at(id).radius,radius,.05);}
 CHECK_EQ(client.entities().count(id),1);
}


TEST(feedback_8635_owner_luck_delta_is_atomic_and_retained_when_unchanged) {
    Fixture f;
    auto& mods = f.world.add<PlayerModifiers>(f.viewer);
    mods.luck = 1.25;
    WorldView client;
    f.tick(client, 1, 1000);
    CHECK_NEAR(client.self().luck, 1.25, 1e-12);
    const auto stable = f.tick(client, 2, 1050);
    mods.luck = 2.75;
    const auto changed = f.tick(client, 3, 1100);
    CHECK_EQ(changed, stable + 8);
    CHECK_NEAR(client.self().luck, 2.75, 1e-12);
    CHECK_EQ(f.tick(client, 4, 1150), stable);
    CHECK_NEAR(client.self().luck, 2.75, 1e-12);
    mods.luck = 4.5;
    ByteWriter out;
    Replicator::Frame frame;
    frame.tick = 5; frame.nowMillis = 1200; frame.events = &f.events;
    f.replicator.build(f.world, f.viewer, f.view, frame, out);
    ByteReader truncated(out.data(), out.size() - 1);
    CHECK_EQ(truncated.u8(), static_cast<std::uint8_t>(net::ServerMessage::Snapshot));
    CHECK(!client.applySnapshot(truncated));
    CHECK_NEAR(client.self().luck, 2.75, 1e-12);
    ByteReader complete(out.data(), out.size()); complete.u8();
    CHECK(client.applySnapshot(complete));
    CHECK_NEAR(client.self().luck, 4.5, 1e-12);
    mods.luck = std::nan("");
    f.tick(client, 6, 1250);
    CHECK_NEAR(client.self().luck, 1.0, 1e-12);
}

#include "server/systems/loot.h"
TEST(feedback_10826_pickup_radius_delta) {
    Fixture f;
    auto& mods = f.world.add<PlayerModifiers>(f.viewer);
    mods.magnetism = 1000;
    WorldView c;
    f.tick(c,1,1000);
    const auto base = lootPickupReach(f.world.tryGet<Body>(f.viewer),0);
    CHECK_NEAR(c.self().pickupReach,base+1000,0.01);
    const auto stable = f.tick(c,2,1050);
    mods.magnetism=1500;
    CHECK_EQ(f.tick(c,3,1100),stable+4);
    CHECK_NEAR(c.self().pickupReach,base+1500,0.01);
    CHECK_EQ(f.tick(c,4,1150),stable);
    mods.magnetism=0;
    f.tick(c,5,1200);
    CHECK_NEAR(c.self().pickupReach,base,0.01);
}

#include "client/minimap.h"
TEST(feedback_10826_two_axes_pickup_map) {
    for(auto extent : {Vec2{40000,20000}, Vec2{20000,40000}, Vec2{30000,30000}})
    for(double radius : {50.,1050.,1550.,3190.}) {
        auto fit=minimapFit(extent,630);
        const auto at=fit.toBox({300,500});
        CHECK_NEAR(fit.toBox({300+radius,500}).x-at.x,radius*fit.scale,1e-6);
        CHECK_NEAR(fit.toBox({300,500+radius}).y-at.y,radius*fit.scale,1e-6);
    }
}

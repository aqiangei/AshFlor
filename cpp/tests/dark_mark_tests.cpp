#include "server/systems/dungeons.h"
#include "test.h"
#include "test_data.h"
#include "server_harness.h"
#include "server/systems/petals.h"
#include "shared/game/dark_mark.h"

using namespace flix;
using Peer = testsupport::GameServerPeer;
namespace {
struct MarkFixture {
    GameServer server;
    net::Connection caster{-1, 81, "127.0.0.1"};
    net::Dialer victimDialer;
    net::Connection* victim = nullptr;
    Entity owner = NULL_ENTITY, target = NULL_ENTITY;
    bool ready = false;
    MarkFixture() {
        ServerConfig config;
        config.port = 47889; config.botCount = 0;
        config.dataDir = testsupport::dataDir();
        config.databasePath = testsupport::tempDir("dark-mark") + "/inventory.json";
        std::string error;
        ready = server.start(config, error);
        CHECK(ready);
        if (!ready) return;
        join(caster);
        victim = Peer::acceptLoopback(server, victimDialer, config.port);
        CHECK(victim != nullptr);
        if (!victim) { ready = false; return; }
        join(*victim, true);
        Query<PlayerTag, PlayerAccount> players{server.world()};
        players.each([&](Entity e, PlayerTag&, PlayerAccount& a) {
            if (a.connection == 81) owner = e;
            if (a.connection == victim->id()) target = e;
        });
        CHECK(owner != NULL_ENTITY); CHECK(target != NULL_ENTITY);
        ready = owner && target;
        if (!ready) return;
        for (const Entity e : {owner, target}) server.world().get<PlayerProgress>(e).level = 20;
        Peer::markClock(server, 1000000);
    }
    void send(net::Connection& connection, ByteWriter& w) {
        ByteReader reader(w.data(), w.size()); server.onMessage(connection, reader); CHECK(reader.ok());
    }
    void refreshTarget() {
        Peer::flushCommands(server);
        target = NULL_ENTITY;
        Query<PlayerTag, PlayerAccount> players{server.world()};
        players.each([&](Entity e, PlayerTag&, PlayerAccount& account) {
            if (account.connection == victim->id()) target = e;
        });
        CHECK(target != NULL_ENTITY);
    }
    void command(net::ClientMessage action) {
        ByteWriter request;
        request.u8(static_cast<std::uint8_t>(action));
        send(*victim, request);
    }
    void join(net::Connection& connection, bool accepted = false) {
        if (!accepted) server.onConnect(connection);
        ByteWriter hello; hello.u8(static_cast<std::uint8_t>(net::ClientMessage::Hello));
        hello.u16(net::kProtocolVersion); hello.u32(content().contentHash()); send(connection, hello);
        ByteWriter guest; guest.u8(static_cast<std::uint8_t>(net::ClientMessage::RegisterGuest)); send(connection, guest);
        enterGarden(connection);
    }
    void enterGarden(net::Connection& connection) {
        ByteWriter join; join.u8(static_cast<std::uint8_t>(net::ClientMessage::JoinGame));
        join.u16(1280); join.u16(720); join.str("garden:spawn"); join.str("Mark QA"); join.boolean(false); send(connection, join);
    }
    void kill() {
        server.world().get<Health>(target).current = 0;
        server.world().ensure<Dead>(target);
        Peer::reportDeaths(server);
    }
    void returnCommand() {
        ByteWriter w; w.u8(static_cast<std::uint8_t>(net::ClientMessage::Chat)); w.str("/mark-return"); send(*victim, w);
    }
};
}

TEST(dark_mark_normal_transports_revives_returns_and_preserves_progress) {
    MarkFixture f; if (!f.ready) return;
    auto& w = f.server.world();
    const Transform before = w.get<Transform>(f.target);
    const auto stars = w.get<PlayerProgress>(f.target).stars;
    CHECK(!Peer::canMark(f.server, f.target, f.owner, Rarity::Apex));
    f.kill();
    CHECK(Peer::applyMark(f.server, f.target, f.owner, Rarity::Unique));
    CHECK(isStanding(w, f.target));
    CHECK(f.server.worldMaps().forRealm(w.get<Transform>(f.target).realm)->biome() == "hel");
    CHECK_NEAR(w.get<TeleporterState>(f.target).markHoldUntilMillis, 0, 0);
    CHECK_EQ(w.get<PlayerProgress>(f.target).stars, stars);
    CHECK_NEAR(w.get<Health>(f.target).current, w.get<Health>(f.target).max, 0);
    f.returnCommand();
    CHECK(w.get<Transform>(f.target).realm == before.realm);
    CHECK(distanceSq(w.get<Transform>(f.target).position, before.position) < 1);
    f.kill();
    CHECK(!Peer::applyMark(f.server, f.target, f.owner, Rarity::Apex));
    Peer::markClock(f.server, 1300000);
    CHECK(Peer::canMark(f.server, f.target, f.owner, Rarity::Apex));
}

TEST(dark_mark_hyper_transports_without_imprisonment) {
    // The legacy H tier still teleports without an Apex hold.
    MarkFixture f; if (!f.ready) return;
    auto& w = f.server.world(); const Transform before = w.get<Transform>(f.target);
    f.kill(); CHECK(Peer::applyMark(f.server, f.target, f.owner, Rarity::Apex));
    CHECK_NEAR(w.get<TeleporterState>(f.target).markHoldUntilMillis, 0, 0);
    CHECK(w.get<Transform>(f.target).realm != before.realm);
    f.returnCommand();
    CHECK(w.get<Transform>(f.target).realm == before.realm);
    Peer::markClock(f.server, 1300000); f.kill();
    CHECK(Peer::applyMark(f.server, f.target, f.owner, Rarity::Apex));
    const Realm hel = w.get<Transform>(f.target).realm;
    Peer::markTeleport(f.server, f.target, before.realm, before.position);
    CHECK(w.get<Transform>(f.target).realm == before.realm);
    CHECK(hel != before.realm);
}

TEST(mark_transport_tells_only_the_victim_the_casters_public_name) {
    using namespace testsupport;
    Harness h("mark-notice-name", [](const std::string& path) {
        seedUser(path, "markerlogin", "password7");
        seedUser(path, "markedlogin", "password7");
    }, dataDir(), 0);
    NetClient caster, victim;
    if (!h.ready || !loginAs(h, caster, "markerlogin", "password7") ||
        !loginAs(h, victim, "markedlogin", "password7")) {
        CHECK(false);
        return;
    }
    caster.joinGame(1280, 720, "garden:spawn", "Amber Star", false);
    victim.joinGame(1280, 720, "garden:spawn", "Fern Sky", false);
    if (!h.stepUntil({&caster, &victim}, [&] {
        return caster.status() == NetClient::Status::Playing &&
               victim.status() == NetClient::Status::Playing;
    })) {
        CHECK(false);
        return;
    }
    auto& world = h.server.world();
    const auto owner = bodyNamed(world, "Amber Star");
    const auto target = bodyNamed(world, "Fern Sky");
    CHECK(owner != NULL_ENTITY && target != NULL_ENTITY);
    if (owner == NULL_ENTITY || target == NULL_ENTITY) return;
    for (const auto entity : {owner, target}) world.get<PlayerProgress>(entity).level = 20;
    const auto previousVictimChat = victim.chat().size();
    const auto previousCasterChat = caster.chat().size();
    world.get<Health>(target).current = 0;
    world.ensure<Dead>(target);
    Peer::reportDeaths(h.server);
    CHECK(Peer::applyMark(h.server, target, owner, Rarity::Unique));
    const auto received = [](const NetClient& client, std::size_t after) {
        return std::any_of(client.chat().begin() + after, client.chat().end(), [](const auto& line) {
            return line.text.find("Amber Star") != std::string::npos &&
                   line.text.find("/mark-return") != std::string::npos;
        });
    };
    CHECK(h.stepUntil({&caster, &victim}, [&] { return received(victim, previousVictimChat); }, 20));
    CHECK(!received(caster, previousCasterChat));
    for (auto i = previousVictimChat; i < victim.chat().size(); ++i)
        CHECK(victim.chat()[i].text.find("markerlogin") == std::string::npos);
}

TEST(apex_and_unique_marks_hold_all_destinations_for_their_wall_clock_duration) {
    struct Variant {
        const char* petal;
        const char* map;
        double chargeMillis;
    };
    const Variant variants[] = {
        {"dark_mark", "hel", 2000.0},
        {"void_mark", "hel", 2000.0},
        {"void_void_mark", "veil_void", 2000.0},
        {"arctic_frozen_mark", "veil_arctic", 500.0},
    };
    for (const auto rarity : {Rarity::Ascendant, Rarity::Zenith})
    for (const auto& variant : variants) {
        const double deadline = rarity == Rarity::Zenith ? 2360000.0 : 2030000.0;
        MarkFixture f;
        if (!f.ready) return;
        auto& w = f.server.world();
        auto& petals = Peer::markPetals(f.server);
        CommandBuffer commands{w};
        const auto index = content().petalIndex(variant.petal);
        auto& slot = w.get<Loadout>(f.owner).slots[0];
        slot.configIndex = index;
        slot.rarity = rarity;
        petals.run(w, content(), 1000000, 0, commands);
        petals.run(w, content(), 1021000, 0, commands);
        Entity mark = NULL_ENTITY;
        for (const Entity e : w.get<Loadout>(f.owner).spawned) {
            if (w.get<PetalInstance>(e).configIndex == index) mark = e;
        }
        CHECK(mark != NULL_ENTITY);
        if (!mark) continue;

        f.kill();
        const Transform dismissedFrom = w.get<Transform>(f.owner);
        w.get<Transform>(f.target).position = dismissedFrom.position;
        w.get<Transform>(mark).position = dismissedFrom.position;
        w.get<PlayerInput>(f.owner).current.flags = net::InputAttack;
        Peer::markClock(f.server, 1021000);
        petals.run(w, content(), 1021000, 0, commands);
        CHECK_EQ(w.get<PetalInstance>(mark).markTarget, f.target);
        const double landingTime = 1021000 + variant.chargeMillis;
        CHECK_NEAR(w.get<PetalInstance>(mark).markReadyAtMillis, landingTime, 0);
        Peer::markClock(f.server, landingTime);
        Peer::markWallClock(f.server, 2000000);
        petals.run(w, content(), landingTime, 0, commands);
        CHECK(isStanding(w, f.target));
        const Realm destination = w.get<Transform>(f.target).realm;
        const auto* map = f.server.worldMaps().forRealm(destination);
        CHECK(map && map->id() == variant.map);
        const auto* pads = w.tryGet<TeleporterState>(f.target);
        CHECK(pads != nullptr);
        if (!pads) continue;
        CHECK_NEAR(pads->markHoldUntilMillis, deadline, 0);

        Peer::markClock(f.server, landingTime + (deadline - 2000000.0) - 1);
        Peer::markWallClock(f.server, deadline - 1);
        f.returnCommand();
        Peer::markTeleport(f.server, f.target, dismissedFrom.realm, dismissedFrom.position);
        CHECK(w.get<Transform>(f.target).realm == destination);

        f.kill();
        if (rarity == Rarity::Zenith) {
            // Isolate the hold from map restrictions after the five-minute immunity.
            auto& at = w.get<Transform>(f.target);
            const auto saved = at;
            at = dismissedFrom;
            CHECK(!Peer::canMark(f.server, f.target, f.owner, Rarity::Ascendant));
            at = saved;
        }
        f.command(net::ClientMessage::Respawn);
        f.refreshTarget();
        CHECK(isStanding(w, f.target));
        CHECK(w.get<Transform>(f.target).realm == destination);

        f.command(net::ClientMessage::LeaveGame);
        f.enterGarden(*f.victim);
        f.refreshTarget();
        CHECK(w.get<Transform>(f.target).realm == destination);
        CHECK_NEAR(w.get<TeleporterState>(f.target).markHoldUntilMillis, deadline, 0);
        f.returnCommand();
        CHECK(w.get<Transform>(f.target).realm == destination);

        Peer::markWallClock(f.server, deadline);
        f.returnCommand();
        CHECK(w.get<Transform>(f.target).realm == dismissedFrom.realm);
        CHECK(distanceSq(w.get<Transform>(f.target).position, dismissedFrom.position) < 1);
    }
}

TEST(void_mark_can_target_a_corpse_near_the_flower_and_return_immediately) {
    MarkFixture f;
    if (!f.ready) return;
    auto& w = f.server.world();
    auto& petals = Peer::markPetals(f.server);
    CommandBuffer commands{w};
    const auto index = content().petalIndex("void_mark");
    auto& slot = w.get<Loadout>(f.owner).slots[0];
    slot.configIndex = index;
    slot.rarity = Rarity::Unique;
    petals.run(w, content(), 1000000, 0, commands);
    petals.run(w, content(), 1021000, 0, commands);
    Entity mark = NULL_ENTITY;
    for (Entity entity : w.get<Loadout>(f.owner).spawned) {
        if (w.get<PetalInstance>(entity).configIndex == index) mark = entity;
    }
    CHECK(mark != NULL_ENTITY);
    if (!mark) return;
    f.kill();
    const Transform before = w.get<Transform>(f.owner);
    w.get<Transform>(f.target).position = before.position;
    w.get<Transform>(mark).position = before.position + Vec2{100, 0};
    w.get<PlayerInput>(f.owner).current.flags = net::InputAttack | net::InputDefend;
    Peer::markClock(f.server, 1021000);
    petals.run(w, content(), 1021000, 0, commands);
    CHECK_EQ(w.get<PetalInstance>(mark).markTarget, f.target);
    const double ready = 1021000 + darkMarkDelayMillis(Rarity::Unique);
    Peer::markClock(f.server, ready);
    petals.run(w, content(), ready, 0, commands);
    CHECK(isStanding(w, f.target));
    const auto* destination = f.server.worldMaps().forRealm(w.get<Transform>(f.target).realm);
    CHECK(destination && destination->id() == "hel");
    f.returnCommand();
    CHECK_EQ(w.get<Transform>(f.target).realm, before.realm);
}

TEST(dark_mark_ignores_equipment_tier_and_checks_level_realm_and_dungeon) {
    MarkFixture f; if (!f.ready) return;
    auto& w = f.server.world(); f.kill();
    for (int slot : {0, kLoadoutActiveSlots}) {
        auto& equipped = w.get<Loadout>(f.target).slots[slot];
        equipped = {content().petalIndex("rose"), Rarity::Ascendant};
        CHECK(Peer::canMark(f.server, f.target, f.owner, Rarity::Common));
        equipped = {};
    }
    w.get<PlayerProgress>(f.target).level = 19;
    CHECK(!Peer::canMark(f.server, f.target, f.owner, Rarity::Apex));
    w.get<PlayerProgress>(f.target).level = 20;
    const Realm original = w.get<Transform>(f.target).realm;
    w.get<Transform>(f.target).realm = Realm::Arena;
    CHECK(!Peer::canMark(f.server, f.target, f.owner, Rarity::Apex));
    bool found = false; const Realm dungeon = f.server.worldMaps().realmOfId("swarm", found); CHECK(found);
    w.get<Transform>(f.target).realm = dungeon; w.get<Transform>(f.owner).realm = dungeon;
    CHECK(!Peer::canMark(f.server, f.target, f.owner, Rarity::Apex));
    w.get<Transform>(f.target).realm = original; w.get<Transform>(f.owner).realm = original;
    CHECK(Peer::canMark(f.server, f.target, f.owner, Rarity::Apex));
}

TEST(dark_mark_real_petal_arms_once_and_cancels_on_revival) {
    MarkFixture f; if (!f.ready) return;
    auto& w = f.server.world(); CommandBuffer commands{w};
    auto& petals = Peer::markPetals(f.server);
    auto& slot = w.get<Loadout>(f.owner).slots[0];
    slot.configIndex = content().petalIndex("dark_mark"); slot.rarity = Rarity::Apex;
    petals.run(w, content(), 1000000, 0, commands);
    petals.run(w, content(), 1021000, 0, commands);
    Entity mark = NULL_ENTITY;
    for (const auto e : w.get<Loadout>(f.owner).spawned) {
        if (w.get<PetalInstance>(e).configIndex == content().petalIndex("dark_mark")) mark = e;
    }
    CHECK(mark != NULL_ENTITY); if (!mark) return;
    f.kill(); w.get<Transform>(f.target).position = w.get<Transform>(mark).position;
    w.get<PlayerInput>(f.owner).current.flags = 1;
    Peer::markClock(f.server, 1021000); petals.run(w, content(), 1021000, 0, commands);
    CHECK(w.get<PetalInstance>(mark).markTarget == f.target);
    const Vec2 parked = w.get<Transform>(mark).position;
    w.get<Transform>(f.owner).position.x += 500;
    petals.run(w, content(), 1022000, 0.016, commands);
    CHECK(distanceSq(w.get<Transform>(mark).position, parked) < 1e-8);
    w.get<Health>(f.target).current = w.get<Health>(f.target).max; w.remove<Dead>(f.target);
    petals.run(w, content(), 1023000, 0, commands);
    CHECK_NEAR(w.get<Health>(mark).current, 0, 0);
    CHECK(w.get<Transform>(f.target).realm == Realm::Overworld);
}
TEST(arctic_frozen_mark_charges_and_transports_through_the_live_petal) {
    MarkFixture f;
    if (!f.ready) return;
    auto& w = f.server.world();
    CommandBuffer commands{w};
    auto& petals = Peer::markPetals(f.server);
    auto& slot = w.get<Loadout>(f.owner).slots[0];
    const auto index = content().petalIndex("arctic_frozen_mark");
    CHECK(index != kInvalidIndex);
    slot.configIndex = index;
    slot.rarity = Rarity::Common;
    petals.run(w, content(), 1000000, 0, commands);
    petals.run(w, content(), 1021000, 0, commands);
    Entity mark = NULL_ENTITY;
    for (const auto e : w.get<Loadout>(f.owner).spawned) {
        if (w.get<PetalInstance>(e).configIndex == index) mark = e;
    }
    CHECK(mark != NULL_ENTITY);
    if (!mark) return;
    const auto originalRealm = w.get<Transform>(f.target).realm;
    f.kill();
    w.get<Transform>(f.target).position = w.get<Transform>(mark).position;
    w.get<PlayerInput>(f.owner).current.flags = net::InputAttack;
    Peer::markClock(f.server, 1021000);
    petals.run(w, content(), 1021000, 0, commands);
    CHECK(w.get<PetalInstance>(mark).markTarget == f.target);
    CHECK_NEAR(w.get<PetalInstance>(mark).markReadyAtMillis, 1141000.0, 0);
    Peer::markClock(f.server, 1140999);
    petals.run(w, content(), 1140999, 0, commands);
    CHECK(w.has<Dead>(f.target));
    Peer::markClock(f.server, 1141000);
    petals.run(w, content(), 1141000, 0, commands);
    CHECK(isStanding(w, f.target));
    const auto* destination = f.server.worldMaps().forRealm(w.get<Transform>(f.target).realm);
    CHECK(destination && destination->id() == "veil_arctic");
    f.returnCommand();
    CHECK(w.get<Transform>(f.target).realm == originalRealm);
}

namespace {
Entity equipRescueTestMark(MarkFixture& f, const char* id, CommandBuffer& commands, Rarity rarity = Rarity::Rare) {
    auto& w = f.server.world();
    auto& petals = Peer::markPetals(f.server);
    const auto index = content().petalIndex(id);
    auto& slot = w.get<Loadout>(f.owner).slots[0];
    slot.configIndex = index;
    slot.rarity = rarity;
    petals.run(w, content(), 1000000, 0, commands);
    petals.run(w, content(), 1021000, 0, commands);
    for (const Entity e : w.get<Loadout>(f.owner).spawned) {
        if (w.get<PetalInstance>(e).configIndex == index) return e;
    }
    return NULL_ENTITY;
}

void startRescueBeforeMark(MarkFixture& f, CommandBuffer& commands) {
    auto& w = f.server.world();
    f.kill();
    w.get<Transform>(f.target) = w.get<Transform>(f.owner);
    Peer::rescueNearby(f.server, 1021000);
    w.get<PlayerInput>(f.owner).current.flags = net::InputAttack;
    Peer::markClock(f.server, 1021500);
    Peer::markPetals(f.server).run(w, content(), 1021500, 0, commands);
    Peer::rescueNearby(f.server, 1021500);
}
}

TEST(mark_capture_accepts_either_anchor_at_90_only_while_attacking) {
    bool byPetal = false;
    for (const auto id : {"dark_mark", "void_mark", "void_void_mark", "arctic_frozen_mark"}) {
        MarkFixture f;
        if (!f.ready) return;
        auto& w = f.server.world();
        CommandBuffer commands{w};
        const auto mark = equipRescueTestMark(f, id, commands);
        CHECK(mark != NULL_ENTITY);
        if (!mark) return;
        f.kill();
        const auto origin = w.get<Transform>(f.owner);
        w.get<Transform>(f.target) = origin;
        auto tick = [&](double offset, bool attack, double time) {
            w.get<Transform>(mark).position = origin.position + Vec2{byPetal ? -150.0 : 150.0, 0};
            w.get<Transform>(f.target).position = origin.position + Vec2{byPetal ? -150.0-offset : -offset, 0};
            w.get<PlayerInput>(f.owner).current.flags = attack ? net::InputAttack : 0;
            Peer::markClock(f.server, time);
            Peer::markPetals(f.server).run(w, content(), time, 0, commands);
            return w.get<PetalInstance>(mark).markTarget;
        };
        CHECK(tick(75, false, 1021100) == NULL_ENTITY);
        CHECK(tick(91, true, 1021150) == NULL_ENTITY);
        CHECK(tick(90, true, 1021200) == f.target);
        CHECK(distanceSq(w.get<Transform>(mark).position, w.get<Transform>(f.target).position) < 1e-8);
        byPetal = !byPetal;
    }
}

TEST(mark_capture_chooses_closest_eligible_corpse_and_never_switches_mid_charge) {
    MarkFixture f;
    if (!f.ready) return;
    auto& w = f.server.world();
    net::Connection other{-1, 83, "127.0.0.3"};
    f.join(other);
    Entity closer = NULL_ENTITY;
    Query<PlayerAccount>{w}.each([&](Entity e, PlayerAccount& a) {
        if (a.connection == other.id()) closer = e;
    });
    CHECK(closer != NULL_ENTITY);
    if (!closer) return;
    w.get<PlayerProgress>(closer).level = 20;
    CommandBuffer commands{w};
    const Entity mark = equipRescueTestMark(f, "dark_mark", commands);
    CHECK(mark != NULL_ENTITY);
    if (!mark) return;
    f.kill();
    w.get<Health>(closer).current = 0;
    w.ensure<Dead>(closer);
    const Transform origin = w.get<Transform>(f.owner);
    w.get<Transform>(mark).position = origin.position + Vec2{150, 0};
    w.get<Transform>(f.target) = w.get<Transform>(closer) = origin;
    w.get<Transform>(f.target).position.x -= 40;
    w.get<Transform>(closer).position.x -= 10;
    w.get<PlayerInput>(f.owner).current.flags = net::InputAttack;
    auto tick = [&](double time) {
        Peer::markClock(f.server, time);
        Peer::markPetals(f.server).run(w, content(), time, 0, commands);
    };
    tick(1021100);
    CHECK(w.get<PetalInstance>(mark).markTarget == closer);
    const auto ready = w.get<PetalInstance>(mark).markReadyAtMillis;
    w.get<Transform>(f.target) = origin;
    tick(1021200);
    CHECK(w.get<PetalInstance>(mark).markTarget == closer);
    CHECK_EQ(w.get<PetalInstance>(mark).markReadyAtMillis, ready);
    w.get<Transform>(closer).position.x -= 60;
    tick(1021300);
    CHECK_NEAR(w.get<Health>(mark).current, 0, 0);
    CHECK(w.has<Dead>(f.target));
}

TEST(placed_marks_take_priority_over_their_casters_nearby_rescue) {
    const std::pair<const char*, const char*> variants[] = {
        {"dark_mark", "hel"}, {"void_mark", "hel"},
        {"void_void_mark", "veil_void"}, {"arctic_frozen_mark", "veil_arctic"}
    };
    for (const auto& [id, destination] : variants) {
        MarkFixture f;
        if (!f.ready) return;
        auto& w = f.server.world();
        CommandBuffer commands{w};
        const Entity mark = equipRescueTestMark(f, id, commands);
        CHECK(mark != NULL_ENTITY);
        if (!mark) return;
        w.get<Loadout>(f.target).slots[kLoadoutActiveSlots] = {
            content().petalIndex("rose"), Rarity::Admin};
        startRescueBeforeMark(f, commands);
        CHECK_EQ(w.get<PetalInstance>(mark).markTarget, f.target);
        const double ready = w.get<PetalInstance>(mark).markReadyAtMillis;
        CHECK(ready > 1025000);
        Peer::rescueNearby(f.server, 1025000);
        CHECK(w.has<Dead>(f.target));
        Peer::markClock(f.server, ready);
        Peer::markPetals(f.server).run(w, content(), ready, 0, commands);
        CHECK(isStanding(w, f.target));
        const auto* map = f.server.worldMaps().forRealm(w.get<Transform>(f.target).realm);
        CHECK(map && map->id() == destination);
    }
}

TEST(active_mark_blocks_passive_rescue_even_on_reload_but_reserve_and_other_helpers_work) {
    for (int scenario = 0; scenario < 3; ++scenario) {
        MarkFixture f;
        if (!f.ready) return;
        auto& w = f.server.world();
        CommandBuffer commands{w};
        const Entity mark = equipRescueTestMark(f, "dark_mark", commands);
        CHECK(mark != NULL_ENTITY);
        if (!mark) return;
        const Realm origin = w.get<Transform>(f.owner).realm;
        net::Connection helper{-1, 83, "127.0.0.3"};
        if (scenario == 0) {
            f.kill();
            w.get<Transform>(f.target) = w.get<Transform>(f.owner);
        } else {
            startRescueBeforeMark(f, commands);
            CHECK_EQ(w.get<PetalInstance>(mark).markTarget, f.target);
            if (scenario == 1) {
                w.get<Health>(mark).current = 0;
            } else {
                f.join(helper);
                Entity rescuer = NULL_ENTITY;
                Query<PlayerAccount>{w}.each([&](Entity e, PlayerAccount& a) {
                    if (a.connection == helper.id()) rescuer = e;
                });
                CHECK(rescuer != NULL_ENTITY);
                if (rescuer == NULL_ENTITY) return;
                w.get<Transform>(rescuer) = w.get<Transform>(f.target);
            }
        }
        Peer::rescueNearby(f.server, 1022000);
        Peer::rescueNearby(f.server, 1024999);
        CHECK(w.has<Dead>(f.target));
        Peer::rescueNearby(f.server, 1025000);
        if (scenario != 2) {
            CHECK(w.has<Dead>(f.target));
            auto& slots = w.get<Loadout>(f.owner).slots;
            std::swap(slots[0], slots[kLoadoutActiveSlots]);
            Peer::rescueNearby(f.server, 1026000);
            Peer::rescueNearby(f.server, 1028999);
            CHECK(w.has<Dead>(f.target));
            Peer::rescueNearby(f.server, 1029000);
        }
        CHECK(isStanding(w, f.target));
        CHECK(w.get<Transform>(f.target).realm == origin);
    }
}

TEST(one_mark_does_not_passively_revive_other_nearby_corpses) {
    MarkFixture f;
    if (!f.ready) return;
    auto& w = f.server.world();
    net::Connection other{-1, 83, "127.0.0.3"};
    f.join(other);
    Entity bystander = NULL_ENTITY;
    Query<PlayerAccount>{w}.each([&](Entity e, PlayerAccount& a) {
        if (a.connection == other.id()) bystander = e;
    });
    CHECK(bystander != NULL_ENTITY);
    if (!bystander) return;
    CommandBuffer commands{w};
    const Entity mark = equipRescueTestMark(f, "dark_mark", commands);
    CHECK(mark != NULL_ENTITY);
    if (!mark) return;
    w.get<Health>(bystander).current = 0;
    w.ensure<Dead>(bystander);
    w.get<Transform>(bystander) = w.get<Transform>(f.owner);
    startRescueBeforeMark(f, commands);
    const auto marked = w.get<PetalInstance>(mark).markTarget;
    CHECK(marked == f.target || marked == bystander);
    Peer::rescueNearby(f.server, 1025000);
    CHECK(w.has<Dead>(f.target));
    CHECK(w.has<Dead>(bystander));
}

TEST(marks_transport_from_prestige_and_return_to_the_same_tier) {
    const struct { const char* id; const char* destination; Rarity rarity; } cases[] = {
        {"arctic_frozen_mark", "veil_arctic", Rarity::Rare},
        {"arctic_frozen_mark", "veil_arctic", Rarity::Ascendant},
        {"arctic_frozen_mark", "veil_arctic", Rarity::Zenith},
        {"dark_mark", "hel", Rarity::Rare},
        {"void_mark", "hel", Rarity::Ascendant},
        {"void_void_mark", "veil_void", Rarity::Zenith},
    };
    for (const auto& [id, expected, rarity] : cases)
    for (const int level : {1, 2, 3}) {
        MarkFixture f;
        if (!f.ready) return;
        auto& w = f.server.world();
        CommandBuffer commands{w};
        const Entity mark = equipRescueTestMark(f, id, commands, rarity);
        CHECK(mark != NULL_ENTITY);
        if (!mark) return;

        auto& owner = w.get<Transform>(f.owner);
        bool found = false;
        const Realm realm = f.server.worldMaps().prestigeRealm(owner.realm, found, level);
        CHECK(found);
        if (!found) return;
        owner.realm = realm;
        w.get<Transform>(f.target) = owner;
        w.get<Transform>(mark) = owner;

        startRescueBeforeMark(f, commands);
        CHECK_EQ(w.get<PetalInstance>(mark).markTarget, f.target);
        const double ready = 1021500 + (std::string_view(id) == "arctic_frozen_mark"
            ? frozenMarkDelayMillis(rarity) : darkMarkDelayMillis(rarity));
        CHECK_NEAR(w.get<PetalInstance>(mark).markReadyAtMillis, ready, 0);
        if (ready > 1024500) {
            Peer::rescueNearby(f.server, 1024500);
            CHECK(w.has<Dead>(f.target));
        }
        w.get<PlayerInput>(f.owner).current.flags = 0;
        Peer::markClock(f.server, ready);
        Peer::markWallClock(f.server, 2000000);
        Peer::markPetals(f.server).run(w, content(), ready, 0, commands);
        CHECK(isStanding(w, f.target));
        const Realm landed = w.get<Transform>(f.target).realm;
        const auto* destination = f.server.worldMaps().forRealm(landed);
        const bool hel = std::string_view(expected) == "hel";
        CHECK(destination && (hel ? destination->biome() : destination->id()) == expected);
        CHECK(destination && destination->prestigeLevel() == (hel ? level : 0));
        const int hold = rarity == Rarity::Zenith ? 360 : rarity == Rarity::Ascendant ? 30 : 0;
        if (hold) {
            Peer::markWallClock(f.server, 2000000 + hold * 1000 - 1);
            f.returnCommand();
            CHECK(w.get<Transform>(f.target).realm == landed);
            Peer::markWallClock(f.server, 2000000 + hold * 1000);
        }
        f.returnCommand();
        CHECK(w.get<Transform>(f.target).realm == realm);
    }
}

TEST(corruption_account_lock_vetoes_rescues_and_survives_database_reload) {
    MarkFixture f;
    if (!f.ready) return;
    auto& w=f.server.world();
    auto& db=Peer::authorityDb(f.server);
    static std::int64_t now;
    now=db.nowMillis();
    db.setClock([]{ return now; });
    const auto id=w.get<PlayerAccount>(f.target).userId;
    w.get<Transform>(f.owner).position=w.get<Transform>(f.target).position;
    auto& v=w.get<PlayerVisuals>(f.target);
    v.apexCorruption=v.equippedCorruption=true;
    w.get<Health>(f.target).current=0;
    w.add<Dead>(f.target,Dead{f.owner});
    CHECK(!Peer::canMark(f.server,f.target,f.owner,Rarity::Zenith));
    Peer::reportDeaths(f.server);
    auto& petals=Peer::markPetals(f.server);
    CHECK(petals.revivalBlocked(f.target));
    CHECK(!Peer::applyMark(f.server,f.target,f.owner,Rarity::Zenith));
    Peer::rescueNearby(f.server,1000000);
    Peer::rescueNearby(f.server,1004000);
    CHECK(w.has<Dead>(f.target));
    Peer::rescueDungeons(f.server).waveRevived(f.target);
    CHECK(w.has<Dead>(f.target));
    CHECK(db.save());
    Database reopened;
    std::string error;
    CHECK(reopened.load(testsupport::tempDir("dark-mark") + "/inventory.json",error));
    const auto* record=reopened.findProgress(id);
    CHECK(record != nullptr);
    if (record) CHECK_EQ(record->extra["corruptionDeathUntil"].asDouble(),now+15000.0);
    now+=15000;
    Peer::markClock(f.server,1015000);
    CHECK(!petals.revivalBlocked(f.target));
    CHECK(Peer::canMark(f.server,f.target,f.owner,Rarity::Zenith));
    Peer::rescueDungeons(f.server).waveRevived(f.target);
    CHECK(!w.has<Dead>(f.target));
}

TEST(mark_split_return_respects_hold_and_independent_routes) {
    MarkFixture f; if (!f.ready) return;
    auto& w = f.server.world();
    const auto origin = w.get<Transform>(f.target);
    Peer::markWallClock(f.server, 1000000);
    f.kill();
    CHECK(Peer::applyMark(f.server, f.target, f.owner, Rarity::Ascendant));
    const auto destination = w.get<Transform>(f.target).realm;
    const auto until = w.get<TeleporterState>(f.target).markHoldUntilMillis;
    CHECK(until > 1000000);
    w.get<TeleporterState>(f.target).pad = 47;
    const Entity clone = Peer::splitMarked(f.server, f.target);
    CHECK(clone != NULL_ENTITY);
    if (!clone) return;
    const auto* copy = w.tryGet<TeleporterState>(clone);
    CHECK(copy && copy->markReturnAvailable && copy->markHoldUntilMillis == until);
    CHECK(copy && copy->pad != 47);
    Peer::switchMarked(f.server, f.target);
    f.returnCommand();
    CHECK(w.get<Transform>(clone).realm == destination);
    Peer::markWallClock(f.server, until + 1);
    f.returnCommand();
    CHECK(w.get<Transform>(clone).realm == origin.realm);
    CHECK(w.get<Transform>(f.target).realm == destination);
    Peer::switchMarked(f.server, clone);
    f.returnCommand();
    CHECK(w.get<Transform>(f.target).realm == origin.realm);
    CHECK(!w.get<TeleporterState>(f.target).markReturnAvailable);
    CHECK(!w.has<TeleporterState>(clone) || !w.get<TeleporterState>(clone).markReturnAvailable);
}

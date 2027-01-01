#include "test.h"
#include "server/respawn_guard.h"
#include "server_harness.h"

using namespace flix;

TEST(respawn_guard_irregular_play_location_and_rescue) {
    RespawnGuard guard;
    std::string message;
    for (int i = 0; i < 30; ++i) {
        const double now = 30000 * i;
        guard.death("normal", Realm::Overworld, {}, now, now);
        CHECK(!guard.blocked("normal", now + (i % 2 ? 1600 : 4600), message));
        guard.death("moving", Realm::Overworld, {i * 500.0, 0}, now, now);
        CHECK(!guard.blocked("moving", now + 100, message));
        guard.death("rescued", Realm::Overworld, {}, now, now);
        guard.clear("rescued");
        CHECK(!guard.blocked("rescued", now + 20, message));
        guard.death("travel", i % 2 ? Realm::Overworld : static_cast<Realm>(3), {}, now, now);
        CHECK(!guard.blocked("travel", now + 50, message));
    }
}

TEST(respawn_guard_cooldown_duplicates_and_continuous_retries) {
    RespawnGuard guard;
    std::string msg;
    for (int i = 0; i < 5; ++i) {
        const double now = 50000 * i;
        guard.death("a", Realm::Overworld, {}, now, now + 15000);
        for (int j = 0; j < 50; ++j)
            CHECK_EQ(guard.blocked("a", now + 18000 + j, msg), i == 4);
    }
    CHECK(!msg.empty());
    const auto answer = msg.substr(msg.find("/rv "), 8);
    CHECK(!guard.confirm("b", 219000, answer));
    CHECK(!guard.confirm("a", 219000, "/rv 0000"));
    for (int i = 1; i <= 240; ++i)
        CHECK(guard.blocked("a", 218000 + 1000 * i, msg));
    CHECK(!guard.blocked("a", 490000, msg));
    CHECK(!guard.confirm("a", 490001, answer));
}

static void runRespawnCheck(bool reconnect) {
    using namespace flix::testsupport;
    Harness h("respawn-check", {}, dataDir(), 0);
    if (!h.ready) { CHECK(false); return; }
    NetClient player, peer;
    CHECK(loginNew(h, player, "runner", "hunter2!"));
    CHECK(loginNew(h, peer, "viewer", "hunter2!"));
    player.joinGame(1280, 720, {}, "runner");
    peer.joinGame(1280, 720, {}, "viewer");
    CHECK(h.stepUntil({&player, &peer}, [&] {
        return player.status() == NetClient::Status::Playing && peer.status() == NetClient::Status::Playing;
    }));
    auto& world = h.server.world();
    Vec2 point{};
    for (int i = 0; i < 5; ++i) {
        Entity e = NULL_ENTITY;
        Query<PlayerTag, PlayerAccount> bodies{world};
        bodies.each([&](Entity body, PlayerTag&, PlayerAccount& a) {
            if (a.username == "runner" && !world.has<Dead>(body)) e = body;
        });
        if (e == NULL_ENTITY) { CHECK(false); return; }
        if (!i) point = world.get<Transform>(e).position;
        world.get<Transform>(e).position = point;
        world.get<Health>(e).current = 0;
        world.add<Dead>(e, Dead{NULL_ENTITY});
        CHECK(h.stepUntil({&player, &peer}, [&] { return player.dead(); }));
        player.requestRespawn();
        if (i < 4) CHECK(h.stepUntil({&player, &peer}, [&] { return !player.dead(); }, 12));
    }
    CHECK(h.stepUntil({&player, &peer}, [&] { return sawText(player, "/rv "); }, 10));
    CHECK(player.dead());
    CHECK(!sawText(peer, "/rv "));
    auto text = transcript(player);
    const auto at = text.rfind("/rv ");
    if (at == std::string::npos) return;
    const auto answer = text.substr(at, 8);
    player.sendChat("/rv 0000");
    player.requestRespawn();
    h.step(24, {&player, &peer});
    CHECK(player.dead());
    if (!reconnect) {
        player.sendChat(answer);
        h.step(3, {&player, &peer});
        CHECK(player.dead());
        CHECK(!sawText(peer, answer));
        player.requestRespawn();
        CHECK(h.stepUntil({&player, &peer}, [&] { return !player.dead(); }, 12));
        return;
    }
    player.leaveGame();
    h.step(5, {&player, &peer});
    player.joinGame(1280, 720, {}, "runner");
    h.step(5, {&player, &peer});
    CHECK(player.status() == NetClient::Status::LoggedIn);
    CHECK(!player.joinPending());
    player.disconnect();
    h.step(10, {&peer});
    NetClient fresh;
    CHECK(loginAs(h, fresh, "runner", "hunter2!"));
    fresh.joinGame(1280, 720, {}, "runner");
    h.step(6, {&fresh, &peer});
    CHECK(fresh.status() == NetClient::Status::LoggedIn);
    CHECK(!fresh.joinPending());
    fresh.sendChat(answer);
    h.step(5, {&fresh, &peer});
    CHECK(!sawText(peer, answer));
    fresh.joinGame(1280, 720, {}, "runner");
    CHECK(h.stepUntil({&fresh, &peer}, [&] { return fresh.status() == NetClient::Status::Playing; }, 12));
}

TEST(respawn_guard_real_deaths_private_confirmation) {
    runRespawnCheck(false);
}

TEST(respawn_guard_lobby_and_fresh_login_cannot_bypass) {
    runRespawnCheck(true);
}

static bool returnTrip(RespawnGuard& guard, double now, double step = 100, double strength = 1,
                       double offset = 0, double span = 1000) {
    guard.loss("split", Realm::Overworld, {}, {span, 0}, now);
    bool prompt = false;
    for (int i = 1; i <= 20; ++i) {
        const double y = offset * std::sin(i * 0.15708);
        prompt |= guard.walk("split", Realm::Overworld, 1, {50.0 * i, y}, strength, 0, now + i * step);
    }
    return prompt;
}

TEST(respawn_guard_split_nearby_push_switch_warp_and_manual_variation) {
    for (int scenario = 0; scenario < 7; ++scenario) {
        RespawnGuard g;
        for (int i = 0; i < 12; ++i) {
            const double t = i * 30000.0;
            if (scenario == 0) CHECK(!returnTrip(g, t, 100, 1, 0, 25));
            if (scenario == 1) CHECK(!returnTrip(g, t, 100, 0));
            if (scenario == 2) CHECK(!returnTrip(g, t, i % 2 ? 100 : 160));
            if (scenario == 3) CHECK(!returnTrip(g, t, 100, 1, i % 2 ? 120 : 0));
            if (scenario >= 4) {
                g.loss("split", Realm::Overworld, {}, {1000, 0}, t);
                CHECK(!g.walk("split", Realm::Overworld, 1, {50, 0}, 1, 0, t + 10));
                CHECK(!g.walk("split", scenario == 4 ? static_cast<Realm>(3) : Realm::Overworld,
                              scenario == 5 ? 2 : 1, {scenario == 6 ? 950.0 : 100.0, 0}, 1, 0, t + 20));
                CHECK(!g.tracking("split"));
            }
        }
    }
}

TEST(respawn_guard_split_private_grace_and_release) {
    for (bool answer : {true, false}) {
        RespawnGuard g;
        for (int i = 0; i < 5; ++i) CHECK_EQ(returnTrip(g, i * 30000.0), i == 4);
        std::string message;
        g.clear("split");
        CHECK(g.blocked("split", 122000, message));
        CHECK(!g.pause("split", 180000));
        CHECK(!g.pause("other", 190000));
        const auto at = message.find("/rv ");
        CHECK(at != std::string::npos);
        if (at == std::string::npos) return;
        const auto code = message.substr(at, 8);
        if (answer) {
            CHECK(g.confirm("split", 123000, code));
            CHECK(!g.confirm("split", 124000, code));
            CHECK(!g.pause("split", 190000));
        } else {
            CHECK(g.pause("split", 182000));
            CHECK(g.blocked("split", 182000, message));
            CHECK(!g.blocked("split", 310000, message));
        }
    }
}

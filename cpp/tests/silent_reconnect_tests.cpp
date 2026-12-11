#include "test.h"
#include "server_harness.h"
#include <thread>

using namespace flix;
using namespace flix::testsupport;

#ifndef RECONNECT_BASELINE
namespace flix { struct SilentConnectionTestPeer {
    static void expire(NetClient& client) {
        client.checkConnectionHealth(renderClockMillis() + client.kConnectionSilenceMillis + 1);
    }
    static double pending(const NetClient& client) { return client.unansweredPingSinceMillis_; }
}; }
#endif

TEST(feedback_8512_silent_open_socket_recovers_session_and_allows_a_fresh_join) {
    Harness h("silent-reconnect", [](const std::string& path) {
        seedUser(path, "rtrfixture", "password7");
    }, dataDir(), 0);
    CHECK(h.ready); if (!h.ready) return;
    NetClient client;
    CHECK(loginAs(h, client, "rtrfixture", "password7"));
    client.joinGame(900, 720, {}, "rtrfixture");
    CHECK(h.stepUntil({&client}, [&] { return client.status() == NetClient::Status::Playing; }));
    const auto token = client.sessionToken();
    h.step(10, {&client}); client.poll();
    // Keep TCP open but stop stepping the server: it cannot answer Leave,
    // Ready or Ping. No transport-disconnect event is injected.
    client.leaveGame();
    client.joinGame(900, 720, {}, "rtrfixture");
    client.sendPing(); client.poll();
    CHECK(client.joinPending());
#ifndef RECONNECT_BASELINE
    SilentConnectionTestPeer::expire(client);
#else
    const double until = renderClockMillis() + 31000;
    while (renderClockMillis() < until) {
        client.poll();
        client.sendPing();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
#endif
    CHECK(client.status() == NetClient::Status::Failed);
    CHECK(client.reconnecting());
    CHECK(!client.joinPending());
    if (client.status() != NetClient::Status::Failed) return;
    CHECK(h.stepUntil({&client}, [&] { return client.status() == NetClient::Status::Ready; }, 3000));
    // The normal App resume path, without a page reload or a new NetClient.
    client.resumeSession(token);
    CHECK(h.stepUntil({&client}, [&] { return client.status() == NetClient::Status::LoggedIn; }));
    client.joinGame(900, 720, {}, "rtrfixture");
    CHECK(h.stepUntil({&client}, [&] { return client.status() == NetClient::Status::Playing; }));
    CHECK(!client.joinPending());
    int bodies = 0;
    Query<PlayerTag, PlayerAccount>{h.server.world()}.each([&](Entity, PlayerTag&, PlayerAccount& p) {
        bodies += p.username == "rtrfixture";
    });
    CHECK_EQ(bodies, 1);
}

#ifndef RECONNECT_BASELINE
TEST(feedback_8512_healthy_heartbeats_ack_and_new_outbound_pings_do_not_extend_the_deadline) {
    Harness h("heartbeat-ack", [](const std::string& path) {
        seedUser(path, "pingfixture", "password7");
    }, dataDir(), 0);
    CHECK(h.ready); if (!h.ready) return;
    NetClient client;
    CHECK(loginAs(h, client, "pingfixture", "password7"));
    client.sendPing();
    CHECK(h.stepUntil({&client}, [&] { return SilentConnectionTestPeer::pending(client) < 0; }));
    CHECK(client.status() == NetClient::Status::LoggedIn);
    client.sendPing();
    const double pending = SilentConnectionTestPeer::pending(client);
    client.sendPing();
    CHECK_NEAR(SilentConnectionTestPeer::pending(client), pending, 1e-12);
    client.disconnect();
    CHECK(!client.reconnecting());
}

TEST(feedback_8512_stalled_handshake_has_a_bounded_retry) {
    Harness h("silent-handshake", {}, dataDir(), 0);
    CHECK(h.ready); if (!h.ready) return;
    NetClient client;
    CHECK(client.connect("127.0.0.1", h.port));
    for (int i = 0; i < 10; ++i) client.poll();
    CHECK(client.status() == NetClient::Status::Connecting || client.status() == NetClient::Status::Handshaking);
    SilentConnectionTestPeer::expire(client);
    CHECK(client.status() == NetClient::Status::Failed);
    CHECK(client.reconnecting());
}
#endif

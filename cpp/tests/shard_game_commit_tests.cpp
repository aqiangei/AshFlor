#include "test.h"
#include "server_harness.h"
using namespace flix;
using namespace flix::testsupport;

TEST(account_transfer_requires_source_password_before_freezing_and_recovers_by_receipt) {
    Harness h("transfer-source-password");
    auto& db = GameServerPeer::authorityDb(h.server);
    db.setPasswordCost(4);
    const auto created = db.createUser("TransferSource", "example-password");
    CHECK(created.account != nullptr);
    if (!created.account) return;
    const auto id = created.account->id;
    db.progress(id).stars = 123;
    const auto token = db.createSession(id, "TransferSource");
    Json request = Json::object();
    request["action"] = "account-transfer-prepare";
    request["receipt"] = std::string(64, 'a');
    request["username"] = "TransferTarget";
    request["realm"] = "2";
    const auto prepare = [&](const std::string& session) {
        return GameServerPeer::transfer(h.server, session, request);
    };
    CHECK_EQ(prepare(token)["error"].asString(), "source_credentials_required");
    request["sourceUsername"] = "TransferSource";
    request["sourcePassword"] = "wrong-password";
    CHECK_EQ(prepare(token)["error"].asString(), "source_credentials_required");
    CHECK(db.storedTable("accountTransferUsers")[id].isNull());
    request["sourcePassword"] = "example-password";
    for(int n=0;n<512;++n) {
        auto& r=db.rawTable("accountTransferOutgoing")[std::to_string(n)];
        r["state"]=n%2?"cancelled":"transferred";
        r["sourceDeleted"]=true;
    }
    CHECK_EQ(prepare(token)["state"].asString(), "frozen");
    request.erase("sourceUsername");
    request.erase("sourcePassword");
    CHECK_EQ(prepare("")["state"].asString(), "frozen");
}

TEST(account_transfer_active_receipts_do_not_exhaust_import_bytes) {
    Harness h("transfer-import-bytes");
    CHECK(h.ready);
    if (!h.ready) return;
    auto& db = GameServerPeer::authorityDb(h.server);
    db.setPasswordCost(4);
    auto& incoming = db.rawTable("accountTransferIncoming");
    for(int n=0;n<512;++n) incoming[std::to_string(n)]["state"]="active";
    incoming["old-active"]["state"] = "active";
    incoming["old-active"]["bytes"] = 32 * 1024 * 1024;
    incoming["pending"]["state"] = "staged";
    incoming["pending"]["bytes"] = 32 * 1024 * 1024;

    Json request = Json::object();
    request["action"] = "account-transfer-stage";
    request["operation"] = std::string(64, 'b');
    request["username"] = "TransferTarget";
    request["password"] = "example-password";
    request["expiresAt"] = static_cast<long long>(db.nowMillis() + 90000);
    request["progress"] = Json::object();
    request["codes"] = Json::object();
    CHECK_EQ(GameServerPeer::transfer(h.server, "", request)["error"].asString(), "transfer_capacity");
    db.rawTable("accountTransferIncoming")["pending"]["state"] = "active";
    CHECK(GameServerPeer::transfer(h.server, "", request)["ok"].asBool());
    CHECK_EQ(db.storedTable("accountTransferIncoming")["old-active"]["state"].asString(), "active");
    CHECK_EQ(db.storedTable("accountTransferIncoming")[std::string(64, 'b')]["state"].asString(), "staged");
}

TEST(shard_game_stop_waits_for_async_release_after_final_save) {
    bool released=false;int releaseCalls=0;
    Harness h("shard-stop-release",{},dataDir(),0,[&](ServerConfig& cfg){
        cfg.authoritySnapshot="{}";
        cfg.authorityCommit=[](const std::string&){return Database::CommitOutcome::Committed;};
        cfg.authorityDeltaCommit=[](const Json&){return Database::CommitOutcome::Committed;};
        cfg.authorityReleaseAsync=[&](const std::vector<std::string>&){
            ++releaseCalls;Json result=Json::object();result[released?"ok":"pending"]=true;return result;
        };
    });
    CHECK(h.ready);if(!h.ready)return;
    h.server.stop();CHECK(h.server.step());CHECK(releaseCalls>0);
    released=true;CHECK(!h.server.step());h.server.shutdown();CHECK_EQ(h.server.exitCode(),0);
}

TEST(shard_game_async_identity_and_grant_wait_without_stopping_simulation) {
    bool lookupReady=false,grantReady=false;int lookups=0,grants=0;
    Harness h("shard-auth-async",{},dataDir(),0,[&](ServerConfig& cfg){
        cfg.authoritySnapshot="{}";
        cfg.authorityCommit=[](const std::string&){return Database::CommitOutcome::Committed;};
        cfg.authorityDeltaCommit=[](const Json&){return Database::CommitOutcome::Committed;};
        cfg.authorityAuth=[&](const Json& input){
            Json reply=Json::object();reply["ok"]=true;
            if(input["action"].asString()=="lookup") {
                ++lookups;if(!lookupReady){reply["pending"]=true;return reply;}
                reply["found"]=true;reply["identityKey"]="AsyncLogin";
                reply["identity"]["id"]="async-login";reply["identity"]["username"]="AsyncLogin";
                reply["identity"]["password"]="test-password-123";reply["identity"]["isPlainText"]=true;
            } else if(input["action"].asString()=="acquireAsync") {
                ++grants;if(!grantReady){reply["pending"]=true;return reply;}
                reply["record"]["totalXP"]=99;reply["epoch"]=1;reply["revision"]=0;
            }
            return reply;
        };
    });
    CHECK(h.ready);if(!h.ready)return;
    NetClient client;CHECK(connectClient(h,client));client.requestLogin("AsyncLogin","test-password-123");
    h.step(8,{&client});CHECK(lookups>0);CHECK_EQ(grants,0);CHECK(client.status()!=NetClient::Status::LoggedIn);
    CHECK(h.server.step());lookupReady=true;h.step(8,{&client});CHECK(grants>0);CHECK(client.status()!=NetClient::Status::LoggedIn);
    CHECK(h.server.step());grantReady=true;
    CHECK(h.stepUntil({&client},[&]{return client.status()==NetClient::Status::LoggedIn;}));
    CHECK_EQ(client.profile().totalXp,99);
    h.server.stop();for(int i=0;i<30&&h.server.step();++i){}h.server.shutdown();CHECK_EQ(h.server.exitCode(),0);
}

TEST(shard_game_shutdown_reports_failure_when_release_is_not_confirmed) {
    Harness h("shard-release-failure",{},dataDir(),0,[&](ServerConfig& cfg){
        cfg.authoritySnapshot="{}";
        cfg.authorityCommit=[](const std::string&){return Database::CommitOutcome::Committed;};
        cfg.authorityReleaseUnused=[](const std::vector<std::string>&){return false;};
    });
    CHECK(h.ready);if(!h.ready)return;
    h.server.stop();h.server.shutdown();CHECK_EQ(h.server.exitCode(),1);
}

TEST(shard_game_direct_shutdown_never_claims_pending_delta_was_saved) {
    // Commit initialization and the handshake before stalling registration.
    auto outcome=Database::CommitOutcome::Committed;
    Harness h("shard-stop-pending",{},dataDir(),0,[&](ServerConfig& cfg){
        cfg.authoritySnapshot="{}";
        cfg.authorityCommit=[](const std::string&){return Database::CommitOutcome::Committed;};
        cfg.authorityDeltaCommit=[&](const Json&){return outcome;};
    });
    CHECK(h.ready);if(!h.ready)return;
    NetClient client;CHECK(connectClient(h,client));
    outcome=Database::CommitOutcome::Pending;
    client.requestRegister("pendingstop","test-password-123");h.step(6,{&client});
    h.server.shutdown();CHECK_EQ(h.server.exitCode(),1);
}

TEST(shard_game_async_commit_defers_auth_without_stopping_simulation) {
    auto outcome=Database::CommitOutcome::Committed;Json submitted;int calls=0;
    Harness h("shard-async",{},dataDir(),0,[&](ServerConfig& cfg){
        cfg.authoritySnapshot="{}";
        cfg.authorityCommit=[](const std::string&){return Database::CommitOutcome::Committed;};
        cfg.authorityDeltaCommit=[&](const Json& delta){++calls;submitted=delta;return outcome;};
    });
    CHECK(h.ready);if(!h.ready)return;
    NetClient client;CHECK(connectClient(h,client));
    calls=0;submitted=Json{};outcome=Database::CommitOutcome::Pending;
    client.requestRegister("asyncaccount","test-password-123");
    h.step(8,{&client});
    CHECK(calls>0);CHECK(client.status()!=NetClient::Status::LoggedIn);
    CHECK(h.server.step());
    outcome=Database::CommitOutcome::Committed;
    CHECK(h.stepUntil({&client},[&]{return client.status()==NetClient::Status::LoggedIn;}));
    CHECK(submitted["users"].isObject());
    h.server.stop();for(int i=0;i<20&&h.server.step();++i){}
    h.server.shutdown();
    CHECK_EQ(h.server.exitCode(),0);
}

TEST(shard_transport_snapshots_skip_commit_but_mixed_economic_batch_waits) {
    struct ServerSide : net::TransportHandler {
        net::Connection* socket = nullptr;
        int commits = 0;
        bool allow = true;
        void onConnect(net::Connection& c) override {
            socket = &c;
            c.setWriteGate([this](bool durable) {
                if (durable) ++commits;
                return allow;
            }, [](const std::byte* data, std::size_t size) {
                return size && static_cast<net::ServerMessage>(std::to_integer<std::uint8_t>(data[0]))
                    != net::ServerMessage::Snapshot;
            });
        }
        void onMessage(net::Connection&, ByteReader&) override {}
    } server;
    struct ClientSide : net::TransportHandler {
        int frames = 0;
        void onMessage(net::Connection&, ByteReader&) override { ++frames; }
    } client;
    net::Listener listener; std::string error;
    std::uint16_t port = 47920;
    for (; port < 47940; ++port) if (listener.start(port, error)) break;
    CHECK(port < 47940); if (port == 47940) return;
    net::Dialer dialer;
    CHECK(dialer.connect("127.0.0.1", port, error));
    for (int i=0;i<20 && !server.socket;++i) { listener.poll(server,1); dialer.poll(client,1); }
    CHECK(server.socket != nullptr); if (!server.socket) return;
    ByteWriter snapshot; snapshot.u8(static_cast<std::uint8_t>(net::ServerMessage::Snapshot));
    ByteWriter profile; profile.u8(static_cast<std::uint8_t>(net::ServerMessage::Profile));
    server.socket->send(snapshot); listener.flush();
    for(int i=0;i<10 && client.frames<1;++i) dialer.poll(client,1);
    CHECK_EQ(client.frames,1); CHECK_EQ(server.commits,0);
    server.socket->send(snapshot); server.socket->send(profile); listener.flush();
    for(int i=0;i<10 && client.frames<3;++i) dialer.poll(client,1);
    CHECK_EQ(client.frames,3); CHECK_EQ(server.commits,1);
    server.allow=false; server.socket->send(profile); listener.flush();
    for(int i=0;i<5;++i) dialer.poll(client,1);
    CHECK_EQ(client.frames,3); CHECK_EQ(server.commits,2);
}

TEST(shard_game_disabled_keeps_local_account_persistence) {
    Harness h("shard-disabled", {}, dataDir(), 0);
    CHECK(h.ready); if (!h.ready) return;
    NetClient client;
    CHECK(loginNew(h, client, "localaccount", "test-password-123"));
    h.server.shutdown();
    Database reloaded; std::string error;
    CHECK(reloaded.load(h.dbPath, error));
    CHECK(reloaded.findUser("localaccount") != nullptr);
    CHECK(!reloaded.authoritative());
}

TEST(shard_game_registration_is_committed_before_auth_success) {
    std::string committed;
    int calls = 0;
    Harness h("shard-commit", {}, dataDir(), 0, [&](ServerConfig& cfg) {
        cfg.authoritySnapshot = "{}";
        cfg.authorityCommit = [&](const std::string& text) {
            committed = text; ++calls; return Database::CommitOutcome::Committed;
        };
    });
    CHECK(h.ready); if (!h.ready) return;
    NetClient client;
    CHECK(loginNew(h, client, "shardcommit", "test-password-123"));
    const auto disk = Json::parseOrNull(committed);
    CHECK(disk["users"].isObject());
    CHECK(!disk["users"]["shardcommit"].isNull());
    CHECK(disk["sessions"].size() > 0);
    CHECK(calls > 0);
    h.server.shutdown();
}

TEST(shard_game_unknown_commit_never_emits_auth_success_or_shutdown_retry) {
    auto result = Database::CommitOutcome::Committed;
    int calls = 0;
    Harness h("shard-unknown", {}, dataDir(), 0, [&](ServerConfig& cfg) {
        cfg.authoritySnapshot = "{}";
        cfg.authorityCommit = [&](const std::string&) { ++calls; return result; };
    });
    CHECK(h.ready); if (!h.ready) return;
    NetClient client;
    CHECK(connectClient(h, client));
    result = Database::CommitOutcome::Unknown;
    const int before = calls;
    client.requestRegister("shardunknown", "test-password-123");
    h.step(8, {&client});
    CHECK(client.status() != NetClient::Status::LoggedIn);
    CHECK_EQ(calls, before + 1);
    CHECK(!h.server.step());
    h.server.shutdown();
    CHECK_EQ(calls, before + 1);
}

TEST(account_transfer_refunds_only_recovered_items_once_and_cancel_preserves_source) {
    Harness h("refund-transfer");
    auto& db = GameServerPeer::authorityDb(h.server);
    db.setPasswordCost(4);
    const auto account=db.createUser("RefundSource","example-password");
    CHECK(account.account);
    if(!account.account) return;
    const auto id=account.account->id;
    auto& player=db.progress(id);
    player.addItem(Rarity::Zenith,"petal_rose",1);
    player.addItem(Rarity::Ascendant,"petal_rose",9);
    player.addItem(Rarity::Apex,"petal_mjolnir",1);
    for(const auto* slot:{"zenith-garden:rose","garden:mjolnir","garden:leaf"}){
        auto& e=db.rawTable("hyperForges")[slot];
        e["owner"]=id;
        e["paid"]=std::string(slot)=="garden:mjolnir"?10:7;
    }
    const auto token=db.createSession(id,"RefundSource");
    Json req=Json::object();
    req["action"]="account-transfer-prepare";
    req["operation"]=std::string(64,'c');
    req["sourceUsername"]="RefundSource";
    req["sourcePassword"]="example-password";
    req["username"]="RefundTarget";
    req["realm"]="2";
    const auto call=[&]{return GameServerPeer::transfer(h.server,token,req);};
    const auto review=call();
    CHECK_EQ(review["error"].asString(),"transfer_forge_review");
    CHECK_EQ(review["apexLoss"].asInt(-1),0);
    CHECK_EQ(review["eternalLoss"].asInt(-1),0); // Missing leaf has no refund or loss.
    CHECK_EQ(review["apexRefund"].asInt(-1),7);
    CHECK_EQ(review["eternalRefund"].asInt(-1),10);
    CHECK_EQ(player.itemCount(Rarity::Zenith,"petal_rose"),1);
    req["releaseForgeClaims"]=true;
    for(int i=0;i<2;++i){
        const auto result=call();
        CHECK_EQ(result["state"].asString(),"frozen");
        const auto& bag=result["progress"]["inventory"];
        CHECK_EQ(bag["ascendant"]["petal_rose"].asInt(),16);
        CHECK_EQ(bag["unique"]["petal_fragment"].asInt(),10);
        CHECK_EQ(bag["unique"]["petal_leaf"].asInt(),0);
        CHECK_EQ(bag["zenith"]["petal_rose"].asInt(),0);
    }
    req["action"]="account-transfer-cancel";
    CHECK(call()["ok"].asBool());
    CHECK_EQ(db.progress(id).itemCount(Rarity::Zenith,"petal_rose"),1);
    CHECK_EQ(db.progress(id).itemCount(Rarity::Ascendant,"petal_rose"),9);
    CHECK_EQ(db.progress(id).itemCount(Rarity::Apex,"petal_mjolnir"),1);
    CHECK_EQ(db.storedTable("hyperForges")["zenith-garden:rose"]["owner"].asString(),id);
}

TEST(corruption_lock_keeps_absolute_expiry_across_transfer) {
    Harness h("corruption-transfer", {}, twoMapDataDir("corruption-transfer-maps"), 0);
    CHECK(h.ready);
    if (!h.ready) return;
    auto& db = GameServerPeer::authorityDb(h.server);
    db.setPasswordCost(4);
    const auto source = db.createUser("WardSource", "example-password");
    CHECK(source.account != nullptr);
    if (!source.account) return;
    const auto id = source.account->id;
    const double expiry = db.nowMillis() + 15000.0;
    db.progress(id).extra["corruptionDeathUntil"] = expiry;
    const auto token = db.createSession(id, "WardSource");
    Json req = Json::object();
    req["action"]="account-transfer-prepare";
    req["operation"]=std::string(64,'a');
    req["sourceUsername"]="WardSource";
    req["sourcePassword"]="example-password";
    req["username"]="WardTarget";
    req["realm"]="2";
    const auto frozen = GameServerPeer::transfer(h.server,token,req);
    CHECK_EQ(frozen["state"].asString(),"frozen");
    CHECK_EQ(frozen["progress"]["corruptionDeathUntil"].asDouble(), expiry);
    req["action"]="account-transfer-stage";
    req["password"]="example-password";
    req["expiresAt"]=static_cast<long long>(db.nowMillis()+90000);
    req["progress"]=frozen["progress"];
    req["codes"]=Json::object();
    CHECK(GameServerPeer::transfer(h.server,"",req)["ok"].asBool());
    const auto* target = db.findUser("WardTarget");
    CHECK(target != nullptr);
    if (target) CHECK_EQ(db.progress(target->id).extra["corruptionDeathUntil"].asDouble(), expiry);
}

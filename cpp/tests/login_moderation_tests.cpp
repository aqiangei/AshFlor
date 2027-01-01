#include "test.h"
#include "server_harness.h"
#include "server/moderation.h"

using namespace flix;
using namespace flix::testsupport;

TEST(login_moderation_saved_warning_and_ban_expiry) {
    Account a;
    auto& m = a.extra["loginModeration"];
    m["warningId"] = "test-id";
    m["warning"] = "测试警告";
    moderation::record(m, "warn", "fixture", 1000, "测试警告");
    m["until"] = 62000;
    m["reason"] = "test";
    auto saved = parseAccountRecord(accountRecordJson(a), "fixture");
    CHECK(moderation::state(saved)["warningId"].asString() == "test-id");
    CHECK(moderation::state(saved)["events"].size() == 1);
    CHECK(moderation::refusal(saved, 1000).find("2 分钟") != std::string::npos);
    CHECK(moderation::banned(saved, 61999));
    CHECK(!moderation::banned(saved, 62000));
    CHECK(moderation::refusal(saved, 62001).empty());
    saved.extra["loginModeration"]["until"] = -1;
    CHECK(moderation::banned(saved, 90000000000LL));
}

TEST(login_moderation_warning_resume_join_and_online_ban) {
    Harness h("mod-login", [](const std::string& path) {
        seedUser(path, "manager", "password7", true);
        seedUser(path, "helper", "password7", true, 3);
        seedUser(path, "visitor", "password7");
    });
    CHECK(h.ready);
    if (!h.ready) return;
    NetClient manager, helper, player, retry, again, denied, other;
    CHECK(loginAs(h, manager, "manager", "password7"));
    CHECK(loginAs(h, helper, "helper", "password7"));
    auto state = [&]() { return moderation::state(*h.server.database().findUser("visitor")); };
    CHECK(say(h, helper, "/admin ban visitor permanent invalid"));
    CHECK(say(h, manager, "/admin ban visitor 0 invalid"));
    CHECK(!state().contains("until"));
    CHECK(say(h, manager, "/admin warn visitor 请勿自动回位"));
    CHECK(say(h, manager, "/admin warn visitor duplicate"));
    CHECK(state()["events"].size() == 1);
    CHECK(say(h, manager, "/admin ban helper permanent invalid"));
    CHECK(!moderation::banned(*h.server.database().findUser("helper"), h.server.database().nowMillis()));
    CHECK(loginAs(h, player, "visitor", "password7"));
    CHECK(player.moderationMessage == "请勿自动回位");
    CHECK(!player.warningReceipt.empty());
    const auto realReceipt = player.warningReceipt;
    player.warningReceipt = "wrong";
    player.acknowledgeWarning();
    player.warningReceipt = realReceipt;
    player.joinGame(1920, 1080, {}, "Visitor");
    h.step(6, {&player});
    CHECK(player.status() == NetClient::Status::LoggedIn);
    CHECK(state().contains("warningId"));
    const std::string token = player.sessionToken();
    CHECK(connectClient(h, retry));
    retry.resumeSession(token);
    CHECK(h.stepUntil({&retry}, [&] { return retry.haveSession(); }));
    CHECK(retry.moderationMessage == "请勿自动回位");
    retry.acknowledgeWarning();
    CHECK(h.stepUntil({&retry}, [&] { return retry.warningReceipt.empty(); }));
    CHECK(retry.moderationMessage.empty());
    CHECK(!state().contains("warningId"));
    CHECK(state()["events"].size() == 2);
    CHECK(state()["events"][1]["kind"].asString() == "ack");
    CHECK(loginAs(h, again, "visitor", "password7"));
    CHECK(again.warningReceipt.empty());
    const std::string bannedToken = again.sessionToken();
    again.joinGame(1920, 1080, {}, "Visitor");
    CHECK(h.stepUntil({&again}, [&] { return again.status() == NetClient::Status::Playing; }));
    CHECK(say(h, manager, "/admin ban visitor 30 timed"));
    CHECK(h.stepUntil({&again}, [&] { return again.moderationBanned; }));
    CHECK(!again.haveSession());
    NetClient revoked;
    CHECK(connectClient(h, revoked));
    revoked.resumeSession(bannedToken);
    CHECK(h.stepUntil({&revoked}, [&] { return revoked.authAnswered; }));
    CHECK(!revoked.haveSession());
    CHECK(again.moderationMessage.find("timed") != std::string::npos);
    CHECK(connectClient(h, denied));
    denied.requestLogin("visitor", "password7");
    CHECK(h.stepUntil({&denied}, [&] { return denied.moderationBanned; }));
    CHECK(!denied.haveSession());
    NetClient badPassword;
    CHECK(connectClient(h, badPassword));
    badPassword.requestLogin("visitor", "wrongpassword");
    CHECK(h.stepUntil({&badPassword}, [&] { return badPassword.authAnswered; }));
    CHECK(!badPassword.moderationBanned);
    CHECK(badPassword.authStatus == net::AuthStatus::BadCredentials);
    CHECK(say(h, manager, "/admin unban visitor"));
    CHECK(say(h, manager, "/admin ban visitor permanent repeated"));
    CHECK(connectClient(h, other));
    other.requestLogin("visitor", "password7");
    CHECK(h.stepUntil({&other}, [&] { return other.moderationBanned; }));
    CHECK(other.moderationMessage.find("永久封禁") != std::string::npos);
    CHECK(say(h, manager, "/admin unban visitor"));
    CHECK(say(h, manager, "/admin warn visitor reminder"));
    other.requestLogin("visitor", "password7");
    CHECK(h.stepUntil({&other}, [&] { return other.haveSession(); }));
    CHECK(other.moderationMessage == "reminder");
    CHECK(say(h, manager, "/admin unwarn visitor"));
    CHECK(h.stepUntil({&other}, [&] { return other.warningReceipt.empty(); }));
    CHECK(say(h, manager, "/admin penalties visitor"));
    CHECK(sawText(manager, "unwarn"));
    CHECK(state()["events"].size() == 8);
    h.server.persistAll();
    Database saved;
    std::string error;
    CHECK(saved.load(h.dbPath, error));
    const auto* user = saved.findUser("visitor");
    CHECK(user != nullptr);
    if (user) {
        CHECK(moderation::state(*user)["events"].size() == 8);
        CHECK(!moderation::state(*user).contains("warningId"));
        CHECK(!moderation::banned(*user, saved.nowMillis()));
    }
}

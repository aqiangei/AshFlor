// The guild protocol and the notification feed, end to end over loopback.
//
// Both surfaces used to be drawn against structures nothing ever filled, so
// what these cover is specifically the round trip: a request leaves a client,
// the server changes the database, and every affected client is told.

#include "test.h"

#include <string>
#include <vector>

#include "server/guilds.h"
#include "server_harness.h"

using namespace flix;
using namespace flix::testsupport;

namespace {

// seedUser and loginAs are the harness's own (server_harness.h).

/// Notifications are stored as a JSON ARRAY, which is the one shape rawTable()
/// would destroy -- so the seed writes the table by hand, exactly as the
/// TypeScript build's database files carry it.
void seedNotifications(const std::string& path, int count) {
    Json feed = Json::array();
    for (int i = 0; i < count; ++i) {
        Json entry = Json::object();
        entry["id"] = Json("n" + std::to_string(i));
        entry["type"] = Json(i % 2 == 0 ? "apex_craft" : "star_code");
        entry["message"] = Json("notice " + std::to_string(i));
        // Ascending, so the newest is the LAST one written and a correct
        // server has to sort rather than echo the file's order.
        entry["timestamp"] = Json(1000.0 + i);
        feed.push(std::move(entry));
    }
    Json root;
    std::string error;
    if (!Json::parseFile(path, root, error)) root = Json::object();
    root["notifications"] = std::move(feed);
    root.writeFile(path, 2);
}

} // namespace

TEST(the_leaderboard_carries_the_account_count_beside_its_rows) {
    Harness h("board-count", [](const std::string& path) {
        seedUser(path, "one", "password7");
        seedUser(path, "two", "password7");
        seedUser(path, "three", "password7");
    });
    if (!h.ready) { CHECK(false); return; }

    NetClient client;
    CHECK(loginAs(h, client, "one", "password7"));
    client.requestLeaderboard();
    CHECK(h.stepUntil({&client}, [&] { return !client.leaderboard().empty(); }, 200));

    // The count is over every account, not over the rows that fit.
    CHECK_EQ(client.totalAccounts(), 3u);
    // The active-today figure is admin-only, and this account is not one.
    CHECK_EQ(client.dailyActiveUsers(), 0u);
}

TEST(the_level_leaderboard_shows_one_hundred_and_returns_rank_beyond_them) {
    Harness h("board-own-rank", [](const std::string& path) {
        seedUser(path, "reader", "password7");
        Database db;
        std::string error;
        if (!db.load(path, error)) return;
        db.setPasswordCost(4);
        for (int i = 0; i < 100; ++i) {
            auto created = db.createUser("larger" + std::to_string(i), "password7");
            if (!created.ok()) continue;
            auto& record = db.progress(created.account->id);
            record.totalXp = 900000 + i;
            record.extra["councilActiveSeconds"] = 100 + i;
        }
        db.markDirty();
        db.save();
    });
    CHECK(h.ready);
    if (!h.ready) return;
    NetClient client;
    CHECK(loginAs(h, client, "reader", "password7"));
    client.requestLeaderboard();
    CHECK(h.stepUntil({&client}, [&] { return !client.leaderboardPending(); }, 200));
    CHECK_EQ(client.leaderboard().size(), std::size_t{100});
    CHECK_EQ(client.leaderboard().front().name, "larger99");
    CHECK_EQ(client.leaderboard().back().name, "larger0");
    CHECK_EQ(client.ownLeaderboardRank(false, false), 101u);
    CHECK_EQ(client.ownLeaderboardRank(true, false), 101u);
    CHECK_EQ(client.ownLeaderboardRank(false, true), 0u);
}

TEST(guild_directory_is_ranked_and_supports_an_application_and_leader_review) {
    Harness h("guild-directory", [](const std::string& path) {
        seedUser(path, "leader", "password7");
        seedUser(path, "otherlead", "password7");
        seedUser(path, "applicant", "password7");
        Database db;
        std::string error;
        if (!db.load(path, error)) return;
        auto& high = db.rawTable("guilds")["HIGH"];
        high["name"] = "HIGH";
        high["leaderUsername"] = "leader";
        high["memberUsernames"].push("leader");
        high["applicationsOpen"] = true;
        auto& low = db.rawTable("guilds")["LOW"];
        low["name"] = "LOW";
        low["leaderUsername"] = "otherlead";
        low["memberUsernames"].push("otherlead");
        const auto* leader = std::as_const(db).findUser("leader");
        if (leader) db.progress(leader->id).totalXp = 100000;
        db.markDirty();
        db.save();
    });
    CHECK(h.ready);
    if (!h.ready) return;
    NetClient leader, applicant;
    CHECK(loginAs(h, leader, "leader", "password7"));
    CHECK(loginAs(h, applicant, "applicant", "password7"));
    applicant.requestGuildDirectory(0);
    CHECK(h.stepUntil({&leader, &applicant}, [&] { return applicant.guildDirectory().rows.size() == 2; }, 200));
    if (applicant.guildDirectory().rows.size() != 2) return;
    CHECK_EQ(applicant.guildDirectory().rows[0].tag, "HIGH");
    CHECK(applicant.guildDirectory().rows[0].open);
    CHECK(!applicant.guildDirectory().rows[1].open);
    applicant.requestGuildDirectory(0, "HIGH");
    CHECK(h.stepUntil({&leader, &applicant}, [&] { return applicant.guildDirectory().rows[0].applied; }, 200));
    CHECK(!applicant.guild().joined);
    leader.sendChat("/guild-review accept applicant");
    CHECK(h.stepUntil({&leader, &applicant}, [&] { return applicant.guild().joined; }, 200));
    CHECK_EQ(applicant.guild().tag, "HIGH");
}

TEST(friend_requests_are_mutual_and_blocking_stops_whispers_and_squad_invites) {
    Harness h("friend-block", [](const std::string& path) {
        seedUser(path, "sender", "password7");
        seedUser(path, "receiver", "password7");
        Database db;
        std::string error;
        if (!db.load(path, error)) return;
        const auto* account = std::as_const(db).findUser("receiver");
        if (!account) return;
        db.progress(account->id).addItem(Rarity::Rare, "petal_rose", 7);
        db.markDirty();
        db.save();
    });
    CHECK(h.ready);
    if (!h.ready) return;
    NetClient sender, receiver;
    CHECK(loginAs(h, sender, "sender", "password7"));
    CHECK(loginAs(h, receiver, "receiver", "password7"));
    const auto saw = [](const NetClient& client, const std::string& fragment) {
        return std::any_of(client.chat().begin(), client.chat().end(),
            [&](const ChatLine& line) { return line.text.find(fragment) != std::string::npos; });
    };
    sender.sendChat("/f add receiver");
    CHECK(h.stepUntil({&sender, &receiver}, [&] { return saw(receiver, "/friend accept sender"); }, 200));
    receiver.sendChat("/f accept sender");
    CHECK(h.stepUntil({&sender, &receiver}, [&] { return saw(receiver, "好友设置已更新"); }, 200));
    sender.sendChat("/friend profile receiver");
    CHECK(h.stepUntil({&sender, &receiver}, [&] { return saw(sender, "@receiver · Lv."); }, 200));
    sender.sendChat("/friend bag receiver");
    CHECK(h.stepUntil({&sender, &receiver}, [&] { return saw(sender, "尚未开放背包"); }, 200));
    CHECK(!saw(sender, "Rose ×7"));
    receiver.sendChat("/friend inventory on");
    CHECK(h.stepUntil({&sender, &receiver}, [&] { return saw(receiver, "已向好友开放背包"); }, 200));
    sender.sendChat("/friend bag receiver 2");
    CHECK(h.stepUntil({&sender, &receiver}, [&] { return saw(sender, "Rose ×7"); }, 200));
    receiver.sendChat("/block sender");
    CHECK(h.stepUntil({&sender, &receiver}, [&] { return saw(receiver, "已拉黑"); }, 200));
    sender.sendChat("/friend bag receiver");
    CHECK(h.stepUntil({&sender, &receiver}, [&] { return saw(sender, "只能查看好友资料"); }, 200));
    sender.sendChat("/w receiver should-not-arrive");
    CHECK(h.stepUntil({&sender, &receiver}, [&] { return saw(sender, "无法接收私聊"); }, 200));
    CHECK(!saw(receiver, "should-not-arrive"));
    sender.sendChat("/squad invite receiver");
    CHECK(h.stepUntil({&sender, &receiver}, [&] { return saw(sender, "无法接收组队邀请"); }, 200));
}

TEST(orb19_source_filter_commands_are_private_and_reversible) {
    Harness h("orb-filter", [](const std::string& path) {
        seedUser(path, "reader", "password7");
    });
    CHECK(h.ready);
    if (!h.ready) return;
    NetClient client;
    CHECK(loginAs(h, client, "reader", "password7"));
    const auto command = [&](const char* text, const char* reply) {
        client.sendChat(text);
        return h.stepUntil({&client}, [&] {
            return std::any_of(client.chat().begin(), client.chat().end(),
                [&](const ChatLine& line) { return line.text.find(reply) != std::string::npos; });
        }, 200);
    };
    CHECK(command("/orb keep 触角", "保留普通掉落 antennae"));
    CHECK(command("/orb list", "保留普通掉落 antennae。"));
    CHECK(command("/orb auto antennae", "跟随宝珠总开关 antennae"));
    CHECK(command("/orb clear", "已清空宝珠保留名单"));
}

TEST(the_magic_drop_setting_round_trips_through_the_player_profile) {
    Harness h("magic-drop-settings", [](const std::string& path) {
        seedUser(path, "reader", "password7");
    });
    CHECK(h.ready);
    if (!h.ready) return;
    NetClient client;
    CHECK(loginAs(h, client, "reader", "password7"));
    CHECK(!client.profile().magicDropConversionOff);
    client.setMagicDropConversion(false);
    CHECK(h.stepUntil({&client}, [&] { return client.profile().magicDropConversionOff; }, 200));
    client.setMagicDropConversion(true);
    CHECK(h.stepUntil({&client}, [&] { return !client.profile().magicDropConversionOff; }, 200));
}

TEST(the_notification_feed_arrives_newest_first_and_pages_backwards) {
    Harness h("notices", [](const std::string& path) {
        seedUser(path, "reader", "password7");
        seedNotifications(path, 7);
    });
    if (!h.ready) { CHECK(false); return; }

    NetClient client;
    CHECK(loginAs(h, client, "reader", "password7"));

    client.requestNotifications(3, 0);
    CHECK(h.stepUntil({&client}, [&] { return !client.notificationsPending(); }, 200));
    CHECK_EQ(client.notifications().size(), static_cast<std::size_t>(3));
    // Newest first, whatever order the file stored them in.
    CHECK_EQ(client.notifications()[0].id, std::string("n6"));
    CHECK_EQ(client.notifications()[2].id, std::string("n4"));
    // A full page means there may be another behind it.
    CHECK(client.notificationsHaveMore());
    // The stored `type` tag survives as the wire enum the stripe colour reads.
    CHECK_EQ(static_cast<int>(client.notifications()[0].kind),
             static_cast<int>(net::NotificationKind::ApexCraft));

    // Paging APPENDS behind the oldest entry held rather than replacing.
    const double oldest = client.notifications().back().timestampMillis;
    client.requestNotifications(3, oldest);
    CHECK(h.stepUntil({&client}, [&] { return !client.notificationsPending(); }, 200));
    CHECK_EQ(client.notifications().size(), static_cast<std::size_t>(6));
    CHECK_EQ(client.notifications()[3].id, std::string("n3"));

    // The tail page is short, which is how the panel learns to stop asking.
    client.requestNotifications(3, client.notifications().back().timestampMillis);
    CHECK(h.stepUntil({&client}, [&] { return !client.notificationsPending(); }, 200));
    CHECK_EQ(client.notifications().size(), static_cast<std::size_t>(7));
    CHECK(!client.notificationsHaveMore());
}

TEST(notification_pages_keep_equal_timestamps_and_report_the_exact_end) {
    Harness h("notices-tie", [](const std::string& path) {
        seedUser(path, "reader", "password7");
        seedNotifications(path, 5);
        Json root;
        std::string error;
        if (!Json::parseFile(path, root, error)) return;
        root["notifications"][2]["timestamp"] = Json(1003.0);
        root.writeFile(path, 2);
    });
    if (!h.ready) { CHECK(false); return; }
    NetClient client;
    CHECK(loginAs(h, client, "reader", "password7"));
    client.requestNotifications(2, 0);
    CHECK(h.stepUntil({&client}, [&] { return !client.notificationsPending(); }, 200));
    CHECK_EQ(client.notifications().size(), std::size_t{3});
    CHECK(client.notificationsHaveMore());
    if (client.notifications().empty()) return;
    client.requestNotifications(2, client.notifications().back().timestampMillis);
    CHECK(h.stepUntil({&client}, [&] { return !client.notificationsPending(); }, 200));
    CHECK_EQ(client.notifications().size(), std::size_t{5});
    CHECK(!client.notificationsHaveMore());
}

TEST(reading_the_notification_feed_leaves_the_stored_array_intact) {
    Harness h("notices-shape", [](const std::string& path) {
        seedUser(path, "reader", "password7");
        seedNotifications(path, 2);
    });
    if (!h.ready) { CHECK(false); return; }

    NetClient client;
    CHECK(loginAs(h, client, "reader", "password7"));
    client.requestNotifications(50, 0);
    CHECK(h.stepUntil({&client}, [&] { return !client.notificationsPending(); }, 200));

    // The feed is the one unmodelled table stored as an array -- the shape the
    // TypeScript build wrote, which existing databases carry. A read through
    // rawTable() would have coerced it to an empty object, and the next save
    // would have written that back over the whole feed.
    Database db;
    std::string error;
    CHECK(db.load(h.dbPath, error));
    CHECK(db.storedTable("notifications").isArray());
    CHECK_EQ(db.storedTable("notifications").size(), static_cast<std::size_t>(2));
}

TEST(notification_feed_hides_retired_crafts_before_paging) {
    Harness h("notices-retired", [](const std::string& path) {
        seedUser(path, "reader", "password7");
        seedNotifications(path, 7);
        Json root;
        std::string error;
        if (!Json::parseFile(path, root, error)) return;
        auto& notices = root["notifications"];
        notices[1]["petalId"] = "light";
        notices[2]["id"] = "n0";
        notices[3]["type"] = "super_craft";
        notices[4]["type"] = "permanent_hyper_forge";
        notices[5]["type"] = "super_craft";
        notices[6]["type"] = "unique_craft";
        notices[6]["message"] = "The Eternal Rose has been forged by @smith";
        root.writeFile(path, 2);
    });
    if (!h.ready) { CHECK(false); return; }
    NetClient client;
    CHECK(loginAs(h, client, "reader", "password7"));
    client.requestNotifications(1, 0);
    CHECK(h.stepUntil({&client}, [&] { return !client.notificationsPending(); }, 200));
    CHECK_EQ(client.notifications().size(), std::size_t(1));
    if (client.notifications().empty()) return;
    CHECK_EQ(client.notifications().front().timestampMillis, 1002.0);
    CHECK(client.notificationsHaveMore());
    client.requestNotifications(10, client.notifications().back().timestampMillis);
    CHECK(h.stepUntil({&client}, [&] { return !client.notificationsPending(); }, 200));
    CHECK(!client.notificationsHaveMore());
    CHECK_EQ(client.notifications().size(), std::size_t(2));
    CHECK_EQ(client.notifications().back().petalId, std::string("light"));
}

TEST(a_guild_is_created_named_and_pushed_back_to_its_leader) {
    Harness h("guild-create", [](const std::string& path) {
        seedUser(path, "leader", "password7");
    });
    if (!h.ready) { CHECK(false); return; }

    NetClient client;
    CHECK(loginAs(h, client, "leader", "password7"));
    // Logging in with no guild is answered, not left silent: the panel needs
    // to know it is in the no-guild state rather than the not-asked-yet one.
    CHECK(h.stepUntil({&client}, [&] { return !client.guild().joined; }, 100));

    // Punctuation is invalid, but the tag can exceed even the display-name limit.
    client.requestGuildCreate("no-pe");
    CHECK(!h.stepUntil({&client}, [&] { return client.guild().joined; }, 40));

    client.requestGuildCreate("longguildtag123456789012345");
    CHECK(h.stepUntil({&client}, [&] { return client.guild().joined; }, 200));
    const std::string tag = "LONGGUILDTAG123456789012345";
    CHECK_EQ(client.guild().tag, tag);
    // No display name was given, so the card is headed with the tag.
    CHECK_EQ(client.guild().name, tag);
    CHECK_EQ(client.guild().leader, std::string("leader"));
    CHECK_EQ(client.guild().members.size(), static_cast<std::size_t>(1));
    // The leader is online, so their own roster says so.
    CHECK_EQ(client.guild().onlineCount(), static_cast<std::size_t>(1));

    // A second guild under the same name is refused, and the first survives.
    NetClient other;
    CHECK(loginNew(h, other, "rival", "password7"));
    other.requestGuildCreate("LongGuildTag123456789012345");
    CHECK(!h.stepUntil({&client, &other}, [&] { return other.guild().joined; }, 40));
}

TEST(an_invitation_reaches_the_invitee_and_joins_them_on_accept) {
    Harness h("guild-invite", [](const std::string& path) {
        seedUser(path, "leader", "password7");
        seedUser(path, "recruit", "password7");
    });
    if (!h.ready) { CHECK(false); return; }

    NetClient boss;
    NetClient recruit;
    CHECK(loginAs(h, boss, "leader", "password7"));
    CHECK(loginAs(h, recruit, "recruit", "password7"));

    boss.requestGuildCreate("ALPHA");
    CHECK(h.stepUntil({&boss, &recruit}, [&] { return boss.guild().joined; }, 200));

    boss.requestGuildInvite("recruit");
    CHECK(h.stepUntil({&boss, &recruit}, [&] { return recruit.guildInvite().waiting; }, 200));
    CHECK_EQ(recruit.guildInvite().guildName, std::string("ALPHA"));
    CHECK_EQ(recruit.guildInvite().fromUsername, std::string("leader"));
    // Created with no display name, so the invitation names it by its tag.
    CHECK_EQ(recruit.guildInvite().displayName, std::string("ALPHA"));
    // The arrival flag is what force-opens the panel, and it is raised once.
    CHECK(recruit.guildInvite().justArrived);

    recruit.requestGuildAccept();
    CHECK(h.stepUntil({&boss, &recruit}, [&] { return recruit.guild().joined; }, 200));
    // Both ends see the new roster: the leader's online column changed too.
    CHECK_EQ(boss.guild().members.size(), static_cast<std::size_t>(2));
    CHECK_EQ(recruit.guild().members.size(), static_cast<std::size_t>(2));
    CHECK_EQ(recruit.guild().leader, std::string("leader"));
    // Joining answers whatever invitation was outstanding.
    CHECK(!recruit.guildInvite().waiting);
}

TEST(guild_panel_can_invite_a_squad_and_fill_the_last_seat) {
    Harness h("guild-squad-merge", [](const std::string& path) {
        for (const char* name : {"leader", "member", "wing", "last"})
            seedUser(path, name, "password7");
    });
    if (!h.ready) { CHECK(false); return; }
    NetClient leader, member, wing, last;
    CHECK(loginAs(h, leader, "leader", "password7"));
    CHECK(loginAs(h, member, "member", "password7"));
    CHECK(loginAs(h, wing, "wing", "password7"));
    CHECK(loginAs(h, last, "last", "password7"));
    const std::vector<NetClient*> clients = {&leader, &member, &wing, &last};

    leader.requestGuildCreate("party", "Party");
    CHECK(h.stepUntil(clients, [&] { return leader.guild().joined; }));
    for (const auto& invitee : {std::pair{"member", &member}, std::pair{"last", &last}}) {
        leader.requestGuildInvite(invitee.first);
        CHECK(h.stepUntil(clients, [&] { return invitee.second->guildInvite().waiting; }));
        invitee.second->requestGuildAccept();
        CHECK(h.stepUntil(clients, [&] { return invitee.second->guild().joined; }));
    }

    CHECK(say(h, member, "/squad-invite wing"));
    CHECK(h.stepUntil(clients, [&] { return wing.squadInvite().waiting; }));
    CHECK(say(h, wing, "/squad-accept"));
    CHECK(h.stepUntil(clients, [&] { return member.squad().members.size() == 2; }));
    CHECK(say(h, member, "/squad-guild-invites off"));
    leader.requestGuildInviteToSquad("member");
    CHECK(!h.stepUntil(clients, [&] { return member.squadInvite().waiting; }, 40));
    CHECK(say(h, member, "/squad-guild-invites on"));
    leader.requestGuildInviteToSquad("member");
    CHECK(h.stepUntil(clients, [&] { return member.squadInvite().waiting; }));
    CHECK(say(h, member, "/squad-accept"));
    CHECK(h.stepUntil(clients, [&] {
        return leader.squad().members.size() == 3 && wing.squad().id == leader.squad().id;
    }));
    leader.requestGuildSquadAll();
    CHECK(h.stepUntil(clients, [&] { return last.squadInvite().waiting; }));
    CHECK(say(h, last, "/squad-accept"));
    CHECK(h.stepUntil(clients, [&] {
        return leader.squad().members.size() == 4 && last.squad().id == leader.squad().id;
    }));
}

TEST(a_kick_empties_the_kicked_players_guild_and_shortens_everyone_elses) {
    Harness h("guild-kick", [](const std::string& path) {
        seedUser(path, "leader", "password7");
        seedUser(path, "member", "password7");
    });
    if (!h.ready) { CHECK(false); return; }

    NetClient boss;
    NetClient member;
    CHECK(loginAs(h, boss, "leader", "password7"));
    CHECK(loginAs(h, member, "member", "password7"));
    boss.requestGuildCreate("ALPHA");
    CHECK(h.stepUntil({&boss, &member}, [&] { return boss.guild().joined; }, 200));
    boss.requestGuildInvite("member");
    CHECK(h.stepUntil({&boss, &member}, [&] { return member.guildInvite().waiting; }, 200));
    member.requestGuildAccept();
    CHECK(h.stepUntil({&boss, &member}, [&] { return member.guild().joined; }, 200));

    // Only the leader may kick: the member's attempt changes nothing.
    member.requestGuildKick("leader");
    CHECK(!h.stepUntil({&boss, &member}, [&] { return !boss.guild().joined; }, 40));

    boss.requestGuildKick("member");
    CHECK(h.stepUntil({&boss, &member}, [&] { return !member.guild().joined; }, 200));
    CHECK_EQ(boss.guild().members.size(), static_cast<std::size_t>(1));
}

TEST(the_last_member_out_disbands_the_guild_and_frees_its_name) {
    Harness h("guild-leave", [](const std::string& path) {
        seedUser(path, "leader", "password7");
    });
    if (!h.ready) { CHECK(false); return; }

    NetClient client;
    CHECK(loginAs(h, client, "leader", "password7"));
    client.requestGuildCreate("ALPHA");
    CHECK(h.stepUntil({&client}, [&] { return client.guild().joined; }, 200));

    client.requestGuildLeave();
    CHECK(h.stepUntil({&client}, [&] { return !client.guild().joined; }, 200));

    // Disbanded, not left standing empty holding a five-character name.
    client.requestGuildCreate("ALPHA");
    CHECK(h.stepUntil({&client}, [&] { return client.guild().joined; }, 200));
    CHECK_EQ(client.guild().members.size(), static_cast<std::size_t>(1));
}

TEST(leaving_promotes_the_next_member_rather_than_orphaning_the_guild) {
    Harness h("guild-promote", [](const std::string& path) {
        seedUser(path, "leader", "password7");
        seedUser(path, "member", "password7");
    });
    if (!h.ready) { CHECK(false); return; }

    NetClient boss;
    NetClient member;
    CHECK(loginAs(h, boss, "leader", "password7"));
    CHECK(loginAs(h, member, "member", "password7"));
    boss.requestGuildCreate("ALPHA");
    CHECK(h.stepUntil({&boss, &member}, [&] { return boss.guild().joined; }, 200));
    boss.requestGuildInvite("member");
    CHECK(h.stepUntil({&boss, &member}, [&] { return member.guildInvite().waiting; }, 200));
    member.requestGuildAccept();
    CHECK(h.stepUntil({&boss, &member}, [&] { return member.guild().joined; }, 200));

    boss.requestGuildLeave();
    CHECK(h.stepUntil({&boss, &member}, [&] { return !boss.guild().joined; }, 200));
    CHECK(h.stepUntil({&boss, &member},
                      [&] { return member.guild().leader == std::string("member"); }, 200));
    CHECK_EQ(member.guild().members.size(), static_cast<std::size_t>(1));
}

TEST(a_guild_is_written_to_the_database_in_the_browser_builds_own_shape) {
    Harness h("guild-persist", [](const std::string& seedPath) {
        seedUser(seedPath, "leader", "password7");
    });
    if (!h.ready) { CHECK(false); return; }

    NetClient client;
    CHECK(loginAs(h, client, "leader", "password7"));
    client.requestGuildCreate("ALPHA");
    CHECK(h.stepUntil({&client}, [&] { return client.guild().joined; }, 200));

    // The database is written on a 30-second timer, so the clock is walked
    // past one rather than the test running 750 real ticks to reach it.
    h.clock += 40000.0;
    h.step(1, {&client});

    // Keyed by the upper-cased name, exactly as the TypeScript build stored
    // it, so a database that build wrote reads back with its guilds intact.
    Database db;
    std::string error;
    CHECK(db.load(h.dbPath, error));
    const Json& guilds = db.storedTable("guilds");
    CHECK(guilds.isObject());
    CHECK(guilds.contains("ALPHA"));
    CHECK_EQ(guilds["ALPHA"]["leaderUsername"].asString(), std::string("leader"));
    CHECK_EQ(guilds["ALPHA"]["memberUsernames"].size(), static_cast<std::size_t>(1));
}

namespace {

const GuildState::Member* rosterEntry(const NetClient& client, const std::string& name) {
    for (const GuildState::Member& member : client.guild().members) {
        if (member.name == name) return &member;
    }
    return nullptr;
}

/// `leader` founds ALPHA and `member` joins it.
bool foundAndJoin(Harness& h, NetClient& boss, NetClient& member) {
    boss.requestGuildCreate("ALPHA", "Alpha Squad");
    if (!h.stepUntil({&boss, &member}, [&] { return boss.guild().joined; }, 200)) return false;
    boss.requestGuildInvite("member");
    if (!h.stepUntil({&boss, &member}, [&] { return member.guildInvite().waiting; }, 200)) {
        return false;
    }
    member.requestGuildAccept();
    return h.stepUntil({&boss, &member}, [&] { return member.guild().joined; }, 200);
}

} // namespace

TEST(a_guild_carries_a_display_name_and_only_its_leader_edits_it) {
    Harness h("guild-edit", [](const std::string& path) {
        seedUser(path, "leader", "password7");
        seedUser(path, "member", "password7");
    });
    if (!h.ready) { CHECK(false); return; }

    NetClient boss;
    NetClient member;
    CHECK(loginAs(h, boss, "leader", "password7"));
    CHECK(loginAs(h, member, "member", "password7"));
    CHECK(foundAndJoin(h, boss, member));
    // The tag is the key and the name is free text: both reach every member.
    CHECK_EQ(member.guild().tag, std::string("ALPHA"));
    CHECK_EQ(member.guild().name, std::string("Alpha Squad"));
    CHECK(member.guild().description.empty());
    CHECK(member.guild().tagNote.empty());

    // A member's edit changes nothing.
    member.requestGuildEdit("Hijacked", "not yours", "fake note");
    CHECK(!h.stepUntil({&boss, &member}, [&] {
        return boss.guild().name == "Hijacked" || !boss.guild().tagNote.empty();
    }, 40));

    boss.requestGuildEdit("  Alpha Company ", "Weekly raids, all welcome", "  Night raid  ");
    CHECK(h.stepUntil({&boss, &member},
                      [&] { return member.guild().description == "Weekly raids, all welcome"; },
                      200));
    // Trimmed, as every other name the server stores is.
    CHECK_EQ(member.guild().name, std::string("Alpha Company"));
    CHECK_EQ(member.guild().tagNote, std::string("Night raid"));
    CHECK_EQ(member.guild().tag, std::string("ALPHA"));

    const std::string announcement = "本周六晚八点组队，欢迎参加！";
    boss.requestGuildEdit("", announcement);
    CHECK(h.stepUntil({&boss, &member},
                      [&] { return member.guild().description == announcement; }, 200));
    CHECK_EQ(member.guild().tagNote, std::string("Night raid"));

    // Invalid UTF-8, controls and overlong text leave the announcement intact.
    CHECK(!validGuildDescription("\xED\xA0\x80"));
    CHECK(!validGuildDescription("\xE4\xB8"));
    CHECK(!validGuildDescription("First\nSecond"));
    CHECK(!validGuildDescription(std::string(119, 'x') + "花"));
    CHECK(validGuildDescription(std::string(117, 'x') + "花"));

    // Over the limits: refused whole, so the stored pair survives.
    boss.requestGuildEdit("Alpha Company", std::string(121, 'x'));
    boss.requestGuildEdit(std::string(21, 'n'), "short");
    boss.requestGuildEdit("Rejected rename", "short", std::string(21, 'x'));
    CHECK(!h.stepUntil({&boss, &member}, [&] {
        return boss.guild().description.size() == 121 || boss.guild().description == "short";
    }, 40));

    h.clock += 40000.0;
    h.step(1, {&boss, &member});
    Database db;
    std::string error;
    CHECK(db.load(h.dbPath, error));
    const Json& guild = db.storedTable("guilds")["ALPHA"];
    CHECK_EQ(guild["name"].asString(), std::string("ALPHA"));
    CHECK_EQ(guild["displayName"].asString(), std::string("Alpha Company"));
    CHECK_EQ(guild["description"].asString(), announcement);
    CHECK_EQ(guild["tagNote"].asString(), std::string("Night raid"));
}

TEST(the_guild_roster_places_members_in_their_biome_and_drops_them_on_disconnect) {
    Harness h("guild-presence", [](const std::string& path) {
        seedUser(path, "leader", "password7");
        seedUser(path, "member", "password7");
    }, dataDir(), 0);
    if (!h.ready) { CHECK(false); return; }

    NetClient boss;
    NetClient member;
    CHECK(loginAs(h, boss, "leader", "password7"));
    CHECK(loginAs(h, member, "member", "password7"));
    CHECK(foundAndJoin(h, boss, member));

    // Signed in but on the title screen: online, and nowhere.
    const GuildState::Member* seen = rosterEntry(boss, "member");
    CHECK(seen != nullptr && seen->online && seen->location.empty());

    member.joinGame(1920, 1080);
    CHECK(h.stepUntil({&boss, &member}, [&] {
        const GuildState::Member* entry = rosterEntry(boss, "member");
        return entry != nullptr && !entry->location.empty();
    }, 200));

    // Gone without a word to the guild: the roster still notices.
    const auto beforeDisconnect = h.server.database().nowMillis();
    member.disconnect();
    CHECK(h.stepUntil({&boss}, [&] {
        const GuildState::Member* entry = rosterEntry(boss, "member");
        return entry != nullptr && !entry->online && entry->location.empty() &&
            entry->lastSeenMillis >= static_cast<std::uint64_t>(beforeDisconnect);
    }, 200));
    h.clock += 40000.0;
    h.step(1, {&boss});
    Database disk;
    std::string error;
    CHECK(disk.load(h.dbPath, error));
    const auto* account = disk.findUser("member");
    CHECK(account && account->lastActiveAtMillis >= beforeDisconnect);
}

TEST(the_guild_roster_leaves_offline_time_unknown_on_legacy_accounts) {
    Harness h("guild-legacy-presence", [](const std::string& path) {
        seedUser(path, "leader", "password7");
        seedUser(path, "legacy", "password7");
        Database db;
        std::string error;
        if (!db.load(path, error)) return;
        db.findUser("legacy")->lastActiveAtMillis = 0;
        auto& guild = db.rawTable("guilds")["TEST"];
        guild["name"] = "TEST";
        guild["leaderUsername"] = "leader";
        guild["memberUsernames"] = Json::array();
        guild["memberUsernames"].push("leader");
        guild["memberUsernames"].push("legacy");
        db.markDirty();
        db.save();
    });
    CHECK(h.ready);
    if (!h.ready) return;

    NetClient boss;
    CHECK(loginAs(h, boss, "leader", "password7"));
    CHECK(h.stepUntil({&boss}, [&] { return rosterEntry(boss, "legacy") != nullptr; }));
    const auto* legacy = rosterEntry(boss, "legacy");
    CHECK(legacy && !legacy->online && legacy->lastSeenMillis == 0);
    const auto* leader = rosterEntry(boss, "leader");
    CHECK(leader && leader->online && leader->sameShard);
}

TEST(guild_chat_commands_take_a_display_name_and_a_description) {
    Harness h("guild-chat-name", [](const std::string& path) {
        seedUser(path, "leader", "password7");
    });
    if (!h.ready) { CHECK(false); return; }

    NetClient client;
    CHECK(loginAs(h, client, "leader", "password7"));
    client.sendChat("/guild-create bt2 Beta Team");
    CHECK(h.stepUntil({&client}, [&] { return client.guild().joined; }, 200));
    CHECK_EQ(client.guild().tag, std::string("BT2"));
    CHECK_EQ(client.guild().name, std::string("Beta Team"));

    client.sendChat("/guild-description Hello <there>");
    CHECK(h.stepUntil({&client},
                      [&] { return client.guild().description == "Hello <there>"; }, 200));
    client.sendChat("/guild-rename Renamed");
    CHECK(h.stepUntil({&client}, [&] { return client.guild().name == "Renamed"; }, 200));
    // A bare description command clears it.
    client.sendChat("/guild-description");
    CHECK(h.stepUntil({&client}, [&] { return client.guild().description.empty(); }, 200));
}

TEST(guild_three_to_five_character_tags_normalize_and_reject_duplicates) {
    for (const char* input : {" ab3 ", " ab34 ", " ab345 "}) {
        const std::string expected = normalizeGuildName(input);
        const std::string fixtureName = "guild-short-" + expected;
        Harness h(fixtureName.c_str());
        CHECK(h.ready); if (!h.ready) continue;
        NetClient leader, rival;
        CHECK(loginNew(h, leader, "leader", "password7"));
        CHECK(loginNew(h, rival, "rival", "password7"));
        const std::vector<NetClient*> clients{&leader, &rival};
        leader.requestGuildCreate("a-b");
        h.step(20, clients);
        CHECK(!leader.guild().joined);
        leader.requestGuildCreate(input, "Short tag guild");
        CHECK(h.stepUntil(clients, [&] { return leader.guild().joined; }));
        CHECK_EQ(leader.guild().tag, expected);
        CHECK_EQ(leader.guild().name, std::string("Short tag guild"));
        CHECK_EQ(leader.guild().members.size(), std::size_t{1});
        rival.requestGuildCreate(expected);
        h.step(40, clients);
        CHECK(!rival.guild().joined);
        CHECK_EQ(leader.guild().tag, expected);
    }
}

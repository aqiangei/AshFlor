// The chat command surface: everything a player can type that begins with '/'.
//
// This build used to have none. handleChat sanitised the line and broadcast
// it, so "/help" reached every player as the literal text "/help" and the
// command table the client offers in its autocomplete answered nothing at all.
//
// Three rules run through the whole file:
//
//  * A slash line is never broadcast. It is answered, refused, or reported
//    unknown. handleChatCommand returning true is what says "dealt with".
//
//  * A command the browser build had says what that build's server said for
//    it, word for word: those System lines were ported from src/server (gone
//    now; read it out of history at d47055a7, as CLAUDE.md describes). That
//    server joined a reply's lines with `<br/>` inside one message. Here the
//    console sends one message per line, the longer listings (/help,
//    /guild-info) still arrive as one message joined with `<br/>`, and the
//    client parses the markup either way (shared/game/markup.cpp). The verbs
//    this build added -- the boss timers, the bot and squad reports,
//    spawn_npc, control, announce, the dashboard and the database editor among
//    them -- have wording of their own.
//
//  * A command this build has no counterpart for is simply not answered, the
//    way the reference leaves an unrecognised admin verb unanswered. It is not
//    told about, apologised for, or listed in /help.

#include "server/game_server.h"
#include "server/moderation.h"
#include "server/achievements.h"
#include "shared/game/shop.h"
#include "server/systems/loot.h"
#include "server/account_limits.h"
#include "server/chat_report.h"
#include "server/systems/combat.h"
#include "server/systems/dungeons.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cmath>
#include "server/systems/movement.h"
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <limits>
#include <iomanip>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "server/admin_db_key.h"
#include "server/auto_update.h"
#include "server/bot_identity.h"
#include "server/chat_moderation.h"
#include "server/guilds.h"
#include "server/hyper_forge.h"
#include "server/loot_eligibility.h"
#include "server/practice_board.h"
#include "server/systems/npcs.h"
#include "server/systems/spawning.h"
#include "server/text.h"
#include "shared/game/prestige.h"
#include "shared/game/config.h"
#include "shared/game/constants.h"
#include "shared/game/terrain.h"

#include "server/orb_filter.h"

namespace flix {

namespace {

/// Parses a decimal integer, whole-token. Returns false on anything with
/// trailing rubbish, so `spawn bee rare 10x` is a diagnostic rather than ten,
/// and on anything outside an int, which a narrowing cast would wrap into a
/// different number entirely (4294967297 is 1).
///
/// strtoll rather than stoll, here and in parseNumber: an emscripten build
/// never catches, so the throw stoll makes of "abc" or of a number past a long
/// long would end the program. strtoll reads exactly what stoll reads, and its
/// two failures are the two stoll threw for.
bool parseInteger(const std::string& text, int& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    errno = 0;
    const long long value = std::strtoll(text.c_str(), &end, 10);
    if (end == text.c_str() || errno == ERANGE) return false;
    const std::size_t used = static_cast<std::size_t>(end - text.c_str());
    if (used != text.size()) return false;
    if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max()) {
        return false;
    }
    out = static_cast<int>(value);
    return true;
}

bool parseNumber(const std::string& text, double& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    errno = 0;
    const double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || errno == ERANGE) return false;
    const std::size_t used = static_cast<std::size_t>(end - text.c_str());
    if (used != text.size() || !std::isfinite(value)) return false;
    out = value;
    return true;
}

/// A whole-number amount as text, for the star balances and code values that
/// are doubles because the economy outgrew 32 bits (see PlayerProgress::stars)
/// but are always integral. std::to_string would print six decimal zeroes.
std::string wholeNumber(double value) {
    char buffer[40];
    std::snprintf(buffer, sizeof buffer, "%.0f", value);
    return buffer;
}

/// A coordinate has to fit the rectangle of the realm the body is in, and
/// nothing outside it is meaningful: the terrain has no tiles there, and a
/// body parked past the edge is invisible to the spawner's whole
/// neighbourhood pass. Refusing is better than clamping, because a typo'd
/// coordinate should be reported rather than silently turned into a corner.
///
/// THAT realm's rectangle -- a world map's own size, the arena square, the
/// maze -- never the overworld's: the arena and the maze are smaller than the
/// overworld and every other world map may be, so the overworld number would
/// admit a point the realm has no tiles for.
bool saneCoordinateIn(const Terrain& terrain, Realm realm, double x, double y) {
    const Vec2 extent = terrain.realmExtent(realm);
    return std::isfinite(x) && std::isfinite(y) && x >= 0.0 && y >= 0.0 && x <= extent.x &&
           y <= extent.y;
}

/// "0..W x 0..H", the span the refusal above is measured against.
std::string realmExtentText(const Terrain& terrain, Realm realm) {
    const Vec2 extent = terrain.realmExtent(realm);
    return "0.." + std::to_string(static_cast<long>(extent.x)) + " x 0.." +
           std::to_string(static_cast<long>(extent.y));
}

Realm realmOf(const World& world, Entity entity) {
    const Transform* transform = world.tryGet<Transform>(entity);
    return transform != nullptr ? transform->realm : Realm::Overworld;
}

/// Rarity by name, strictly -- unlike parseRarity(), which reads unknown text
/// as Common so a hand-edited save degrades instead of failing to load. A
/// typed command wants the typo reported.
bool parseRarityStrict(const std::string& text, Rarity& out) {
    const std::string key = lowerCase(text);
    for (int i = 0; i < kRarityCount; ++i) {
        if (key == kRarityNames[static_cast<std::size_t>(i)]) {
            out = static_cast<Rarity>(i);
            return true;
        }
    }
    return false;
}

std::string rarityList() {
    std::string out;
    for (int i = 0; i < kRarityCount; ++i) {
        if (i > 0) out += ", ";
        out += kRarityNames[static_cast<std::size_t>(i)];
    }
    return out;
}

/// The three cosmetic bits, in the reference's own enum order. `set_skin`
/// takes a name from this list, "none", or a raw bitmask, and its usage line
/// is built from it exactly as the reference builds its own.
constexpr std::array<const char*, 3> kSkinNames = {"Pumpkin", "Robot", "Glitch"};

std::string skinNameList(const char* separator) {
    std::string out;
    for (std::size_t i = 0; i < kSkinNames.size(); ++i) {
        if (i > 0) out += separator;
        out += kSkinNames[i];
    }
    return out;
}

std::string joined(const std::vector<std::string>& words, std::size_t from) {
    std::string out;
    for (std::size_t i = from; i < words.size(); ++i) {
        if (!out.empty()) out += ' ';
        out += words[i];
    }
    return out;
}

/// Everything after the first run of whitespace, trimmed. The argument of a
/// one-argument command, kept whole so a guild name or a notification message
/// may contain spaces.
std::string argumentOf(const std::string& line) {
    const std::size_t space = line.find_first_of(" \t");
    if (space == std::string::npos) return {};
    return trimmed(line.substr(space + 1));
}

/// `30`, `30s`, `5m`, `2h` -- the duration grammar `restart` and `update`
/// share. A bare number is SECONDS, which is what an operator typing
/// `restart 30` means; whitespace between the number and its unit is allowed
/// because the reference's own pattern allows it.
bool parseDurationMillis(const std::string& text, double& out) {
    std::size_t digits = 0;
    while (digits < text.size() && std::isdigit(static_cast<unsigned char>(text[digits]))) {
        ++digits;
    }
    if (digits == 0) return false;
    std::string unit = text.substr(digits);
    while (!unit.empty() && (unit.front() == ' ' || unit.front() == '\t')) unit.erase(0, 1);
    unit = lowerCase(unit);

    double scale = 0;
    if (unit.empty() || unit == "s" || unit == "sec" || unit == "secs") scale = 1000.0;
    else if (unit == "m" || unit == "min" || unit == "mins") scale = 60000.0;
    else if (unit == "h" || unit == "hr" || unit == "hrs") scale = 3600000.0;
    else return false;

    out = std::strtod(text.substr(0, digits).c_str(), nullptr) * scale;
    return true;
}

/// The reference prints byte counts as `(bytes / 1024).toFixed(1)` KB.
std::string kilobytes(std::size_t bytes) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.1f", static_cast<double>(bytes) / 1024.0);
    return buffer;
}

/// The verb: the first word, lower-cased.
std::string verbOf(const std::string& line) {
    const std::vector<std::string> words = splitWords(line);
    return words.empty() ? std::string() : lowerCase(words[0]);
}

std::string plural(int n, const char* singular, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? singular : many);
}

/// "3m ago", "2h 5m ago", "just now" -- the browser build's own wording for
/// the last-active column.
std::string agoLabel(std::int64_t millis) {
    const long minutes = static_cast<long>(millis / 60000);
    if (minutes < 1) return "just now";
    if (minutes < 60) return std::to_string(minutes) + "m ago";
    return std::to_string(minutes / 60) + "h " + std::to_string(minutes % 60) + "m ago";
}

/// What is left on a boss clock: "ready", "12m 3s", or "1h 5m" past an hour.
std::string clockWaitLabel(double leftMillis) {
    if (leftMillis <= 0.0) return "ready";
    const long seconds = static_cast<long>(std::ceil(leftMillis / 1000.0));
    if (seconds < 3600) {
        return std::to_string(seconds / 60) + "m " + std::to_string(seconds % 60) + "s";
    }
    return std::to_string(seconds / 3600) + "h " + std::to_string(seconds % 3600 / 60) + "m";
}

/// The reference prints `new Date(createdAt).toLocaleString()`, which on its
/// servers is the en-US form. Same shape, from the same instant.
std::string localeTimestamp(std::int64_t millis) {
    const std::time_t seconds = static_cast<std::time_t>(millis / 1000);
    std::tm parts{};
    localtime_r(&seconds, &parts);
    char buffer[64];
    if (std::strftime(buffer, sizeof buffer, "%m/%d/%Y, %I:%M:%S %p", &parts) == 0) return {};
    return buffer;
}

/// Eight characters of A-Z0-9, as the browser build minted them, so codes from
/// before and after the port look the same and paste into the same shop field.
std::string mintCode(Rng& rng) {
    static const char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    std::string code;
    code.reserve(8);
    for (int i = 0; i < 8; ++i) code.push_back(kAlphabet[rng.below(36)]);
    return code;
}

/// grant_admin's and promote_admin's answer to a tier word that is not 1-4.
/// The owner's rank is not among them, and says where it is set instead.
std::string invalidTier(const std::string& word) {
    return "Invalid tier \"" + word + "\". A tier is a whole number from " +
           std::to_string(kTopAdminTier) + " (everything) to " +
           std::to_string(kBottomAdminTier) +
           ". Server owner is not a tier: it is set only in the database file on the server.";
}

/// The two lines several commands share, spelled once. The mute notice is
/// the reference's own coloured span, and every road a line takes to another
/// player sends it through GameServer::speakerMuted; the unknown-command line
/// names the commands its chat handler names, less the reference's two
/// API-key commands: only the browser server's HTTP API ever honoured those
/// keys, and this server has no such API to hand one to.
constexpr const char* kMutedNotice =
    "<span style=\"color: #ff8866;\">You are muted and cannot send chat messages.</span>";
constexpr const char* kUnknownCommand =
    "Unknown command. Available commands: /biome, /level-from-string, /loadout-from-string";
/// The squad usage line, which is both the answer to a bare `/squad` and to a
/// subcommand nothing matches.
constexpr const char* kSquadCommands =
    "Squad commands: /squad-create [public|private], /squad-invite &lt;username&gt;, "
    "/squad-find-public, /squad-join &lt;squadId&gt;, /squad-code [code], /squad-public, /squad-private, "
    "/squad-accept, /squad-decline, /squad-leave, /squad-info "
    "(short: /sqi &lt;username&gt;, /sqa, /sqd, /sqc [code], /sql)";

} // namespace

// ---------------------------------------------------------------------------
// Plumbing
// ---------------------------------------------------------------------------

void GameServer::sendSystem(net::Connection& connection, const std::string& text) {
    sendChatTo(connection, net::ChatChannel::System, "System", text);
}

void GameServer::sendSquadInvite(net::Connection& connection, const std::string& fromUsername,
                                 bool fromGuild) {
    ByteWriter w;
    w.u8(static_cast<std::uint8_t>(net::ServerMessage::SquadInviteReceived));
    w.str(fromUsername);
    w.u8(fromGuild ? 1u : 0u);
    connection.send(w);
    std::string line = "<span style=\"color: #4fc3f7;\">@" + fromUsername;
    if (fromGuild) line += " (guild)";
    line += " has invited you to their squad. Use /squad-accept or /squad-decline.</span>";
    sendSystem(connection, line);
}

bool GameServer::effectiveAdmin(const Session& session) const {
    return session.admin || tempAdmins_.count(session.connection) != 0;
}

int GameServer::adminTier(const Session& session) const {
    // The database flag first: a full admin never holds a grant (grant_admin
    // refuses one), so there is no second tier to choose between.
    if (session.admin) return session.adminTier;
    const auto grant = tempAdmins_.find(session.connection);
    return grant != tempAdmins_.end() ? grant->second.tier : kNotAnAdmin;
}

bool GameServer::adminMay(const Session& session, AdminPower power) const {
    return adminTierAllows(adminTier(session), power);
}

std::string GameServer::moderateAccount(Session& actor, const std::string& verb,
                                        const std::string& args) {
    const auto* issuer = std::as_const(database_).findUserById(actor.userId);
    if (!actor.admin || !issuer || !issuer->adminActive() || issuer->adminTier > kTopAdminTier)
        return "仅服主和一级正式管理员可管理账号处罚。";
    const auto words = splitWords(args);
    if (words.empty()) return "请指定账号。";
    auto* target = database_.findUser(words[0]);
    if (!target || target->guest || target->admin || target->id == actor.userId)
        return "只能指定普通注册账号。";
    if (transferBlocksLogin(target->id)) return "账号正在转服或已迁出。";
    const auto now = database_.nowMillis();
    const auto& current = moderation::state(*target);
    const bool active = moderation::banned(*target, now);
    const auto pending = current["warningId"].asString();
    if (verb == "penalties") {
        const auto& events = current["events"].items();
        std::size_t count = 0;
        for (const auto& event : events) if (event["kind"].asString() == "warn") ++count;
        std::string status = target->username + " 警告 " + std::to_string(count) + " 次" +
            (pending.empty() ? "" : "（待确认）") + (active ? "，封禁中" : "，未封禁");
        if (events.empty()) return status + "，无记录。";
        int index = 1;
        if (words.size() > 2 || (words.size() == 2 && !parseInteger(words[1], index)) ||
            index < 1 || static_cast<std::size_t>(index) > events.size())
            return "记录序号从 1 到 " + std::to_string(events.size()) + "，1 为最新。";
        const auto& e = events[events.size() - index];
        const auto until = e["until"].asInt64();
        return status + " | " + std::to_string(index) + "/" + std::to_string(events.size()) +
            " " + moderation::date(e["at"].asInt64()) + " " + e["kind"].asString() + " " +
            e["actor"].asString() + (until > 0 ? " 至 " + moderation::date(until) :
            until == -1 ? " 永久" : "") + " " + e["reason"].asString();
    }

    const bool ban = verb == "ban";
    std::string reason;
    int minutes = 0;
    if (ban || verb == "warn") {
        if (ban && (words.size() < 3 || (words[1] != "permanent" &&
            (!parseInteger(words[1], minutes) || minutes < 1 || minutes > 5256000))))
            return "用法 /admin ban 账号 分钟数或permanent 原因";
        reason = argumentOf(args);
        if (ban) reason = argumentOf(reason);
        if (reason.empty() || reason.size() > 120 || reason.find_first_of("\r\n<>") != std::string::npos)
            return "请提供单行原因，最多 120 字节，不能含尖括号。";
    } else if (words.size() != 1) return "只需指定账号。";
    if (verb == "warn" && !pending.empty()) return "已有待确认警告，未重复创建。";
    if (verb == "unwarn" && pending.empty()) return "没有待确认警告。";
    if (ban && active) return "账号仍在封禁中，如需调整请先解封。";
    if (verb == "unban" && !active) return "账号未被封禁。";

    const std::string id = target->id;
    Json& m = target->extra["loginModeration"];
    if (verb == "warn") {
        m["warningId"] = "w" + std::to_string(now) + "-" + std::to_string(m["events"].size());
        m["warning"] = reason;
    } else if (ban) {
        m["until"] = Json(minutes ? now + 60000LL * minutes : -1LL);
        m["reason"] = reason;
    } else if (verb == "unban") {
        m.erase("until");
        m.erase("reason");
    }
    moderation::record(m, verb, issuer->username, now, reason);
    if (verb == "unwarn") {
        moderation::clearWarning(m);
        for (auto& entry : sessions_) {
            auto& peer = entry.second;
            if (peer.userId != id || peer.warningReceipt != pending) continue;
            peer.warningReceipt.clear();
            if (auto* socket = listener_.find(peer.connection))
                sendNotice(*socket, net::NoticeSeverity::Good, net::kWarningConfirmed + pending);
        }
    }
    database_.markDirty();
    if (ban) {
        const auto message = moderation::refusal(*target, now);
        database_.revokeSessionsForUser(target->username);
        adminDbSignOutConnections(id, message);
    }
    database_.maybeSave(monotonicMillis());
    if (ban) return "已封禁并撤销登录。";
    if (verb == "warn") return "已设置下次登录警告。";
    return verb == "unwarn" ? "已撤回待确认警告。" : "已解封。";
}

bool GameServer::setAccountMuted(const Session& actor, Account& account, bool muted, std::string& answer) {
    if (muted && account.adminActive()) {
        answer = account.username + " is a full admin and cannot be muted.";
        return false;
    }
    if (!muted && account.extra["reportMuteUntil"].asDouble() > 0) {
        account.extra["reportMuteUntil"] = 0;
        database_.markDirty();
        if (!account.muted) { answer = "Unmuted " + account.username + "."; return true; }
    }
    if (account.muted == muted) {
        answer = account.username + " is already " + (muted ? "muted." : "not muted.");
        return true;
    }
    account.muted = muted;
    account.mutedAtMillis = muted ? database_.nowMillis() : 0;
    account.mutedBy = muted ? actor.username : std::string();
    database_.markDirty();

    Session* holder = sessionForUser(account.username);
    if (holder != nullptr) {
        if (net::Connection* peer = listener_.find(holder->connection)) {
            sendSystem(*peer, muted ? "You have been muted by an admin and can no longer send chat messages."
                                    : "You have been unmuted and can send chat messages again.");
        }
    }
    answer = std::string(muted ? "Muted " : "Unmuted ") + account.username +
             (holder != nullptr ? "." : " (offline).");
    return true;
}

bool GameServer::speakerMuted(const Session& session, net::Connection& connection) {
    // Through the const lookup: this only reads the flag, and the mutable one
    // would drop the speaker's cached row on every line they say.
    const Account* account = std::as_const(database_).findUser(session.username);
    if (!account || !account->muted) return false;
    sendSystem(connection, kMutedNotice);
    return true;
}

bool GameServer::grantAdmin(const std::string& sessionToken) {
    // Which account this is, the database says, from a credential the server
    // issued: the token the page's own client holds. Never a name, which is a
    // string a player chose and anyone can type.
    if (sessionToken.empty()) return false;
    const Database::Session* record = database_.resolveSession(sessionToken);
    if (record == nullptr) return false;
    // Copied out: `record` points into the session table.
    const std::string userId = record->userId;
    Account* account = database_.findUserById(userId);
    if (account == nullptr) return false;
    if (!account->adminActive() || account->adminTier > kTopAdminTier) {
        // The top tier, and no ban: this is the player's own server, in their
        // own page. An owner is left the owner.
        account->admin = true;
        account->adminTier = std::min(account->adminTier, kTopAdminTier);
        account->adminBanned = false;
        account->adminBannedAtMillis = 0;
        account->adminBannedBy.clear();
        // In memory until the database is next written: the periodic save half
        // a minute out, or sooner when the page goes away -- the offline
        // page's pagehide handler flushes every account and the database into
        // browser storage (persistAll), which is what keeps a grant made just
        // before the tab closes. Only a page that dies without that event (a
        // crash, a killed browser) can lose it.
        database_.markDirty();
    }

    // The session carries its own copy of the flag, taken at login: without
    // this the grant would not be real until the player logged in again. Every
    // connection signed into the account, by its id -- one account has one
    // live session (replaceOtherSessions), so this is that one.
    for (auto& [id, session] : sessions_) {
        if (!session.authenticated() || session.userId != userId) continue;
        session.admin = true;
        session.adminTier = account->adminTier;
        net::Connection* connection = listener_.find(id);
        if (connection == nullptr) continue;
        // The same resend a temporary grant does, and for the same reason: the
        // catalog's leading flag is where the client learns its standing, and
        // it is what un-hides the /admin rows in the command autocomplete.
        sendSkinCatalog(session, *connection);
        // With the database editor's key, where the key is a fixed one -- the
        // offline page's, the one caller of this, and the one place a player
        // has no file to read it out of. `/admin db` says it too; the key in a
        // server's file is never said (see the editor's branch of the console).
        const std::string editor =
            config_.fixedAdminDbKey.empty()
                ? std::string()
                : " The database editor's key here is " + escapedMarkup(config_.fixedAdminDbKey) +
                      ": /admin db " + escapedMarkup(config_.fixedAdminDbKey) + ".";
        sendSystem(*connection, "<span style=\"color: #ffb74d;\">You are now an admin. Use "
                                "/admin &lt;command&gt; or /help." +
                                    editor + "</span>");
    }
    return true;
}

void GameServer::revokeTempAdmin(net::ConnectionId id) {
    if (tempAdmins_.erase(id) == 0) return;
    Session* session = sessionFor(id);
    if (session == nullptr) return;
    // A flower steered on the strength of the grant goes back to its player
    // with it, now rather than at the next tick's check: the grant is what the
    // control was lent on. Only control the grantee HOLDS -- being steered by
    // somebody else has nothing to do with their own console.
    if (session->controlling != 0) {
        endControl(*session, "Control ended: your temporary admin access ended.", true);
    }
    // The client learns its admin standing from the skin catalog's leading
    // flag, and that flag is what un-hides the admin rows in its command
    // autocomplete. Resending it is how a revoked console disappears from the
    // grantee's screen rather than lingering until their next login.
    if (net::Connection* connection = listener_.find(id)) sendSkinCatalog(*session, *connection);
}

void GameServer::restateAdminStanding(const Account& account, const std::string& notice) {
    // Every connection signed into the account, by its id, as grantAdmin
    // walks them.
    for (auto& [id, session] : sessions_) {
        if (!session.authenticated() || session.userId != account.id) continue;
        session.admin = account.adminActive();
        session.adminTier = account.adminTier;
        // As a revoked grant does: control was taken on the standing that is
        // gone.
        if (!session.admin && session.controlling != 0) {
            endControl(session, "Control ended: your admin permissions were banned.", true);
        }
        // And the editor's key was typed by an admin who could use the editor,
        // which a ban or a demotion past tier 2 says this one cannot now: every
        // op re-checks, and an unban or promotion asks for the key again.
        if (!adminMay(session, AdminPower::GivePetals)) session.adminDbUnlockedFor.clear();
        net::Connection* connection = listener_.find(id);
        if (connection == nullptr) continue;
        // The catalog's leading flag is the client's standing: it closes the
        // admin panels and hides the /admin rows, or brings them back.
        sendSkinCatalog(session, *connection);
        sendSystem(*connection, notice);
    }
}

bool GameServer::resolveCommandTarget(const std::string& identifier, CommandTarget& out) {
    const std::string key = lowerCase(trimmed(identifier));
    if (key.empty()) return false;

    // Account name first: it is the spelling an admin types, it is unique, and
    // the server holds it -- no client chooses it.
    for (auto& entry : sessions_) {
        Session& session = entry.second;
        if (!session.playing()) continue;
        if (lowerCase(session.username) != key) continue;
        out = {session.entity, &session, session.username};
        return true;
    }

    // Then a bot, by nameplate: bots own no account, so the name is all there
    // is to type, and teleporting them is half of what the console is for.
    // Bots ONLY. A person's nameplate is any twenty printable bytes their
    // client sent, and anyone may wear anyone's: matched here, a flower named
    // after a player who is offline or on the title screen would take the
    // grant, the give or the control meant for that player. resolveSquadTarget
    // draws the same line.
    for (const Bot& bot : bots_) {
        if (bot.entity == NULL_ENTITY || !world_.isAlive(bot.entity)) continue;
        if (lowerCase(bot.name) != key) continue;
        out = {bot.entity, nullptr, bot.name};
        return true;
    }
    return false;
}

void GameServer::teleportEntity(Entity entity, Vec2 position) {
    if (!world_.isAlive(entity)) return;
    if (Transform* transform = world_.tryGet<Transform>(entity)) transform->position = position;
    // Velocity and knockback are properties of where the body WAS going. A
    // flower dropped across the map still carrying the impulse that was
    // pushing it there arrives sliding.
    if (Motion* motion = world_.tryGet<Motion>(entity)) motion->velocity = {0, 0};
    if (Knockback* knockback = world_.tryGet<Knockback>(entity)) *knockback = Knockback{};
    // No position on the wire: the client cuts its interpolation on any jump
    // past kTeleportSnapDistance (600 units) on its own, which every teleport
    // worth the name exceeds. One under that distance is close enough that
    // easing to it looks better than snapping. It does hear that it was
    // teleported, as the reference's playerTeleported told it, for the iris.
    sendTeleported(entity);
}

// ---------------------------------------------------------------------------
// The '/' dispatch
// ---------------------------------------------------------------------------

bool GameServer::handleChatCommand(Session& session, net::Connection& connection,
                                   const std::string& message) {
    if (message.empty() || message[0] != '/') return false;

    const std::string command = verbOf(message);
    const std::string verb = command == "/f" ? "/friend" : command;
    const std::string argument = argumentOf(message);
    const auto out = [&](const std::string& text) { sendSystem(connection, text); };

    if (verb == "/collection" || verb == "/ach" || verb == "/style" || verb == "/hunt") {
        if (!session.authenticated() || session.userId.empty() || session.arena || session.inRift ||
            session.controlling || session.controlledBy) {
            out("请在普通游戏状态使用。");
            return true;
        }
        if (session.nextCollectionMillis > clockMillis_) return true;
        session.nextCollectionMillis = clockMillis_ + 400;
        auto& record = database_.progress(session.userId);
        const auto& saved = std::as_const(record.extra);
        using Prize=std::pair<std::uint16_t,Rarity>;
        std::vector<Prize> prizes;
        auto sendCollection=[&](const AchievementSnapshot& stats) {
            ByteWriter packet;
            packet.u8(static_cast<std::uint8_t>(net::ServerMessage::CollectionState));
            packet.u32(huntingCoins(record));
            packet.u8(huntingEarned(record,database_.nowMillis()));
            packet.u8(std::min(8,stats.highestPetal));
            packet.u8(huntingMisses(record));
            packet.u8(prizes.size());
            for (auto [index,tier]:prizes) {
                packet.u16(index);
                packet.u8(rarityIndex(tier));
            }
            packet.u8(achievementIndex(saved["medalStyle"].asString().c_str())+1);
            packet.u8(kAchievementCount);
            for (int i=0;i<kAchievementCount;++i) {
                packet.u32(static_cast<std::uint32_t>(std::clamp(stats.values[i],0.0,kAchievements[i].target)));
                packet.boolean(saved["medals"][kAchievements[i].id].asBool());
            }
            connection.send(packet);
        };
        if (verb == "/hunt") {
            const int coins = huntingCoins(record);
            const int count=argument=="ten" ? 10 : argument=="roll" ? 1 : 0;
            if (!count || coins<count*5) {
                out("狩猎商店 · 余额 "+std::to_string(coins)+" · 今日 "+
                    std::to_string(huntingEarned(record,database_.nowMillis()))+
                    "/100 · 单抽 /hunt roll 需 5 币，十连 /hunt ten 需 50 币。");
                return true;
            }
            // Fix the pool for the whole transaction. Check repeated stacks before
            // committing anything, including the pity counter and the coin debit.
            const int ceiling=std::min(8,AchievementSnapshot(record).highestPetal);
            int misses=huntingMisses(record);
            std::array<std::vector<std::uint16_t>,kRarityCount> pools;
            for (int draw=0;draw<count;++draw) {
                const auto tier=huntingReward(rng_.below(1000),ceiling,misses);
                auto& pool=pools[rarityIndex(tier)];
                if (pool.empty()) for (auto index:content().petalDisplayOrder())
                    if (shopSellsPetal(index) && petalComesAt(content().petal(index),tier))
                        pool.push_back(index);
                if (pool.empty()) { out("本次奖池不可用，未扣币。"); return true; }
                const auto index=pool[rng_.below(pool.size())];
                const auto key="petal_"+content().petal(index).id;
                const auto pending=std::count(prizes.begin(),prizes.end(),Prize{index,tier});
                if (record.itemCount(tier,key)>=kMaxStackCount-pending) {
                    out("背包已满，整次抽取取消，未扣币。"); return true;
                }
                prizes.emplace_back(index,tier);
                misses=nextHuntMisses(misses,ceiling,tier);
            }
            for (auto [index,tier]:prizes)
                record.addItem(tier,"petal_"+content().petal(index).id,1);
            record.extra["huntMisses"]=misses;
            record.extra["huntingCoins"]=coins-count*5;
            database_.markDirty();
            sendProfile(session,connection);
            sendCollection(AchievementSnapshot(record));
            out("获得 "+std::to_string(count)+" 枚花瓣 · 狩猎商店查看结果 · 剩余 "+std::to_string(coins-count*5));
            return true;
        }
        int number = 1;
        constexpr int pages = (kAchievementCount+4)/5;
        if ((!argument.empty() && !parseInteger(argument,number)) ||
            (verb=="/ach" && (number<1 || number>pages)) ||
            (verb=="/style" && (argument.empty() || number<0 || number>kAchievementCount)) ||
            (verb=="/collection" && !argument.empty())) {
            out("/ach 1–"+std::to_string(pages)+" · /style 0–"+std::to_string(kAchievementCount));
            return true;
        }
        AchievementSnapshot snapshot(record);
        if (unlockMedals(record,snapshot)) database_.markDirty();
        if (verb=="/collection") { sendCollection(snapshot); return true; }
        if (verb=="/style") {
            const std::string id = number ? kAchievements[number-1].id : "";
            if (number && !saved["medals"][id].asBool()) { out("尚未解锁这个名牌。"); return true; }
            record.extra["medalStyle"]=id;
            for (auto body:bodiesOf(session))
                if (body!=NULL_ENTITY) if (auto* v=world_.tryGet<PlayerVisuals>(body)) v->medalStyle=number;
            database_.markDirty();
            sendCollection(snapshot);
            out(number ? "已佩戴 · "+std::string(medalNames[number-1]) : "已恢复默认名牌。");
            return true;
        }
        std::ostringstream page;
        page<<"成就手册 "<<number<<"/"<<pages<<" · /ach 页码 · /style 编号";
        for (int i=(number-1)*5;i<std::min(number*5,kAchievementCount);++i) {
            const auto& a=kAchievements[i];
            const bool done=saved["medals"][a.id].asBool();
            page<<"<br/>"<<i+1<<". ";
            if (!done && a.secret) { page<<"隐藏成就"; continue; }
            page<<medalNames[i]<<" · "<<medalGoals[i];
            if (done) page<<(saved["medalStyle"].asString()==a.id?" [佩戴中]":" [已解锁]");
            else page<<" ("<<snapshot.values[i]<<"/"<<a.target<<")";
        }
        out(page.str());
        return true;
    }
    if (verb == "/rift") {
        handleRiftCommand(session, connection, argument);
        return true;
    }
    if (verb == "/run-loot") {
        if (!session.playing() || !isStanding(world_, session.entity)) {
            out("请在存活时查看本局收集。");
            return true;
        }
        const auto sendRunStats = [&](net::ServerMessage message, const auto& entries) {
            ByteWriter reply;
            reply.u8(static_cast<std::uint8_t>(message));
            reply.u32(static_cast<std::uint32_t>(entries.size()));
            for (const auto& [entry, count] : entries) {
                reply.u16(entry.first);
                reply.u8(static_cast<std::uint8_t>(entry.second));
                reply.u32(count);
            }
            connection.send(reply);
        };
        sendRunStats(net::ServerMessage::RunLoot, session.runLoot);
        sendRunStats(net::ServerMessage::RunKills, session.runKills);
        return true;
    }
    if (session.inRift && !effectiveAdmin(session)) return true;

    if (verb == "/forge") {
        out("唯一花瓣需在泰坦处查看持有人、保护期和价格，确认后争夺。");
        return true;
    }

    if (verb == "/server-status") {
        if (!effectiveAdmin(session) && !canModeratePublicSkins(session)) {
            out("Command does not exist.");
            return true;
        }
        const auto online = std::count_if(sessions_.begin(), sessions_.end(),
            [](const auto& entry) { return entry.second.authenticated(); });
        std::ostringstream report;
        report << "服务器状态 · 协议 " << net::kProtocolVersion << " · 在线 " << online
               << " · 游戏中 " << playerCount() << " · 目标 "
               << simulationPacing_.ticksPerSecond() << " TPS";
        if (lastMeasuredTps_ > 0.0)
            report << " · 上个采样窗实际 " << std::fixed << std::setprecision(1) << lastMeasuredTps_ << " TPS";
        else
            report << " · 实际 TPS 正在采样";
        out(report.str());
        return true;
    }

    if (verb == "/wave") {
        if (argument == "rank" || argument == "rank last") {
            const bool previous = argument == "rank last";
            const auto rows = database_.waveWeeklyRanking(previous);
            std::ostringstream report;
            report << (previous ? "Wave 上周结算" : "Wave 本服周榜") << "（北京时间周一 00:00 换榜）";
            if (rows.empty()) report << " · 暂无通关记录";
            for (std::size_t i = 0; i < std::min<std::size_t>(10, rows.size()); ++i) {
                report << "<br/>" << i + 1 << ". " << escapedMarkup(rows[i].username) << " · " << rows[i].cleared << " 波";
            }
            if (session.authenticated()) {
                if (auto own = std::find_if(rows.begin(), rows.end(), [&](const auto& row) {
                    return row.userId == session.userId;
                }); own != rows.end()) {
                    report << "<br/>你的排名 · " << std::distance(rows.begin(), own) + 1 << " · " << own->cleared << " 波";
                }
            }
            out(report.str());
            return true;
        }
        if (!session.playing() || session.controlling != 0 ||
            session.controlledBy != 0 || !dungeons_) {
            out("当前状态无法操作试炼房。");
        } else {
            out(dungeons_->waveCommand(world_, *terrain_, session.entity, argument, rng_, clockMillis_));
        }
        return true;
    }

    if (verb == "/dungeon-leave") {
        if (!session.playing() || !isStanding(world_, session.entity) ||
            session.controlling != 0 || session.controlledBy != 0 || !dungeons_) {
            out("You cannot leave a dungeon in your current state.");
            return true;
        }
        const Entity player = session.entity;
        const auto origin = world_.get<Transform>(player).realm;
        const Body& body = world_.get<Body>(player);
        Realm destination;
        Vec2 landing;
        if (!dungeons_->exitFor(origin, rng_, body.radius, destination, landing)) {
            out("You are not inside an active termite mound.");
            return true;
        }
        moveEntityToRealm(player, destination, landing);
        if (world_.get<Transform>(player).realm == origin)
            out("You cannot leave a dungeon in your current state.");
        else
            out("You left the termite mound.");
        return true;
    }

    if (verb == "/orb") {
        if (!session.authenticated() || session.userId.empty() || session.arena ||
            session.inRift || session.controlling || session.controlledBy) {
            out("请在普通游戏状态设置宝珠。");
            return true;
        }
        const char* help = "/orb keep 触角 保留普通版，/orb auto 触角 恢复转化，/orb list 查看，/orb clear 清空。按原掉落名称设置，受总开关限制。";
        if (argument.empty()) { out(help); return true; }
        auto& extra = database_.progress(session.userId).extra;
        if (argument == "list") {
            std::string line = "保留普通掉落";
            for (const auto& [id, value] : std::as_const(extra)["orbKeep"].members()) {
                if (!value.asBool() || content().petalIndex(id) == kInvalidIndex) continue;
                if (line.size() + id.size() > 175) { out(line); line = "续"; }
                line += " " + id;
            }
            out(line + "。");
            return true;
        }
        if (argument == "clear") {
            extra.erase("orbKeep");
            out("已清空宝珠保留名单。");
        } else {
            const bool keep = argument.rfind("keep ", 0) == 0;
            if (!keep && argument.rfind("auto ", 0) != 0) { out(help); return true; }
            const auto name = argument.substr(5);
            auto index = content().petalIndex(name);
            if (index == kInvalidIndex) {
                struct Label { const char* id; const char* zh; };
                static constexpr Label labels[] = {
#include "shared/game/petal_names_zh.inc"
                };
                for (const auto& label : labels) if (name == label.zh) {
                    auto match = content().petalIndex(label.id);
                    if (match == kInvalidIndex) continue;
                    if (index != kInvalidIndex && index != match) {
                        out("名称重复，请用英文物品编号。"); return true;
                    }
                    index = match;
                }
            }
            if (index == kInvalidIndex || content().petal(index).isAdminPetal) {
                out("找不到普通掉落名称。"); return true;
            }
            const auto& id = content().petal(index).id;
            if (keep) extra["orbKeep"][id] = true;
            else extra["orbKeep"].erase(id);
            out(std::string(keep ? "保留普通掉落 " : "跟随宝珠总开关 ") + id);
        }
        database_.markDirty();
        for (Entity body : bodiesOf(session))
            if (world_.isAlive(body) && world_.has<PlayerAccount>(body))
                world_.ensure<OrbFilter>(body).load(extra, content());
        return true;
    }

    if (verb == "/magnetism") {
        if (!argument.empty()) {
            out("/magnetism");
            return true;
        }
        if (!session.playing() || !isStanding(world_, session.entity)) {
            out("请在存活时查看磁性范围。 / Join alive to view magnetism range.");
            return true;
        }
        const auto* modifiers = world_.tryGet<PlayerModifiers>(session.entity);
        const double pickup = lootPickupReach(world_.tryGet<Body>(session.entity),
                                             modifiers ? modifiers->magnetism : 0.0);
        const double pull = modifiers ? modifiers->ringMagnetism : 0.0;
        std::ostringstream report;
        report << std::fixed << std::setprecision(1)
               << "拾取 / Pickup: " << pickup << " · 戒指牵引 / Ring pull: " << pull;
        out(report.str());
        return true;
    }

    if (verb == "/dps") {
        if (!session.playing() || !combat_) return true;
        if (argument == "reset") {
            combat_->resetPracticeDamage(session.entity);
            out("\u5df2\u6e05\u7a7a\u4f60\u7684\u6728\u6869\u4f24\u5bb3\u8bb0\u5f55\u3002");
            return true;
        }
        if (!argument.empty()) {
            out("/dps | /dps reset");
            return true;
        }
        const auto rows = combat_->practiceDamage(session.entity, clockMillis_);
        if (rows.empty()) {
            out("\u8fd1 10 \u79d2\u6ca1\u6709\u6728\u6869\u4f24\u5bb3\u3002\u653b\u51fb\u6728\u6869\u540e\u518d\u8f93\u5165 /dps\u3002");
            return true;
        }
        double total = 0.0;
        for (const auto& row : rows) total += row.amount;

        std::ostringstream report;
        report << std::fixed << std::setprecision(1) << "\u6728\u6869\u8fd1 10 \u79d2\u5e73\u5747 "
               << total / CombatSystem::kPracticeSeconds << " DPS";
        constexpr std::size_t maxRows = 8;
        double other = 0.0;
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const auto& row = rows[i];
            if (i >= maxRows) {
                other += row.amount;
                continue;
            }
            using Source = CombatSystem::PracticeSource;
            const char* category = "\u5176\u4ed6";
            switch (row.source) {
            case Source::Petal: category = "\u82b1\u74e3"; break;
            case Source::Summon: category = "\u53ec\u5524"; break;
            case Source::Burn: category = "\u6301\u7eed\u71c3\u70e7"; break;
            case Source::Poison: category = "\u6301\u7eed\u6bd2\u4f24"; break;
            case Source::Reflect: category = "\u53cd\u4f24"; break;
            case Source::Field: category = "\u8303\u56f4\u6548\u679c"; break;
            case Source::Other: break;
            }
            report << "<br/>" << category;
            if (row.petal < content().petalCount()) {
                report << " \u00b7 " << rarityLabel(row.rarity) << ' '
                       << escapedMarkup(content().petal(row.petal).name);
            }
            report << " \u00b7 " << row.amount / CombatSystem::kPracticeSeconds
                   << " DPS (" << row.amount / total * 100.0 << "%)";
        }
        if (other > 0.0) report << "<br/>\u5176\u4f59\u6765\u6e90 \u00b7 " << other / CombatSystem::kPracticeSeconds << " DPS";
        out(report.str());
        return true;
    }

    // -- channel shorthands ------------------------------------------------

    if (verb == "/g") {
        // An empty `/g` is not answered at all, which is what the reference
        // does with it: there is nothing to say and nothing to send.
        if (argument.empty()) return true;
        if (speakerMuted(session, connection)) return true;
        const std::string guildName = guildNameForUser(session.username);
        if (guildName.empty()) {
            out("You are not in a guild.");
            return true;
        }
        const Json& membership = database_.storedTable("guilds")[guildName];
        if (membership["mutedUntilMillis"][session.userId].asDouble() > static_cast<double>(database_.nowMillis())) {
            out("你已被会长禁言，暂时不能在本公会频道发言。");
            return true;
        }
        // Billed as a line said to other players, which is what it is: on the
        // command budget alone a guild could be buried at two lines a second.
        if (!spend(session.chatAllowance)) {
            sendNotice(connection, net::NoticeSeverity::Warning,
                       "You are sending messages too quickly.");
            return true;
        }
        std::string said = argument;
        if (!screenChatLine(session, connection, net::ChatChannel::Guild, "", said)) return true;
        const Json& guild = database_.storedTable("guilds")[guildName];
        const Json& members = guild["memberUsernames"];
        for (std::size_t i = 0; i < members.size(); ++i) {
            if (net::Connection* peer = connectionForUser(members[i].asString())) {
                // Signed with the speaker alone: the channel is what tags the
                // line "[Guild]" in the transcript, and a member can only ever
                // be in the one guild.
                sendChatTo(*peer, net::ChatChannel::Guild, session.username, said);
            }
        }
        return true;
    }

    if (verb == "/s") {
        if (argument.empty()) return true;
        if (speakerMuted(session, connection)) return true;
        const Squad* squad = squads_.forMember(squadIdOf(session));
        if (squad == nullptr) {
            out("You are not in a squad.");
            return true;
        }
        // Billed as a guild line is.
        if (!spend(session.chatAllowance)) {
            sendNotice(connection, net::NoticeSeverity::Warning,
                       "You are sending messages too quickly.");
            return true;
        }
        std::string said = argument;
        if (!screenChatLine(session, connection, net::ChatChannel::Squad, "", said)) return true;
        // Signed with the speaker alone, as a guild line is: the channel is
        // what tags it "[Squad]".
        for (const SquadMemberId& member : squad->members) {
            if (net::Connection* peer = squadConnection(member)) {
                sendChatTo(*peer, net::ChatChannel::Squad, session.username, said);
            }
        }
        return true;
    }

    if (verb == "/l" || verb == "/local") {
        // Speech, not a question: the public line's own path bills it and
        // checks the mute.
        if (argument.empty()) return true;
        sayInPublic(session, connection, net::ChatChannel::Local, argument);
        return true;
    }

    if (verb == "/report") {
        const auto& db = std::as_const(database_);
        const auto* reporter = db.findUserById(session.userId);
        Session* target = sessionForUser(argument);
        const double now = database_.nowMillis();
        if (!reporter || !target || target->userId == session.userId || target->recentLines.empty() ||
            wallClockMillis_ - target->recentLines.back().atMillis > kReportWindowMillis) {
            out("Select another player who recently spoke on this server.");
            return true;
        }
        Account* account = database_.findUserById(target->userId);
        if (!account || account->adminActive() || account->muted ||
            account->extra["reportMuteUntil"].asDouble() > now) {
            out("This player cannot receive another report now.");
            return true;
        }
        const auto result = countChatReport(account->extra, session.userId,
            database_.accountAddressHash(addressKey(session.clientAddress)), now);
        if (result == ReportResult::Duplicate) {
            out("This report has already been counted.");
            return true;
        }
        database_.markDirty();
        if (result == ReportResult::Muted) {
            if (auto* peer = listener_.find(target->connection))
                sendSystem(*peer, "You have been temporarily muted after multiple chat reports.");
        }
        out("Chat report received.");
        return true;
    }
    if (verb == "/friend" || verb == "/block" || verb == "/unblock") {
        if (!session.authenticated()) return true;
        const auto& db = std::as_const(database_);
        const auto words = splitWords(argument);
        const auto action = verb == "/friend" ? (words.empty() ? "list" : words[0]) : verb.substr(1);
        const auto* record = db.findProgress(session.userId);
        const Json emptySocial;
        const auto& saved = record ? record->extra["social"] : emptySocial;
        const auto contains = [](const Json& array, const std::string& other) {
            const auto& values = array.items();
            return std::any_of(values.begin(), values.end(),
                [&](const Json& value) { return value.asString() == other; });
        };
        const auto erase = [](Json& array, const std::string& other) {
            auto& values = array.items();
            values.erase(std::remove_if(values.begin(), values.end(),
                [&](const Json& value) { return value.asString() == other; }), values.end());
        };
        const bool friendCommand = verb == "/friend";
        if (friendCommand && action == "list") {
            int page = 1;
            if (words.size() > 1 && (!parseInteger(words[1], page) || page < 1)) page = 1;
            const auto& ids = saved["friends"].items();
            if (ids.empty()) {
                out("好友列表为空。可右键聊天里的玩家名添加好友。");
                return true;
            }
            constexpr std::size_t perPage = 8;
            const auto pages = (ids.size() + perPage - 1) / perPage;
            const auto index = std::min<std::size_t>(page - 1, pages - 1);
            out("好友 · " + std::to_string(index + 1) + "/" + std::to_string(pages) +
                " · 右键昵称可私聊或邀请组队 · /friend list 页码");
            for (auto i = index * perPage; i < std::min(ids.size(), (index + 1) * perPage); ++i) {
                const auto* account = db.findUserById(ids[i].asString());
                if (!account) continue;
                const auto* friendRecord = db.findProgress(account->id);
                const std::string state = sessionForUser(account->username) ? "在线" : "离线";
                sendChatTo(connection, net::ChatChannel::FriendEntry, account->username,
                    state + " · Lv." + std::to_string(levelFromTotalXp(friendRecord ? friendRecord->totalXp : 0.0).level));
            }
            return true;
        }
        if (friendCommand && (action == "requests" || action == "blocked")) {
            const auto& ids = saved[action == "requests" ? "requests" : "blocked"].items();
            std::string lines;
            for (const auto& id : ids) {
                const auto* account = db.findUserById(id.asString());
                if (!account) continue;
                if (lines.size() > 1400) break;
                lines += "<br/>@" + account->username;
            }
            out(lines.empty() ? "列表为空。" : "玩家列表" + lines);
            return true;
        }
        if (friendCommand && action == "loadout" && words.size() == 2 &&
            (words[1] == "on" || words[1] == "off")) {
            database_.progress(session.userId).extra["social"]["shareLoadout"] = words[1] == "on";
            database_.markDirty();
            out(words[1] == "on" ? "已向好友开放装备栏。" : "已关闭好友装备展示。");
            return true;
        }
        if (friendCommand && action == "inventory" && words.size() == 2 &&
            (words[1] == "on" || words[1] == "off")) {
            const bool open = words[1] == "on";
            database_.progress(session.userId).extra["social"]["shareInventory"] = open;
            database_.markDirty();
            out(open ? "已向好友开放背包。" : "已关闭好友背包展示。");
            return true;
        }
        const bool knownAction = action == "add" || action == "accept" || action == "remove" ||
            action == "decline" || action == "profile" || action == "bag" ||
            action == "block" || action == "unblock";
        const bool pagedBag = friendCommand && action == "bag" && words.size() == 3;
        if (!knownAction || (!pagedBag && words.size() != (friendCommand ? 2u : 1u))) {
            out("好友命令：/friend add|accept|decline|remove|profile 昵称，/friend requests，"
                "/friend loadout on|off，/friend inventory on|off，/friend bag 昵称 [页码]，"
                "/block 昵称，/unblock 昵称，/friend blocked");
            return true;
        }
        const auto* target = db.findUser(pagedBag ? words[1] : words.back());
        if (!target || target->id == session.userId) {
            out("找不到可执行该操作的玩家。");
            return true;
        }
        const auto* peerRecord = db.findProgress(target->id);
        const auto& peerSaved = peerRecord ? peerRecord->extra["social"] : emptySocial;
        if (action == "profile" || action == "bag") {
            if (!contains(saved["friends"], target->id) ||
                !contains(peerSaved["friends"], session.userId) ||
                socialContactBlocked(session.userId, target->id)) {
                out("只能查看好友资料。");
                return true;
            }
            if (action == "bag") {
                if (!peerRecord || !peerSaved["shareInventory"].asBool()) {
                    out("对方尚未开放背包。");
                    return true;
                }
                int page = 1;
                if (pagedBag && (!parseInteger(words[2], page) || page < 1)) page = 1;
                std::vector<std::string> rows;
                for (const auto& tier : peerRecord->inventory.keys()) {
                    Rarity rarity;
                    if (!tryParseRarity(tier, rarity) || rarity == Rarity::Admin) continue;
                    for (const auto& [key, value] : peerRecord->inventory[tier].members()) {
                        const int copies = PlayerRecord::stackCount(value);
                        if (copies <= 0) continue;
                        auto index = content().petalIndex(key);
                        if (index == kInvalidIndex && key.rfind("petal_", 0) == 0)
                            index = content().petalIndex(key.substr(6));
                        if (index == kInvalidIndex || content().petal(index).isAdminPetal) continue;
                        rows.push_back(rarityLabel(rarity) + std::string(" ") +
                            escapedMarkup(content().petal(index).name) + " ×" + std::to_string(copies));
                    }
                }
                if (rows.empty()) {
                    out("好友背包为空。");
                    return true;
                }
                constexpr std::size_t perPage = 8;
                const auto pages = (rows.size() + perPage - 1) / perPage;
                const auto selected = std::min<std::size_t>(page - 1, pages - 1);
                std::string text = "@" + target->username + " 的背包 · " +
                    std::to_string(selected + 1) + "/" + std::to_string(pages);
                for (auto i = selected * perPage; i < std::min(rows.size(), (selected + 1) * perPage); ++i)
                    text += "<br/>" + rows[i];
                out(text);
                return true;
            }
            double damage = 0.0;
            if (peerRecord) {
                for (const auto& row : peerRecord->extra["practiceRecords"]["rows"].items())
                    if (row["public"].asBool() && !practiceHistorical(row))
                        damage = std::max(damage, row["damage"].asDouble());
            }
            std::string text = "@" + target->username + " · Lv." +
                std::to_string(levelFromTotalXp(peerRecord ? peerRecord->totalXp : 0.0).level) +
                (damage > 0.0 ? " · DPS " + std::to_string(damage / net::kPracticeWindowSeconds) : " · 未公开 DPS");
            text += sessionForUser(target->username) ? " · 在线" : " · 离线";
            if (peerSaved["shareInventory"].asBool())
                text += "<br/>背包已开放 · /friend bag " + target->username;
            if (peerRecord && peerSaved["shareLoadout"].asBool()) {
                text += "<br/>装备栏";
                for (std::size_t i = 0; i < std::min(peerRecord->loadout.size(),
                     static_cast<std::size_t>(kLoadoutActiveSlots)); ++i) {
                    const auto& item = peerRecord->loadout[i];
                    if (!item) continue;
                    text += "<br/>" + std::to_string(i + 1) + ". " + escapedMarkup(item->petalType) + " " +
                        rarityLabel(item->rarity);
                }
            }
            out(text);
            return true;
        }
        if ((action == "add" || action == "accept") && socialContactBlocked(session.userId, target->id)) {
            out("该玩家当前无法接收好友请求。");
            return true;
        }
        if (action == "add" && (contains(saved["friends"], target->id) ||
            contains(peerSaved["requests"], session.userId) || peerSaved["requests"].size() >= 50)) {
            out("已发送过请求，或对方暂时无法接收。");
            return true;
        }
        if (action == "accept" && (!contains(saved["requests"], target->id) ||
            saved["friends"].size() >= 100 || peerSaved["friends"].size() >= 100)) {
            out("暂无该请求，或好友列表已满。");
            return true;
        }
        if (action == "block" && !contains(saved["blocked"], target->id) && saved["blocked"].size() >= 100) {
            out("黑名单已满。");
            return true;
        }
        auto& mine = database_.progress(session.userId).extra["social"];
        auto& theirs = database_.progress(target->id).extra["social"];
        if (action == "add") {
            theirs["requests"].push(session.userId);
            if (net::Connection* peer = connectionForUser(target->username))
                sendSystem(*peer, "@" + session.username + " 申请加你为好友。使用 /friend accept " + session.username + " 同意。");
        } else if (action == "accept") {
            erase(mine["requests"], target->id);
            erase(theirs["requests"], session.userId);
            mine["friends"].push(target->id);
            theirs["friends"].push(session.userId);
        } else if (action == "decline") {
            erase(mine["requests"], target->id);
        } else if (action == "unblock") {
            erase(mine["blocked"], target->id);
        } else {
            erase(mine["friends"], target->id);
            erase(theirs["friends"], session.userId);
            if (action == "block") {
                erase(mine["requests"], target->id);
                erase(theirs["requests"], session.userId);
                if (!contains(mine["blocked"], target->id)) mine["blocked"].push(target->id);
            }
        }
        database_.markDirty();
        out(action == "block" ? "已拉黑该玩家。" : action == "add" ? "已发送好友请求。" : "好友设置已更新。");
        return true;
    }

    if (verb == "/w" || verb == "/whisper") {
        const std::vector<std::string> words = splitWords(argument);
        const std::string message =
            words.empty() ? std::string() : argumentOf(argument);
        if (words.empty() || message.empty()) {
            out("Usage: /w &lt;player&gt; &lt;message&gt;");
            return true;
        }
        if (speakerMuted(session, connection)) return true;
        const Session* target = sessionForUser(words[0]);
        net::Connection* peer = target != nullptr ? listener_.find(target->connection) : nullptr;
        if (peer == nullptr) {
            out("No player named " + words[0] + " is online.");
            return true;
        }
        if (target == &session) {
            out("You cannot whisper to yourself.");
            return true;
        }
        if (socialContactBlocked(session.userId, target->userId)) {
            out("该玩家目前无法接收私聊。");
            return true;
        }
        // Billed as a line said to another player, which is what it is: the
        // command budget alone would let one player bury another in whispers.
        if (!spend(session.chatAllowance)) {
            sendNotice(connection, net::NoticeSeverity::Warning,
                       "You are sending messages too quickly.");
            return true;
        }
        // Each side's copy names the OTHER party, so either one can answer by
        // whispering to whoever their latest line names. The name is the
        // account's own spelling, not what was typed.
        std::string said = message;
        if (!screenChatLine(session, connection, net::ChatChannel::Whisper, target->username, said)) {
            return true;
        }
        sendChatTo(*peer, net::ChatChannel::Whisper, session.username, said);
        sendChatTo(connection, net::ChatChannel::WhisperSent, target->username, said);
        return true;
    }

    // -- squads ------------------------------------------------------------
    //
    // The short spellings players bring from florr: /sqi bob, /sqa, /sqd,
    // /sqc 007, /sql -- each is exactly its long form.
    static constexpr std::pair<const char*, const char*> kSquadShorthands[] = {
        {"/sqi", "invite"}, {"/sqa", "accept"}, {"/sqd", "decline"},
        {"/sqc", "code"}, {"/sql", "leave"},
    };
    for (const auto& [shorthand, sub] : kSquadShorthands) {
        if (verb != shorthand) continue;
        const std::vector<std::string> words = splitWords(message);
        runSquadCommand(session, connection, sub, words.size() > 1 ? words[1] : std::string());
        return true;
    }
    // The reference accepts both spellings of every one of these -- `/squad
    // invite bob` and `/squad-invite bob` -- by rewriting the hyphen form into
    // the space form before it parses. Same here, so there is ONE parser and
    // the two spellings cannot answer differently.
    if (verb == "/squad" || verb.rfind("/squad-", 0) == 0) {
        const std::vector<std::string> words = splitWords(message);
        std::string sub;
        std::size_t firstArgument = 1;
        if (verb == "/squad") {
            sub = words.size() > 1 ? lowerCase(words[1]) : std::string();
            firstArgument = 2;
        } else {
            sub = verb.substr(std::string("/squad-").size());
        }
        runSquadCommand(session, connection,
                        sub, words.size() > firstArgument ? words[firstArgument] : std::string());
        return true;
    }

    // -- the admin console -------------------------------------------------

    if (verb == "/admin" || verb == "/cmd") {
        if (!effectiveAdmin(session)) {
            // A banned admin already knows the console is there, so they are
            // told why it does not answer.
            const Account* own = std::as_const(database_).findUserById(session.userId);
            if (own != nullptr && own->admin && own->adminBanned) {
                out("You are banned from using admin permissions.");
                return true;
            }
            // The browser build denies the command's EXISTENCE rather than the
            // permission, and so does this: telling a stranger that a console
            // is there is half of finding a way into it.
            out("Command does not exist.");
            return true;
        }
        if (argument.empty()) {
            out(kUnknownCommand);
            return true;
        }
        runAdminCommand(session, connection, argument);
        return true;
    }

    // -- guilds ------------------------------------------------------------
    //
    // Routed into the same cores the guild panel's binary messages use, so the
    // two roads cannot disagree about who may do what.

    if (verb == "/guild-mute" || verb == "/guild-unmute") {
        const std::string tag = guildNameForUser(session.username);
        const Json& current = database_.storedTable("guilds")[tag];
        const bool mute = verb == "/guild-mute";
        const bool leader = !tag.empty() && lowerCase(current["leaderUsername"].asString()) == lowerCase(session.username);
        const auto deputies = guildDeputies(current);
        const bool deputy = std::any_of(deputies.begin(), deputies.end(), [&](const auto& name) {
            return lowerCase(name) == lowerCase(session.username);
        });
        if (!leader && (mute || !deputy)) {
            out("仅会长可以禁言；会长和副会长可以解除本公会禁言。");
            return true;
        }
        std::istringstream args(argument);
        std::string target, duration, extra;
        args >> target >> duration >> extra;
        int minutes = 5;
        if ((!mute && !duration.empty()) || !extra.empty() ||
            (!duration.empty() && duration != "1" && duration != "5" && duration != "10" && duration != "30")) {
            out("用法：/guild-mute <账号> [1|5|10|30分钟]；/guild-unmute <账号>。");
            return true;
        }
        if (!duration.empty()) minutes = std::stoi(duration);
        const int memberIndex = guildMemberIndex(current, target);
        if (memberIndex < 0) {
            out("请选择本公会的成员：/guild-mute <账号> 或 /guild-unmute <账号>。");
            return true;
        }
        const std::string member = current["memberUsernames"][static_cast<std::size_t>(memberIndex)].asString();
        const Account* account = std::as_const(database_).findUser(member);
        if (!account || (mute && (account->id == session.userId || account->adminActive()))) {
            out("不能对自己或正式管理员执行公会禁言。");
            return true;
        }
        // Guild scope only. The persisted key follows the server-held account
        // identity, never its display name or the text supplied to a command.
        const double now = static_cast<double>(database_.nowMillis());
        const double prior = current["mutedUntilMillis"][account->id].asDouble();
        const double until = mute ? std::min(now + 60.0 * 60000.0,
            std::max(now, prior) + minutes * 60000.0) : 0.0;
        database_.rawTable("guilds")[tag]["mutedUntilMillis"][account->id] = Json(until);
        database_.markDirty();
        out(mute ? "已限时禁言该成员，仅本公会频道生效；累计最多60分钟。" : "已解除该成员的公会禁言。");
        if (net::Connection* peer = connectionForUser(member))
            sendSystem(*peer, mute ? "你已被会长限时禁言，仅影响本公会频道，到时自动解除。" : "公会管理者已解除你的公会禁言。");
        return true;
    }
    if (verb == "/guild-create") {
        // The tag first, then everything after it as the display name, so
        // `/guild-create ALPHA Alpha Squad` names the guild in one go
        // and the old one-word form still makes a guild named after its tag.
        const std::size_t gap = argument.find_first_of(" \t");
        const std::string tag = argument.substr(0, gap);
        const std::string displayName =
            gap == std::string::npos ? std::string() : trimmed(argument.substr(gap));
        guildCreate(session, connection, tag, displayName);
        return true;
    }
    if (verb == "/guild-rename") {
        guildEdit(session, connection, argument, std::nullopt);
        return true;
    }
    if (verb == "/guild-description") {
        // A bare `/guild-description` clears it.
        guildEdit(session, connection, std::nullopt, argument);
        return true;
    }
    if (verb == "/guild-invite") { guildInvite(session, connection, argument); return true; }
    if (verb == "/guild-kick")   { guildKick(session, connection, argument); return true; }
    if (verb == "/guild-transfer") { guildTransfer(session, connection, argument); return true; }
    if (verb == "/guild-deputy") { guildDeputy(session, connection, argument); return true; }
    if (verb == "/guild-undeputy") { guildDeputy(session, connection, argument, true); return true; }
    if (verb == "/guild-accept") { handleGuildAccept(session, connection); return true; }
    if (verb == "/guild-decline"){ handleGuildDecline(session, connection); return true; }
    if (verb == "/guild-leave")  { handleGuildLeave(session, connection); return true; }
    if (verb == "/guild-squad")  { handleGuildSquadAll(session, connection); return true; }

    if (verb == "/guild-applications" || verb == "/guild-review") {
        const std::string tag = guildNameForUser(session.username);
        const auto& db = std::as_const(database_);
        const auto& guild = db.storedTable("guilds")[tag];
        if (tag.empty() || lowerCase(guild["leaderUsername"].asString()) != lowerCase(session.username)) {
            out("仅会长可以管理入会申请。");
            return true;
        }
        if (verb == "/guild-applications") {
            if (argument == "on" || argument == "off") {
                database_.rawTable("guilds")[tag]["applicationsOpen"] = argument == "on";
                database_.markDirty();
                out(argument == "on" ? "已开放入会申请。" : "已关闭新申请。");
                return true;
            }
            std::string lines;
            for (const auto& id : guild["applications"].items()) {
                const auto* applicant = db.findUserById(id.asString());
                const auto* record = applicant ? db.findProgress(applicant->id) : nullptr;
                if (!applicant || !guildNameForUser(applicant->username).empty()) continue;
                double publicDamage = 0.0;
                if (record) {
                    for (const auto& row : record->extra["practiceRecords"]["rows"].items()) {
                        if (row["public"].asBool() && !practiceHistorical(row))
                            publicDamage = std::max(publicDamage, row["damage"].asDouble());
                    }
                }
                if (lines.size() > 1500) break;
                lines += "<br/>@" + applicant->username + " Lv." +
                    std::to_string(levelFromTotalXp(record ? record->totalXp : 0.0).level) +
                    (publicDamage > 0.0
                        ? " · DPS " + std::to_string(publicDamage / net::kPracticeWindowSeconds)
                        : " · 未公开 DPS");
            }
            out(lines.empty() ? "暂无待审入会申请。"
                              : "入会申请 · /guild-review accept|reject 昵称" + lines);
            return true;
        }
        const auto decision = splitWords(argument);
        if (decision.size() != 2 || (decision[0] != "accept" && decision[0] != "reject")) {
            out("用法 /guild-review accept|reject 昵称");
            return true;
        }
        const auto* applicant = db.findUser(decision[1]);
        const auto& pending = guild["applications"].items();
        if (!applicant || std::none_of(pending.begin(), pending.end(),
            [&](const Json& id) { return id.asString() == applicant->id; })) {
            out("没有该玩家的入会申请。");
            return true;
        }
        const bool accept = decision[0] == "accept";
        if (accept && (socialContactBlocked(session.userId, applicant->id) ||
                       guild["memberUsernames"].size() >= kMaxGuildSize ||
                       !guildNameForUser(applicant->username).empty())) {
            out("公会已满，或该玩家已加入其他公会。");
            return true;
        }
        auto& updated = database_.rawTable("guilds")[tag];
        auto& applications = updated["applications"].items();
        applications.erase(std::remove_if(applications.begin(), applications.end(),
            [&](const Json& id) { return id.asString() == applicant->id; }), applications.end());
        if (accept) updated["memberUsernames"].push(applicant->username);
        database_.markDirty();
        out(accept ? "已通过入会申请。" : "已拒绝入会申请。");
        if (accept) {
            sendGuildSystem(updated, applicant->username + " has joined the guild.");
            broadcastGuildRoster(updated);
        }
        return true;
    }

    if (verb == "/guild-info") {
        const std::string guildName = guildNameForUser(session.username);
        if (guildName.empty()) {
            out("You are not in a guild.");
            return true;
        }
        const Json& guild = database_.storedTable("guilds")[guildName];
        const Json& members = guild["memberUsernames"];
        const std::string leader = lowerCase(guild["leaderUsername"].asString());
        const auto deputies = guildDeputies(guild);
        const auto query = lowerCase(argument);
        std::string lines;
        for (std::size_t i = 0; i < members.size(); ++i) {
            const std::string member = members[i].asString();
            if (!query.empty() && lowerCase(member).find(query) == std::string::npos) continue;
            if (!lines.empty()) lines += "<br/>";
            // A green dot for an online member, grey for one who is not --
            // with U+2022 where the reference writes U+25CF, which is the one
            // character in any of these lines this client's font cannot draw.
            lines += sessionForUser(member) != nullptr
                         ? "<span style=\"color: #6eff6e;\">&#8226;</span>"
                         : "<span style=\"color: #888;\">&#8226;</span>";
            lines += " @" + member;
            if (lowerCase(member) == leader) {
                lines += " <span style=\"color: #ffd54f;\">(Leader)</span>";
            } else if (std::find(deputies.begin(), deputies.end(), member) != deputies.end()) {
                lines += " (Deputy)";
            }
        }
        if (!query.empty() && lines.empty()) {
            out("No matching guild members.");
            return true;
        }
        const std::string description = guild["description"].asString();
        out("<span style=\"color: #ffb74d;\">Guild \"" + escapedMarkup(guildDisplayName(guild)) +
            "\" [" + guildName + "] (" + std::to_string(members.size()) + "/" +
            std::to_string(kMaxGuildSize) + "):<br/>" +
            (description.empty() ? std::string() : escapedMarkup(description) + "<br/>") + lines +
            "</span>");
        return true;
    }

    if (verb == "/guild-list") {
        const Json& guilds = database_.storedTable("guilds");
        if (!guilds.isObject() || guilds.keys().empty()) {
            out("No guilds exist yet.");
            return true;
        }
        std::string lines;
        for (const std::string& key : guilds.keys()) {
            const Json& guild = guilds[key];
            if (!lines.empty()) lines += "<br/>";
            lines += "[" + key + "] " + escapedMarkup(guildDisplayName(guild)) + " \xE2\x80\x94 " +
                     std::to_string(guild["memberUsernames"].size()) + "/" +
                     std::to_string(kMaxGuildSize) + " \xE2\x80\x94 leader @" +
                     guild["leaderUsername"].asString();
        }
        out("<span style=\"color: #ffb74d;\">Guilds:<br/>" + lines + "</span>");
        return true;
    }

    // Any other /guild-* line: the reference normalises it to `/guild <word>`,
    // matches no subcommand, and answers with the list of the ones it has.
    if (verb.rfind("/guild", 0) == 0) {
        out("Guild commands: /guild-create &lt;tag&gt; [name], /guild-invite &lt;username&gt;, "
            "/guild-accept, /guild-decline, /guild-leave, /guild-kick &lt;username&gt;, "
            "/guild-rename &lt;name&gt;, /guild-description [text], "
            "/guild-deputy &lt;username&gt;, /guild-undeputy &lt;username&gt;, "
            "/guild-mute &lt;username&gt; [1|5|10|30], /guild-unmute &lt;username&gt;, "
            "/guild-info, /guild-squad, /guild-list");
        return true;
    }

    // -- account and world questions ---------------------------------------

    if (verb == "/biome") {
        // Every flower counts, bots included: the question is where the world
        // is busy, and a section full of bots is a section full of fights.
        // The OVERWORLD's flowers, that is: the nine biomes are that map's
        // sections, and a flower in the arena, the maze or a biome sublevel
        // is not standing in any of them whatever its numbers say.
        std::array<int, kSectionCount> counts{};
        int total = 0;
        Query<PlayerTag, Transform> flowers{world_};
        flowers.each([&](Entity entity, PlayerTag&, Transform& transform) {
            if (world_.has<Dead>(entity)) return;
            if (transform.realm != Realm::Overworld) return;
            const int section = sectionAt(transform.position);
            if (section < 0) return;
            ++counts[static_cast<std::size_t>(section)];
            ++total;
        });
        if (total == 0) {
            out("No players are currently in any section.");
            return true;
        }
        // Busiest first, which is the order the reference sorts its breakdown
        // into and where it reads the headline off.
        std::vector<int> populated;
        for (int i = 0; i < kSectionCount; ++i) {
            if (counts[static_cast<std::size_t>(i)] > 0) populated.push_back(i);
        }
        std::stable_sort(populated.begin(), populated.end(), [&](int a, int b) {
            return counts[static_cast<std::size_t>(a)] > counts[static_cast<std::size_t>(b)];
        });
        std::string breakdown;
        for (int section : populated) {
            if (!breakdown.empty()) breakdown += "<br/>";
            breakdown += std::string(biomeOf(section).name) + ": " +
                         std::to_string(counts[static_cast<std::size_t>(section)]);
        }
        const int best = populated.front();
        out(std::string("<span style=\"color: #4fc3f7;\">Most populated biome: <b>") +
            biomeOf(best).name + "</b> (" +
            plural(counts[static_cast<std::size_t>(best)], "player", "players") + ")</span><br/>" +
            breakdown);
        return true;
    }

    if (verb == "/mob-damage") {
        if (!session.playing() || !isStanding(world_, session.entity)) {
            out("请进入地图后再查询怪物伤害排行。");
            return true;
        }
        const auto& self = world_.get<Transform>(session.entity);
        const auto mine = [&](const Bounty::Share& share) {
            return share.owner != 0 ? share.owner == session.connection
                                    : share.player == session.entity;
        };
        Entity target = NULL_ENTITY;
        double nearest = 1200.0 * 1200.0;
        bool hasMyDamage = false;
        Query<MobTag, Transform, MobType, Health, Bounty> mobs(world_);
        mobs.without<Dead, Pet, WaveEnemy>();
        mobs.each([&](Entity e, MobTag&, Transform& at, MobType&, Health& hp, Bounty& bounty) {
            if (at.realm != self.realm || !hp.alive() || bounty.contributors.empty()) return;
            const auto* subdivision = world_.tryGet<CancerSubdivision>(e);
            if (subdivision && subdivision->spawnedCopy) return;
            const double gap = distanceSq(at.position, self.position);
            if (gap > 1200.0 * 1200.0) return;
            const bool ownsShare = std::any_of(bounty.contributors.begin(), bounty.contributors.end(), mine);
            if ((hasMyDamage && !ownsShare) || (ownsShare == hasMyDamage && gap >= nearest)) return;
            target = e;
            nearest = gap;
            hasMyDamage = ownsShare;
        });
        if (target == NULL_ENTITY) {
            out("附近没有已受伤害的常规怪物。");
            return true;
        }
        std::vector<Bounty::Share> ranked;
        for (const auto& share : world_.get<Bounty>(target).contributors) {
            if (share.damage <= 0.0) continue;
            const auto live = refreshedShare(world_, share);
            if (world_.isAlive(live.player) && !world_.has<PlayerTag>(live.player)) continue;
            ranked.push_back(live);
        }
        std::stable_sort(ranked.begin(), ranked.end(),
                         [](const auto& a, const auto& b) { return a.damage > b.damage; });
        const auto& type = world_.get<MobType>(target);
        const double maximum = world_.get<Health>(target).max;
        std::vector<Entity> eligible;
        selectLootRecipients(ranked, lootSlotsForRarity(type.rarity), &squadIndex_, eligible,
                             lootDamageFloor(type.rarity, maximum));
        const bool selected = std::any_of(eligible.begin(), eligible.end(), [&](Entity body) {
            const auto* owner = sessionForEntity(body);
            return body == session.entity || (owner && owner->connection == session.connection);
        });
        const auto personal = std::find_if(ranked.begin(), ranked.end(), mine);

        std::ostringstream report;
        report << escapedMarkup(content().mob(type.configIndex).name) << " · 个人伤害排行";
        const auto showPercent = [&](double damage) {
            if (maximum > 0.0 && std::isfinite(maximum) && std::isfinite(damage)) {
                // Truncate at hundredths so a near miss never rounds up to the drop threshold.
                const double pct = std::floor(damage / maximum * 10000.0) / 100.0;
                report << " (" << std::fixed << std::setprecision(2) << pct << "%)";
            }
        };
        constexpr std::size_t displayed = 5;
        for (std::size_t i = 0; i < ranked.size() && i < displayed; ++i) {
            const auto& share = ranked[i];
            const auto* owner = sessionForEntity(share.player);
            std::string name = "已离场";
            if (owner && (share.owner == 0 || owner->connection == share.owner)) {
                name = owner->displayName.empty() ? owner->username : owner->displayName;
            } else if (botForEntity(share.player)) {
                name = squadDisplayName(SquadMemberId::ofBot(share.player));
            }
            report << "<br/>" << i + 1 << ". " << escapedMarkup(name) << " · "
                   << std::fixed << std::setprecision(1) << share.damage;
            showPercent(share.damage);
        }
        report << "<br/>你的排名 ";
        if (personal == ranked.end()) report << "暂无个人伤害";
        else report << (personal - ranked.begin() + 1) << " / " << ranked.size();
        if (personal != ranked.end() && maximum > 0.0 && std::isfinite(maximum)) {
            report << " · 个人伤害占最大生命";
            showPercent(personal->damage);
        }
        report << " · 常规掉落资格预计" << (selected ? "有" : "无")
               << " · 图鉴击杀预计" << (selected && personal != ranked.end() ? "有" : "无")
               << "<br/>当前伤害快照，最终以击杀时结算为准。";
        out(report.str());
        return true;
    }

    if (verb == "/calamity") {
        const auto now = database_.nowMillis();
        const auto ready = database_.storedTable("calamity")["readyAt"].asDouble();
        if (world_.isAlive(calamityBoss_)) {
            const auto* at = world_.tryGet<Transform>(calamityBoss_);
            out(std::string("世界讨伐进行中") + (at ? " · " + std::string(biomeLabel(biomeOfRealm(at->realm))) : ""));
        } else if (now <= 0) out("暂时无法查询讨伐冷却。");
        else if (ready > now) out("世界讨伐冷却剩余 " + clockWaitLabel(ready - now) + "，结束后需手动开启，请等公告。");
        else out("世界讨伐可手动开启，具体时间请等公告。");
        return true;
    }
    if (verb == "/boss-timers") {
        // A wild unique or apex is a super its biome's clock upgraded, so
        // "when is the next unique" is a question about these clocks.
        // "ready" means the next super spawned there rolls for the upgrade;
        // until then an admin's `spawn` refuses that tier there as well.
        const auto& clocks = spawning_->bossClocks();
        std::string lines;
        for (const SpawnSystem::BiomeBossClock& clock : clocks) {
            if (!clock.scattered) continue;
            if (!lines.empty()) lines += "<br/>";
            lines += escapedMarkup(biomeLabel(clock.biome)) + ": unique " +
                     clockWaitLabel(clock.uniqueReadyMillis - clockMillis_) + ", apex " +
                     clockWaitLabel(clock.apexReadyMillis - clockMillis_);
        }
        if (lines.empty()) {
            out("No biome clocks yet (the spawner has not run).");
            return true;
        }
        out("<span style=\"color: #ffb74d;\">Boss cooldowns:</span><br/>" + lines);
        return true;
    }

    if (verb == "/level-from-string" || verb == "/loadout-from-string") {
        if (argument.empty()) {
            out("Usage: " + verb + " &lt;name&gt;");
            return true;
        }
        const BotIdentity identity = botIdentityForName(argument, kLoadoutActiveSlots);
        if (verb == "/level-from-string") {
            out("\"" + argument + "\" would be level " + std::to_string(identity.level) + ".");
            return true;
        }
        std::string lines;
        for (std::size_t i = 0; i < identity.slots.size(); ++i) {
            const BotIdentity::Slot& slot = identity.slots[i];
            const std::string petal = slot.petalIndex == kInvalidIndex
                                          ? std::string("(none)")
                                          : content().petal(slot.petalIndex).id;
            if (i > 0) lines += "<br/>";
            lines += "Slot " + std::to_string(i + 1) + ": " + rarityName(slot.rarity) + " " + petal;
        }
        out("\"" + argument + "\" loadout:<br/>" + lines);
        return true;
    }

    if (verb == "/mark-return") {
        auto* pads = world_.tryGet<TeleporterState>(session.entity);
        if (!session.playing() || !isStanding(world_, session.entity) ||
            !pads || !pads->markReturnAvailable) {
            out("当前没有可用的Mark返程；死亡后可正常复活或返回菜单。");
            return true;
        }
        if (const auto* hold = activeMarkHold(session)) {
            out("Mark 暂不可返回，还剩 " + std::to_string(static_cast<int>(std::ceil(
                (hold->holdUntilMillis - wallClockMillis_) / 1000.0))) + " 秒。");
            return true;
        }
        const RealmPoint origin = pads->markOrigin;
        const auto* body = world_.tryGet<Body>(session.entity);
        const Vec2 position = playerRespawnPosition(*terrain_, origin.realm, origin.position, body ? body->radius : 25.0);
        pads->markReturnAvailable = false;
        moveEntityToRealm(session.entity, origin.realm, position);
        out("已返回Mark传送前的位置。");
        return true;
    }

    if (verb == "/hyper-abandon") {
        persistPlayer(session);
        if(argument.empty()) {
            out("主动放弃会销毁所选1份超凡或唯一，不返还材料；若已换成硬币也可解除并释放名额。请按下列编号输入 /hyper-abandon 编号 confirm；可放弃的持有记录：");
            for(const auto& [key,row]:database_.storedTable("hyperForges").members())
                if(row["owner"].asString()==session.userId)out(escapedMarkup(key));
            return true;
        }
        const std::string suffix=" confirm";
        const bool confirmed=argument.size()>suffix.size() && argument.compare(argument.size()-suffix.size(),suffix.size(),suffix)==0;
        auto key=confirmed?argument.substr(0,argument.size()-suffix.size()):argument;
        if (key.rfind("here ", 0) == 0) {
            const auto* body = session.playing() && world_.isAlive(session.entity) &&
                !world_.has<Dead>(session.entity) ? world_.tryGet<Transform>(session.entity) : nullptr;
            if (!body || !npcs_ ||
                npcs_->findService(world_, NpcService::Titan, body->position, body->realm,
                                   kNpcServiceReach + kNpcServiceSlack) == NULL_ENTITY) {
                out("请在泰坦附近解除超凡花瓣。"); return true;
            }
            const auto& id = key.substr(5);
            if (content().petalIndex(id) == kInvalidIndex) {out("未找到这件花瓣。");return true;}
            const auto* map = worldMaps_.forRealm(body->realm);
            key = hyperForgeKey(id, map && map->templateId() == "garden" ? "garden" : "");
            if (!confirmed) {out("请在泰坦界面确认销毁所选超凡花瓣。");return true;}
        }
        if(database_.storedTable("hyperForges")[key]["owner"].asString()!=session.userId){out("你未持有这份超凡，请输入 /hyper-abandon 查看编号。");return true;}
        if(!confirmed){out("确认永久销毁所选花瓣且不返还材料？其他玩家接手前，你不能重新争夺该名额。再次输入：/hyper-abandon "+escapedMarkup(key)+" confirm");return true;}
        if(config_.authorityAuth) {
            Json request=Json::object();request["action"]="abandon";request["forgeKey"]=key;
            if(!beginSharedHyper(session,connection,request,0,false))out("超凡事务正在处理，请稍后重试。");
            return true;
        }
        const auto result=abandonHyper(database_,session.userId,key);
        if(!result.ok){out(result.reason);return true;}
        for(auto& [id,other]:sessions_) {
            if(!other.authenticated() || other.userId!=session.userId)continue;
            if(other.playing())applyAccountToSession(other);
            if(auto* peer=listener_.find(id))sendProfile(other,*peer);
        }
        out(result.reason);
        return true;
    }

    if (verb == "/help") {
        // One message, laid out with the reference's own markup: the client
        // parses this subset, so the listing arrives looking the way it looks
        // in the browser rather than as a wall of tags.
        std::string help = "Available commands:\n";
        help += "/mark-return - Mark传送后返回原处<br/>";
        help += "/hyper-abandon [编号] - 主动放弃1份超凡，不返还材料（需要确认）<br/>";
        help += "/wave start / resume / join 房号 / leave / rank [last] - 最多 " + std::to_string(kWaveMaxPlayers) +
                " 人，按开房地图选怪，起始波取全队等级的一半的平均值<br/>";
        help += "/magnetism - 查看拾取和戒指牵引范围。 / View pickup and ring pull ranges.<br/>";
        help += "/dps / /dps reset - \u67e5\u770b\u6216\u6e05\u7a7a\u4e2a\u4eba\u6728\u6869\u4f24\u5bb3\u7edf\u8ba1<br/>";
        help += "/biome - Show the most populated biome <br/>";
        help += "/calamity - 世界讨伐状态和冷却<br/>/boss-timers - Show each biome's unique/apex cooldown <br/>";
        help += "/mob-damage - 查看附近已受伤害怪物的排行和当前常规奖励资格<br/>";
        help += "/level-from-string &lt;name&gt; - Show what level a bot named &lt;name&gt; would "
                "roll <br/>";
        help += "/loadout-from-string &lt;name&gt; - Show the loadout a bot named &lt;name&gt; "
                "would roll <br/>";
        help += "/friend list [页码] / /friend requests - 查看好友或申请<br/>";
        help += "/friend add|accept|decline|remove|profile 昵称 - 管理或查看好友<br/>";
        help += "/friend bag 昵称 [页码] / /friend loadout on|off / /friend inventory on|off - 好友共享<br/>";
        help += "/block 昵称 / /unblock 昵称 / /friend blocked - 管理屏蔽<br/>";
        help += "<br/><b>Squad commands (groups of " + std::to_string(kMaxSquadSize) +
                ", share loot as one instance):</b><br/>";
        help += "/squad-create [public|private] - Create a new squad (defaults to private)<br/>";
        help += "/squad-invite &lt;username&gt; - Invite a player to your squad<br/>";
        help += "/squad-find-public - List joinable public squads<br/>";
        help += "/squad-auto on/off - 开启或取消自动组队<br/>";
        help += "/squad-guild-invites on|off - 接收或屏蔽公会组队邀请<br/>";
        help += "/squad-join &lt;squadId&gt; - Join a public squad<br/>";
        help += "/squad-code [code] - 获取组队码，或按代码加入队伍（保留邀请功能）<br/>";
        help += "/squad-public / /squad-private - Toggle your squad's visibility (leader "
                "only)<br/>";
        help += "/squad-accept / /squad-decline - Respond to an invite<br/>";
        help += "/squad-leave - Leave your squad<br/>";
        help += "/squad-info - Show squad members<br/>";
        help += "/sqi &lt;username&gt; /sqa /sqd /sqc [code] /sql - 组队简写：邀请 / 接受 / 拒绝 / 组队码 / 退出<br/>";
        help += "/s &lt;message&gt; - Send a message to your squad<br/>";
        help += "<br/><b>Guild commands (up to " + std::to_string(kMaxGuildSize) +
                " members, persistent):</b><br/>";
        help += "/guild-create &lt;tag&gt; [name] - Create a new guild (alphanumeric "
                "tag, optional display name)<br/>";
        help += "/guild-invite &lt;username&gt; - Invite a player (leader or deputy)<br/>";
        help += "/guild-deputy &lt;username&gt; - Appoint an invite-only deputy (leader only)<br/>";
        help += "/guild-undeputy &lt;username&gt; - Remove a deputy (leader only)<br/>";
        help += "/guild-transfer &lt;username&gt; - Transfer leadership (leader only)<br/>";
        help += "/guild-accept / /guild-decline - Respond to a guild invite<br/>";
        help += "/guild-leave - Leave your guild<br/>";
        help += "/guild-kick &lt;username&gt; - Kick a member (leader only)<br/>";
        help += "/guild-mute &lt;username&gt; [1|5|10|30] - Guild-chat mute in minutes (leader, stacks to 60)<br/>/guild-unmute &lt;username&gt; - End guild mute (leader or deputy)<br/>";
        help += "/guild-rename &lt;name&gt; - Rename the guild (leader only)<br/>";
        help += "/guild-description [text] - Set or clear the description (leader only)<br/>";
        help += "/guild-info [name] - Filter your guild members by name<br/>";
        help += "/guild-squad - Invite online guildmates into a squad<br/>";
        help += "/guild-list - List all guilds<br/>";
        help += "/guild-menu - Toggle guild menu panel (client, also \"G\" key)<br/>";
        help += "/g &lt;message&gt; - Send a message to your guild<br/>";
        help += "<br/>Chat supports HTML tags: <b>bold</b>, <i>italic</i>, <u>underline</u>, "
                "<span style=\"color: red\">colored text</span>, <blink>blinking text</blink>";
        if (effectiveAdmin(session) || canModeratePublicSkins(session))
            help += "<br/>/server-status - 查看服务器在线人数与 TPS<br/>";
        if (effectiveAdmin(session)) {
            // The reference leaves its own angle brackets unescaped here, which
            // its sanitiser then eats along with the rest of the line. Escaped,
            // so the same words survive to the screen.
            help += "<br/><br/>Admin commands:<br/>";
            help += "/admin &lt;command&gt; - Execute server command<br/>";
            help += "/cmd &lt;command&gt; - Execute server command (alternative)<br/>";
            // There is no lookup by id: a player is named by account, and a
            // bot -- which has none -- by the name over its flower.
            help += "A &lt;username&gt; is an account name, or a bot's name.<br/>";
            // The tiers in one line (server/admin_tiers.h), so the "(tiers
            // 1-3)" marks in the listing below read without a key.
            help += (adminTier(session) == kOwnerAdminTier
                         ? std::string("You are the server owner.")
                         : "You are a tier " + std::to_string(adminTier(session)) + " admin.") +
                    " Tier 1 can do everything; tier 2 cannot update the server; tier 3 also "
                    "cannot give petals; tier 4 also cannot spawn mobs. The server owner is tier "
                    "1 that can also manage tier 1 admins.<br/>";
            help += "Available server commands: save, list-players, list-sockets, "
                    "set_max_enemies, set_bot_count &lt;0-" + std::to_string(kMaxBots) +
                    "|default&gt;, bots (what the bot population is doing), squads (who the "
                    "loot rule pools), spawn &lt;mobType&gt; &lt;rarity&gt; "
                    "[x] [y] [amount] [stack|unstack] (tiers 1-3), spawn_npc &lt;mobType&gt; "
                    "[rarity] [players|hostile|neutral] (any mob, as an NPC where you stand; "
                    "tiers 1-3), "
                    "clear_npcs, killall (kill all wild "
                    "mobs), teleport "
                    "&lt;username&gt; &lt;x&gt; &lt;y&gt;, teleport_all &lt;x&gt; "
                    "&lt;y&gt; (move every player and bot), teleport_bots &lt;x&gt; &lt;y&gt; "
                    "(move every bot only), give &lt;username&gt; &lt;itemType&gt; "
                    "&lt;rarity&gt; [amount] or give all &lt;rarity&gt; &lt;amount&gt; [username] [--exclude &lt;petal&gt; ...] (tiers 1-2), set_skin &lt;username&gt; "
                    "&lt;skin|none&gt;, corrupt &lt;username&gt; [on|off|toggle] "
                    "(corrupted flowers fight players anywhere, not just in PVP), god "
                    "[on|off|toggle] (make yourself invulnerable), control &lt;username&gt; "
                    "(steer another player's flower with your own controls), release (give "
                    "it back), announce &lt;message&gt; (a banner for every player; full "
                    "admins only), gui (open the admin dashboard), grant_admin "
                    "&lt;username&gt; [tier] (lend the admin console until they respawn, at "
                    "your own tier or below), "
                    "revoke_admin &lt;username&gt;, list_admins (temporary grants and banned "
                    "admins), ban_admin &lt;username&gt; (bar a lower-tier admin from every "
                    "admin power until unbanned), unban_admin &lt;username&gt;, promote_admin "
                    "&lt;username&gt; [tier] (raise a lower-tier admin, up to your own tier; "
                    "default one tier up), demote_admin &lt;username&gt; [tier] (lower a "
                    "lower-tier admin; default one tier down), mute "
                    "&lt;username&gt; (bar an account from chat, persists across "
                    "sessions), unmute &lt;username&gt;, unmute_all (lift every mute), "
                    "warn &lt;account&gt; &lt;reason&gt;, unwarn &lt;account&gt;, "
                    "ban &lt;account&gt; &lt;minutes|permanent&gt; &lt;reason&gt;, "
                    "unban &lt;account&gt;, penalties &lt;account&gt; [event], "
                    "notification &lt;type&gt; "
                    "&lt;message&gt;, clear_notifications, delete_guests, list_today_logins, "
                    "guild_list, guild_info &lt;guild name&gt;, guild_force_join &lt;guild "
                    "name&gt; &lt;username&gt;, restart [&lt;N&gt;(s|m|h)|cancel|status], "
                    "backup_db [list], db [username] (open the database editor; full admins "
                    "only, tiers 1-2), update [now|&lt;N&gt;(s|m|h)|status|cancel] (backs up "
                    "DB first, then installs latest build + restarts; tier 1 only), change-maze "
                    "[next|garden|desert|ocean|&lt;dayNumber&gt;], sacrifice (lay Hel's "
                    "Apex Sacrifice now)";
        }
        out(help);
        return true;
    }

    out(kUnknownCommand);
    return true;
}

// ---------------------------------------------------------------------------
// Squads
// ---------------------------------------------------------------------------

void GameServer::runSquadCommand(Session& session, net::Connection& connection,
                                 const std::string& sub, const std::string& argument) {
    const auto out = [&](const std::string& text) { sendSystem(connection, text); };
    const SquadMemberId me = squadIdOf(session);
    const auto now = static_cast<std::int64_t>(wallClockMillis_);

    if (sub == "guild-invites") {
        if (!session.authenticated()) {
            out("请登录后设置公会组队邀请。 Log in to change guild squad invites.");
            return;
        }
        const std::string mode = lowerCase(argument);
        if (!mode.empty() && mode != "on" && mode != "off") {
            out("用法 / Usage: /squad-guild-invites on|off");
            return;
        }
        if (!mode.empty() && blocksGuildSquadInvites(session) != (mode == "off")) {
            auto& settings = database_.progress(session.userId).extra;
            if (mode == "off") settings["blockGuildSquadInvites"] = Json(true);
            else settings.erase("blockGuildSquadInvites");
            database_.markDirty();
        }
        out(blocksGuildSquadInvites(session)
            ? "公会组队邀请已关闭。 Guild squad invites: off."
            : "公会组队邀请已开启。 Guild squad invites: on.");
        return;
    }

    if (sub == "auto") {
        const std::string mode = lowerCase(argument);
        if (mode == "on") {
            if (squads_.forMember(me)) {
                out("你已经在队伍里，离队后可以开启自动组队。");
                return;
            }
            session.autoSquad = true;
            out("自动组队已开启。寻找同地图、等级相差不超过 " +
                std::to_string(kAutoSquadMaxLevelGap) + " 级且同意匹配的玩家。");
        } else if (mode == "off") {
            session.autoSquad = false;
            out("已取消自动组队。");
        } else if (mode.empty()) {
            out(session.autoSquad ? "正在自动组队。输入 /squad-auto off 取消。"
                                  : "输入 /squad-auto on 开启自动组队。");
        } else {
            out("用法：/squad-auto on 或 /squad-auto off");
        }
        return;
    }

    const auto notifyDeparture = [&](const SquadRoster::Departure& left) {
        if (!left.wasMember) return;
        Squad* remaining = squads_.find(left.squadId);
        if (!remaining) return;
        if (left.promoted.valid()) {
            sendSquadSystem(*remaining, squadDisplayName(left.promoted) +
                                         " is now the squad leader.");
        }
        sendSquadSystem(*remaining, squadDisplayName(me) + " has left the squad.");
        broadcastSquadUpdate(*remaining);
    };

    if (sub == "create") {
        const bool isPublic = lowerCase(argument) == "public";
        Squad* squad = squads_.create(me, isPublic, rng_);
        if (squad == nullptr) {
            out("You are already in a squad.");
            return;
        }
        sendSquadUpdate(connection, squad);
        out(std::string("<span style=\"color: #4fc3f7;\">") + (isPublic ? "public" : "private") +
            " squad created! Use /squad-invite &lt;username&gt; to invite players" +
            (isPublic ? ", or wait for others to join via /squad-find-public" : "") + ".</span>");
        return;
    }

    if (sub == "invite" && !argument.empty()) {
        SquadMemberId target;
        if (!resolveSquadTarget(argument, target)) {
            out("Player \"" + argument + "\" not found.");
            return;
        }
        if (target == me) {
            out("You cannot invite yourself.");
            return;
        }
        if (const auto* invited = sessionFor(target.connection);
            invited && socialContactBlocked(session.userId, invited->userId)) {
            out("该玩家目前无法接收组队邀请。");
            return;
        }
        if (Session* invitee = target.bot() ? nullptr : sessionFor(target.connection);
            invitee && blocksGuildSquadInvites(*invitee)) {
            const std::string guildName = guildNameForUser(session.username);
            if (!guildName.empty() && guildName == guildNameForUser(invitee->username)) {
                out("This player is not accepting guild squad invites.");
                return;
            }
        }
        // An invitation is the entry point; no separate create step is needed.
        Squad* inviting = squadOrCreate(session, connection);
        if (inviting == nullptr) { out("Failed to create a squad."); return; }
        if (target.bot()) {
            // A bot has nobody to answer an invitation, so it joins outright.
            // Any squadmate may pull one in (same rule as invite()).
            Squad* squad = squads_.forMember(me);
            if (squad == nullptr) {
                out("You are not in a squad. Use /squad create first.");
                return;
            }
            const std::string wrongBiome =
                squadBiomeRefusal(*squad, target, squadDisplayName(target) + " is");
            if (!wrongBiome.empty()) {
                out(wrongBiome);
                return;
            }
            const std::string error = squads_.addBot(squad->id, target);
            if (!error.empty()) {
                out(error);
                return;
            }
            sendSquadSystem(*squad, squadDisplayName(target) + " has joined the squad.");
            broadcastSquadUpdate(*squad);
            return;
        }
        // Checked against the squad the inviter is ALREADY in, and again when
        // the invitation is accepted: thirty seconds is long enough for either
        // of them to have respawned into another biome.
        if (const Squad* mine = squads_.forMember(me)) {
            const std::string wrongBiome =
                squadInviteeRefusal(*mine, target, squadAccountName(target) + " is");
            if (!wrongBiome.empty()) {
                out(wrongBiome);
                return;
            }
        }
        const std::string error = squads_.invite(me, target, now);
        if (!error.empty()) {
            out(error);
            return;
        }
        out("<span style=\"color: #4fc3f7;\">Invite sent to " + argument + ".</span>");
        if (net::Connection* peer = squadConnection(target)) {
            sendSquadInvite(*peer, session.username, false);
        }
        return;
    }

    if (sub == "find-public") {
        std::vector<const Squad*> open = squads_.publicSquads();
        // Only the ones in this player's own biome. A listing is a list of
        // things to type `/squad-join` at, and a squad they would be refused
        // is not one of them.
        open.erase(std::remove_if(open.begin(), open.end(),
                                  [&](const Squad* squad) { return !squadAcceptsBiome(*squad, me); }),
                   open.end());
        if (open.empty()) {
            out("No public squads available in your biome. Create one with /squad create "
                "public.");
            return;
        }
        std::string lines;
        for (const Squad* squad : open) {
            if (!lines.empty()) lines += "<br/>";
            // An em dash as bytes, where the reference writes `&mdash;`: the
            // client's entity table carries only the handful the server
            // actually needs, and one more name in it is one more thing to
            // keep true.
            lines += squad->id + " \xE2\x80\x94 leader: " + squadDisplayName(squad->leader) +
                     " (" + std::to_string(squad->members.size()) + "/" +
                     std::to_string(kMaxSquadSize) + ") [/squad-join " + squad->id + "]";
        }
        out("<span style=\"color: #4fc3f7;\">Public squads:<br/>" + lines + "</span>");
        return;
    }

    if (sub == "code" && argument.empty()) {
        auto* squad = squadOrCreate(session, connection);
        if (!squad) return;
        const std::string& code = squads_.issueCode(*squad, rng_);
        if (code.empty()) out("组队码暂时用完，请使用组队邀请。");
        else out("组队码：" + code +
                 "；同服同地图玩家输入 /squad-code 组队码 加入，也可以继续发送邀请。");
        return;
    }
    if ((sub == "join" || sub == "code") && !argument.empty()) {
        const bool byCode = sub == "code";
        const std::string& code = argument;
        if (byCode && (code.size() != 3 || code.find_first_not_of("0123456789") != std::string::npos)) {
            out("请输入三位数字组队码，例如 /squad-code 007。");
            return;
        }
        const Squad* wanted = byCode ? squads_.findByCode(code) : squads_.find(argument);
        const std::string squadId = wanted ? wanted->id : argument;
        if (wanted) {
            const std::string wrongBiome = squadBiomeRefusal(*wanted, me, "You are");
            if (!wrongBiome.empty()) {
                out(wrongBiome);
                return;
            }
        }
        SquadRoster::Departure leftPrevious;
        const std::string error = byCode ? squads_.joinWithCode(code, me, leftPrevious)
                                         : squads_.joinPublic(squadId, me);
        if (!error.empty()) {
            out(error);
            return;
        }
        notifyDeparture(leftPrevious);
        Squad* squad = squads_.find(squadId);
        if (squad == nullptr) return;
        sendSquadSystem(*squad, squadDisplayName(me) + " has joined the squad.");
        broadcastSquadUpdate(*squad);
        return;
    }

    if (sub == "public" || sub == "private") {
        Squad* squad = nullptr;
        const std::string error = squads_.setVisibility(me, sub == "public", &squad);
        if (!error.empty()) {
            out(error);
            return;
        }
        sendSquadSystem(*squad, "Squad is now " + sub + ".");
        broadcastSquadUpdate(*squad);
        return;
    }

    if (sub == "accept") {
        // Re-checked here, not only at the invitation: an invite lives for
        // thirty seconds, and either end of it can have respawned into
        // another biome in that time.
        if (const Squad* pending = squads_.pendingInviteSquad(me, now)) {
            const std::string wrongBiome = squadInviteeRefusal(*pending, me, "You are");
            if (!wrongBiome.empty()) {
                squads_.decline(me);
                out(wrongBiome);
                return;
            }
        }
        const bool merging = squads_.forMember(me) != nullptr;
        std::string squadId;
        const std::string error = squads_.accept(me, now, squadId);
        if (!error.empty()) {
            out(error);
            return;
        }
        Squad* squad = squads_.find(squadId);
        if (squad == nullptr) return;
        sendSquadSystem(*squad, merging ? "The two squads have merged."
                                       : squadDisplayName(me) + " has joined the squad.");
        broadcastSquadUpdate(*squad);
        return;
    }

    if (sub == "decline") {
        squads_.decline(me);
        out("Squad invite declined.");
        return;
    }

    if (sub == "leave") {
        if (squads_.forMember(me) == nullptr) {
            out("You are not in a squad.");
            return;
        }
        departSquad(session, &connection, squadDisplayName(me));
        out("You have left the squad.");
        return;
    }

    if (sub == "info") {
        const Squad* squad = squads_.forMember(me);
        if (squad == nullptr) {
            out("You are not in a squad.");
            return;
        }
        std::string lines;
        for (const SquadMemberId& member : squad->members) {
            if (!lines.empty()) lines += "<br/>";
            lines += "@" + squadAccountName(member) + " [" + squadDisplayName(member) + "]";
            if (squad->leader == member) lines += " (Leader)";
        }
        out("<span style=\"color: #4fc3f7;\">Squad " + squad->id + " [" +
            (squad->isPublic ? "public" : "private") + "] (" +
            std::to_string(squad->members.size()) + "/" + std::to_string(kMaxSquadSize) +
            "):<br/>" + lines + "</span>");
        return;
    }

    out(kSquadCommands);
}

// ---------------------------------------------------------------------------
// The admin console
// ---------------------------------------------------------------------------

void GameServer::runAdminCommand(Session& session, net::Connection& connection,
                                 const std::string& command) {
    // Escaped: the console's own output is plain text, and an unescaped
    // "<x>" in a usage line would be read as a tag and swallow the rest of
    // it (which is what it does in the browser).
    const auto out = [&](const std::string& text) { sendSystem(connection, escapedMarkup(text)); };

    const std::vector<std::string> words = splitWords(command);
    if (words.empty()) return;
    const std::string verb = lowerCase(words[0]);
    const std::string rest = argumentOf(trimmed(command));

    // The database editor's key is blanked out of the echo: the line sits in
    // the chat log for anyone looking over the admin's shoulder.
    const bool databaseEditor = verb == "db" || verb == "database" || verb == "db_editor";
    if (databaseEditor && words.size() >= 2) {
        std::string echoed = words[0] + " ****";
        for (std::size_t i = 2; i < words.size(); ++i) echoed += " " + words[i];
        out("[ADMIN] " + session.username + " executed: " + echoed);
    } else {
        out("[ADMIN] " + session.username + " executed: " + command);
    }

    // The tier's powers (server/admin_tiers.h), asked before a verb reads its
    // arguments: a usage line for a command this tier cannot run would only
    // read as an invitation to type it again.
    const auto lacks = [&](AdminPower power) {
        if (adminMay(session, power)) return false;
        out(adminTierRefusal(adminTier(session), power));
        return true;
    };

    // -- flower control and announcements ----------------------------------
    //
    // The admin dashboard's other road (server/admin_dashboard.cpp). Its panel
    // asks for control by connection in a binary request; these verbs ask by
    // name, and both land in controlFlower and releaseFlower, so the console
    // and the panel cannot disagree about who may steer whom. The panel
    // announces through this verb itself, so its refusals land in chat the way
    // every console answer does.

    if (verb == "control") {
        if (words.size() != 2) {
            out("Usage: control <username>  (steer another player's flower; release to stop)");
            return;
        }
        // By account name, or a bot by its nameplate -- the console's one
        // rule for naming somebody (resolveCommandTarget).
        CommandTarget target;
        if (!resolveCommandTarget(words[1], target)) {
            out("No player named " + words[1] + " is in the world.");
            return;
        }
        if (target.session == nullptr) {
            // Control is two sessions, one steering the other's input, and a
            // bot has no session for its input to come from.
            out(target.name + " is a bot, and only a player's flower can be controlled.");
            return;
        }
        std::string answer;
        controlFlower(session, *target.session, answer);
        out(answer);
        return;
    }

    if (verb == "release") {
        std::string answer;
        releaseFlower(session, answer);
        out(answer);
        return;
    }

    // A verified purchase award is permanent, like other rank honors. Never
    // infer paid value from item grants, display names or redeemed codes.
    if (verb == "supporter_award") {
        const auto& db = std::as_const(database_);
        const auto* issuer = db.findUserById(session.userId);
        if (!session.admin || !issuer || !issuer->adminActive() ||
            !adminTierAllows(issuer->adminTier, AdminPower::GivePetals) ||
            lacks(AdminPower::GivePetals)) {
            out("A permanent admin with grant permission is required.");
            return;
        }
        if (words.size() != 2 || database_.authoritative() || config_.authorityAuth ||
            pendingLocalHyper_ || persistenceFrozen_ || transferBlocksLogin(words[1])) {
            out("Supporter award unavailable.");
            return;
        }
        const auto* target = db.findUserById(words[1]);
        const auto* current = db.findProgress(words[1]);
        if (!target || target->admin || !current) {
            out("Supporter account unavailable.");
            return;
        }
        if (current->extra["rankHonors"]["supporter1"].asInt() == 1 &&
            current->extra["medals"]["supporter1"].asBool()) {
            out("Supporter already awarded.");
            return;
        }
        auto& record = database_.progress(words[1]);
        record.extra["rankHonors"]["supporter1"] = 1;
        record.extra["medals"]["supporter1"] = true;
        database_.markDirty();
        out("Supporter awarded.");
        return;
    }

    if (verb == "announce") {
        // The database flag, as grant_admin and the editor check it, and not
        // the console: the Admin channel is the one line every connected
        // client raises a banner for, so it is the server's own voice, and a
        // grant lent for one life does not lend that. Nothing about the
        // sender's NAME enters into it.
        if (!session.admin) {
            out("Only a full admin can send announcements.");
            return;
        }
        if (rest.empty()) {
            out("Write a message after announce.");
            return;
        }
        if (rest.size() > net::kMaxAnnouncementBytes) {
            out("Announcements can contain up to " + std::to_string(net::kMaxAnnouncementBytes) +
                " bytes.");
            return;
        }
        // The word check alone: a banner is a full admin's deliberate act,
        // not a line in a stream, so the spam checks have nothing to say
        // about it -- and the rate limit below still bounds a burst.
        const std::string said = escapedMarkup(rest);
        if (!blockedWordIn(said).empty()) {
            out("Announcement not sent: it contains a word that is not allowed in chat.");
            return;
        }
        // Billed as a line said to other players, which is what it is, the
        // way a whisper is: the command budget alone would let one admin
        // bury everyone in banners.
        if (!spend(session.chatAllowance)) {
            sendNotice(connection, net::NoticeSeverity::Warning,
                       "You are sending messages too quickly.");
            return;
        }
        // The echo above reaches the sender alone, so the log is the one
        // record of who said what to everyone.
        std::printf("[admin] %s announced: %s\n", session.username.c_str(), rest.c_str());
        // Signed with the account's own name, which the server holds and no
        // client chooses.
        broadcastChat(net::ChatChannel::Admin, session.username, said, 0);
        return;
    }

    // -- accounts and sessions ---------------------------------------------

    if (verb == "save") {
        if (words.size() >= 2) {
            CommandTarget target;
            if (!resolveCommandTarget(words[1], target) || target.session == nullptr) {
                out("Player " + words[1] + " not found");
                return;
            }
            persistPlayer(*target.session);
            out("Saved player " + target.name + " (" +
                std::to_string(target.session->connection) + ")");
            return;
        }
        // Straight to disk rather than waiting out the rate limiter: an
        // operator typing `save` is usually about to restart something.
        const std::size_t saved = persistAll();
        out("Saved " + std::to_string(saved) + " player(s)");
        return;
    }

    if (verb == "list-players") {
        std::vector<std::string> rows;
        for (auto& entry : sessions_) {
            const Session& other = entry.second;
            if (!other.playing()) continue;
            const PlayerProgress* progress = world_.tryGet<PlayerProgress>(other.entity);
            rows.push_back("Player ID: " + std::to_string(entry.first) + ", Username: " +
                           other.username + ", Nickname: " +
                           (other.displayName.empty() ? other.username : other.displayName) +
                           ", Level: " + std::to_string(progress != nullptr ? progress->level : 0));
        }
        // Bots are players to every system in the world; hiding them here
        // would make the count disagree with what the console can teleport.
        // They own no socket, so the reference reads their username as
        // "Unknown" and this does the same.
        for (const Bot& bot : bots_) {
            if (bot.entity == NULL_ENTITY || !world_.isAlive(bot.entity)) continue;
            const PlayerProgress* progress = world_.tryGet<PlayerProgress>(bot.entity);
            rows.push_back("Player ID: " + std::to_string(bot.entity) +
                           ", Username: Unknown, Nickname: " +
                           (bot.name.empty() ? std::string("(unnamed)") : bot.name) + ", Level: " +
                           std::to_string(progress != nullptr ? progress->level : 0));
        }
        if (rows.empty()) {
            out("No players online");
            return;
        }
        out("Players (" + std::to_string(rows.size()) + "):");
        for (const std::string& row : rows) out(row);
        return;
    }

    if (verb == "list-sockets") {
        if (sessions_.empty()) {
            out("No sockets connected");
            return;
        }
        out("Sockets (" + std::to_string(sessions_.size()) + "):");
        for (auto& entry : sessions_) out("Socket ID: " + std::to_string(entry.first));
        return;
    }

    if (verb == "delete_guests") {
        // Only guests that never played: a guest who levelled up is a player
        // whose account happens to be named like a guest.
        std::vector<std::string> doomed;
        for (const std::string& username : database_.usernames()) {
            // The browser build's pattern: "User" followed by exactly eight
            // digits.
            if (username.size() != 12 || username.rfind("User", 0) != 0) continue;
            bool digits = true;
            for (std::size_t i = 4; i < username.size(); ++i) {
                if (!std::isdigit(static_cast<unsigned char>(username[i]))) digits = false;
            }
            if (!digits) continue;
            // The const lookup: this walk only reads, and the mutable one
            // drops each row's cached text, which re-serialises every account
            // on the next save (Database::Table).
            const Account* account = std::as_const(database_).findUser(username);
            if (account == nullptr) continue;
            const PlayerRecord* record = database_.findProgress(account->id);
            if (record != nullptr && !Database::isStarterProgress(*record)) continue;
            // Never delete an account that is logged in right now: the session
            // holding it would go on writing progress to a record that no
            // longer exists.
            if (sessionForUser(username) != nullptr) continue;
            doomed.push_back(username);
        }
        for (const std::string& username : doomed) database_.eraseUser(username);
        out("Deleted " + std::to_string(doomed.size()) +
            " guest account(s) and their player data.");
        return;
    }

    if (verb == "list_today_logins" || verb == "list_active") {
        const std::int64_t now = database_.nowMillis();
        const std::int64_t dayAgo = now - 24LL * 60 * 60 * 1000;
        std::vector<std::pair<std::string, std::int64_t>> active;
        for (const std::string& username : database_.usernames()) {
            // Read-only, so the const lookup, as in delete_guests above.
            const Account* account = std::as_const(database_).findUser(username);
            if (account == nullptr || account->lastActiveAtMillis < dayAgo) continue;
            active.emplace_back(account->username, account->lastActiveAtMillis);
        }
        if (active.empty()) {
            out("No accounts active in the last 24 hours.");
            return;
        }
        std::sort(active.begin(), active.end(),
                  [](const auto& a, const auto& b) { return a.second > b.second; });
        out("Accounts active in last 24 hours (" + std::to_string(active.size()) + "):");
        for (const auto& [username, stamp] : active) {
            out("  " + username + " \xE2\x80\x94 " + agoLabel(now - stamp));
        }
        return;
    }

    // -- population knobs --------------------------------------------------

    if (verb == "set_max_enemies") {
        int count = 0;
        if (words.size() < 2 || !parseInteger(words[1], count) || count < 0) {
            out("Invalid enemy count. Please provide a valid number.");
            return;
        }
        spawning_->mobCap = count;
        // Lowering the cap does not cull: every path that creates an entity
        // tests it, so the simulated population drains through the ordinary
        // despawn rather than a few hundred mobs vanishing in front of whoever
        // is fighting them.
        //
        // And it is the SIMULATED population, not the map's. The bands hold
        // what their area buys whatever this is set to; the rest of it is
        // asleep and costs nothing. An operator turning this down is asking
        // for less of the world to be awake at once, which is the knob they
        // actually want when a box is struggling.
        out("Max enemies set to " + std::to_string(count) + " (simulated at once; the map holds " +
            std::to_string(spawning_->census().latent + spawning_->census().mobs) +
            " mobs, " + std::to_string(spawning_->census().latent) + " of them asleep)");
        return;
    }

    if (verb == "set_bot_count") {
        if (words.size() >= 2 && lowerCase(words[1]) == "default") {
            botCountOverride_ = -1;
            nextBotMaintainMillis_ = 0;
            out("Bot count override cleared (using default formula, was " +
                plural(static_cast<int>(bots_.size()), "bot", "bots") + ").");
            return;
        }
        int requested = 0;
        if (words.size() < 2 || !parseInteger(words[1], requested) || requested < 0) {
            out("Usage: set_bot_count <0-" + std::to_string(kMaxBots) +
                "|default> \xE2\x80\x94 current override: " +
                (botCountOverride_ < 0 ? std::string("default")
                                       : std::to_string(botCountOverride_)));
            return;
        }
        // Over the cap CLAMPS and applies. The browser build reported the
        // clamp and then returned without applying anything, so
        // `set_bot_count 100` said it had capped and did nothing at all.
        const int applied = std::min(requested, kMaxBots);
        botCountOverride_ = applied;
        // Due on the very next tick rather than up to a maintain interval
        // later: an operator watching the count should see it move now.
        nextBotMaintainMillis_ = 0;
        std::string reply = "Bot count target set to " + std::to_string(applied);
        if (applied != requested) {
            reply += " (requested " + std::to_string(requested) + ", capped at " +
                     std::to_string(kMaxBots) + ")";
        }
        // What the world held when the command ran, so the operator can see
        // the change rather than only being told what was asked for. Phrased
        // as the PREVIOUS count: the population is corrected on the next tick,
        // so quoting it as "currently" would name a number that is already
        // wrong by the time the line is read.
        reply += " (was " + plural(static_cast<int>(bots_.size()), "bot", "bots") + ").";
        out(reply);
        return;
    }

    if (verb == "squads") {
        // What the REWARD RULE sees, which is the question a report of
        // "squad loot is not working" is actually asking. The party bar is
        // drawn from the roster; loot and XP are ranked off the per-tick
        // index, and the two can legitimately disagree -- a member with no
        // body, a bot, a squad of one. Printing both side by side is what
        // tells an operator which of those it is.
        if (squads_.empty()) {
            out("No squads.");
            return;
        }
        for (const auto& entry : squads_.all()) {
            const Squad& squad = entry.second;
            std::string line = squad.id + (squad.isPublic ? " [public]" : " [private]") + ":";
            int inWorld = 0;       // members with a body, bots included
            int bodiless = 0;
            bool pooled = false;
            for (const SquadMemberId& member : squad.members) {
                const Entity body = squadEntityOf(member);
                line += " " + squadDisplayName(member) + "(";
                if (body == NULL_ENTITY) {
                    ++bodiless;
                    line += "no body";
                } else {
                    ++inWorld;
                    if (member.bot()) line += "bot, ";
                    const std::string biome = biomeOfEntity(body);
                    line += biome.empty() ? "?" : biomeLabel(biome);
                    if (squadIndex_.membersOf(body) != nullptr) {
                        pooled = true;
                        // A bot pools its damage in but is never handed a
                        // free share, so it is not "shares" either way.
                        line += member.bot() ? ", pools" : ", shares";
                    } else {
                        line += ", ALONE";
                    }
                }
                line += ")";
            }
            out(line);
            // The VERDICT, and when it is no, the reason -- which is the
            // whole point of the command. "It says ALONE" is not something
            // anybody should have to bring back here to have interpreted.
            if (pooled) {
                out("  -> pooled: loot and XP are shared across this squad "
                    "(bots pool their damage in but are paid nothing they did not earn)");
            } else if (inWorld >= 2) {
                out("  -> NOT pooled, and it should be. This is a bug; say so.");
            } else {
                std::string why = "  -> not pooled: a squad needs two members in the world "
                                  "at once";
                if (bodiless > 0) {
                    why += "; " + plural(bodiless, "member has", "members have") +
                           " no body right now (title screen)";
                }
                out(why + ".");
            }
        }
        return;
    }

    if (verb == "bots") {
        // What the population is DOING, not how big it is. A field of bots
        // that all report "roam" is a field of bots with nothing to fight,
        // which is a fact about the map's mob supply rather than about the
        // controller -- and it is otherwise invisible from inside the game.
        std::array<int, 7> tally{};
        int alive = 0;
        int dead = 0;
        for (const Bot& bot : bots_) {
            if (bot.entity == NULL_ENTITY || !world_.isAlive(bot.entity)) { ++dead; continue; }
            if (world_.has<Dead>(bot.entity)) { ++dead; continue; }
            ++alive;
            const auto slot = static_cast<std::size_t>(bot.ai.activity);
            if (slot < tally.size()) ++tally[slot];
        }
        std::string line = plural(alive, "bot", "bots") + " alive";
        if (dead > 0) line += ", " + std::to_string(dead) + " down";
        line += ":";
        for (std::size_t i = 0; i < tally.size(); ++i) {
            if (tally[i] == 0) continue;
            line += " " + std::to_string(tally[i]) + " " +
                    botActivityName(static_cast<BotActivity>(i));
        }
        if (alive == 0) line = "No bots.";
        out(line);
        // And WHERE they are. The population is spread evenly over the
        // biomes, and "evenly" is a claim an operator should be able to hold
        // to the light rather than take on trust.
        std::vector<int> perBiome;
        countBotsPerBiome(perBiome);
        std::string spread;
        for (std::size_t i = 0; i < botBiomes().size(); ++i) {
            if (!spread.empty()) spread += ", ";
            spread += biomeLabel(botBiomes()[i].name) + " " + std::to_string(perBiome[i]);
        }
        if (!perBiome.empty() && perBiome.back() > 0) {
            spread += (spread.empty() ? "" : ", ") + std::string("elsewhere ") +
                      std::to_string(perBiome.back());
        }
        if (!spread.empty()) out("By biome: " + spread);
        return;
    }

    if (verb == "killall" || verb == "kill_all" || verb == "clear_mobs") {
        int removed = 0;
        Query<MobTag> mobs{world_};
        mobs.without<Pet>();
        mobs.each([&](Entity entity, MobTag&) {
            // Removed outright rather than killed, so there is no death for
            // bankKills() to announce -- each boss gets its line here instead,
            // with nobody to credit.
            if (const MobType* type = world_.tryGet<MobType>(entity)) {
                announceBossDefeat(entity, *type, {});
            }
            commands_.destroy(entity);
            ++removed;
        });
        out("Killed " + plural(removed, "mob", "mobs") + " (pets left intact)");
        return;
    }

    if (verb == "calamity") {
        if (lacks(AdminPower::SpawnMobs)) return;
        if (!session.admin) { out("仅限正式管理员。"); return; }
        if (words.size()!=2 || !session.playing() || !isStanding(world_,session.entity)) {
            out("/admin calamity 怪物ID · 在当前位置开启一次世界讨伐");
            return;
        }
        const auto* pos = world_.tryGet<Transform>(session.entity);
        if (!pos || !isWorldRealm(pos->realm) || isRiftRealm(pos->realm) ||
            (dungeons_ && dungeons_->isInstance(pos->realm)) || spawning_->prestigeRealm(pos->realm)) {
            out("仅能从普通地图发起讨伐。"); return;
        }
        const auto realm = pos->realm;
        const auto location = pos->position;
        const auto id=content().mobIndex(words[1]);
        if (id==kInvalidIndex || content().mob(id).neverAmbient || content().mob(id).dungeon.present ||
            content().mob(id).intangible || content().mob(id).segmentCount || words[1]=="flower") {
            out("无法选择此怪物。"); return;
        }
        const auto ready=database_.storedTable("calamity")["readyAt"].asDouble();
        const double epoch=static_cast<double>(database_.nowMillis());
        if (epoch<=0 || epoch<ready || world_.isAlive(calamityBoss_)) {
            out("讨伐进行中或仍在 72 小时冷却内。"); return;
        }
        if (spawning_->census().mobs>=spawning_->mobCap) { out("怪物容量已满。"); return; }
        const auto boss=spawning_->spawnMob(world_,*terrain_,content(),id,Rarity::Ascendant,
                                            location,realm,clockMillis_,rng_,SpawnSystem::MobSpawnScope::Calamity);
        auto* hp=boss==NULL_ENTITY ? nullptr : world_.tryGet<Health>(boss);
        if (!hp) { out("地图容量或首领冷却限制，本次未开启。"); return; }
        calamityBoss_=boss;
        calamityHealth_=hp->current=hp->max*=10.0;
        database_.rawTable("calamity")["readyAt"]=epoch+72.0*3600000;
        database_.markDirty();
        broadcastChat(net::ChatChannel::Admin,"","世界讨伐 · "+biomeLabel(biomeOfRealm(realm))+
            " · "+words[1]+" · 个人累计伤害达到 1.5% 可额外获得 10 狩猎币。",0);
        return;
    }
    if (verb == "spawn") {
        if (lacks(AdminPower::SpawnMobs)) return;
        // Grammar, everything after <mob> <rarity> optional:
        //   spawn <mob> <rarity>                          -> 1 on you
        //   spawn <mob> <rarity> <amount> [stack|unstack] -> N on you
        //   spawn <mob> <rarity> <x> <y>                  -> 1 at (x,y)
        //   spawn <mob> <rarity> <x> <y> <amount> [stack] -> N at (x,y)
        const auto isStackWord = [](const std::string& s) {
            const std::string k = lowerCase(s);
            return k == "stack" || k == "stacked";
        };
        const auto isUnstackWord = [](const std::string& s) {
            const std::string k = lowerCase(s);
            return k == "unstack" || k == "unstacked" || k == "nostack";
        };
        const auto isStackFlag = [&](const std::string& s) {
            return isStackWord(s) || isUnstackWord(s);
        };

        if (words.size() < 3) {
            std::string mobTypes;
            for (std::size_t i = 0; i < content().mobCount(); ++i) {
                if (!mobTypes.empty()) mobTypes += ", ";
                mobTypes += content().mob(static_cast<std::uint16_t>(i)).id;
            }
            out("Usage: spawn <mobType> <rarity> [x] [y] [amount] [stack|unstack]");
            out("  No x/y spawns on you (or randomly if run from the server console).");
            out("  amount: how many to spawn (default 1, max 500). stack piles them on");
            out("  one spot; the default (unstacked) spreads them via mob collision.");
            out("  Examples:");
            out("    spawn bee rare");
            out("    spawn bee rare 10                (10 bees, spread apart)");
            out("    spawn bee rare 10 stack          (10 bees in a pile)");
            out("    spawn bee legendary 1000 2000    (1 bee at 1000,2000)");
            out("    spawn bee legendary 1000 2000 5  (5 bees at 1000,2000)");
            out("Available mob types: " + mobTypes);
            // Every name parseRarityStrict takes. Apex is the top of the mob
            // ladder; universal is a petal tier and spawns as apex
            // (SpawnSystem::spawnMobAt clamps it), so it is named as that.
            out("Valid rarities: common, uncommon, rare, epic, legendary, mythic, ultra, super, "
                "unique, apex (universal spawns as apex)");
            return;
        }

        // A bad mob type or rarity is a console diagnostic and nothing else,
        // exactly as it is in the reference: its spawnMob logs the two lines
        // and returns, and the chat still gets the "Spawned" acknowledgement.
        const std::uint16_t mobIndex = content().mobIndex(words[1]);
        Rarity rarity = Rarity::Common;
        const bool knownRarity = parseRarityStrict(words[2], rarity);
        if (mobIndex == kInvalidIndex) std::printf("Invalid mob type: %s\n", words[1].c_str());
        if (!knownRarity) std::printf("Invalid rarity: %s\n", words[2].c_str());

        // Coordinates are present only when BOTH slots 3 and 4 parse as
        // numbers. `spawn bee rare 10 stack` has a stack word in slot 4, so
        // slot 3 there is an amount, not an x.
        // Into the realm the admin is standing in: a spawn typed from inside
        // the maze lands in the maze, in maze coordinates -- so an explicit
        // point is judged against THAT realm's rectangle, not the overworld's.
        Realm spawnRealm = Realm::Overworld;
        if (session.playing()) {
            if (const Transform* mine = world_.tryGet<Transform>(session.entity)) {
                spawnRealm = mine->realm;
            }
        }
        double x = 0;
        double y = 0;
        bool hasCoords = false;
        std::size_t amountAt = 3;
        if (words.size() >= 5 && !isStackFlag(words[4]) && parseNumber(words[3], x) &&
            parseNumber(words[4], y)) {
            if (!saneCoordinateIn(*terrain_, spawnRealm, x, y)) {
                out("Coordinates out of range: (" + words[3] + ", " + words[4] +
                    "). Your realm spans " + realmExtentText(*terrain_, spawnRealm) + ".");
                return;
            }
            hasCoords = true;
            amountAt = 5;
        }

        int count = 1;
        bool stack = false;
        std::size_t stackAt = amountAt + 1;
        if (amountAt < words.size() && !isStackFlag(words[amountAt])) {
            if (!parseInteger(words[amountAt], count) || count < 1) {
                out("Invalid amount \"" + words[amountAt] +
                    "\". Amount must be a positive whole number.");
                return;
            }
        } else {
            stackAt = amountAt;
        }
        if (stackAt < words.size()) {
            if (isStackWord(words[stackAt])) {
                stack = true;
            } else if (!isUnstackWord(words[stackAt])) {
                out("Unknown option \"" + words[stackAt] + "\". Expected \"stack\" or \"unstack\".");
                return;
            }
        }
        // Clamped silently, as the reference clamps it inside spawnMob.
        constexpr int kMaxSpawnBatch = 500;
        count = std::min(count, kMaxSpawnBatch);

        // With no explicit coordinates the mobs land on whoever ran the
        // command, and on a random legal point when that player has no body --
        // a console command run from the title screen still has to put the mob
        // somewhere the world will accept.
        std::string where = hasCoords ? " at (" + words[3] + ", " + words[4] + ")" : std::string();
        bool placed = hasCoords;
        if (!placed && session.playing() && world_.isAlive(session.entity)) {
            if (const Transform* transform = world_.tryGet<Transform>(session.entity)) {
                x = transform->position.x;
                y = transform->position.y;
                where = " at your location";
                placed = true;
            }
        }
        if (!placed) {
            // In the realm the mob is being spawned into, which for a session
            // with no body is the overworld, exactly as `spawnRealm` above is.
            const Vec2 point = pickBotSpawn(spawnRealm);
            x = point.x;
            y = point.y;
            where = " at a random location";
        }

        if (mobIndex != kInvalidIndex && knownRarity) {
            // The console is held to the biome's boss clocks like every other
            // path: while one is cooling down, spawnMob refuses its tier
            // outright. Asked here only so the operator is told why nothing
            // appeared -- at the tier the mob would really stand at, its own
            // floor included.
            const Rarity standing = clampLadderRarity(
                std::max(rarityIndex(rarity), rarityIndex(content().mob(mobIndex).minRarity)));
            if (barredFromPrestige(standing) && spawning_->prestigeRealm(spawnRealm)) {
                out(std::string("Refused: no ") + rarityName(standing) +
                    " can stand in a prestige biome");
                return;
            }
            const double cooling =
                spawning_->bossCooldownLeft(standing, spawnRealm, clockMillis_);
            if (cooling > 0.0) {
                const std::string biome = biomeOfRealm(spawnRealm);
                out(std::string("Refused: ") + (biome.empty() ? "this biome" : biomeLabel(biome)) +
                    "'s " + rarityName(standing) + " clock is cooling down (ready in " +
                    clockWaitLabel(cooling) + "; see /boss-timers)");
                return;
            }
            bool placedAny = false;
            for (int i = 0; i < count; ++i) {
                Vec2 at{x, y};
                if (!stack && count > 1) {
                    // A ring rather than a pile: spawnMob pushes a point out of
                    // the terrain but does nothing about mobs standing on each
                    // other, so unstacked has to mean actually apart.
                    const double angle = rng_.angle();
                    const double radius = rng_.range(0.0, 40.0 + 8.0 * static_cast<double>(i));
                    at = {x + std::cos(angle) * radius, y + std::sin(angle) * radius};
                }
                // The SIMULATION's clock, not the wall clock. Every timestamp
                // on a mob -- when it last saw a player, when it next decides,
                // when its nest is next due -- is compared against the
                // nowMillis the tick was handed, and a mob stamped from
                // somewhere else is a mob whose grace period has already
                // expired. In the server the two agree; in any harness driving
                // tick() on a clock of its own they do not, and an operator's
                // spawn was being recycled by the very next census.
                if (spawning_->spawnMob(world_, *terrain_, content(), mobIndex, rarity, at,
                                        spawnRealm, clockMillis_, rng_) != NULL_ENTITY) {
                    placedAny = true;
                }
            }
            // An admin's unique or apex spends the biome's clock just as a
            // wild one does, so the next one there -- wild or typed -- waits a
            // full cooldown. Charged once, after the whole batch: charging on
            // the first would have spawnMob refuse the rest of `amount`, and
            // the extras of a batch are the population pass's to cull anyway.
            if (placedAny) {
                spawning_->chargeBossClock(standing, spawnRealm, clockMillis_);
                persistBossClocks();
            }
        }
        out("Spawned " + (count > 1 ? std::to_string(count) + "x " : std::string()) + words[2] +
            " " + words[1] + where +
            (count > 1 ? (stack ? ", stacked" : ", unstacked") : ""));
        return;
    }

    if (verb == "spawn_npc") {
        // A mob all the same, and `hostile` stands it on the mobs' side.
        if (lacks(AdminPower::SpawnMobs)) return;
        // The NPC half of a creature `spawn` makes an enemy of: the same
        // mobs.json entry, standing still (or cruising, if it flies like a
        // bee) with a pool that never moves, where the admin is standing. ANY
        // mob: one with an `npc` block stands on the side it names and offers
        // its service, one without stands as an empty block would have it, on
        // the players' side offering nothing -- and a side typed after the
        // name overrides either, which is how any creature becomes a dummy to
        // test a build on. For the places a map cannot put one -- the maze and
        // the arena are generated -- and for trying an NPC out before drawing
        // it into a map. Not persisted: the maps are where a permanent one
        // belongs.
        if (words.size() < 2) {
            std::string npcTypes;
            for (std::size_t i = 0; i < content().mobCount(); ++i) {
                const MobConfig& mob = content().mob(static_cast<std::uint16_t>(i));
                if (!mob.npc.present) continue;
                if (!npcTypes.empty()) npcTypes += ", ";
                npcTypes += mob.id;
            }
            out("Usage: spawn_npc <mobType> [rarity] [players|hostile|neutral]");
            out("  Places any mob as an NPC where you stand. `spawn` makes it a wild enemy.");
            out("  The side defaults to the mob's `npc` block, else players (can't be hit).");
            out("Mobs with an `npc` block: " +
                (npcTypes.empty() ? std::string("none") : npcTypes));
            return;
        }
        const std::uint16_t mobIndex = content().mobIndex(words[1]);
        if (mobIndex == kInvalidIndex) {
            out("Unknown mob type \"" + words[1] + "\".");
            return;
        }
        // The tier and the side, in either order: each word is one or the
        // other, and a word that is neither is a typo worth saying so about.
        Rarity rarity = Rarity::Common;
        std::optional<Team> side;
        for (std::size_t i = 2; i < words.size(); ++i) {
            const std::string& word = words[i];
            if (word == "players") side = Team::Players;
            else if (word == "hostile") side = Team::Hostiles;
            else if (word == "neutral") side = Team::Neutral;
            else if (!parseRarityStrict(word, rarity)) {
                out("\"" + word + "\" is neither a rarity nor a side (players, hostile, neutral).");
                return;
            }
        }
        const Transform* mine = session.playing() && world_.isAlive(session.entity)
                                    ? world_.tryGet<Transform>(session.entity)
                                    : nullptr;
        if (mine == nullptr) {
            out("spawn_npc puts the NPC where you are standing; join a game first.");
            return;
        }
        // Copied out: the spawn's create relocates rows under the pointer.
        const Vec2 at = mine->position;
        const Realm realm = mine->realm;
        const Entity npc = npcs_->spawnNpc(world_, *terrain_, content(), mobIndex, rarity, at,
                                           realm, clockMillis_, side, wallClockMillis_);
        // Read back rather than echoed: the mob's own floor may have raised
        // the tier, and the side may have come from its `npc` block.
        const Rarity placed = world_.isAlive(npc) ? world_.get<Npc>(npc).rarity : rarity;
        const Team team = world_.isAlive(npc) ? world_.get<Faction>(npc).team : Team::Players;
        const char* sideName = team == Team::Players  ? "players'"
                             : team == Team::Hostiles ? "hostile"
                                                      : "neutral";
        out("Placed a " + std::string(rarityName(placed)) + " " + words[1] + " NPC (" +
            sideName + " side) at your location");
        return;
    }

    if (verb == "clear_npcs") {
        // Every NPC, map-placed or not. The map's own are back on the next
        // tick -- they are part of the map -- so what this really clears is
        // whatever spawn_npc put down.
        int removed = 0;
        Query<NpcTag> npcs{world_};
        npcs.each([&](Entity entity, NpcTag&) {
            // As a flower's body goes: a titan's ring and anything it summoned
            // go with it, rather than orbiting nothing.
            destroyBody(entity);
            ++removed;
        });
        out("Removed " + plural(removed, "NPC", "NPCs") +
            " (the ones the maps place come straight back)");
        return;
    }

    // -- teleports ---------------------------------------------------------

    if (verb == "teleport" || verb == "tp") {
        if (words.size() != 4) {
            out("Usage: teleport <username> <x> <y>");
            out("  Examples:");
            out("    teleport Username 5000 3000");
            out("    tp Username 1000 2000  (shorthand)");
            return;
        }
        double x = 0;
        double y = 0;
        if (!parseNumber(words[2], x) || !parseNumber(words[3], y)) {
            out("Invalid coordinates. Usage: teleport <username> <x> <y>");
            return;
        }
        CommandTarget target;
        if (!resolveCommandTarget(words[1], target)) {
            out("Player \"" + words[1] + "\" not found. Use list-players to see available "
                "players.");
            return;
        }
        // Judged against the realm the target is in, which is where it stays.
        const Realm realm = realmOf(world_, target.entity);
        if (!saneCoordinateIn(*terrain_, realm, x, y)) {
            out("Coordinates out of range: (" + words[2] + ", " + words[3] + "). " +
                target.name + "'s realm spans " + realmExtentText(*terrain_, realm) + ".");
            return;
        }
        teleportEntity(target.entity, {x, y});
        out("Teleported player " + target.name + " (" +
            std::to_string(target.session != nullptr
                               ? static_cast<std::uint64_t>(target.session->connection)
                               : static_cast<std::uint64_t>(target.entity)) +
            ") to (" + words[2] + ", " + words[3] + ")");
        return;
    }

    if (verb == "teleport_all" || verb == "tpall" || verb == "teleport_bots" || verb == "tpbots") {
        const bool botsOnly = verb == "teleport_bots" || verb == "tpbots";
        const std::string name = botsOnly ? "teleport_bots" : "teleport_all";
        if (words.size() != 3) {
            out("Usage: " + name + " <x> <y>");
            out(botsOnly ? "  Teleports every bot to (x, y); real players are untouched."
                         : "  Teleports every online player and bot to (x, y).");
            out(botsOnly ? "  Example: teleport_bots 1000 2000   (tpbots works too)"
                         : "  Example: teleport_all 1000 2000   (tpall works too)");
            return;
        }
        double x = 0;
        double y = 0;
        if (!parseNumber(words[1], x) || !parseNumber(words[2], y)) {
            out("Invalid coordinates. Usage: " + name + " <x> <y>");
            return;
        }
        if (!std::isfinite(x) || !std::isfinite(y)) {
            out("Invalid coordinates. Usage: " + name + " <x> <y>");
            return;
        }
        // Everyone is judged against their own realm: a flower in the arena
        // and one on a world map do not share a rectangle, so one point can
        // be inside for some and past the edge for others. Those it does not
        // fit are left where they are and counted, rather than the whole
        // command refused for one body that happens to be elsewhere.
        int movedBots = 0;
        int left = 0;
        for (const Bot& bot : bots_) {
            if (bot.entity == NULL_ENTITY || !world_.isAlive(bot.entity)) continue;
            if (!saneCoordinateIn(*terrain_, realmOf(world_, bot.entity), x, y)) {
                ++left;
                continue;
            }
            teleportEntity(bot.entity, {x, y});
            ++movedBots;
        }
        const auto leftText = [&] {
            return left == 0 ? std::string()
                             : " (" + plural(left, "body", "bodies") + " left in place: (" +
                                   words[1] + ", " + words[2] + ") is outside their realm)";
        };
        if (botsOnly) {
            if (movedBots == 0 && left > 0) {
                out("Coordinates out of range: (" + words[1] + ", " + words[2] +
                    ") is outside every bot's realm.");
                return;
            }
            out("Teleported " + plural(movedBots, "bot", "bots") + " to (" + words[1] + ", " +
                words[2] + ")" + leftText());
            return;
        }
        int moved = 0;
        for (auto& entry : sessions_) {
            if (!entry.second.playing()) continue;
            if (!saneCoordinateIn(*terrain_, realmOf(world_, entry.second.entity), x, y)) {
                ++left;
                continue;
            }
            teleportEntity(entry.second.entity, {x, y});
            ++moved;
        }
        if (moved == 0 && movedBots == 0 && left > 0) {
            out("Coordinates out of range: (" + words[1] + ", " + words[2] +
                ") is outside every player's realm.");
            return;
        }
        out("Teleported " + plural(moved, "player", "players") + " and " +
            plural(movedBots, "bot", "bots") + " to (" + words[1] + ", " + words[2] + ")" +
            leftText());
        return;
    }

    // -- player state ------------------------------------------------------

    if (verb == "corrupt") {
        if (words.size() < 2 || words.size() > 3) {
            out("Usage: corrupt <username> [on|off|toggle]  (default: toggle)");
            return;
        }
        const std::string mode = words.size() == 3 ? lowerCase(words[2]) : "toggle";
        if (mode != "on" && mode != "off" && mode != "toggle") {
            out("Unknown mode \"" + mode + "\". Use on, off or toggle.");
            return;
        }
        CommandTarget target;
        PlayerVisuals* visuals = nullptr;
        if (resolveCommandTarget(words[1], target)) {
            visuals = world_.tryGet<PlayerVisuals>(target.entity);
        }
        if (visuals == nullptr) {
            out("Player \"" + words[1] + "\" not found. Use list-players to see available "
                "players.");
            return;
        }
        visuals->corrupted = mode == "toggle" ? !visuals->corrupted : mode == "on";
        if (!visuals->corrupted) visuals->activatedMagicCorruption = false;
        out((visuals->corrupted ? std::string("Corrupted ") : std::string("Cleansed ")) +
            target.name + " (" +
            std::to_string(target.session != nullptr
                               ? static_cast<std::uint64_t>(target.session->connection)
                               : static_cast<std::uint64_t>(target.entity)) +
            ")");
        return;
    }

    if (verb == "god" || verb == "invulnerable") {
        if (words.size() > 2) {
            out("Usage: god [on|off|toggle]  (default: toggle)");
            return;
        }
        const std::string mode = words.size() == 2 ? lowerCase(words[1]) : "toggle";
        if (mode != "on" && mode != "off" && mode != "toggle") {
            out("Unknown mode \"" + mode + "\". Use on, off or toggle.");
            return;
        }
        Health* health = session.playing() && !world_.has<Dead>(session.entity)
                             ? world_.tryGet<Health>(session.entity)
                             : nullptr;
        if (health == nullptr) {
            out("You have no living flower to make invulnerable. Join the game first.");
            return;
        }
        // Respawn protection that never ends. Every hit in the game asks
        // canHit() first, so a deadline at infinity refuses all of them --
        // poison, sponge repayments and PvP included -- and replication shows
        // the same pale invulnerable health bar the respawn window does.
        //
        // It belongs to the BODY: a new flower (leaving to the title screen
        // and joining again) starts mortal, the way a temporary admin grant
        // ends on respawn.
        const bool on = mode == "toggle" ? !std::isinf(health->invulnerableUntilMillis)
                                         : mode == "on";
        const double until = on ? std::numeric_limits<double>::infinity() : 0.0;
        // Both halves of a split flower: protecting only the steered one would
        // leave the parked half to die and hand control back across it.
        for (const Entity body : {session.entity, session.splitOther}) {
            if (Health* bodyHealth = world_.tryGet<Health>(body)) {
                bodyHealth->invulnerableUntilMillis = until;
            }
        }
        out(on ? "You are now invulnerable. Use god off to undo it."
               : "You are no longer invulnerable.");
        return;
    }

    if (verb == "set_skin") {
        if (words.size() != 3) {
            out("Usage: set_skin <username> <" + skinNameList("|") + "|none|bitmask>");
            return;
        }
        // A skin name, "none", or a raw bitmask -- the three spellings the
        // reference accepts, resolved in the same order.
        int flags = -1;
        const std::string wanted = lowerCase(words[2]);
        if (wanted == "none") {
            flags = 0;
        } else {
            for (std::size_t i = 0; i < kSkinNames.size(); ++i) {
                if (wanted == lowerCase(kSkinNames[i])) flags = 1 << static_cast<int>(i);
            }
        }
        if (flags < 0 && (!parseInteger(words[2], flags) || flags < 0)) {
            out("Unknown skin \"" + words[2] + "\". Available: " + skinNameList(", ") +
                ", none, or a numeric bitmask.");
            return;
        }
        CommandTarget target;
        if (!resolveCommandTarget(words[1], target) || target.session == nullptr) {
            out("Player \"" + words[1] + "\" not found. Use list-players to see available "
                "players.");
            return;
        }
        if (PlayerVisuals* visuals = world_.tryGet<PlayerVisuals>(target.entity)) {
            visuals->renderFlags = static_cast<std::uint32_t>(flags);
        }
        // Persisted immediately: a skin is account content, and waiting for
        // the periodic save would lose it to a restart.
        database_.progress(target.session->userId).renderFlags = static_cast<std::uint32_t>(flags);
        database_.markDirty();
        out("Set " + target.name + "'s renderFlags to " + std::to_string(flags) +
            (flags == 0 ? " (default flower)" : ""));
        return;
    }

    if (verb == "give") {
        // To anyone, the giver included: a tier that may not hand petals out
        // may not hand them to itself either.
        if (lacks(AdminPower::GivePetals)) return;
        if (words.size() >= 2 && lowerCase(words[1]) == "all") {
            Rarity rarity = Rarity::Common;
            int amount = 0;
            if (words.size() < 4 || !parseRarityStrict(lowerCase(words[2]), rarity) ||
                !parseInteger(words[3], amount) || amount < 1 || amount > kMaxStackCount) {
                out("Usage: give all <rarity> <amount> [username] [--exclude <petal> ...] (1 to " +
                    std::to_string(kMaxStackCount) + ")");
                return;
            }
            std::size_t next = 4;
            const bool self = next == words.size() || words[next] == "--exclude";
            const std::string username = self ? std::string() : words[next++];
            std::vector<bool> excluded(content().petalCount(), false);
            std::string excludedNames;
            if (next < words.size()) {
                if (words[next++] != "--exclude" || next == words.size()) {
                    out("Usage: give all <rarity> <amount> [username] [--exclude <petal> ...]");
                    return;
                }
                for (; next < words.size(); ++next) {
                    // Accept space-separated IDs and comma-separated lists.
                    std::size_t begin = 0;
                    do {
                        const std::size_t comma = words[next].find(',', begin);
                        const std::string name = lowerCase(words[next].substr(begin, comma - begin));
                        const std::uint16_t index = content().petalIndex(name);
                        if (name.empty() || index == kInvalidIndex) {
                            out("Unknown excluded petal \"" + name + "\". Nothing was given.");
                            return;
                        }
                        if (!excluded[index]) {
                            excluded[index] = true;
                            excludedNames += (excludedNames.empty() ? "" : ", ") + name;
                        }
                        if (comma == std::string::npos) break;
                        begin = comma + 1;
                    } while (true);
                }
            }
            CommandTarget target;
            target.session = !self ? sessionForUser(username) : nullptr;
            const bool online = target.session != nullptr;
            const Account* offline = !self && !online ? database_.findUser(username) : nullptr;
            const std::string userId = self ? session.userId
                : online ? target.session->userId : offline != nullptr ? offline->id : std::string();
            if (userId.empty()) {
                out("Player \"" + username + "\" not found.");
                return;
            }
            PlayerRecord& record = database_.progress(userId);
            for (std::size_t i = 0; i < content().petalCount(); ++i) {
                if (excluded[i]) continue;
                if (record.itemCount(rarity, "petal_" + content().petal(i).id) > kMaxStackCount - amount) {
                    out("Grant refused: an inventory stack would exceed its limit.");
                    return;
                }
            }
            for (std::size_t i = 0; i < content().petalCount(); ++i) {
                if (excluded[i]) continue;
                record.addItem(rarity, "petal_" + content().petal(i).id, amount);
            }
            database_.markDirty();
            // One profile for the whole batch, rather than one per petal.
            if (self) sendProfile(session, connection);
            else if (online) {
                if (net::Connection* peer = listener_.find(target.session->connection)) {
                    sendProfile(*target.session, *peer);
                }
            }
            out("Gave " + std::to_string(amount) + "x every " + rarityName(rarity) +
                " petal" + (excludedNames.empty() ? std::string() : " except " + excludedNames) +
                " to " + (self ? std::string("yourself") : username) + ".");
            return;
        }
        if (words.size() < 4 || words.size() > 5) {
            out("Usage: give <username> <itemType> <rarity> [amount]");
            out("       give all <rarity> <amount> [username] [--exclude <petal> ...]");
            out("  amount: how many to give (default 1).");
            out("  Works for online players and offline accounts alike, by account name");
            out("  \xE2\x80\x94 offline gives are saved directly to the account.");
            out("  Examples:");
            out("    give Username basic rare");
            out("    give Username rose legendary 5");
            out("  Item types:");
            out("    Petals: any petal type (e.g., basic, rose, stinger)");
            out("  Valid rarities: " + rarityList());
            return;
        }
        int amount = 1;
        if (words.size() == 5 && (!parseInteger(words[4], amount) || amount < 1)) {
            out("Invalid amount \"" + words[4] + "\". Amount must be a whole number from 1 to " +
                std::to_string(kMaxStackCount) + ".");
            return;
        }
        const std::string itemType = lowerCase(words[2]);
        const std::string rarityText = lowerCase(words[3]);
        Rarity rarity = Rarity::Common;
        if (!parseRarityStrict(rarityText, rarity)) {
            out("Invalid rarity. Valid rarities: " + rarityList());
            return;
        }
        const std::uint16_t petalIndex = content().petalIndex(itemType);
        if (petalIndex == kInvalidIndex) {
            out("Petal type \"" + itemType + "\" does not exist or does not have rarity \"" +
                rarityText + "\"");
            return;
        }

        // Online by account name, otherwise straight into the persisted
        // account: a give that only worked for people currently logged in is
        // half a command, and the live inventory is rebuilt from the record on
        // the next connection anyway.
        CommandTarget target;
        target.session = sessionForUser(words[1]);
        const bool online = target.session != nullptr;
        if (online) target.name = target.session->username;
        const std::string userId =
            online ? target.session->userId
                   : [&] {
                         const Account* account = database_.findUser(words[1]);
                         return account != nullptr ? account->id : std::string();
                     }();
        if (userId.empty()) {
            out("Player \"" + words[1] + "\" not found. Use list-players to see online players, "
                "or double-check the username for offline accounts.");
            return;
        }

        PlayerRecord& record = database_.progress(userId);
        if (amount > kMaxStackCount ||
            record.itemCount(rarity, "petal_" + content().petal(petalIndex).id) > kMaxStackCount - amount) {
            out("Grant refused: the inventory stack would exceed its limit.");
            return;
        }
        record.addItem(rarity, "petal_" + content().petal(petalIndex).id, amount);
        database_.markDirty();
        std::printf("[admin-grant] actor=%s account=%s petal=%s rarity=%s amount=%d\n",
                    session.userId.c_str(), userId.c_str(),
                    content().petal(petalIndex).id.c_str(), rarityName(rarity), amount);
        if (online) {
            if (net::Connection* peer = listener_.find(target.session->connection)) {
                sendProfile(*target.session, *peer);
            }
        }
        const std::string amountLabel = amount > 1 ? std::to_string(amount) + "x " : std::string();
        out("Gave " + amountLabel + rarityText + " " + itemType + " petal to " +
            (online ? target.name + " (" + std::to_string(target.session->connection) + ")"
                    : database_.canonicalUsername(words[1]) + " (offline)"));
        return;
    }

    // -- moderation --------------------------------------------------------

    if (verb == "grant_admin" || verb == "revoke_admin") {
        const bool granting = verb == "grant_admin";
        // The console is lent, not given: only a database-flagged admin hands
        // grants out or takes them back, so a grantee cannot extend the loan.
        if (!session.admin) {
            out("Only a full admin can grant or revoke admin access.");
            return;
        }
        if (words.size() != 2 && !(granting && words.size() == 3)) {
            out(granting ? "Usage: grant_admin <username> [tier 1-4]  (default: your own tier, "
                           "or 1 from the owner)"
                         : "Usage: revoke_admin <username>");
            return;
        }
        // Lent at the lender's own tier unless a lower one is named, and never
        // a higher one: a grant must not reach what its lender cannot. The
        // owner lends tier 1 at most: ownership is never lent.
        const int ownTier = adminTier(session);
        int tier = std::max(ownTier, kTopAdminTier);
        if (words.size() == 3 && (!parseInteger(words[2], tier) || !validAdminTier(tier))) {
            out(invalidTier(words[2]));
            return;
        }
        if (tier < ownTier) {
            out("You are a tier " + std::to_string(ownTier) + " admin, so you can grant tier " +
                std::to_string(ownTier) + " to " + std::to_string(kBottomAdminTier) + " only.");
            return;
        }
        CommandTarget target;
        if (!resolveCommandTarget(words[1], target) || target.session == nullptr) {
            out("Player \"" + words[1] + "\" not found. Use list-players to see available "
                "players.");
            return;
        }
        const std::string grantId = std::to_string(target.session->connection);
        net::Connection* peer = listener_.find(target.session->connection);
        if (granting) {
            if (target.session->admin) {
                out(target.name + " is already a full admin.");
                return;
            }
            // A banned admin's session holds no standing, so the test above
            // passes them; a grant would be the way round the ban.
            const Account* held = std::as_const(database_).findUserById(target.session->userId);
            if (held != nullptr && held->adminBanned) {
                out(target.name + " is banned from admin permissions. unban_admin lifts it.");
                return;
            }
            if (tempAdmins_.count(target.session->connection) != 0) {
                out(target.name + " already has a temporary admin grant.");
                return;
            }
            tempAdmins_[target.session->connection] = {
                session.username, static_cast<double>(database_.nowMillis()), tier};
            if (peer != nullptr) {
                // Resent so the grantee's own client learns it is admin and
                // stops hiding the /admin rows in its command autocomplete.
                sendSkinCatalog(*target.session, *peer);
                sendSystem(*peer, "<span style=\"color: #ffb74d;\">You have been granted tier " +
                                      std::to_string(tier) +
                                      " admin commands until you respawn. Use /admin "
                                      "&lt;command&gt; or /help.</span>");
            }
            out("Granted temporary admin to " + target.name + " (" + grantId + ") at tier " +
                std::to_string(tier) + " until they respawn.");
            return;
        }
        if (tempAdmins_.count(target.session->connection) == 0) {
            out(target.name + " has no temporary admin grant.");
            return;
        }
        revokeTempAdmin(target.session->connection);
        if (peer != nullptr) {
            sendSystem(*peer, "<span style=\"color: #ff8866;\">Your temporary admin access has "
                              "been revoked.</span>");
        }
        out("Revoked temporary admin from " + target.name + " (" + grantId + ").");
        return;
    }

    if (verb == "ban_admin" || verb == "unban_admin") {
        const bool banning = verb == "ban_admin";
        // A database admin's act, as grant_admin is: a console lent for one
        // life does not reach the standing of the admins who lend them.
        if (!session.admin) {
            out("Only a full admin can ban or unban admins.");
            return;
        }
        if (words.size() != 2) {
            out("Usage: " + verb + " <username>");
            return;
        }
        // By account name, online or not, as mute is: the ban is on the
        // account and outlives the session. Never by nameplate.
        Account* account = database_.findUser(words[1]);
        if (account == nullptr) {
            out("No account named \"" + words[1] + "\" exists.");
            return;
        }
        if (!account->admin) {
            out(account->username + " is not a full admin. A temporary grant is taken back with "
                                    "revoke_admin.");
            return;
        }
        // Downward only: a higher tier (a smaller number) over a lower one.
        // Nobody reaches their own tier, themselves included, so the owner is
        // banned by nobody, tier 1 only by the owner, and tier 4 bans nobody.
        const int ownTier = adminTier(session);
        if (account->adminTier <= ownTier) {
            out("You can only " + std::string(banning ? "ban" : "unban") +
                " admins of a lower tier than your own (" + adminTierLabel(ownTier) + "). " +
                account->username + " is " + adminTierLabel(account->adminTier) + ".");
            return;
        }
        if (account->adminBanned == banning) {
            out(account->username + (banning ? " is already banned from admin permissions."
                                             : " is not banned from admin permissions."));
            return;
        }
        account->adminBanned = banning;
        account->adminBannedAtMillis = banning ? database_.nowMillis() : 0;
        account->adminBannedBy = banning ? session.username : std::string();
        database_.markDirty();
        // The echo reaches the sender alone, so the log is the one record.
        std::printf("[admin] %s %s %s (tier %d)\n", session.username.c_str(),
                    banning ? "banned" : "unbanned", account->username.c_str(), account->adminTier);
        const bool online = sessionForUser(account->username) != nullptr;
        restateAdminStanding(*account,
                             banning ? "<span style=\"color: #ff8866;\">You have been banned from "
                                       "using admin permissions by a higher-tier admin.</span>"
                                     : "<span style=\"color: #6eff6e;\">Your admin permissions "
                                       "have been restored.</span>");
        const std::string who =
            account->username + " (tier " + std::to_string(account->adminTier) + ")";
        out((banning ? "Banned " + who + " from admin permissions"
                     : "Unbanned " + who + ": admin permissions restored") +
            (online ? "." : " (offline)."));
        return;
    }

    if (verb == "promote_admin" || verb == "demote_admin") {
        // ban_admin's rules, in both directions: a full admin moves an admin
        // of a lower tier, up to their own tier and no further, or down to the
        // bottom. So nobody moves themselves, a peer or anyone above them, and
        // nobody hands out a tier they do not hold. The owner moves tier 1
        // admins, and promotes to tier 1 at most: ownership is not a tier.
        const bool raising = verb == "promote_admin";
        const std::string doing = raising ? "promote" : "demote";
        if (!session.admin) {
            out("Only a full admin can " + doing + " admins.");
            return;
        }
        if (words.size() != 2 && words.size() != 3) {
            out("Usage: " + verb + " <username> [tier]  (default: one tier " +
                (raising ? "up" : "down") + ")");
            return;
        }
        // Moves an admin, never makes or unmakes one: who holds the flag is
        // still decided on the server's own machine (admin_db.cpp).
        Account* account = database_.findUser(words[1]);
        if (account == nullptr) {
            out("No account named \"" + words[1] + "\" exists.");
            return;
        }
        if (!account->admin) {
            out(account->username + " is not a full admin. A temporary grant's tier is chosen "
                                    "with grant_admin.");
            return;
        }
        const int ownTier = adminTier(session);
        const int from = account->adminTier;
        if (from <= ownTier) {
            out("You can only " + doing + " admins of a lower tier than your own (" +
                adminTierLabel(ownTier) + "). " + account->username + " is " +
                adminTierLabel(from) + ".");
            return;
        }
        if (!raising && from == kBottomAdminTier && words.size() == 2) {
            out(account->username + " is already tier " + std::to_string(kBottomAdminTier) +
                ", the bottom tier.");
            return;
        }
        // And the top, for the owner's one step up from tier 1: that step would
        // land on the owner's rank, which is not a tier anyone is promoted to.
        if (raising && from == kTopAdminTier && words.size() == 2) {
            out(account->username + " is already tier " + std::to_string(kTopAdminTier) +
                ", the top tier. Server owner is set only in the database file on the server.");
            return;
        }
        int to = raising ? from - 1 : from + 1;
        if (words.size() == 3 && (!parseInteger(words[2], to) || !validAdminTier(to))) {
            out(invalidTier(words[2]));
            return;
        }
        if (raising && to < ownTier) {
            out("You can promote up to your own tier (tier " + std::to_string(ownTier) +
                ") only.");
            return;
        }
        if (raising ? to >= from : to <= from) {
            out(account->username + " is already tier " + std::to_string(from) + "; " + verb +
                " only " + (raising ? "raises" : "lowers") + " a tier.");
            return;
        }
        // A ban is lifted first, by whoever may: raised while barred, the
        // admin could land on a tier the banner can no longer reach. Lowered,
        // they stay in reach, so a demotion does not wait for it.
        if (raising && account->adminBanned) {
            out(account->username + " is banned from admin permissions. unban_admin lifts it "
                                    "first.");
            return;
        }
        account->adminTier = to;
        database_.markDirty();
        std::printf("[admin] %s %s %s from tier %d to tier %d\n", session.username.c_str(),
                    raising ? "promoted" : "demoted", account->username.c_str(), from, to);
        const bool online = sessionForUser(account->username) != nullptr;
        restateAdminStanding(*account, std::string("<span style=\"color: ") +
                                           (raising ? "#6eff6e" : "#ff8866") +
                                           ";\">You have been " +
                                           (raising ? "promoted" : "demoted") + " to tier " +
                                           std::to_string(to) + " admin.</span>");
        out(std::string(raising ? "Promoted " : "Demoted ") + account->username + " from tier " +
            std::to_string(from) + " to tier " + std::to_string(to) +
            (online ? "." : " (offline)."));
        return;
    }

    if (databaseEditor) {
        // The database flag, as grant_admin checks it: the editor resets
        // passwords and rewrites any record, which a console lent for one life
        // must not reach.
        if (!session.admin) {
            out("Only a full admin can open the database editor.");
            return;
        }
        // And a tier that may give petals: the editor writes any bag, which
        // would be the way round `give` for every tier that may not.
        if (!adminMay(session, AdminPower::GivePetals)) {
            out("Tier " + std::to_string(adminTier(session)) +
                " admins cannot open the database editor: it can write any player's petals "
                "(tiers 1-" + std::to_string(lowestTierWith(AdminPower::GivePetals)) + " only).");
            return;
        }
        // And the key, which only the server's machine knows (it is in a file
        // beside the database): an admin account alone is not the database.
        // See server/admin_db_key.h.
        //
        // Except where the key is FIXED, which only the offline page makes it:
        // the same string in every copy of the page, written in its source --
        // public by construction -- and that page has no file anybody opens.
        // So it is said right here, in the answers that ask for it. The key in
        // a server's file is never said: being able to read that machine's
        // files is the whole of what it proves.
        const std::string fixedKey = config_.fixedAdminDbKey;
        const std::string whereTheKeyIs =
            fixedKey.empty()
                ? std::string(" The key is in ") + admin_db::kKeyFileName +
                      ", beside the database on the server."
                : " This server's key is fixed: " + fixedKey + ".";
        if (words.size() < 2) {
            out("Usage: db <key> [username]." + whereTheKeyIs);
            return;
        }
        // Read again on every attempt, so a key changed in the file is the key
        // from the next attempt on, with no restart.
        std::string key = fixedKey;
        if (key.empty()) {
            std::string error;
            if (!admin_db::readKeyFile(adminDbKeyPath_, key, error)) {
                std::printf("[admin] database editor locked: %s\n", error.c_str());
                out(std::string("The database editor is locked: ") + admin_db::kKeyFileName +
                    " on the server is missing or unusable. The server log says why.");
                return;
            }
        }
        if (!admin_db::keyMatches(words[1], key)) {
            std::printf("[admin] wrong database editor key from %s\n", session.username.c_str());
            out("Wrong database editor key." +
                (fixedKey.empty() ? std::string() : whereTheKeyIs));
            return;
        }
        session.adminDbUnlockedFor = session.userId;
        sendAdminDbOpen(connection, words.size() >= 3 ? words[2] : std::string());
        out(words.size() >= 3 ? "Opened the database editor on " + words[2] + "."
                              : std::string("Opened the database editor."));
        return;
    }

    if (verb == "list_admins") {
        // Temporary grants, and banned admins. Permanent admins in good
        // standing are a database flag, not a thing with a lifetime, and
        // listing them here would read as if they were about to expire.
        const double now = static_cast<double>(database_.nowMillis());
        if (tempAdmins_.empty()) {
            out("No temporary admin grants are active.");
        } else {
            out("Temporary admins (" + std::to_string(tempAdmins_.size()) + "):");
            for (const auto& [id, grant] : tempAdmins_) {
                const Session* holder = sessionFor(id);
                const std::string name = holder != nullptr ? holder->username : "Unknown";
                out(name + " (" + std::to_string(id) + ") \xE2\x80\x94 tier " +
                    std::to_string(grant.tier) + ", granted by " + grant.grantedBy + ", " +
                    std::to_string(static_cast<long>((now - grant.grantedAtMillis) / 1000)) +
                    "s ago");
            }
        }
        std::vector<std::string> banned;
        for (const std::string& username : database_.usernames()) {
            // The const lookup, as delete_guests reads.
            const Account* account = std::as_const(database_).findUser(username);
            if (account == nullptr || !account->admin || !account->adminBanned) continue;
            banned.push_back(account->username + " \xE2\x80\x94 " +
                             adminTierLabel(account->adminTier) + ", banned by " +
                             (account->adminBannedBy.empty() ? std::string("Unknown")
                                                             : account->adminBannedBy) +
                             (account->adminBannedAtMillis != 0
                                  ? ", " + agoLabel(static_cast<std::int64_t>(now) -
                                                    account->adminBannedAtMillis)
                                  : std::string()));
        }
        if (!banned.empty()) {
            out("Banned admins (" + std::to_string(banned.size()) + "):");
            for (const std::string& row : banned) out("  " + row);
        }
        return;
    }

    if (verb == "warn" || verb == "unwarn" || verb == "ban" ||
        verb == "unban" || verb == "penalties") {
        out(moderateAccount(session, verb, rest));
        return;
    }
    if (verb == "mute" || verb == "unmute") {
        const bool muting = verb == "mute";
        if (words.size() != 2) {
            out("Usage: " + verb + " <username>");
            return;
        }
        // Straight to the account, so an offline player can be muted too: the
        // flag is persisted and outlives the session. By account name alone:
        // a nameplate is not a name anyone owns (see resolveCommandTarget).
        Account* account = database_.findUser(words[1]);
        if (account == nullptr) {
            out("No account named \"" + words[1] +
                "\" exists. Use list-players to see online players.");
            return;
        }
        std::string answer;
        setAccountMuted(session, *account, muting, answer);
        out(answer);
        return;
    }

    if (verb == "unmute_all") {
        // Every account, online or not: the flag lives on the account and a
        // mute that survived because its owner was logged out is not lifted.
        int lifted = 0;
        for (const std::string& name : database_.usernames()) {
            // Read through the const lookup first: the mutable one drops the
            // row's cached text, and every account would be re-serialised.
            const Account* seen = std::as_const(database_).findUser(name);
            if (seen == nullptr || (!seen->muted && seen->extra["reportMuteUntil"].asDouble() <= database_.nowMillis())) continue;
            Account* account = database_.findUser(name);
            account->muted = false;
            account->mutedAtMillis = 0;
            account->mutedBy.clear();
            account->extra["reportMuteUntil"] = 0;
            ++lifted;
            Session* holder = sessionForUser(account->username);
            if (holder == nullptr) continue;
            if (net::Connection* peer = listener_.find(holder->connection)) {
                sendSystem(*peer, "<span style=\"color: #6eff6e;\">You have been unmuted and "
                                  "can send chat messages again.</span>");
            }
        }
        if (lifted == 0) {
            out("Nobody is muted.");
            return;
        }
        database_.markDirty();
        out("Unmuted " + plural(lifted, "account", "accounts") + ".");
        return;
    }

    // -- star codes --------------------------------------------------------

    if (verb == "generate_code" || verb == "gen_code") {
        if (words.size() < 2) {
            out("Usage: generate_code <stars> [maxUses]");
            out("  Default maxUses is 1. Use 0 for unlimited.");
            out("  Examples:");
            out("    generate_code 100  (single use)");
            out("    generate_code 500 10  (max 10 uses)");
            out("    generate_code 1000 0  (unlimited uses)");
            out("    gen_code 1000  (shorthand, single use)");
            return;
        }
        // parseNumber, not parseInteger: the codes the reference mints are
        // JS numbers, and a 32-bit parse turns a ten-billion-star code into
        // whatever the wrap lands on.
        double stars = 0;
        if (!parseNumber(words[1], stars) || !(stars >= 1.0)) {
            out("Invalid stars amount. Usage: generate_code <stars> [maxUses]");
            out("  Default maxUses is 1. Use 0 for unlimited.");
            return;
        }
        // A maxUses that does not parse leaves the default of 1 standing, as
        // it does in the reference; only a valid 0 means unlimited.
        int maxUses = 1;
        if (words.size() >= 3) {
            int requested = 0;
            if (parseInteger(words[2], requested) && requested >= 0) maxUses = requested;
        }

        Json& codes = database_.rawTable("codes");
        Rng codeRng(static_cast<std::uint64_t>(database_.nowMillis()) * 0x9E3779B97F4A7C15ull ^
                    static_cast<std::uint64_t>(codes.keys().size()));
        std::string code;
        for (int attempt = 0; attempt < 100; ++attempt) {
            code = mintCode(codeRng);
            if (!codes.contains(code)) break;
            code.clear();
        }
        if (code.empty()) {
            out("Failed to generate unique code after 100 attempts");
            return;
        }

        stars = std::floor(stars);

        Json entry = Json::object();
        entry["code"] = code;
        entry["stars"] = stars;
        // Absent rather than zero for unlimited, which is the shape the
        // browser build wrote and handleRedeemCode already reads: it treats a
        // maxUses of 0 as no limit, and an absent key reads as 0.
        if (maxUses > 0) entry["maxUses"] = maxUses;
        entry["uses"] = 0;
        entry["usedBy"] = Json::array();
        entry["createdBy"] = session.username;
        entry["createdAt"] = static_cast<double>(database_.nowMillis());
        codes[code] = std::move(entry);
        database_.markDirty();

        out("[CODE GENERATED]");
        out("Code: " + code);
        out("Stars: " + wholeNumber(stars));
        out(maxUses > 0 ? "Max Uses: " + std::to_string(maxUses) : "Max Uses: Unlimited");
        out("Created by: " + session.username);
        out("Players can redeem this code in the shop!");
        return;
    }

    if (verb == "list_codes") {
        const Json& codes = database_.storedTable("codes");
        if (!codes.isObject() || codes.keys().empty()) {
            out("No codes have been generated.");
            return;
        }
        out("[GENERATED CODES] (" + std::to_string(codes.keys().size()) + " total)");
        for (const std::string& code : codes.keys()) {
            const Json& entry = codes[code];
            const int maxUses = entry["maxUses"].asInt(0);
            out("Code: " + code);
            out("  Stars: " + wholeNumber(entry["stars"].asDouble(0)));
            out("  Uses: " + std::to_string(entry["uses"].asInt(0)) +
                (maxUses > 0 ? "/" + std::to_string(maxUses) : std::string(" (unlimited)")));
            out("  Created by: " + entry["createdBy"].asString("Unknown"));
            const std::int64_t createdAt = static_cast<std::int64_t>(entry["createdAt"].asDouble(0));
            if (createdAt > 0) out("  Created: " + localeTimestamp(createdAt));
        }
        return;
    }

    if (verb == "delete_code") {
        if (words.size() != 2) {
            out("Usage: delete_code <code>");
            return;
        }
        std::string code = words[1];
        for (char& c : code) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        Json& codes = database_.rawTable("codes");
        if (!codes.contains(code)) {
            out("Code " + code + " not found.");
            return;
        }
        codes.erase(code);
        database_.markDirty();
        out("Code " + code + " has been deleted.");
        return;
    }

    // -- notifications -----------------------------------------------------

    if (verb == "notification" || verb == "notify") {
        const std::string type = words.size() >= 2 ? lowerCase(words[1]) : std::string();
        const std::string text = words.size() >= 3 ? joined(words, 2) : std::string();
        if (text.empty()) {
            out("Usage: notification <type> <message>");
            out("  Or: notify <type> <message> (shorthand)");
            out("  Valid types: unique_craft, apex_craft, star_code, universal_craft");
            out("  Examples:");
            out("    notification star_code Special event starting now!");
            out("    notify unique_craft New unique petal discovered!");
            return;
        }
        // The feed's own list of tags (notificationKind), so a tag the console
        // accepts is always one the feed can tell apart from Generic.
        const auto kind = notificationKind(type);
        if (kind == net::NotificationKind::Generic || kind == net::NotificationKind::SuperCraft) {
            out("Invalid notification type. Valid types: unique_craft, apex_craft, "
                "star_code, universal_craft");
            return;
        }
        // The same writer a rare craft and a redeemed code go through, so a
        // hand-written notice cannot end up shaped differently from an earned
        // one.
        addNotification(type, text);
        out("Notification created: " + text);
        return;
    }

    if (verb == "clear_notifications" || verb == "clear_notifs") {
        Json& feed = database_.rawArrayTable("notifications");
        const std::size_t count = feed.size();
        feed = Json::array();
        database_.markDirty();
        out("Cleared " + std::to_string(count) + " notification(s)");
        return;
    }

    // -- guilds ------------------------------------------------------------

    if (verb == "guild_list" || verb == "list_guilds") {
        const Json& guilds = database_.storedTable("guilds");
        if (!guilds.isObject() || guilds.keys().empty()) {
            out("No guilds exist.");
            return;
        }
        out("Guilds (" + std::to_string(guilds.keys().size()) + "):");
        for (const std::string& key : guilds.keys()) {
            const Json& guild = guilds[key];
            out("  [" + key + "] " + guildDisplayName(guild) + " \xE2\x80\x94 " +
                std::to_string(guild["memberUsernames"].size()) + "/" +
                std::to_string(kMaxGuildSize) + " \xE2\x80\x94 leader @" +
                guild["leaderUsername"].asString());
        }
        return;
    }

    if (verb == "guild_info") {
        const std::string name = normalizeGuildName(rest);
        const Json& guilds = database_.storedTable("guilds");
        if (name.empty()) {
            out("Usage: guild_info <guild name>");
            return;
        }
        if (!guilds.isObject() || !guilds.contains(name)) {
            out("Guild \"" + name + "\" not found.");
            return;
        }
        const Json& guild = guilds[name];
        const Json& members = guild["memberUsernames"];
        out("[" + name + "] " + guildDisplayName(guild) + " \xE2\x80\x94 leader @" +
            guild["leaderUsername"].asString() + " \xE2\x80\x94 " +
            std::to_string(members.size()) + "/" + std::to_string(kMaxGuildSize));
        if (!guild["description"].asString().empty()) {
            out("Description: " + guild["description"].asString());
        }
        std::string list;
        for (std::size_t i = 0; i < members.size(); ++i) {
            if (i > 0) list += ", ";
            list += members[i].asString();
        }
        out("Members: " + list);
        return;
    }

    if (verb == "guild_force_join" || verb == "guild_force") {
        // The guild name may contain spaces in the browser build, so the LAST
        // token is the username and everything between is the name.
        if (words.size() < 3) {
            out("Usage: guild_force_join <guild name> <username>");
            return;
        }
        const std::string targetUser = words.back();
        std::string guildName;
        for (std::size_t i = 1; i + 1 < words.size(); ++i) {
            if (!guildName.empty()) guildName += ' ';
            guildName += words[i];
        }
        guildName = normalizeGuildName(guildName);

        Json& guilds = database_.rawTable("guilds");
        if (!guilds.contains(guildName)) {
            out("Guild \"" + guildName + "\" not found.");
            return;
        }
        if (guilds[guildName]["memberUsernames"].size() >= kMaxGuildSize) {
            out("Guild is full.");
            return;
        }
        const std::string canonical = database_.canonicalUsername(targetUser);
        if (canonical.empty()) {
            out("No player named \"" + targetUser + "\" exists.");
            return;
        }

        // Leaving the previous guild is part of joining: membership is stored
        // on the guild, so a player left in two member arrays IS in two guilds
        // and guildNameForUser would answer with whichever it walked first.
        const std::string previous = guildNameForUser(canonical);
        if (previous == guildName) {
            out(canonical + " is already in this guild.");
            return;
        }
        if (!previous.empty()) {
            Json& old = guilds[previous];
            const int index = guildMemberIndex(old, canonical);
            if (index >= 0) {
                Json kept = Json::array();
                const Json& members = old["memberUsernames"];
                for (std::size_t i = 0; i < members.size(); ++i) {
                    if (static_cast<int>(i) != index) kept.push(members[i]);
                }
                old["memberUsernames"] = std::move(kept);
            }
            broadcastGuildRoster(guilds[previous]);
        }
        guilds[guildName]["memberUsernames"].push(Json(canonical));
        database_.markDirty();

        out("Force-joined " + canonical + " into guild \"" + guildName + "\".");

        sendGuildSystem(guilds[guildName], canonical + " was added to the guild by an admin.");
        if (net::Connection* peer = connectionForUser(canonical)) {
            sendSystem(*peer, "<span style=\"color: #ffb74d;\">You were added to guild \"" +
                                  guildName + "\" by an admin.</span>");
        }
        broadcastGuildRoster(guilds[guildName]);
        return;
    }

    // -- the process itself ------------------------------------------------
    //
    // A restart IS a process exit: pm2, systemd or docker is what brings the
    // server back. Players get the reference's warnings on the way down, which
    // is the whole reason it is scheduled rather than done.

    if (verb == "restart") {
        const std::string arg = lowerCase(rest);
        if (arg.empty()) {
            out(scheduleRestart(60000.0, "admin")
                    ? "Restart scheduled in 60 seconds. Use \"restart cancel\" to abort."
                    : "Cannot schedule: a restart is already firing.");
            return;
        }
        if (arg == "status") {
            double remaining = 0;
            std::string reason;
            if (!scheduledRestartInfo(remaining, reason)) {
                out("No restart scheduled.");
                return;
            }
            const long minutes = static_cast<long>(remaining / 60000.0);
            const long seconds = static_cast<long>(std::fmod(remaining, 60000.0) / 1000.0);
            out("Restart scheduled in " + std::to_string(minutes) + "m " +
                std::to_string(seconds) + "s (reason: " + reason + ").");
            return;
        }
        if (arg == "cancel" || arg == "abort") {
            out(cancelScheduledRestart() ? "Pending restart cancelled."
                                         : "No pending restart to cancel.");
            return;
        }
        double millis = 0;
        if (!parseDurationMillis(arg, millis)) {
            out("Usage: restart [<seconds>|<N>(s|m|h)|cancel|status]");
            return;
        }
        if (!scheduleRestart(millis, "admin")) {
            out("Cannot schedule: a restart is already firing.");
            return;
        }
        out("Restart scheduled in " + std::to_string(std::lround(millis / 1000.0)) +
            "s. Use \"restart cancel\" to abort.");
        return;
    }

    if (verb == "backup_db" || verb == "db_backup") {
        const std::string arg = lowerCase(rest);
        if (arg == "list") {
            const std::vector<Database::BackupInfo> backups = database_.listBackups();
            if (backups.empty()) {
                out("No database backups yet. Run \"backup_db\" to create one.");
                return;
            }
            out("Database backups (" + std::to_string(backups.size()) + ", newest first):");
            for (const Database::BackupInfo& backup : backups) {
                out("  " + backup.file + " \xE2\x80\x94 " + kilobytes(backup.bytes) +
                    " KB \xE2\x80\x94 " + localeTimestamp(backup.modifiedMillis));
            }
            out("To restore: copy a backup over inventory.json (in dist/) and restart the "
                "server.");
            // The directory is shared with whatever wrote snapshots there
            // before this server, so what pruning will and will not touch is
            // said where an operator reads the list (see Database::backup).
            out("Only this server's own snapshots (*" + std::string(Database::kSnapshotSuffix) +
                ") are pruned, to the newest " + std::to_string(Database::kMaxDatabaseBackups) +
                "; any other file listed here is never deleted.");
            return;
        }
        if (!arg.empty()) {
            out("Usage: backup_db [list]");
            return;
        }
        Database::BackupInfo backup;
        std::string error;
        if (!database_.backup("manual-" + session.username, backup, error)) {
            out("Database backup FAILED: " + error);
            return;
        }
        out("Database backed up to " + backup.file + " (" + kilobytes(backup.bytes) + " KB)");
        return;
    }

    if (verb == "update") {
        // Every form of it, status included: the tier is "does not touch the
        // update", not "may watch one".
        if (lacks(AdminPower::UpdateServer)) return;
        const std::string arg = lowerCase(rest);
        if (arg == "status") {
            out(autoupdate::inProgress() ? "Update in progress. " + autoupdate::lastStatus()
                                         : autoupdate::lastStatus());
            double remaining = 0;
            std::string reason;
            if (scheduledRestartInfo(remaining, reason) && reason == "update") {
                out("Post-update restart in " +
                    std::to_string(static_cast<long>(std::ceil(remaining / 1000.0))) + "s.");
            }
            return;
        }
        if (arg == "cancel" || arg == "abort") {
            if (autoupdate::inProgress()) {
                out("Update is mid-install and cannot be cancelled (it only takes a few "
                    "seconds).");
                return;
            }
            double remaining = 0;
            std::string reason;
            if (scheduledRestartInfo(remaining, reason) && reason == "update" &&
                cancelScheduledRestart()) {
                out("Post-update restart cancelled. The new build is already on disk and will "
                    "load on the next restart.");
            } else {
                out("No pending post-update restart to cancel.");
            }
            return;
        }
        if (arg == "help" || arg == "?") {
            out("Usage: update [now|<N>(s|m|h)|status|cancel]");
            out("  Backs up the database FIRST (aborts if that fails), downloads the latest");
            out("  build (dist/) from the GitHub repo, installs it over the running server");
            out("  (inventory.json is never touched), then restarts. Default restart delay");
            out("  is 60s so players get warned.");
            return;
        }

        double delayMillis = 60000.0;
        if (arg == "now") {
            delayMillis = 0;
        } else if (!arg.empty() && !parseDurationMillis(arg, delayMillis)) {
            out("Usage: update [now|<N>(s|m|h)|status|cancel]");
            return;
        }
        if (!autoupdate::supported()) {
            out(autoupdate::lastStatus());
            return;
        }
        if (autoupdate::inProgress()) {
            out("An update is already in progress. Use \"update status\" to check on it.");
            return;
        }

        // Step one is the server's own, not the installer's: the backup has to
        // succeed before a single file is touched, and a failure here aborts
        // with the running build untouched.
        out("[UPDATE] Step 1/4: backing up database (required before updating)...");
        Database::BackupInfo backup;
        std::string error;
        if (!database_.backup("pre-update", backup, error)) {
            out("[UPDATE] FAILED: Database backup FAILED - update aborted, nothing was "
                "changed. (" + error + ")");
            return;
        }
        out("[UPDATE] Database backed up to " + backup.file + " (" + kilobytes(backup.bytes) +
            " KB)");

        updateRestartDelayMillis_ = delayMillis;
        // The progress lines follow the SOCKET, not the session: the answer is
        // for whoever is still on the other end of it when each step lands.
        updateRequester_ = session.connection;
        if (!autoupdate::start(autoupdate::defaultUrl())) {
            out("An update is already in progress. Use \"update status\" to check on it.");
        }
        return;
    }

    if (verb == "change-maze" || verb == "change_maze") {
        out(adminChangeMaze(rest));
        return;
    }

    if (verb == "sacrifice" || verb == "spawn_sacrifice" || verb == "spawn-sacrifice") {
        out(adminPlaceSacrifice());
        return;
    }

    // An unrecognised verb is not answered. The reference's command chain
    // simply falls off its last `else if`, and the only thing the operator
    // sees is the "[ADMIN] ... executed" echo above.
}

} // namespace flix

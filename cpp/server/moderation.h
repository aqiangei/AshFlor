#pragma once

#include "server/db.h"
#include "shared/net/moderation.h"
#include <ctime>

namespace flix::moderation {
inline const Json& state(const Account& a) { return a.extra["loginModeration"]; }

inline std::string date(std::int64_t millis) {
    const std::time_t sec = millis / 1000 + 8 * 3600;
    char stamp[32]{};
    const auto* tm = std::gmtime(&sec);
    if (tm) std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", tm);
    return stamp;
}

inline bool banned(const Account& a, std::int64_t now) {
    const auto until = state(a)["until"].asInt64();
    return until == -1 || until > now;
}

inline std::string refusal(const Account& a, std::int64_t now) {
    if (!banned(a, now)) return {};
    const auto& m = state(a);
    const auto until = m["until"].asInt64();
    const std::string duration = until == -1 ? "永久封禁" :
        "解封时间（北京时间） " + date(until) + "\n剩余约 " +
        std::to_string((until - now + 59999) / 60000) + " 分钟";
    return std::string(net::kBanPrefix) + duration + "\n原因：" + m["reason"].asString();
}

inline void record(Json& m, const std::string& kind, const std::string& actor,
                   std::int64_t now, const std::string& reason = {}) {
    Json e = Json::object();
    e["kind"] = kind;
    e["actor"] = actor;
    e["at"] = Json(static_cast<long long>(now));
    if (!reason.empty()) e["reason"] = reason;
    if (kind == "ban") e["until"] = m["until"];
    if (m.contains("warningId") && kind != "ban" && kind != "unban")
        e["id"] = m["warningId"];
    m["events"].push(std::move(e));
}

inline void clearWarning(Json& m) {
    m.erase("warningId");
    m.erase("warning");
}
} // namespace flix::moderation

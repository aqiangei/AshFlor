#pragma once
#include "shared/core/json.h"
#include <algorithm>

namespace flix {
enum class ReportResult { Duplicate, Counted, Muted };
inline constexpr double kReportWindowMillis = 5 * 60 * 1000;

inline ReportResult countChatReport(Json& state, const std::string& reporter,
                                    const std::string& source, double now) {
    auto& reports = state["recentChatReports"];
    if (!reports.isArray()) reports = Json::array();
    auto& votes = reports.items();
    votes.erase(std::remove_if(votes.begin(), votes.end(), [&](const Json& vote) {
        return now - vote["at"].asDouble() >= kReportWindowMillis;
    }), votes.end());

    if (std::any_of(votes.begin(), votes.end(), [&](const Json& vote) {
            return vote["reporter"].asString() == reporter || vote["source"].asString() == source;
        })) {
        return ReportResult::Duplicate;
    }
    Json vote = Json::object();
    vote["reporter"] = reporter;
    vote["source"] = source;
    vote["at"] = now;
    votes.push_back(vote);

    if (votes.size() >= 3) {
        const double minutes = 10.0 + state["reportMuteMinutes"].asDouble();
        state["reportMuteMinutes"] = minutes;
        state["reportMuteUntil"] = now + minutes * 60000;

        state["recentChatReports"] = Json::array();
        return ReportResult::Muted;
    }
    return ReportResult::Counted;
}
} // namespace flix

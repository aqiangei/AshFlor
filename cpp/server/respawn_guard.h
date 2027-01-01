#pragma once

#include "shared/core/types.h"
#include "shared/game/realm.h"
#include <algorithm>
#include <array>
#include "shared/core/entity.h"
#include <cmath>
#include <string>
#include <unordered_map>

namespace flix {

// Server-only, per account. Nearby respawn is intentional. Count only distinct
// deaths followed by manual re-entry requests, never positions on every tick.
class RespawnGuard {
    struct Route {
        Realm realm{};
        Vec2 target{}, origin{}, last{};
        std::array<Vec2, 3> samples{}, baseline{};
        Entity walker = NULL_ENTITY;
        double started = 0, lost = 0, walked = 0, duration = 0, first = 0;
        unsigned points = 0, matches = 0;
        bool watching = false;
    };
    std::unordered_map<std::string, Route> routes_;
    double routeSweep_ = 0;
    struct Trail {
        Realm realm{};
        Vec2 anchor{};
        double start = 0, death = 0, ready = 0, last = 0;
        double minDelay = 0, maxDelay = 0;
        double until = 0, nextPrompt = 0, nextGuess = 0;
        unsigned count = 0, code = 0;
        bool awaiting = false, split = false;
    };
    std::unordered_map<std::string, Trail> trails_;
    double sweepAt_ = 0;
    Rng prompts_;
    static constexpr double window = 20 * 60 * 1000;
    static constexpr double timeout = 180000;

public:
    explicit RespawnGuard(std::uint64_t seed = 1) : prompts_(seed) {}
    void clear(const std::string& id) {
        auto it = trails_.find(id);
        if (it != trails_.end() && !it->second.split) trails_.erase(it);
    }
    void loss(const std::string&, Realm, Vec2, Vec2, double);
    bool walk(const std::string&, Realm, Entity, Vec2, double, double, double);
    void cancel(const std::string& id) { routes_.erase(id); }
    bool tracking(const std::string& id) const { return routes_.count(id); }
    bool pause(const std::string& id, double now) const {
        const auto i = trails_.find(id);
        return i != trails_.end() && i->second.split && now >= i->second.until - timeout + 60000;
    }

    void death(const std::string& id, Realm realm, Vec2 pos, double now, double ready) {
        if (id.empty()) return;
        if (now >= sweepAt_) {
            sweepAt_ = now + 60000;
            for (auto it = trails_.begin(); it != trails_.end(); ) {
                if (now - it->second.last > window) it = trails_.erase(it);
                else ++it;
            }
        }
        if (trails_.size() >= 8192 && !trails_.count(id)) return;
        auto& t = trails_[id];
        if (t.split || t.until > now) return;
        if (!t.count || t.until || now - t.start > window || t.realm != realm ||
            distanceSq(pos, t.anchor) > 360.0 * 360.0) {
            t = {};
            t.start = now;
            t.realm = realm;
            t.anchor = pos;
        }
        t.death = t.last = now;
        t.ready = std::max(now, ready);
        t.awaiting = true;
    }

    // Empty message while throttled still means blocked. Repeated packets
    // cannot add evidence or reroll the prompt. After three minutes a quiet
    // interval also releases the check for clients without chat access.
    bool blocked(const std::string& id, double now, std::string& message) {
        const auto it = trails_.find(id);
        if (it == trails_.end()) return false;
        auto& t = it->second;
        if (t.until && now >= t.until && now - t.last >= 30000) {
            trails_.erase(it);
            return false;
        }
        if (t.awaiting) {
            t.awaiting = false;
            const double delay = std::max(0.0, now - t.ready);
            if (delay > 20000 || now - t.start > window) { trails_.erase(it); return false; }
            if (!t.count) t.minDelay = t.maxDelay = delay;
            t.minDelay = std::min(t.minDelay, delay);
            t.maxDelay = std::max(t.maxDelay, delay);
            ++t.count;
            if (t.count >= 5 && (t.maxDelay <= 700 || t.maxDelay - t.minDelay <= 300)) {
                t.until = now + timeout;
                t.code = 1000 + prompts_.below(9000);
            } else if (t.count >= 5) {
                // Start a fresh run after irregular human timing.
                t.count = 1;
                t.start = t.death;
                t.minDelay = t.maxDelay = delay;
            }
        }
        if (!t.until) return false;
        t.last = now;
        if (now >= t.nextPrompt) {
            t.nextPrompt = now + 2500;
            message = std::string(t.split ? "分身多次沿相同路线回位，请在聊天框输入 /rv " :
                "连续多次在同一地点快速或定时复活，请在聊天框输入 /rv ") +
                std::to_string(t.code) + (t.split ? " 确认。未确认将返回大厅，可停止重试并等待 " : " 确认，或停止重试并等待 ") +
                std::to_string(static_cast<int>(std::ceil(std::max(30000.0, t.until - now) / 1000))) + " 秒。";
        }
        return true;
    }

    bool confirm(const std::string& id, double now, const std::string& answer) {
        auto it = trails_.find(id);
        if (it == trails_.end() || !it->second.until || now - it->second.last > window || now < it->second.nextGuess) return false;
        it->second.nextGuess = now + 1000;
        if (answer != "/rv " + std::to_string(it->second.code)) return false;
        trails_.erase(it);
        return true;
    }
};
} // namespace flix

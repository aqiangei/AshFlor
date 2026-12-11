#pragma once
#include <algorithm>
#include <sstream>
#include <string>
#include <vector>
#include "client/net_client.h"

namespace flix::ui {
// The existing /friend list reply is a System header followed by typed
// FriendEntry lines. Ignore historical chat and unrelated channels.
struct FriendListState {
    bool open = false;
    bool ready = false;
    bool empty = false;
    int page = 1;
    int pages = 1;
    double requestedAt = 0;
    std::uint64_t seen = 0;
    std::vector<ChatLine> rows;

    void request(NetClient& net, int target, double now) {
        begin(net.chatSequence(), target, now);
        net.sendChat("/friend list " + std::to_string(page));
    }
    void begin(std::uint64_t sequence, int target, double now) {
        open = true;
        ready = false;
        empty = false;
        page = std::max(1, target);
        requestedAt = now;
        seen = sequence;
        rows.clear();
    }
    void accept(const ChatLine& line) {
        if (line.channel == net::ChatChannel::System) {
            if (line.text.rfind("好友列表为空。", 0) == 0) {
                ready = true;
                empty = true;
                page = pages = 1;
                rows.clear();
            } else if (line.text.rfind("好友 · ", 0) == 0) {
                std::istringstream value(line.text.substr(std::string("好友 · ").size()));
                int current = 0, total = 0;
                char slash = 0;
                if (value >> current >> slash >> total && slash == '/' && current >= 1 && total >= current) {
                    page = current;
                    pages = total;
                    rows.clear();
                    empty = false;
                    ready = true;
                }
            }
        } else if (ready && line.channel == net::ChatChannel::FriendEntry && rows.size() < 8) {
            rows.push_back(line);
        }
    }
    void update(const NetClient& client) {
        const auto end = client.chatSequence();
        const auto& chat = client.chat();
        const auto base = end - chat.size();
        for (std::size_t i = 0; i < chat.size(); ++i)
            if (base + i + 1 > seen) accept(chat[i]);
        seen = end;
    }
    bool timedOut(double now) const { return !ready && now - requestedAt >= 10; }
};
} // namespace flix::ui

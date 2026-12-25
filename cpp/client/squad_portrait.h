#pragma once
#include "client/net_client.h"

namespace flix {
// Only choose an appearance. Location, health and mana still describe the row.
inline std::uint32_t squadPortraitId(const SquadState::Member& row, const SelfState& self,
                                     const std::string& account, bool splitter, bool streamed) {
    if (streamed || row.bot || !splitter || !row.netId || !self.netId) return row.netId;
    const bool own = self.splitNetId ? row.netId == self.splitNetId
                                     : !account.empty() && row.account == account;
    return own ? self.netId : row.netId;
}
}

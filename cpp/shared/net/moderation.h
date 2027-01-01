#pragma once

namespace flix::net {
// Reserved text in existing AuthResult.reason and
// ServerMessage::Notice. These are never parsed from a player's chat feed.
inline constexpr char kWarningPrefix[] = "\036warning:";
inline constexpr char kBanPrefix[] = "\036ban:";
inline constexpr char kWarningConfirmed[] = "\036acknowledged:";
} // namespace flix::net

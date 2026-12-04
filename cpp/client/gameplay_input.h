#pragma once

#include "shared/game/constants.h"
#include "shared/net/protocol.h"

namespace flix {

/// Significant changes can go out between the regular 20 Hz input frames.
/// The pointer steers aimed petals and pets independently of keyboard walking.
inline bool shouldSendGameplayInput(const net::InputFrame& input, const net::InputFrame& last,
                                    double heartbeatSeconds, double millisSinceSend) {
    if (millisSinceSend < 20.0) return false;
    if (heartbeatSeconds >= net::kTickSeconds || input.flags != last.flags) return true;
    constexpr double turnThreshold = kPi / 15.0;
    if ((input.moveStrength > 0) != (last.moveStrength > 0) ||
        std::abs(input.moveStrength - last.moveStrength) >= 0.20 ||
        (input.moveStrength > 0 &&
         std::abs(wrapAngle(input.moveAngle - last.moveAngle)) > turnThreshold)) return true;

    // Aim can borrow one heartbeat. While repaying it, movement and button
    // changes keep their priority and continuous pointer motion stays at 20 Hz.
    if (heartbeatSeconds < 0.0 || (input.flags & net::InputNoPetPointer)) return false;
    const bool aimTurn = input.aimDistance > kCursorMoveDeadZone &&
                         std::abs(wrapAngle(input.aimAngle - last.aimAngle)) > turnThreshold;
    const int reachChange = std::abs(int(input.aimDistance) - int(last.aimDistance));
    return aimTurn || reachChange >= kFullSpeedCursorDistance * 0.20;
}

inline double gameplayHeartbeatAfterSend(double seconds) {
    if (seconds >= net::kTickSeconds) return std::fmod(seconds, net::kTickSeconds);
    return std::max(-net::kTickSeconds, seconds - net::kTickSeconds);
}

} // namespace flix

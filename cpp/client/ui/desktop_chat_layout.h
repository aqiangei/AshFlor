#pragma once
#include "shared/core/types.h"
#include <algorithm>
namespace flix::ui {
struct DesktopChatLayout { Rect field, panel; };
inline DesktopChatLayout desktopChatLayout(double width, double height, double left,
                                           double barHeight, double scale) {
    const double x = std::min(96.0, width * .2);
    const double w = std::max(0.0, std::min(558.0 * scale, width - x - 12.0));
    const double lift = x + w + 12.0 > left ? std::max(0.0, barHeight - 8.0) : 0.0;
    const double y = std::max(0.0, height - 44.0 - lift);
    const double h = std::max(0.0, std::min(300.0 * scale, y - 41.0));
    return {{x + 4.0, y, std::max(0.0, std::min(w - 8.0, 257.0 * scale)), 24.0},
            {x, y - 5.0 - h, w, h}};
}
}

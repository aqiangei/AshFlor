#pragma once
#include "shared/game/canopy_catalog.h"
#include <cmath>

namespace flix::canopy {
// A current changes speed along the chosen heading. No forced motion at rest.
// Holding a matching petal always removes the whole penalty, including headwind.
inline double traversal(unsigned surface, unsigned passes, double heading, bool guarding) {
    if (!surface || (passes & surface)) return 1.0;
    const double base = speed(surface);
    double along = 0.0;
    switch (surface) {
    case 1u << 4:  along =  std::cos(heading); break;  // fen, downstream east
    case 1u << 7:  along = -std::cos(heading); break;  // ridge, west wind
    case 1u << 10: along = -std::sin(heading); break;  // reef, flood north
    case 1u << 13: along =  std::sin(heading); break;  // hollow, downward shaft
    case 1u << 17: return guarding ? 0.82 : base;      // crown, fold in during eclipse
    default: return base;
    }
    return base + (along > 0.0 ? (1.0 - base) * along : 0.0);
}
} // namespace flix::canopy

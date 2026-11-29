#pragma once

#include "shared/game/rarity.h"

namespace flix {

inline constexpr double kChromosomeRepairHealthCap = 0.30;

inline double chromosomeRepairPerPulse(Rarity rarity) {
    return 10.0 * petalHealScale(rarity) * (rarity == Rarity::Ascendant ? 2.0 : 1.0);
}

} // namespace flix

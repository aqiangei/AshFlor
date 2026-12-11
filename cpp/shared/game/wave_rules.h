#pragma once

#include <algorithm>
#include <cstdint>
#include "shared/game/rarity.h"

namespace flix {

constexpr int waveStartingRound(int level) { return std::max(1, level / 2); }

constexpr Rarity waveEnemyRarity(std::uint64_t wave, int slot) {
    if (wave <= 100) return Rarity::Super;
    if (wave <= 125) return slot % 2 == 0 ? Rarity::Super : Rarity::Unique;
    if (wave <= 150) return slot % 5 == 0 ? Rarity::Super : Rarity::Unique;
    if (wave <= 170) return slot % 8 == 7 ? Rarity::Apex : Rarity::Unique;
    if (wave <= 200) return slot % 2 == 0 ? Rarity::Unique : Rarity::Apex;
    return Rarity::Apex;
}

constexpr int waveEnemyCount(std::uint64_t wave, int players) {
    return 16 + 2 * static_cast<int>(std::min<std::uint64_t>(wave / 10, 8)) +
           4 * (std::clamp(players, 1, 4) - 1);
}

// Every enemy in the round can roll its normal drops.
constexpr bool waveLootSlot(std::uint64_t, int slot, int packSize) {
    return slot >= 0 && slot < packSize;
}

constexpr double avocadoEggRadiusScale(int avocadoTier, int eggTier) {
    return avocadoTier >= eggTier ? 1.08 : 1.0;
}

} // namespace flix

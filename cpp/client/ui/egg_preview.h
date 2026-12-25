#pragma once
#include "shared/game/config.h"

namespace flix::ui {
inline bool fixedBroodEgg(const PetalConfig& config) {
    return config.petMobIndex != kInvalidIndex && config.petLifetimeMillis <= 0.0 &&
           petalIsEgg(config) && !summonUsesDuplicator(config);
}

// An extra egg on the equipment tile promises an extra hatch. For eggs with
// their own brood progression leave the authored art intact at every tier.
inline int previewPetalCopies(const PetalConfig& config, int base, const SkillSet* skills,
                              int slot, Rarity rarity) {
    if (slot < 0 || fixedBroodEgg(config)) return base;
    return orbitPetalCopies(base, skills, slot, petalTier(rarity), config.stackable);
}
}

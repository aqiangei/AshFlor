#pragma once

#include "shared/game/config.h"

namespace flix {

// Unique effects are shared by role across active slots. A resolved Mimic
// uses the copied petal's role, so a second copy cannot double the effect.
enum class UniqueRole {
    Copy, Vision, Escort, Recovery, Guard, Mobility, Mana, Ranged,
    Field, Blast, Harvest, Purge, Anchor, Orbit, Count
};

inline UniqueRole uniqueRole(const PetalConfig& petal, const PetalStats& stats) {
    const auto& id = petal.id;
    if (id == "mimic" || id == "magic_mimic") return UniqueRole::Copy;
    if (id == "antennae" || id == "magic_antennae" || id == "observer" ||
        id == "third_eye" || id == "paranormal_goggles") return UniqueRole::Vision;
    if (id == "clover" || id == "coin" || id == "magic_yuan" || id == "yuan" ||
        stats.modifiers.magnetism > 0 || stats.modifiers.luck > 0) return UniqueRole::Harvest;
    if (petal.blastRadiusPerTier > 0 || id.find("bomb") != std::string::npos ||
        id == "arctic_nuke" || id == "void_landmine" || id == "magic_void_landmine")
        return UniqueRole::Blast;
    if (petal.radiation.present || petal.spill.kind != SpillKind::None) return UniqueRole::Field;
    if (stats.poisonPerSecond > 0 || petal.burnPerSecond > 0 ||
        id == "arctic_ice" || id == "lotus" || id == "magic_pill") return UniqueRole::Purge;
    if (stats.flowerKnockback != 0 || stats.flowerHealthBonus > 0 ||
        id == "rock" || id == "magic_rubber" || id == "heavy" || id == "moon_rock" ||
        id == "cactus" || id == "soil" || id == "void_attractor") return UniqueRole::Anchor;
    if (id == "bulb" || id == "dna" || id == "rna" || id == "magic_dna" || id == "magic_rna" ||
        id == "avocado" || id == "crystal_leaf" || id == "magic_crystal_leaf" ||
        petal.petMobIndex != kInvalidIndex || petalControlsPets(petal) ||
        id == "magic_blood_sacrifice" || id == "pharaoh_s_crown" || id == "corruption")
        return UniqueRole::Escort;
    if (petal.burrowDurationMillis > 0 || id == "magic_bubble" || id == "bubble" ||
        id == "air" || id == "magic_air" || id == "feather" || id == "bugatti" ||
        id == "wing" || id == "magic_wing" || stats.modifiers.speed > 1) return UniqueRole::Mobility;
    if (stats.heal > 0 || stats.passiveHealPerSecond > 0 || stats.conditionalHealPerSecond > 0 ||
        stats.healBonus > 0 || stats.totemHealPerSecond > 0 || stats.lifesteal > 0 ||
        id == "yggdrasil" || id == "magic_yggdrasil" || id == "blood_sacrifice" || id == "bandage") return UniqueRole::Recovery;
    if (stats.shield > 0 || stats.collisionResist > 0 || stats.petalArmor > 0 ||
        stats.armorPerStack > 0 || stats.modifiers.poisonArmor > 0 || stats.modifiers.evasion > 0 ||
        id == "nazar_amulet" || id == "magic_cotton" || id == "cotton" || id == "amulet" ||
        id == "magic_corruption" || id == "sponge" || petalSharesFlowerDamage(petal))
        return UniqueRole::Guard;
    if (stats.mana > 0 || stats.maxMana > 0 || stats.passiveManaPerSecond > 0 ||
        id == "magic_sponge" || id == "magic_mysterious_relic") return UniqueRole::Mana;
    if (petal.projectile.present || stats.lightningDamagePerHit > 0 || id == "magic_eye" ||
        id == "capacitor" || id == "lightning_cutter" || id == "fractal" || id == "magic_battery")
        return UniqueRole::Ranged;
    return UniqueRole::Orbit;
}

inline constexpr double kUniqueManaShareDiscount = 0.10;
inline constexpr double kUniqueManaDeferral = 0.35;
inline constexpr double kUniqueAimUpkeep = 0.75;
inline constexpr double kUniqueCorruptionChargeMillis = 1500;
inline constexpr double kUniqueReach = 30;
inline constexpr double kUniquePetPace = 0.12;
inline constexpr double kUniqueHealing = 0.08;
inline constexpr double kUniqueGuard = 0.06;
inline constexpr double kUniqueMobility = 0.06;
inline constexpr double kUniqueMana = 0.12;
inline constexpr double kUniqueRangedStride = 0.04;
inline constexpr double kUniqueFieldRadius = 0.08;
inline constexpr double kUniqueBlastRadius = 0.06;
inline constexpr double kUniquePickupReach = 60;
inline constexpr double kUniqueStatusReduction = 0.10;
inline constexpr double kUniqueKnockbackReduction = 0.15;
inline constexpr double kUniqueSpin = 0.08;

}  // namespace flix

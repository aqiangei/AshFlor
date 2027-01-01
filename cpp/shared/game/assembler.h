#pragma once

#include <chrono>
#include <vector>

#include "shared/game/config.h"

namespace flix {

inline constexpr bool assemblerAcceptsTier(Rarity tier, bool hourly) {
    return rarityIndex(tier) <= rarityIndex(Rarity::Unique) ||
           (!hourly && (tier == Rarity::PermanentHyper || tier == Rarity::Ascendant));
}

inline constexpr double kBioAssemblerRotationMillis = 3600000.0;
inline constexpr double kBioAssemblerCooldownMillis = 600000.0;
inline constexpr std::uint8_t kAssemblerUnavailableRecipe = 255;

inline constexpr double kAssemblerRecipeRefreshMillis = 10.0 * 60.0 * 1000.0;

inline std::vector<std::uint8_t> availableAssemblyRecipes(
        const MobConfig& config, const ContentRegistry& content, Rarity rarity) {
    std::vector<std::uint8_t> result;
    for (std::size_t i = 0; i < config.npc.recipes.size(); ++i) {
        const auto& recipe = config.npc.recipes[i];
        bool valid = true;
        for (const auto& input : recipe.inputs)
            valid = valid && petalComesAt(content.petal(input.petal), rarity);
        for (const auto& output : recipe.outputs)
            valid = valid && petalComesAt(content.petal(output.petal), recipe.outputRarity.value_or(rarity));
        if (valid) result.push_back(static_cast<std::uint8_t>(i));
    }
    return result;
}

// The client preview and the live machine share the same tier filter and clock.
inline double assemblyIntervalMillis(const MobConfig& config, Rarity rarity, std::size_t count) {
    if (config.npc.hourlyRecipeSlots > 0) return kBioAssemblerRotationMillis;
    if (config.id == "assembler" || config.id == "cyber_assembler") {
        const std::size_t slots = ladderIndex(rarity) >= ladderIndex(Rarity::Ultra) ? 17 : 15;
        if (count > slots) return kAssemblerRecipeRefreshMillis * slots / count;
    }
    return kAssemblerRecipeRefreshMillis;
}

inline double assemblerEpochMillis() {
    return std::chrono::duration<double, std::milli>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

inline int assemblyRotationSlot(const NpcSpec& spec, double epochMillis, int hourOffset = 0) {
    if (spec.hourlyRecipeSlots <= 0) return -1;
    const auto hour = static_cast<std::int64_t>(std::floor(epochMillis / kBioAssemblerRotationMillis)) +
                      hourOffset;
    const auto count = spec.hourlyRecipeSlots;
    return static_cast<int>((hour % count + count) % count);
}

inline std::uint8_t assemblyRecipeAtSlot(const NpcSpec& spec, int slot) {
    if (slot < 0) return kAssemblerUnavailableRecipe;
    for (std::size_t i = 0; i < spec.recipes.size(); ++i) {
        if (spec.recipes[i].rotationSlot == slot) return static_cast<std::uint8_t>(i);
    }
    return kAssemblerUnavailableRecipe;
}

inline std::uint8_t hourlyAssemblyRecipe(const NpcSpec& spec, double epochMillis,
                                         int hourOffset = 0) {
    const auto index = assemblyRecipeAtSlot(spec, assemblyRotationSlot(spec, epochMillis, hourOffset));
    return index < spec.recipes.size() && !spec.recipes[index].previewOnly
        ? index : kAssemblerUnavailableRecipe;
}

/// Only the Super fragment-and-gear recipe pays the premium. The alternate
/// Mimic + RAM recipe and the equivalent recipes at other tiers keep their price.
inline std::int64_t assemblerInputCount(const AssemblyRecipe& recipe, const ContentRegistry& registry,
                                       Rarity tier, std::uint16_t ingredient, std::int64_t base) {
    if (tier==Rarity::Unique && base>0 && ingredient==registry.petalIndex("glass") &&
        recipe.outputs.size()==1 &&
        recipe.outputs.front().petal==registry.petalIndex("prism_mirror")) return 50;
    if (tier == Rarity::Super && recipe.inputs.size() == 2 && recipe.outputs.size() == 1 &&
        recipe.outputs.front().petal == registry.petalIndex("sawblade") &&
        recipe.takes(registry.petalIndex("fragment")) > 0 &&
        recipe.takes(registry.petalIndex("cogwheel")) > 0) {
        if (ingredient == registry.petalIndex("fragment")) return 28;
        if (ingredient == registry.petalIndex("cogwheel")) return 2;
    }
    return base;
}

/// Limit a batch using the same gross and net output bounds as settlement.
inline int assemblerOutputCapacity(std::int64_t held, std::int64_t produced,
                                   std::int64_t consumed) {
    const auto gross = kMaxStackCount / produced;
    const auto net = produced - consumed;
    const auto room = kMaxStackCount - held;
    return static_cast<int>(net > 0 ? std::min(gross, room / net) : gross);
}

} // namespace flix

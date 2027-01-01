#pragma once
#include "client/net_client.h"
namespace flix {
inline bool showMagicFissionTarget(const ContentRegistry& registry, const EquippedPetal& modifier,
                                   const EquippedPetal& target) {
    if (!magicFissionCanAffect(registry, modifier, target)) return false;
    // Orb delivery and passive cotton have no break event to start a fragment wave.
    const auto& id = registry.petal(target.configIndex).id;
    return id != "mana_orb" && id != "magic_cotton";
}
inline std::uint16_t mimicArt(const Profile& profile, int slot, std::uint16_t original, bool linked) {
    const auto& registry = content();
    if (!linked || slot < 0 || slot >= kLoadoutSlots || slot % kLoadoutActiveSlots >= profile.loadoutSlotCount() ||
        static_cast<std::size_t>(slot) >= profile.loadout.size() ||
        profile.loadout[slot].petalIndex != original || original >= registry.petalCount()) return original;
    const auto& petal = registry.petal(original);
    if (!petalMimicsLeft(petal) && petal.id != "magic_mimic") return original;
    const auto target = profile.equipped(registry, slot);
    return target.empty() ? original : target.configIndex;
}
}

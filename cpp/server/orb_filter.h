#pragma once
#include "shared/core/component.h"
#include "shared/game/config.h"
#include "shared/core/json.h"
#include <unordered_set>

namespace flix {
// Persist source ids, never catalogue indexes or converted item names.
struct OrbFilter {
    std::unordered_set<std::uint16_t> keep;
    void load(const Json& extra, const ContentRegistry& registry) {
        keep.clear();
        for (const auto& [id, value] : extra["orbKeep"].members()) {
            const auto index = registry.petalIndex(id);
            if (value.asBool() && index != kInvalidIndex) keep.insert(index);
        }
    }
};
} // namespace flix
FLIX_COMPONENT(flix::OrbFilter);

#pragma once
#include "client/world_view.h"
#include <algorithm>
#include <vector>

namespace flix {

// Keep the nearest full tiles, but paint by rarity across both detail levels.
// Snapshot iteration order is not stable, so break exact ties by network id.
template<class Draw>
void drawVisibleDrops(std::vector<const RemoteEntity*>& drops, Vec2 self,
                      std::size_t budget, Draw draw) {
    const auto nearer = [self](const RemoteEntity* a, const RemoteEntity* b) {
        const double da = distanceSq(a->position, self);
        const double db = distanceSq(b->position, self);
        if (da != db) return da < db;
        if (a->rarity != b->rarity) return a->rarity > b->rarity;
        if (a->position.x != b->position.x) return a->position.x < b->position.x;
        if (a->position.y != b->position.y) return a->position.y < b->position.y;
        return a->netId < b->netId;
    };
    const RemoteEntity* firstCompact = nullptr;
    if (drops.size() > budget) {
        std::nth_element(drops.begin(), drops.begin() + budget, drops.end(), nearer);
        firstCompact = drops[budget];
    }
    std::sort(drops.begin(), drops.end(), [&](const RemoteEntity* a, const RemoteEntity* b) {
        if (a->rarity != b->rarity) return a->rarity < b->rarity;
        return nearer(b, a);
    });
    for (const auto* drop : drops)
        draw(*drop, !firstCompact || nearer(drop, firstCompact));
}

} // namespace flix

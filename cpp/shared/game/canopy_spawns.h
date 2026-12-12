#pragma once
#include <string_view>

namespace flix {
// Cutoffs follow the authored habitat steps. Keep the ordinary difficulty
// curve intact while sharing the Super overlay with the server.
struct CanopySpawns {
    int superFloor, eternalFloor, hyperFloor, supers;
    explicit constexpr operator bool() const { return supers > 0; }
};
inline constexpr CanopySpawns canopySpawns(std::string_view id) {
    if (id == "canopy_grove")  return {68, 77, 80, 24};
    if (id == "canopy_fen")    return {60, 71, 73, 24};
    if (id == "canopy_ridge")  return {71, 79, 81, 30};
    if (id == "canopy_reef")   return {78, 86, 87, 30};
    if (id == "canopy_hollow") return {93, 97, 100, 36};
    if (id == "canopy_crown")  return {124, 130, 133, 42};
    return {};
}
} // namespace flix

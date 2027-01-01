#pragma once
// Content-facing Chinese/English names (petals, mobs, rarities, talents).
// Machine ids and rarityName() stay English; only display helpers live here.

#include <string>
#include <string_view>

#include "shared/game/rarity.h"
#include "shared/game/skills.h"

namespace flix {
namespace ui {

const char* rarityTr(Rarity r);
const char* rarityNameZh(Rarity r);
const char* skillTr(SkillId id, int tier = 0);
const char* petalNameZh(const std::string& id);
const char* petalSearchAliases(const std::string& id);
bool& usePreviousPetalNames();
bool& previousMobAnnouncements();
const char* previousPetalName(const std::string& id);
inline const char* petalNameEn(const std::string& id, const char* fallback) {
    return id == "mysterious_stick" ? "Mysterious Stick" : fallback;
}
const char* petalNameTr(const std::string& id, const char* fallback);
const char* petalDescTr(const std::string& id, const char* fallback);
const char* mobNameZh(const std::string& id);
const char* mobNameTr(const std::string& id, const char* fallback);
const char* mobNameZh(const std::string& id);
const char* mobDescTr(const std::string& id, const char* fallback);
/// Spawn-picker / biome tab label for a machine id (`garden`, `ant_hell`, …).
const char* biomeTr(const std::string& id, const char* fallback);

const char* tipHp();
const char* tipDamage();
const char* tipBodyDamage();
const char* tipCritDamage();
const char* tipFlowerHealth();
const char* tipHeal();
const char* tipHealPerSec();
const char* tipHealBonus();
const char* tipLifesteal();
const char* tipShield();
const char* tipPoison();
const char* tipArmor();
const char* tipHoldUpgrade();
const char* tipHoldRefund();
const char* tipMoreTp();
const char* tipReset();
const char* tipAccept();
const char* tipDecline();
const char* tipContinue();
const char* tipRefresh();
std::string tipSummon(std::string_view owner);
const char* tipDefaultSpawn();
const char* tipPvpArena();
const char* tipMaze();
const char* tipLightning();

} // namespace ui
} // namespace flix

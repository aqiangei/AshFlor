#pragma once
// Talent tree aligned with florrclone (mirrored client talent table).
//
// Talent points are DERIVED: one per level, minus what tiers cost. The save
// stores only per-branch levels (0 = unbought in florrclone JSON; we store
// tier index 0..n-1 for the highest owned tier, or -1 when none).

#include <array>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace flix {

inline constexpr double kConcentratedPoisonRate = 1.2;

enum class SkillId : std::uint8_t {
    Health = 0,
    Loadout,
    Rotation,
    Antennae,
    Luck,
    Medic,
    PetalHealth,
    Poison,
    Reach,
    Reload,
    SharpEdges,
    SecondChance,
    Magnetism,
    Duplicator,
    BodyToxicity,
    ConcentratedPoison,
    Summoner,
    // Append new branches to preserve all existing save and wire indices.
    Damage,
    Absorbing,
    MovementSpeed,
    Prestige,
    PetDamage,
    ManaRegen,
    FluidReach,
    ManaCap,
    RadiationReach,
    RadiationPower,
    SpillRate,
    SecondaryReload,
    FirePower,
    LightningPower,
    ExplosionReach,
    CorruptDamage,
    CorruptReload,
    CorruptReach,
    Particle,
    Count,
};

inline constexpr int kSkillCount = static_cast<int>(SkillId::Count);

/// Database / wire keys — exact florrclone `save.talents` field names.
inline constexpr std::array<const char*, kSkillCount> kSkillKeys = {
    "health", "loadout", "rotation", "antennae", "luck", "medic", "petalHealth",
    "poison", "reach", "reload", "sharpEdges", "secondChance", "magnetism",
    "duplicator", "bodyToxicity", "concentratedPoison", "summoner", "damage", "absorbing", "movementSpeed", "prestige", "petDamage", "manaRegen", "fluidReach", "manaCap", "radiationReach", "radiationPower", "spillRate", "secondaryReload", "firePower", "lightningPower", "explosionReach", "corruptDamage", "corruptReload", "corruptReach", "particle",
};

inline constexpr std::array<const char*, kSkillCount> kSkillLabels = {
    "Health", "Loadout", "Petal Rotation", "Antennae", "Luck", "Medic",
    "Petal Health", "Poison", "Reach", "Reload", "Sharp Edges", "Second Chance",
    "Magnetism", "Duplicator", "Body Toxicity", "Concentrated Poison", "Summoner", "Damage", "Absorption", "Movement Speed", "Prestige", "Pet Damage", "Mana Regeneration", "Fluid Reach", "Mana Capacity", "Radioactive", "Radiation Power", "Laminer", "Secondary Reload", "BURN!", "Thunder", "Explosion", "Corrupt Damage", "Corrupt Reload", "Corrupt Range", "Particle",
};

inline constexpr std::array<const char*, kSkillCount> kSkillLabelsZh = {
    "血量", "槽位", "转速", "触角", "幸运", "治疗", "花瓣耐久", "剧毒", "攻击范围",
    "刷新", "锐利边缘", "第二次机会", "磁性", "重瓣", "身体毒性", "浓缩剧毒", "召唤师", "伤害", "吸收", "移动速度", "声望", "宠物伤害", "魔力回复", "流体范围", "魔力上限", "辐射范围", "辐射增幅", "流体频率", "二次装填", "火伤增幅", "雷伤增幅", "爆炸范围", "腐化伤害", "腐化装填", "腐化范围", "多粒子",
};

/// How many buyable tiers each branch has (florrclone costs[].length).
inline constexpr std::array<int, kSkillCount> kSkillTiers = {
    9, 5, 5, 3, 9, 9, 9, 9, 3, 9, 8, 2, 2, 4, 1, 1, 9, 10, 10, 3, 3, 10, 9, 3, 9, 5, 3, 5, 2, 2, 2, 4, 7, 3, 3, 4,
};

/// Per-tier point costs from florrclone.
inline constexpr std::array<std::array<int, 10>, kSkillCount> kSkillCosts = {{
    {{2, 5, 8, 11, 14, 17, 20, 21, 24}},       // health
    {{3, 6, 9, 12, 15, 0, 0, 0, 0}},             // loadout
    {{1, 2, 3, 4, 5, 0, 0, 0, 0}},               // rotation
    {{1, 3, 5, 0, 0, 0, 0, 0, 0}},               // antennae
    {{2, 3, 4, 5, 6, 7, 8, 9, 10}},              // luck
    {{2, 5, 8, 11, 14, 17, 20, 23, 26}},         // medic
    {{2, 4, 6, 8, 10, 12, 14, 16, 18}},          // petalHealth
    {{1, 2, 3, 3, 3, 3, 3, 3, 3}},               // poison
    {{3, 6, 9, 0, 0, 0, 0, 0, 0}},               // reach
    {{2, 6, 10, 12, 16, 20, 24, 28, 32}},        // reload
    {{2, 3, 4, 5, 6, 7, 8, 9, 0}},               // sharpEdges
    {{10, 20, 0, 0, 0, 0, 0, 0, 0}},             // secondChance
    {{15, 25, 0, 0, 0, 0, 0, 0, 0}},             // magnetism
    {{10, 15, 25, 30, 0, 0, 0, 0, 0}},           // duplicator
    {{10, 0, 0, 0, 0, 0, 0, 0, 0}},              // bodyToxicity
    {{15, 0, 0, 0, 0, 0, 0, 0, 0}},              // concentratedPoison
    {{2, 5, 8, 11, 14, 17, 20, 23, 26}},         // summoner
    {{1, 2, 3, 5, 8, 12, 18, 25, 26, 30}},     // reference Damage
    {{1, 2, 3, 5, 8, 12, 18, 25, 26, 30}},     // reference Absorption
    {{4, 6, 10}},                              // movement speed
    {{50, 150, 150}},                                  // unlock the prestige worlds
    {{2, 3, 5, 8, 12, 16, 20, 25, 30, 35}},   // pet damage
    {{2, 4, 6, 8, 10, 14, 18, 22, 26}}, // mana regeneration
    {{4, 8, 14}}, // fluid reach
    {{2, 4, 6, 8, 10, 14, 18, 22, 26}}, // mana capacity
    {{6, 12, 18, 24, 30}}, // radiation reach (cumulative 6/18/36/60/90 TP)
    {{4, 8, 14}}, // radiation power
    {{6, 12, 18, 24, 30}}, // spill rate
    {{39, 24}}, // secondary reload after Reload 5
    {{35, 40}}, // fire after Damage 5
    {{35, 40}}, // lightning after Damage 5
    {{15, 20, 15, 35}}, // explosion reach
    {{3, 3, 3, 6, 9, 14, 24}}, // corrupt damage
    {{12, 12, 12}}, // corrupt reload
    {{9, 3, 3}}, // corrupt reach
    {{43, 43, 43, 86}}, // Particle cumulative 43/86/129/215 TP
}};

inline constexpr std::array<double, 2> kMagnetismRange = {1000.0, 1500.0};
inline constexpr std::array<double, 7> kCorruptDamageScale = {1.025, 1.05, 1.075, 1.10, 1.125, 1.15, 1.175};
inline constexpr std::array<double, 3> kCorruptReloadScale = {1.04, 1.08, 1.12};
inline constexpr std::array<double, 3> kCorruptReachBonus = {20.0, 40.0, 60.0};
inline constexpr std::array<double, 5> kSpillRateTalentScale = {1.06, 1.12, 1.18, 1.24, 1.30};
inline constexpr std::array<double, 2> kSecondaryReloadTalentScale = {1.075, 1.15};
inline constexpr std::array<double, 2> kElementalPowerTalentScale = {1.15, 1.30};
inline constexpr std::array<double, 4> kExplosionReachTalentBonus = {75.0, 150.0, 225.0, 300.0};
inline constexpr std::array<double, 5> kRadiationReachTalentScale = {1.20, 1.40, 1.60, 1.80, 2.00};
inline constexpr std::array<double, 3> kRadiationPowerTalentScale = {1.15, 1.30, 1.50};
inline constexpr std::array<double, 3> kFluidReachTalentScale = {1.30, 1.65, 2.00};
inline constexpr std::array<double, 9> kManaRegenTalentScale = {1.08, 1.16, 1.25, 1.35, 1.45, 1.56, 1.68, 1.82, 2.0};
inline constexpr std::array<double, 9> kManaCapTalentScale = {1.12, 1.25, 1.40, 1.55, 1.72, 1.90, 2.10, 2.35, 2.60};
// zorr's Speed talent is +20% a level over six; our three tiers are its
// levels 2/4/6 (+40/80/120%) at an eighth of the strength.
inline constexpr std::array<double, 3> kMovementSpeedTalentScale = {1.05, 1.10, 1.15};
inline constexpr std::array<double, 10> kPetDamageTalentScale = {
    1.1, 1.2, 1.3, 1.45, 1.6, 1.75, 1.9, 2.1, 2.3, 2.5,
};

inline int skillTierCost(SkillId id, int tier) {
    const std::size_t i = static_cast<std::size_t>(id);
    if (i >= kSkillCount || tier < 0 || tier >= kSkillTiers[i]) return 0;
    return kSkillCosts[i][static_cast<std::size_t>(tier)];
}

inline int skillTierCount(SkillId id) {
    const std::size_t i = static_cast<std::size_t>(id);
    return i < kSkillCount ? kSkillTiers[i] : 0;
}

inline constexpr int skillTierRequiredPlayerLevel(SkillId id, int tier) {
    if (id != SkillId::Prestige) return 0;
    if (tier == 0) return 240;
    if (tier == 1) return 290;
    if (tier == 2) return 305;
    return 0;
}

// Child → parent requirement (florrclone `requires`).
struct SkillGate {
    SkillId child;
    SkillId parent;
    int parentLevel;  ///< 1-based owned level required on parent
};

inline constexpr std::array<SkillGate, 10> kSkillGates = {{
    {SkillId::Antennae, SkillId::Loadout, 1},
    {SkillId::Reach, SkillId::Loadout, 2},
    {SkillId::SecondChance, SkillId::Health, 3},
    {SkillId::Magnetism, SkillId::Loadout, 5},
    {SkillId::Duplicator, SkillId::Loadout, 4},
    {SkillId::BodyToxicity, SkillId::SharpEdges, 7},
    {SkillId::ConcentratedPoison, SkillId::Poison, 3},
    {SkillId::FirePower, SkillId::Damage, 5},
    {SkillId::LightningPower, SkillId::Damage, 5},
    {SkillId::SecondaryReload, SkillId::Reload, 5},
}};

inline const SkillGate* skillGate(SkillId id) {
    for (const SkillGate& gate : kSkillGates) {
        if (gate.child == id) return &gate;
    }
    return nullptr;
}

inline int skillTierRarityIndex(SkillId id,int tier) {
    static constexpr int antennae[]={2,3,4},reach[]={2,5,7},duplicate[]={4,6,7,8},second[]={4,5};
    if(tier<0)return 0;
    switch(id){case SkillId::Antennae:return antennae[std::min(tier,2)];
    case SkillId::Reach:return reach[std::min(tier,2)];case SkillId::Duplicator:return duplicate[std::min(tier,3)];
    case SkillId::SecondChance:return second[std::min(tier,1)];case SkillId::Magnetism:return tier == 0 ? 5 : 6;
    case SkillId::BodyToxicity:return 6;case SkillId::ConcentratedPoison:return 7;
    case SkillId::Poison:return std::min(tier,2);default:return tier;}
}

inline const char* skillTierLabel(SkillId id, int /*tier*/) {
    const std::size_t i = static_cast<std::size_t>(id);
    return i < kSkillLabels.size() ? kSkillLabels[i] : "";
}

// -- effect tables (florrclone client) ----------------------------------------

/// Health: base HP multiplier by owned tier index.
inline constexpr std::array<double, 9> kHealthTalentScale = {
    1.3, 1.69, 2.2, 2.86, 3.71, 4.83, 6.27, 8.16, 10.6,
};
/// Medic / petal healing multiplier.
inline constexpr std::array<double, 9> kMedicTalentScale = {
    1.15, 1.3225, 1.5209, 1.749, 2.0114, 2.3132, 2.66, 3.059, 4.0456,
};
/// Petal Health multiplier (same curve as medic in florrclone).
inline constexpr std::array<double, 9> kPetalHealthTalentScale = {
    1.15, 1.3225, 1.5209, 1.749, 2.0114, 2.3132, 2.66, 3.059, 4.0456,
};
/// Reload time reduction fractions; cooldown *= (1 - value).
inline constexpr std::array<double, 9> kReloadReduce = {
    0.1, 0.19, 0.271, 0.3439, 0.47512, 0.580096, 0.6640768, 0.73126144, 0.811883008,
};
/// Rotation speed rad/s.
inline constexpr std::array<double, 5> kRotationRad = {3.1, 3.7, 4.3, 4.9, 5.5};
/// Antennae FOV bonus.
inline constexpr std::array<double, 3> kAntennaeFov = {0.25, 0.5, 1.0};
/// Luck values.
inline constexpr std::array<double, 9> kLuckTalent = {
    0.1, 0.25, 0.45, 0.7, 1.0, 1.35, 1.75, 2.2, 2.7,
};
inline constexpr double diceBaseCriticalChance(bool magic, double luck) {
    return (magic ? 0.02 : 0.05) + std::clamp(luck / kLuckTalent.back(), 0.0, 1.0) *
           (magic ? 0.005 : 0.02);
}
/// Poison damage bonus fractions.
inline constexpr std::array<double, 9> kPoisonBonus = {
    0.0625, 0.125, 0.1875, 0.25, 0.3125, 0.375, 0.4375, 0.5, 0.5625,
};
/// Reach attack-range bonus.
inline constexpr std::array<double, 3> kReachBonus = {50.0, 100.0, 150.0};
/// Summon health multiplier.
inline constexpr std::array<double, 9> kSummonerScale = {
    1.075, 1.16125, 1.26045, 1.3745, 1.5057, 1.6566, 1.83, 2.0295, 2.5228,
};
/// Second Chance: duration / cooldown ms by tier.
inline constexpr std::array<double, 2> kSecondChanceDurationMillis = {300.0, 1500.0};
inline constexpr std::array<double, 2> kSecondChanceCooldownMillis = {60000.0, 30000.0};

inline constexpr int kMaxPetalCopies = 64;
inline constexpr int kDuplicatorMinCopies = 2;
inline constexpr int kBaseLoadoutSlots = 5;
inline constexpr int kMaxLoadoutSlots = 10;

inline double tableAt(const double* table, int size, int tier) {
    return (tier >= 0 && tier < size) ? table[tier] : 1.0;
}

template <std::size_t N>
inline double tableAt(const std::array<double, N>& table, int tier) {
    return (tier >= 0 && tier < static_cast<int>(N)) ? table[static_cast<std::size_t>(tier)] : 1.0;
}

/// Compatibility name used by talent UI helpers.
template <std::size_t N>
inline double scaleAt(const std::array<double, N>& table, int tier) {
    return tableAt(table, tier);
}

inline std::array<double, 2> secondChanceEffect(int tier) {
    if (tier < 0 || tier >= 2) return {0.0, 0.0};
    return {kSecondChanceDurationMillis[static_cast<std::size_t>(tier)],
            kSecondChanceCooldownMillis[static_cast<std::size_t>(tier)]};
}

// Reference florr_clone-web/shared/game/skills.h: independent body, petal
// damage and absorbed-XP curves. Unowned branches remain neutral.
inline constexpr std::array<double, 10> kDamageTalentBodyScale = {
    1.0, 1.1, 1.2, 1.3, 1.4, 1.5, 1.6, 1.7, 1.8, 1.9,
};
inline constexpr std::array<double, 10> kDamageTalentPetalScale = {
    1.0, 1.1, 1.2, 1.35, 1.6, 2.0, 2.1, 2.2, 2.3, 2.4,
};
inline constexpr std::array<double, 10> kAbsorbTalentScale = {
    1.0, 1.26, 1.59, 2.0, 2.52, 3.17, 4.0, 5.04, 6.35, 8.0,
};

struct SkillSet {
    /// Highest owned tier index per branch, or -1 if none.
    /// florrclone JSON stores 1-based levels (0 = none); convert on load/save.
    std::array<std::int8_t, kSkillCount> tier{};

    SkillSet() { clear(); }
    void clear() { tier.fill(-1); }

    int level(SkillId id) const { return tier[static_cast<std::size_t>(id)]; }
    void set(SkillId id, int t) { tier[static_cast<std::size_t>(id)] = static_cast<std::int8_t>(t); }

    /// florrclone save uses 0 for none, 1..n for owned level.
    int florrLevel(SkillId id) const {
        const int t = level(id);
        return t < 0 ? 0 : t + 1;
    }
    void setFlorrLevel(SkillId id, int florrLevel) {
        if (florrLevel <= 0) set(id, -1);
        else set(id, florrLevel - 1);
    }

    int spent() const {
        int total = 0;
        for (int s = 0; s < kSkillCount; ++s) {
            const int owned = tier[static_cast<std::size_t>(s)];
            for (int t = 0; t <= owned; ++t) total += skillTierCost(static_cast<SkillId>(s), t);
        }
        return total;
    }

    bool prerequisiteMet(SkillId id) const {
        const SkillGate* gate = skillGate(id);
        if (gate == nullptr) return true;
        return florrLevel(gate->parent) >= gate->parentLevel;
    }

    int loadoutSlots(int playerLevel = 1) const {
        const int slots = std::min(kBaseLoadoutSlots + florrLevel(SkillId::Loadout), kMaxLoadoutSlots);
        if (slots < kMaxLoadoutSlots) return slots;
        return slots + (playerLevel >= 245) + (playerLevel >= 295) + (playerLevel >= 310);
    }

    double healthScale() const {
        const int t = level(SkillId::Health);
        return t < 0 ? 1.0 : tableAt(kHealthTalentScale, t);
    }
    double petalHealthScale() const {
        const int t = level(SkillId::PetalHealth);
        return t < 0 ? 1.0 : tableAt(kPetalHealthTalentScale, t);
    }
    double medicScale() const {
        const int t = level(SkillId::Medic);
        return t < 0 ? 1.0 : tableAt(kMedicTalentScale, t);
    }
    /// Cooldown multiplier (≤ 1). Also applies florrclone feel half-reload outside.
    double reloadScale() const {
        const int t = level(SkillId::Reload);
        if (t < 0) return 1.0;
        return 1.0 - tableAt(kReloadReduce, t);
    }
    double equipReloadFloorMillis() const {
        const int tier=level(SkillId::Reload);
        return tier<0 ? 2500.0 : std::max(0.0,2000.0-500.0*tier);
    }
    double rotationSpeed() const {
        const int t = level(SkillId::Rotation);
        return t < 0 ? 2.5 : tableAt(kRotationRad, t);  // base ~2.5 if unknown
    }
    double antennaeFovBonus() const {
        const int t = level(SkillId::Antennae);
        return t < 0 || !prerequisiteMet(SkillId::Antennae) ? 0.0 : tableAt(kAntennaeFov, t);
    }
    double luck() const {
        const int t = level(SkillId::Luck);
        return t < 0 ? 0.0 : tableAt(kLuckTalent, t);
    }
    double poisonBonus() const {
        const int t = level(SkillId::Poison);
        return t < 0 ? 0.0 : tableAt(kPoisonBonus, t);
    }
    double reachBonus() const {
        const int t = level(SkillId::Reach);
        return t < 0 || !prerequisiteMet(SkillId::Reach) ? 0.0 : tableAt(kReachBonus, t);
    }
    double summonerScale() const {
        const int t = level(SkillId::Summoner);
        return t < 0 ? 1.0 : tableAt(kSummonerScale, t);
    }
    /// Body damage × 1.38^(tier+1) when Sharp Edges owned.
    double bodyDamageScale() const {
        const int t = level(SkillId::SharpEdges);
        if (t < 0) return 1.0;
        double m = 1.0;
        for (int i = 0; i <= t; ++i) m *= 1.38;  // 1.38^(t+1)
        return m;
    }
    bool bodyToxicity() const {
        return level(SkillId::BodyToxicity) >= 0 && prerequisiteMet(SkillId::BodyToxicity);
    }
    bool concentratedPoison() const {
        return level(SkillId::ConcentratedPoison) >= 0 &&
               prerequisiteMet(SkillId::ConcentratedPoison);
    }
    bool secondChanceUnlocked() const { return prerequisiteMet(SkillId::SecondChance); }
    bool magnetismUnlocked() const {
        return level(SkillId::Magnetism) >= 0 && prerequisiteMet(SkillId::Magnetism);
    }
    double magnetismBonus() const {
        const int tier = level(SkillId::Magnetism);
        return magnetismUnlocked() && tier < skillTierCount(SkillId::Magnetism)
            ? kMagnetismRange[tier] : 0.0;
    }

    /// florrclone duplicator: tiers unlock higher rarity duplication; bonus copies
    /// for multi-petal slots. Conservative: +1 at tier0, +2 at tier1+.
    int petalCopies(int copies, int slot = -1, int rarity = 0, bool stackable = true) const {
        if (copies <= 0 || !prerequisiteMet(SkillId::Duplicator)) return copies;
        const int t=level(SkillId::Duplicator);if(t<0)return copies;
        int extra=copies>=2 ? (t>=1?2:1) : 0;
        if(slot==0 && t>=2 && stackable && (rarity<8 || t>=3)) ++extra;
        return std::min(kMaxPetalCopies,copies+extra);
    }

    // Evaluate the resolved petal's own count, before native duplication or fission.
    // A brood size is not an orbit particle count; use only for physical petal copies.
    int extraParticle(int baseCount) const {
        const int t = level(SkillId::Particle);
        static constexpr int minimum[] = {5, 4, 3, 2};
        return t >= 0 && t < 4 && baseCount > minimum[t] ? 1 : 0;
    }

    // Compatibility shims for call sites still using old flowrix SkillId names
    // via overloaded helpers below — prefer the methods above.
    double healthScale(SkillId id) const {
        if (id == SkillId::PetalHealth) return petalHealthScale();
        if (id == SkillId::Health) return healthScale();
        if (id == SkillId::Summoner) return summonerScale();
        return 1.0;
    }
    double effectScale(SkillId id) const {
        if (id == SkillId::ManaRegen) return tableAt(kManaRegenTalentScale, level(id));
        if (id == SkillId::ManaCap) return tableAt(kManaCapTalentScale, level(id));
        if (id == SkillId::PetDamage) return tableAt(kPetDamageTalentScale, level(id));
        if (id == SkillId::Damage) return tableAt(kDamageTalentPetalScale, level(id));
        if (id == SkillId::CorruptDamage) return tableAt(kCorruptDamageScale, level(id));
        if (id == SkillId::CorruptReload) return tableAt(kCorruptReloadScale, level(id));
        if (id == SkillId::SpillRate) return tableAt(kSpillRateTalentScale, level(id));
        if (id == SkillId::SecondaryReload || id == SkillId::FirePower || id == SkillId::LightningPower) {
            if (!prerequisiteMet(id)) return 1.0;
            return tableAt(id == SkillId::SecondaryReload ? kSecondaryReloadTalentScale : kElementalPowerTalentScale,
                           level(id));
        }
        if (id == SkillId::RadiationReach) return tableAt(kRadiationReachTalentScale, level(id));
        if (id == SkillId::RadiationPower) return tableAt(kRadiationPowerTalentScale, level(id));
        if (id == SkillId::FluidReach) return tableAt(kFluidReachTalentScale, level(id));
        if (id == SkillId::Absorbing) return tableAt(kAbsorbTalentScale, level(id));
        if (id == SkillId::Medic) return medicScale();
        return 1.0;
    }
    double corruptReachBonus() const {
        const int tier = level(SkillId::CorruptReach);
        return tier < 0 || tier >= static_cast<int>(kCorruptReachBonus.size())
            ? 0.0 : kCorruptReachBonus[static_cast<std::size_t>(tier)];
    }
    double statScale(SkillId id) const {
        if (id == SkillId::ExplosionReach) {
            const int tier = level(id);
            return tier < 0 || tier >= static_cast<int>(kExplosionReachTalentBonus.size())
                ? 0.0 : kExplosionReachTalentBonus[static_cast<std::size_t>(tier)];
        }
        if (id == SkillId::Damage) return tableAt(kDamageTalentBodyScale, level(id));
        if (id == SkillId::Health) return healthScale();
        if (id == SkillId::SharpEdges) return bodyDamageScale();
        return 1.0;
    }
    bool prestigeUnlocked() const { return level(SkillId::Prestige) >= 0; }
};

inline int petalCopies(int copies, const SkillSet* skills, int slot=-1, int rarity=0, bool stackable=true) {
    return skills != nullptr ? skills->petalCopies(copies,slot,rarity,stackable) : copies;
}

inline int orbitPetalCopies(int baseCount, const SkillSet* skills, int slot=-1,
                            int rarity=0, bool stackable=true) {
    return std::min(kMaxPetalCopies, petalCopies(baseCount, skills, slot, rarity, stackable) +
                    (skills ? skills->extraParticle(baseCount) : 0));
}

inline int availableTalentPoints(int level, const SkillSet& skills, int migrationBonus = 0) {
    // Derived from total level so existing accounts receive the same credit
    // as new ones, without a repeatable login or migration grant.
    const int free = 2 * level + migrationBonus - skills.spent();
    return free > 0 ? free : 0;
}

inline SkillId skillFromKey(const std::string& key) {
    for (int i = 0; i < kSkillCount; ++i) {
        if (key == kSkillKeys[static_cast<std::size_t>(i)]) return static_cast<SkillId>(i);
    }
    // Legacy flowrix keys → nearest florrclone branch (import only).
    if (key == "playerHealth") return SkillId::Health;
    if (key == "healingMultiplier" || key == "healing") return SkillId::Medic;
    if (key == "petHealth") return SkillId::Count;  // drop
    return SkillId::Count;
}

struct SkillStep {
    SkillId id = SkillId::Health;
    int tier = 0;
};

inline std::vector<SkillStep> skillPurchasePath(const SkillSet& skills, SkillId id, int tier) {
    std::vector<SkillStep> path;
    if (tier < 0 || tier >= skillTierCount(id) || tier <= skills.level(id)) return path;
    if (const SkillGate* gate = skillGate(id); gate != nullptr && !skills.prerequisiteMet(id)) {
        const int needTier = gate->parentLevel - 1;
        for (int t = skills.level(gate->parent) + 1; t <= needTier; ++t) {
            path.push_back({gate->parent, t});
        }
    }
    for (int t = skills.level(id) + 1; t <= tier; ++t) path.push_back({id, t});
    return path;
}

inline int skillPurchaseCost(const SkillSet& skills, SkillId id, int tier) {
    int total = 0;
    for (const SkillStep& step : skillPurchasePath(skills, id, tier)) {
        total += skillTierCost(step.id, step.tier);
    }
    return total;
}

inline void skillRefundTo(SkillSet& skills, SkillId id, int newLevel) {
    if (newLevel < -1) newLevel = -1;
    if (newLevel >= skillTierCount(id)) newLevel = skillTierCount(id) - 1;
    skills.set(id, newLevel);
    for (const SkillGate& gate : kSkillGates) {
        if (gate.parent != id) continue;
        if (!skills.prerequisiteMet(gate.child)) skills.set(gate.child, -1);
    }
}

// Dead aliases kept so older docs/comments still compile if referenced as ints.
inline constexpr SkillId kSecondChanceParent = SkillId::Health;

}  // namespace flix

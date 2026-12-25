#pragma once
// Adapted from flowrix-io/florr_clone e218e95. Append IDs only.
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#include "shared/game/rarity.h"

namespace flix {

enum class AchievementDifficulty : std::uint8_t {
    Easy = 0,
    Normal,
    Hard,
    Expert,
    Insane,
    Count
};

inline constexpr int kAchievementDifficultyCount = static_cast<int>(AchievementDifficulty::Count);

inline constexpr std::array<const char*, kAchievementDifficultyCount> kAchievementDifficultyLabels = {
    "Easy", "Normal", "Hard", "Expert", "Insane",
};

/// A traffic-light ramp, green to red, then the apex magenta for Insane.
inline constexpr std::array<std::uint32_t, kAchievementDifficultyCount> kAchievementDifficultyColors = {
    0x5FD35Fu,  // easy    green
    0x4FA8F0u,  // normal  blue
    0xF0B43Cu,  // hard    amber
    0xF0643Cu,  // expert  red-orange
    0xD03CF0u,  // insane  magenta
};

inline constexpr const char* achievementDifficultyLabel(AchievementDifficulty d) {
    const int i = static_cast<int>(d);
    return i >= 0 && i < kAchievementDifficultyCount ? kAchievementDifficultyLabels[i] : "Easy";
}
inline constexpr std::uint32_t achievementDifficultyColor(AchievementDifficulty d) {
    const int i = static_cast<int>(d);
    return i >= 0 && i < kAchievementDifficultyCount ? kAchievementDifficultyColors[i] : 0xFFFFFFu;
}

/// What an achievement counts. Each reads one figure off the account (see
/// AchievementStats in server/achievements.h).
enum class AchievementGoal : std::uint8_t {
    Level,            ///< the outside level
    TotalKills,       ///< every mob killed, any kind, any tier
    KillsAtRarity,    ///< mobs killed at `rarity` or above
    MobKills,         ///< `mob` killed, any tier
    SpeciesKilled,    ///< distinct kinds of mob killed
    PetalAtRarity,    ///< petals held (bag + loadout) at `rarity` or above
    PetalSpecies,     ///< distinct kinds of petal held
    StarsHeld,        ///< stars in hand right now
    DailyStreak,      ///< the daily login streak
    TalentPoints,     ///< talent points spent on the outside tree
    WaveFloors,      ///< Wave floors cleared
    MazeLevel,        ///< the maze track's level
    SkinEquipped,     ///< 1 once a skin is worn
    AchievementsClaimed, ///< other achievements already claimed
    /// 1 once a petal of `rarity` or above has been crafted (the craft table
    /// or an oracle). Kept on the record from the first craft after this
    /// goal existed (kBestCraftKey in server/achievements.h).
    CraftedAtRarity,
    RankHonor,
};

struct AchievementDef {
    const char* id;
    const char* name;
    const char* description;
    Rarity rarity;
    AchievementDifficulty difficulty;
    AchievementGoal goal;
    double target;
    /// KillsAtRarity / PetalAtRarity: the lowest tier that counts.
    Rarity param = Rarity::Common;
    /// MobKills: the mob's id in mobs.json.
    const char* mob = "";
    /// Kept out of the panel until it is complete: no name, no goal, no
    /// heading. Not counted by AchievementsClaimed either, so the
    /// completionist never needs it and can never be reached through it.
    bool secret = false;
};

/// Every achievement, in the order the wire carries them (the panel sorts its
/// own: achievementDisplayOrder). APPEND ONLY between releases, and see the
/// header on ids.
inline constexpr AchievementDef kAchievements[] = {
    // --- First steps --------------------------------------------------------
    {"first_blood", "Need to Start Somewhere", "Kill your first mob.",
     Rarity::Common, AchievementDifficulty::Easy, AchievementGoal::TotalKills, 1},
    {"level_10", "Sprouting", "Reach level 10.",
     Rarity::Common, AchievementDifficulty::Easy, AchievementGoal::Level, 10},
    {"ladybug_100", "Ladybug Squisher", "Kill 100 Ladybugs.",
     Rarity::Common, AchievementDifficulty::Easy, AchievementGoal::MobKills, 100, Rarity::Common, "ladybug"},
    {"bee_100", "Beekeeper", "Kill 100 Bees.",
     Rarity::Common, AchievementDifficulty::Easy, AchievementGoal::MobKills, 100, Rarity::Common, "bee"},
    {"petal_rare", "Rare Find", "Hold a Rare petal or better.",
     Rarity::Uncommon, AchievementDifficulty::Easy, AchievementGoal::PetalAtRarity, 1, Rarity::Rare},
    {"streak_3", "Regular", "Reach a 3 day login streak.",
     Rarity::Common, AchievementDifficulty::Easy, AchievementGoal::DailyStreak, 3},
    {"dress_up", "Dress Up", "Equip a skin.",
     Rarity::Common, AchievementDifficulty::Easy, AchievementGoal::SkinEquipped, 1},

    // --- Getting stronger ---------------------------------------------------
    {"level_30", "Getting There", "Reach level 30.",
     Rarity::Uncommon, AchievementDifficulty::Normal, AchievementGoal::Level, 30},
    {"kills_1000", "Bug Squisher", "Kill 1,000 mobs.",
     Rarity::Uncommon, AchievementDifficulty::Normal, AchievementGoal::TotalKills, 1000},
    {"kill_legendary", "Giant Slayer", "Kill a Legendary mob or better.",
     Rarity::Rare, AchievementDifficulty::Normal, AchievementGoal::KillsAtRarity, 1, Rarity::Legendary},
    {"petal_epic", "Epic Loot", "Hold an Epic petal or better.",
     Rarity::Rare, AchievementDifficulty::Normal, AchievementGoal::PetalAtRarity, 1, Rarity::Epic},
    {"species_15", "Biodiversity", "Kill 15 different kinds of mob.",
     Rarity::Uncommon, AchievementDifficulty::Normal, AchievementGoal::SpeciesKilled, 15},
    {"petals_10", "Petal Collector", "Hold 10 different kinds of petal.",
     Rarity::Uncommon, AchievementDifficulty::Normal, AchievementGoal::PetalSpecies, 10},
    {"talents_10", "Talented", "Spend 10 talent points.",
     Rarity::Uncommon, AchievementDifficulty::Normal, AchievementGoal::TalentPoints, 10},
    {"streak_7", "Weekly Ritual", "Reach a 7 day login streak.",
     Rarity::Rare, AchievementDifficulty::Normal, AchievementGoal::DailyStreak, 7},
    {"trial_1", "Wave Run", "Clear a Wave floor.",
     Rarity::Rare, AchievementDifficulty::Normal, AchievementGoal::WaveFloors, 1},
    {"hornet_250", "Hornet Warrior", "Kill 250 Hornets.",
     Rarity::Uncommon, AchievementDifficulty::Normal, AchievementGoal::MobKills, 250, Rarity::Common, "hornet"},

    // --- Seasoned -----------------------------------------------------------
    {"level_60", "Old Growth", "Reach level 60.",
     Rarity::Epic, AchievementDifficulty::Hard, AchievementGoal::Level, 60},
    {"kills_10000", "Bug Destroyer", "Kill 10,000 mobs.",
     Rarity::Epic, AchievementDifficulty::Hard, AchievementGoal::TotalKills, 10000},
    {"kill_mythic", "Myth Buster", "Kill a Mythic mob or better.",
     Rarity::Epic, AchievementDifficulty::Hard, AchievementGoal::KillsAtRarity, 1, Rarity::Mythic},
    {"petal_legendary", "Legendary Secret", "Hold a Legendary petal or better.",
     Rarity::Epic, AchievementDifficulty::Hard, AchievementGoal::PetalAtRarity, 1, Rarity::Legendary},
    {"queen_ant_50", "Regicide", "Kill 50 Queen Ants.",
     Rarity::Rare, AchievementDifficulty::Hard, AchievementGoal::MobKills, 50, Rarity::Common, "queen_ant"},
    {"species_30", "Naturalist", "Kill 30 different kinds of mob.",
     Rarity::Epic, AchievementDifficulty::Hard, AchievementGoal::SpeciesKilled, 30},
    {"petals_25", "Hoarder", "Hold 25 different kinds of petal.",
     Rarity::Epic, AchievementDifficulty::Hard, AchievementGoal::PetalSpecies, 25},
    {"stars_1000", "Middle Class", "Hold 1,000 stars at once.",
     Rarity::Rare, AchievementDifficulty::Hard, AchievementGoal::StarsHeld, 1000},
    {"streak_30", "Devoted", "Reach a 30 day login streak.",
     Rarity::Legendary, AchievementDifficulty::Hard, AchievementGoal::DailyStreak, 30},
    {"trial_6", "Wave Master", "Clear 6 Wave floors.",
     Rarity::Epic, AchievementDifficulty::Hard, AchievementGoal::WaveFloors, 6},
    {"maze_10", "Lost and Found", "Reach maze level 10.",
     Rarity::Rare, AchievementDifficulty::Hard, AchievementGoal::MazeLevel, 10},

    // --- Veteran ------------------------------------------------------------
    {"level_100", "Veteran", "Reach level 100.",
     Rarity::Legendary, AchievementDifficulty::Expert, AchievementGoal::Level, 100},
    {"kills_100000", "Extinction Event", "Kill 100,000 mobs.",
     Rarity::Legendary, AchievementDifficulty::Expert, AchievementGoal::TotalKills, 100000},
    {"kill_ultra", "Ultra Conqueror", "Kill an Ultra mob or better.",
     Rarity::Legendary, AchievementDifficulty::Expert, AchievementGoal::KillsAtRarity, 1, Rarity::Ultra},
    {"petal_mythic", "Mythical", "Hold a Mythic petal or better.",
     Rarity::Legendary, AchievementDifficulty::Expert, AchievementGoal::PetalAtRarity, 1, Rarity::Mythic},
    {"overmind_25", "Fat Slayer", "Kill 25 Termite Overminds.",
     Rarity::Legendary, AchievementDifficulty::Expert, AchievementGoal::MobKills, 25, Rarity::Common, "termite_overmind"},
    {"stars_25000", "A Bit Rich", "Hold 25,000 stars at once.",
     Rarity::Legendary, AchievementDifficulty::Expert, AchievementGoal::StarsHeld, 25000},
    {"trial_12", "Wave Master", "Clear 12 Wave floors.",
     Rarity::Mythic, AchievementDifficulty::Expert, AchievementGoal::WaveFloors, 12},
    {"half_done", "Halfway There", "Claim 20 other achievements.",
     Rarity::Mythic, AchievementDifficulty::Expert, AchievementGoal::AchievementsClaimed, 20},

    // --- Legend -------------------------------------------------------------
    {"kill_super", "Super Nova", "Kill a Super mob or better.",
     Rarity::Ultra, AchievementDifficulty::Insane, AchievementGoal::KillsAtRarity, 1, Rarity::Super},
    {"petal_super", "A Super Achievement", "Hold a Super petal or better.",
     Rarity::Super, AchievementDifficulty::Insane, AchievementGoal::PetalAtRarity, 1, Rarity::Super},
    {"kills_1000000", "Mob Exterminator", "Kill 1,000,000 mobs.",
     Rarity::Super, AchievementDifficulty::Insane, AchievementGoal::TotalKills, 1000000},
    {"kill_eternal", "Forever Fallen", "Kill an Eternal mob or better.",
     Rarity::Unique, AchievementDifficulty::Insane, AchievementGoal::KillsAtRarity, 1, Rarity::Unique},
    {"petal_eternal", "Eternal Secret", "Hold an Eternal petal or better.",
     Rarity::Unique, AchievementDifficulty::Insane, AchievementGoal::PetalAtRarity, 1, Rarity::Unique},
    {"kill_apex", "Apex Predator", "Kill an Apex mob.",
     Rarity::Apex, AchievementDifficulty::Insane, AchievementGoal::KillsAtRarity, 1, Rarity::Ascendant},
    {"completionist", "Completionist", "Claim every other achievement.",
     Rarity::Apex, AchievementDifficulty::Insane, AchievementGoal::AchievementsClaimed, 45},

    // --- Secret (Universal) ---------------------------------------------------
    {"apex_500", "Beyond the Apex", "Kill 500 Apex mobs.",
     Rarity::Universal, AchievementDifficulty::Insane, AchievementGoal::KillsAtRarity, 500,
     Rarity::Ascendant, "", true},

    // --- Appended (the wire order is append-only; the panel sorts them) ------
    {"species_50", "Field Guide", "Kill 50 different kinds of mob.",
     Rarity::Mythic, AchievementDifficulty::Expert, AchievementGoal::SpeciesKilled, 50},
    {"level_150", "Ancient Tree", "Reach level 150.",
     Rarity::Ultra, AchievementDifficulty::Insane, AchievementGoal::Level, 150},
    {"craft_ultra", "Master Crafter", "Craft an Ultra petal or better.",
     Rarity::Ultra, AchievementDifficulty::Insane, AchievementGoal::CraftedAtRarity, 1, Rarity::Ultra},
    {"petal_universal", "Hold the Universe", "Hold a Universal petal.",
     Rarity::Universal, AchievementDifficulty::Insane, AchievementGoal::PetalAtRarity, 1,
     Rarity::Universal, "", true},
    {"apex_hoard", "Apex Hoarder", "Hold 5 Apex petals or better, of any kind.",
     Rarity::Universal, AchievementDifficulty::Insane, AchievementGoal::PetalAtRarity, 5,
     Rarity::Ascendant, "", true},
    {"rank100", "Rising Star", "Reach the realm XP top 100.",
     Rarity::Epic, AchievementDifficulty::Expert, AchievementGoal::RankHonor, 1},
    {"rank50", "Elite", "Reach the realm XP top 50.",
     Rarity::Legendary, AchievementDifficulty::Expert, AchievementGoal::RankHonor, 1},
    {"rank10", "Pinnacle", "Reach the realm XP top 10.",
     Rarity::Mythic, AchievementDifficulty::Expert, AchievementGoal::RankHonor, 1},
    {"rank3", "Podium", "Reach the realm XP top 3.",
     Rarity::Ultra, AchievementDifficulty::Insane, AchievementGoal::RankHonor, 1},
    {"rank1", "Realm Champion", "Lead the realm XP board.",
     Rarity::Super, AchievementDifficulty::Insane, AchievementGoal::RankHonor, 1},
    {"global1", "World Champion", "Lead all three XP boards.",
     Rarity::Unique, AchievementDifficulty::Insane, AchievementGoal::RankHonor, 1},
    {"rank7", "Unbeaten", "Top the realm for 7 consecutive days.",
     Rarity::Unique, AchievementDifficulty::Insane, AchievementGoal::RankHonor, 7},
    {"rank30", "Living Legend", "Top the realm on 30 days.",
     Rarity::Unique, AchievementDifficulty::Insane, AchievementGoal::RankHonor, 30},
    {"supporter1", "Top Supporter", "Rank first in total purchases across all three realms.",
     Rarity::Unique, AchievementDifficulty::Insane, AchievementGoal::RankHonor, 1},
};

inline constexpr int kAchievementCount =
    static_cast<int>(sizeof(kAchievements) / sizeof(kAchievements[0]));

// Competitive honors are optional. Keep the original completionist goal attainable.
inline constexpr bool countsForCompletion(const AchievementDef& a) {
    return !a.secret && a.goal != AchievementGoal::RankHonor;
}
static_assert(kAchievementCount <= 63);
namespace achievement_detail {
constexpr int publicCount() {
    int n = 0;
    for (const AchievementDef& def : kAchievements) n += countsForCompletion(def) ? 1 : 0;
    return n;
}
constexpr bool sameId(const char* a, const char* b) {
    while (*a != '\0' && *a == *b) { ++a; ++b; }
    return *a == *b;
}
constexpr double completionistTarget() {
    for (const AchievementDef& def : kAchievements) {
        if (sameId(def.id, "completionist")) return def.target;
    }
    return -1;
}
} // namespace achievement_detail

/// The completionist's target is every other non-competitive public row: kept
/// honest at compile time, so a row appended without bumping it fails the
/// build rather than making the achievement impossible or free.
static_assert(achievement_detail::completionistTarget() == achievement_detail::publicCount() - 1,
              "completionist must count every other non-secret achievement");

/// Every row's index, in the order the panel lists them: by rarity, Common
/// first, then by difficulty, then in table order.
inline const std::vector<int>& achievementDisplayOrder() {
    static const std::vector<int> order = [] {
        std::vector<int> out(static_cast<std::size_t>(kAchievementCount));
        for (int i = 0; i < kAchievementCount; ++i) out[static_cast<std::size_t>(i)] = i;
        std::stable_sort(out.begin(), out.end(), [](int a, int b) {
            const AchievementDef& x = kAchievements[a];
            const AchievementDef& y = kAchievements[b];
            if (x.rarity != y.rarity) return rarityIndex(x.rarity) < rarityIndex(y.rarity);
            return static_cast<int>(x.difficulty) < static_cast<int>(y.difficulty);
        });
        return out;
    }();
    return order;
}

/// The row of `id`, or -1.
inline int achievementIndex(const char* id) {
    for (int i = 0; i < kAchievementCount; ++i) {
        const char* a = kAchievements[i].id;
        const char* b = id;
        while (*a != '\0' && *a == *b) { ++a; ++b; }
        if (*a == *b) return i;
    }
    return -1;
}

inline constexpr const char* medalNames[] = {
    "初次出击",
    "萌芽",
    "瓢虫猎人",
    "养蜂人",
    "稀有发现",
    "常客",
    "换装",
    "成长",
    "捕虫能手",
    "巨兽杀手",
    "史诗收藏",
    "生物多样性",
    "花瓣收藏家",
    "天赋初成",
    "每周约定",
    "初试身手",
    "黄蜂战士",
    "枝繁叶茂",
    "捕虫专家",
    "神话终结者",
    "传奇收藏",
    "弑后",
    "自然学家",
    "收藏成家",
    "第一桶金",
    "坚持不懈",
    "乘风破浪",
    "迷途知返",
    "百级老将",
    "灭绝事件",
    "究极征服者",
    "神话收藏",
    "蚁穴终结者",
    "小有积蓄",
    "试炼大师",
    "完成一半",
    "超级新星",
    "超级收藏",
    "百万猎人",
    "永恒猎手",
    "永恒收藏",
    "巅峰猎手",
    "完美主义者",
    "超越巅峰",
    "野外图鉴",
    "远古之树",
    "合成大师",
    "掌握宇宙",
    "巅峰宝库",
    "新星",
    "精英",
    "风云人物",
    "巅峰强者",
    "本服至尊",
    "天下无双",
    "不败神话",
    "一代传奇",
    "氪金第一"
};
inline constexpr const char* medalGoals[] = {
    "击杀首只怪物",
    "达到10级",
    "击杀100只瓢虫",
    "击杀100只蜜蜂",
    "持有稀有以上花瓣",
    "连签3天",
    "装备皮肤",
    "达到30级",
    "击杀1000只怪物",
    "击杀传奇以上怪物",
    "持有史诗以上花瓣",
    "击杀15种怪物",
    "持有10种花瓣",
    "使用10点天赋",
    "连签7天",
    "通过Wave第1波",
    "击杀250只黄蜂",
    "达到60级",
    "击杀1万只怪物",
    "击杀神话以上怪物",
    "持有传奇以上花瓣",
    "击杀50只蚁后",
    "击杀30种怪物",
    "持有25种花瓣",
    "持有1000星",
    "连签30天",
    "通过Wave第6波",
    "迷宫达到10级",
    "达到100级",
    "击杀10万只怪物",
    "击杀究极以上怪物",
    "持有神话以上花瓣",
    "击杀25只白蚁主宰",
    "持有25000星",
    "通过Wave第12波",
    "解锁20项公开成就",
    "击杀超级以上怪物",
    "持有超级以上花瓣",
    "击杀100万只怪物",
    "击杀永恒以上怪物",
    "持有永恒以上花瓣",
    "击杀Apex怪物",
    "解锁其余公开成就",
    "击杀500只Apex",
    "击杀50种怪物",
    "达到150级",
    "合成究极以上花瓣",
    "持有神圣花瓣",
    "持有5枚Apex以上花瓣",
    "总经验进入本服前 100",
    "总经验进入本服前 50",
    "总经验进入本服前 10",
    "总经验进入本服前三",
    "总经验达到本服第一",
    "三服总经验综合第一",
    "连续 7 天登顶本服经验榜",
    "累计 30 天登顶本服经验榜",
    "三服累计充值排名第一"
};
static_assert(std::size(medalGoals)==kAchievementCount && std::size(medalNames)==kAchievementCount);
inline constexpr int kDailyHuntingCoins = 100;
inline constexpr int kHuntPity = 30;
using HuntWeights = std::array<int,kRarityCount>; // per thousand, indexed by wire rarity
inline constexpr HuntWeights huntWeights(int ceiling) {
    if (ceiling >= 8) {
        HuntWeights top{};
        top[rarityIndex(Rarity::Super)] = 690;
        top[rarityIndex(Rarity::Unique)] = 250;
        top[rarityIndex(Rarity::PermanentHyper)] = 50;
        top[rarityIndex(Rarity::Ascendant)] = 10;
        return top;
    }
    if (ceiling == 7) return {0,0,0,0,600,290,90,20,0};
    if (ceiling == 6) return {0,0,0,550,300,130,20,0,0};
    if (ceiling == 5) return {0,0,550,300,120,30,0,0,0};
    HuntWeights w{350,250,170,100,60,40,20,8,2};
    for (int i=8; i>std::max(0,ceiling); --i) { w[i-1]+=w[i]; w[i]=0; }
    return w;
}
} // namespace flix

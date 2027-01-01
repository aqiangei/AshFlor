#pragma once

#include <algorithm>
#include <array>
#include <string_view>

#include "shared/game/rarity.h"

namespace flix {

inline constexpr Rarity pharaohCrownSummonRarity(Rarity crown) {
    if (crown == Rarity::Zenith) return crown;
    return isHyperPetal(crown) ? Rarity::Apex : Rarity::Super;
}

inline constexpr Rarity pharaohCrownSummonLabelRarity(Rarity crown) {
    return crown == Rarity::PermanentHyper || crown == Rarity::Ascendant ? crown : pharaohCrownSummonRarity(crown);
}

inline constexpr int pharaohCrownSummonSeconds(Rarity crown) {
    if (petalGameplayRarity(crown) == Rarity::Ascendant) return 10;
    return isHyperPetal(crown) ? 8 : 6;
}

// Permanent Hyper keeps the Eternal hull tier for armor and native mob stats.
inline constexpr Rarity pharaohCrownSummonStatsRarity(Rarity crown) {
    return crown == Rarity::PermanentHyper ? Rarity::Unique : pharaohCrownSummonRarity(petalGameplayRarity(crown));
}

enum class HyperTechnique {
    None, WideSight, QuickCharge, SwiftHeal, RescueReach,
    DefensiveWeb, RapidWeb, BroadPollen, DistantBait, LocalCompass,
    WingReach, MissileSpeed, MagicMissileRange, CarrotBank, SteadyPeas,
    PatientGrapes, StableBlueberry, BoneGuard, QuickRecall, LongRicochet,
    AttackSpread, CleanseBerry, CommandApex, CrownReach,
    CutterShove, EarlySummon, Existing, FastMecha, FastOrbit,
    ManaLeafRecovery, GhostSight, GuardAggro, GuardAir, GuardBasil, GuardDisc,
    GuardLentil, GuardLotus, GuardMagnet, GuardOverheal, GuardSpread,
    LongMeteor, LongShip, LongSponge, LongTotem, LongWax,
    ManaCotton, Material, MoonEase, NazarWard, OpenEye,
    Preserved, QuickDig, RootRecovery, SplitRecovery, StarfishWindow, SteeredBubble,
    TameOrbit, WideArc, WideBlast, WideMagicEye, WideMonstera, WideRadiation,
    WideRelic, WildNoHeal, WildPoisonWindow, WildShove, WildShred, WildSlow,
    YuccaEmergency,
    CapacitorRelease, CornCover, FangRecovery, JellyWake, PlankIntercept, RockBrace,
    SaltRetort, SawbladeNotch, StingerFocus, TomatoRipening,
    BasicRally, BeanSolo, BloodRecovery, BroccoliBurst, CodeParity,
    CactusThorns, CardLastStand, ClawFollowup, ClayThrow, CogwheelLock,
    CoinSweep, ChipTracking, CoralFragments, CottonPadding, CubeBracing,
    DeadLeafShelter, DiceFloor, DustWake, SingularityAnchor, TorchWildfire, AcidPoolBoost, GlassPhase, GlassPressure,
    GlitchJam, GoldenRecovery, HornetShot, ScriptCast, LaserPulse,
    LeafRecovery, LightRecovery, MagicCactusReserve, MagicNeedleReserve, PentagonShove,
    PokerOdds, RamRecovery, RiceCleanup, RubberGround, RubyEcho,
    SoilSettle, EvasionWake, TriangleStrike, WaspWeave, PowderRush,
};

struct HyperTechniqueInfo {
    std::string_view id;
    HyperTechnique technique;
    const char* english;
    const char* chinese;
    double amount;
    // Keep catalogued but inactive release techniques out of gameplay lookups.
    bool enabled = true;
};

inline constexpr HyperTechniqueInfo kAcidBombTechnique{"acid_bomb", HyperTechnique::AcidPoolBoost,
    "Acid pools from this bomb deal 20% more damage per second.",
    "该炸弹的酸池每秒伤害提高 20%。", 1.2};

inline constexpr HyperTechniqueInfo kHyperTechniques[] = {
    kAcidBombTechnique,
    {"air", HyperTechnique::GuardAir,
     "Defending reduces Air’s extra flower size by 12%.",
     "防御时，空气附加的花朵体积缩小 12%。", 0.88},
    {"amulet", HyperTechnique::GuardOverheal,
     "While defending, converts 5 more percentage points of overheal into shields.",
     "防御时，溢出治疗转护盾的比例提高 5 个百分点。", 0.05},
    {"ankh", HyperTechnique::Preserved,
     "If your flower is alive, breaking the Ankh teleports it to the break point. This does not revive it.",
     "花朵存活时，生命之符破碎会将花朵传送到破碎处。该效果不复活花朵。", 0},
    {"antennae", HyperTechnique::WideSight,
     "See 11 times the default width, up from 10 at Eternal.",
     "可见范围宽度为默认的 11 倍，永恒为 10 倍。", 0.0},
    {"bandage", HyperTechnique::Existing,
     "Hyper Bandage prolongs the existing Undead window.",
     "超凡绷带延长原有的亡灵时间。", 0},
    {"basic", HyperTechnique::BasicRally,
     "While defending, Basic takes 12% less contact recoil from wild mobs.",
     "防御时，基础花瓣承受的野怪接触反伤减少 12%。", 0.88},
    {"basil", HyperTechnique::GuardBasil,
     "Below 35% health, defending improves the basil healing bonus by up to 25%.",
     "防御且生命低于 35% 时，罗勒提供的治疗加成最多提高 25%。", 1.25},
    {"battery", HyperTechnique::WideArc,
     "Each discharge searches 25% farther for its next target.",
     "每次放电寻找下一个目标的距离增加 25%。", 1.25},
    {"bean", HyperTechnique::BeanSolo,
     "On attack, hits 25% harder against wild mobs no other player has damaged.",
     "主动攻击时，对尚未被其他玩家打伤的野怪造成额外 25% 伤害。", 1.25},
    {"beetle_egg", HyperTechnique::Existing,
     "Hyper escorts retain their wild body-impact protection.",
     "超凡孵化物保留对野怪体撞的专属防护。", 0},
    {"blood_sacrifice", HyperTechnique::Preserved,
     "Hyper Blood Sacrifice follows its separate acquisition and summoning rules.",
     "超凡血祭沿用独立的获取和召唤规则。", 0},
    {"blood_stinger", HyperTechnique::BloodRecovery,
     "Attacking while below 30% health recovers 2% of the actual wild-mob damage, capped at 0.5% max health once per second.",
     "攻击且生命低于 30% 时，吸收对野怪实际伤害的 2%，每秒最多触发一次，额外回复不超过自身最大生命的 0.5%。", 0.02},
    {"bomb", HyperTechnique::WideBlast,
     "The explosion covers 30% more radius at the same damage.",
     "炸弹爆炸半径增加 30%，单次伤害相同。", 1.3},
    {"bone", HyperTechnique::BoneGuard,
     "While defending, Bone uses 25% more armor against recoil from wild mob contact.",
     "防御时，骨头抵挡野怪体撞反伤的护甲效果提高 25%。", 1.25},
    {"broccoli", HyperTechnique::BroccoliBurst,
     "Breaks into a burst of seeds with 12% of its base contact damage within 80 units of the break.",
     "被打碎时，种子在破碎点周围 80 单位内迸发，对野怪造成基础接触伤害的 12%。", 0.12},
    {"bubble", HyperTechnique::SteeredBubble,
     "While moving, a pop steers slightly toward your movement.",
     "移动时，泡泡的冲刺略向移动方向偏转。", 0.2},
    {"bulb", HyperTechnique::GuardAggro,
     "Defending makes the bulb’s existing pull on wild mobs 25% stronger.",
     "防御时，灯泡原有的引怪增量提高 25%。", 1.25},
    {"bur", HyperTechnique::WildShred,
     "Armor shred lasts 20% longer against wild mobs.",
     "对野怪施加的破甲延长 20%。", 1.2},
    {"c++", HyperTechnique::CodeParity,
     "Defending with three distinct Hyper computer parts reduces its wild-mob contact recoil by 12%.",
     "装备至少三类超凡电脑部件并防御时，C++ 受到的野怪接触反伤减少 12%。", 0.88},
    {"cactus", HyperTechnique::CactusThorns,
     "While defending below half health, returns 8% of health lost to a wild body hit. Uses the stronger reflection if Salt also applies.",
     "防御且生命低于一半时，将野怪体撞造成实际掉血的 8% 返还。与盐的反伤取较强者。", 0.08},
    {"capacitor", HyperTechnique::CapacitorRelease,
     "Defending when contact ends early spreads the stored discharge 30% farther. A fully charged discharge is unchanged.",
     "防御时，提前脱离接触释放的未满电闪电范围扩大 30%，满电放电沿用原范围。", 1.3},
    {"card", HyperTechnique::CardLastStand,
     "While defending, takes 12% less wild physical projectile damage when the card is at or below half durability.",
     "防御且扑克牌耐久不超过一半时，野怪物理弹幕对它的伤害减少 12%。", 0.88},
    {"carrot", HyperTechnique::CarrotBank,
     "Bouncing shots travel 20% farther at their usual speed.",
     "反弹弹道的总射程增加 20%，弹速相同。", 1.20},
    {"champion_crown", HyperTechnique::CrownReach,
     "Hyper Basic loans reach allies 25% farther away.",
     "超凡基础花瓣可借给远 25% 的友方。", 1.25},
    {"claw", HyperTechnique::ClawFollowup,
     "On attack, wild targets at 75–80% health take 20% of Claw’s usual opening bonus.",
     "主动攻击时，对生命高于 75% 且不超过 80% 的野怪，额外造成原开场加成的 20%。", 0.2},
    {"clay", HyperTechnique::ClayThrow,
     "Attack throws one heavy clay shot up to 250 units. It hits wild mobs for 55% of base contact damage.",
     "攻击时投出一颗沉重黏土弹，射程 250 单位，对野怪造成基础接触伤害的 55%。", 0.55},
    {"clover", HyperTechnique::Existing,
     "Hyper Clover grants 1.15 Luck and has a 2.1 s base reload.",
     "超凡三叶草提供 1.15 幸运，基础装填 2.1 秒。", 0},
    {"cogwheel", HyperTechnique::CogwheelLock,
     "While defending, the ring pauses for 0.2 seconds every 2 seconds.",
     "防御时，花环每 2 秒暂停转动 0.2 秒。", 200},
    {"coin", HyperTechnique::CoinSweep,
     "A wild-mob finishing blow increases pickup range by 40 units for 4 seconds. Refreshes without stacking.",
     "用硬币击杀野怪后，拾取范围增加 40 单位，持续 4 秒。重复触发只刷新时间。", 40},
    {"compass", HyperTechnique::LocalCompass,
     "Points to the closest Hyper or Apex wild mob on the current map. Magnets do not affect its bearing.",
     "指向同一地图最近的超凡或 Apex 野怪，不受磁铁影响。", 0.0},
    {"computer_chip", HyperTechnique::ChipTracking,
     "With three distinct Hyper computer parts, expands Hyper Spaceship tracking range by 25%.",
     "装备至少三类超凡电脑部件时，超凡飞船的锁定半径提高 25%。", 1.25},
    {"coral", HyperTechnique::CoralFragments,
     "On breaking, scatters a 60-unit patch that slows wild mobs by up to 15% for a brief moment.",
     "被打碎时留下半径 60 单位的珊瑚碎片区，短暂让野怪减速最多 15%。", 0.85},
    {"corn", HyperTechnique::CornCover,
     "While defending, Corn itself takes 18% less physical damage from wild mob projectiles.",
     "防御时，玉米自身受到野怪弹幕的物理伤害降低 18%。", 0.82},
    {"corruption", HyperTechnique::Existing,
     "Corruption halves Bandage's Undead duration.",
     "腐化会使绷带续命时间减半。", 0},
    {"cotton", HyperTechnique::CottonPadding,
     "Defending reduces Cotton’s wear by 12% when it catches a wild physical hit for you.",
     "防御时，棉花替花朵吸收野怪物理伤害所损失的耐久减少 12%。", 0.88},
    {"cube", HyperTechnique::CubeBracing,
     "With four distinct Hyper computer parts, defending makes Cube take 10% less damage from wild physical projectiles.",
     "装备至少四类超凡电脑部件并防御时，立方体承受的野怪物理弹幕伤害减少 10%。", 0.9},
    {"cursor", HyperTechnique::CommandApex,
     "Your own Hyper summons can also follow your pointer.",
     "自己的超凡召唤物也能服从光标指挥。", 0},
    {"cutter", HyperTechnique::CutterShove,
     "Attacking body slams nudge wild mobs outward.",
     "主动攻击时，花朵的撞击会额外推开野怪。", 28},
    {"dahlia", HyperTechnique::SwiftHeal,
     "Healing petals fly back 25% more strongly when called in.",
     "触发治疗后，回身加速度提高 25%。", 1.25},
    {"dandelion", HyperTechnique::WildNoHeal,
     "Healing lock lasts 30% longer against wild mobs.",
     "对野怪施加的禁疗延长 30%。", 1.3},
    {"dark_mark", HyperTechnique::Existing,
     "The target can return immediately after transport.",
     "目标传送后可立即返回。", 0},
    {"dead_leaf", HyperTechnique::DeadLeafShelter,
     "While defending, worn Dead Leaf reduces wild recoil on your Hyper leaf-family petals by 10%.",
     "防御时，装备枯叶会让自身超凡叶、魔法叶、金叶和枯叶承受的野怪接触反伤减少 10%。", 0.9},
    {"dice", HyperTechnique::DiceFloor,
     "Non-critical contact hits on wild mobs deal 50% more damage.",
     "对野怪的非暴击接触伤害提高 50%。", 1.5},
    {"disc", HyperTechnique::GuardDisc,
     "While defending, takes 8% less remaining damage from wild body contact.",
     "防御时，野怪体撞造成的剩余伤害再降低 8%。", 0.92},
    {"domino", HyperTechnique::Existing,
     "Hyper Domino still rolls both ends independently, including blanks.",
     "超凡多米诺仍独立掷两端点数，允许空白。", 0},
    {"dust", HyperTechnique::DustWake,
     "While moving, contact slows an unslowed wild mob by up to 10% for 0.35 seconds.",
     "移动时，尘埃触碰未减速的野怪，使其减速最多 10%，持续 0.35 秒。", 0.9},
    {"egg", HyperTechnique::Existing,
     "Hyper escorts retain their wild body-impact protection.",
     "超凡孵化物保留对野怪体撞的专属防护。", 0},
    {"electric_web", HyperTechnique::RapidWeb,
     "Thrown electric webs deploy in 0.28 seconds.",
     "投掷电网时，布网时间缩短到 0.28 秒。", 0.28},
    {"fang", HyperTechnique::FangRecovery,
     "While defending below 40% health, bites on wild mobs heal 15% more, with the extra healing capped at 2% max health per bite.",
     "生命低于 40% 且防御时，咬中野怪的吸血提高 15%，每次额外回复最多为自身最大生命的 2%。", 0.15},
    {"faster", HyperTechnique::FastOrbit,
     "Attacking improves the petal’s existing spin bonus by 25%.",
     "攻击时，加速花瓣原有的转速加成提高 25%。", 1.25},
    {"fragment", HyperTechnique::Material,
     "Use 10 Eternal Fragments to contest Hyper Mjolnir. It can be claimed by another player.",
     "10 个永恒碎片争夺超凡雷神之锤，可被其他玩家夺取。", 0},
    {"glass", HyperTechnique::GlassPhase,
     "While defending, the delay between Glass hits on wild mobs is 10% shorter.",
     "防御时，玻璃命中野怪后的伤害间隔缩短 10%。", 0.9},
    {"glasss", HyperTechnique::GlassPressure,
     "While attacking, a hit on an already slowed wild mob has a 12% shorter recovery.",
     "主动攻击时，玻璃命中已减速野怪后的伤害间隔缩短 12%。", 0.88},
    {"glitch", HyperTechnique::GlitchJam,
     "While defending, Glitch is used only when a wild mob enters its 75-unit reach. Its field slows wild mobs by up to 20% for 0.8 seconds.",
     "防御且 75 单位内有野怪时才消耗故障花瓣，布下持续 0.8 秒的干扰区，野怪减速最多 20%。", 0.8},
    {"golden_leaf", HyperTechnique::GoldenRecovery,
     "When Golden Leaf breaks while defending, its own reload is 10% shorter.",
     "防御时金叶碎裂，自身装填时间缩短 10%。", 0.9},
    {"grapes", HyperTechnique::PatientGrapes,
     "Attacking venom shots travel 30% farther at their usual speed.",
     "攻击射击时，毒弹射程增加 30%，弹速相同。", 1.30},
    {"heavy", HyperTechnique::WildShove,
     "Defending pushes wild mobs 25% harder.",
     "防御时，击中野怪的击退提高 25%。", 1.25},
    {"honey", HyperTechnique::DistantBait,
     "Throws the lure 25% farther with the same flight time.",
     "投掷诱饵的距离增加 25%，飞行时间相同。", 1.25},
    {"hornet_missile", HyperTechnique::HornetShot,
     "Attack fires a straight needle up to 425 units, for 65% of base contact damage against wild mobs.",
     "攻击时发射直线黄蜂导弹，射程 425 单位，对野怪造成基础接触伤害的 65%。", 0.65},
    {"icosahedron", HyperTechnique::LongRicochet,
     "Finds ricochet targets 15% farther from the petal.",
     "弹射时，可寻找距离花瓣远 15% 的目标。", 1.15},
    {"iris", HyperTechnique::WildPoisonWindow,
     "Defending stretches wild-mob poison 20% longer at the same total dose.",
     "防御时，对野怪的毒伤在总量不变的前提下延长 20%。", 1.2},
    {"javascript", HyperTechnique::ScriptCast,
     "With three distinct Hyper computer parts, attack fires one script bolt up to 330 units for 45% base contact damage against wild mobs.",
     "装备至少三类超凡电脑部件后，攻击会发射一枚脚本弹，射程 330 单位，对野怪造成基础接触伤害的 45%。", 0.45},
    {"jelly", HyperTechnique::JellyWake,
     "While defending, Jelly slows a wild mob by up to 15% for 0.4 seconds if it survives and is not already slowed.",
     "防御时，果冻让撞到它后仍存活、且未被减速的野怪减速最多 15%，持续 0.4 秒。", 0.85},
    {"laser", HyperTechnique::LaserPulse,
     "Attack fires a brief straight pulse up to 390 units, for 45% base contact damage against wild mobs.",
     "攻击时放出一道短促直线脉冲，射程 390 单位，对野怪造成基础接触伤害的 45%。", 0.45},
    {"leaf", HyperTechnique::LeafRecovery,
     "Standing still with a neutral ring below half health shortens active wild-mob poison by 0.4 seconds once per 8 seconds.",
     "生命低于一半时，停步并放松花环，叶会缩短野怪中毒 0.4 秒，每 8 秒一次。", 400},
    {"lentil", HyperTechnique::GuardLentil,
     "Defending increases the existing attraction range by 25%.",
     "防御时，扁豆原有的牵引距离提高 25%。", 1.25},
    {"light", HyperTechnique::LightRecovery,
     "A broken Light grain reloads 8% sooner.",
     "光的一粒花瓣碎裂后，该粒装填缩短 8%。", 0.92},
    {"lightning", HyperTechnique::WideArc,
     "Lightning searches 30% farther for its next target.",
     "闪电寻找下一个目标的距离增加 30%。", 1.3},
    {"lotus", HyperTechnique::GuardLotus,
     "Defending shortens new poison from wild mobs by 10%.",
     "防御时，野怪新施加的中毒时间缩短 10%。", 0.9},
    {"magic_basil", HyperTechnique::ManaLeafRecovery,
     "While below half mana, this basil's passive mana recovery is 10% stronger.",
     "自身魔力低于一半时，这枚魔法罗勒的被动回蓝提高 10%。", 1.10},
    {"magic_bubble", HyperTechnique::SteeredBubble,
     "Dashes in the movement direction with 10% more push.",
     "沿移动方向冲刺，推力提高 10%。", 1.10},
    {"magic_cactus", HyperTechnique::MagicCactusReserve,
     "While defending below 25% mana, restores 0.4% of its own mana-capacity bonus each second.",
     "防御且魔力低于 25% 时，每秒回复魔法仙人掌自身提供的魔力上限的 0.4%。", 0.004},
    {"magic_cotton", HyperTechnique::ManaCotton,
     "While defending, each point of mana absorbs 25% more damage from wild mob body contact.",
     "防御时，每点法力可多吸收 25% 的野怪体撞伤害。", 1.25},
    {"magic_eye", HyperTechnique::WideMagicEye,
     "Detects targets and casts in a 25% larger radius.",
     "魔眼侦测与施法半径增加 25%。", 1.25},
    {"magic_leaf", HyperTechnique::ManaLeafRecovery,
     "While below half mana, this leaf's passive mana recovery is 25% stronger.",
     "自身魔力低于一半时，这片叶子的被动回蓝提高 25%。", 1.25},
    {"magic_missile", HyperTechnique::MagicMissileRange,
     "The charged shot flies 15% farther for the same mana.",
     "充能飞弹的射程增加 15%，魔耗相同。", 1.15},
    {"magic_peas", HyperTechnique::StableBlueberry,
     "Defensive shots fly 15% faster without changing their range.",
     "防御射击时，弹速提高 15%，射程相同。", 1.15},
    {"magic_stick", HyperTechnique::Existing,
     "Hyper improves Sandstorm strength within the existing summon cap.",
     "超凡提高沙暴召唤物强度，仍受现有数量上限限制。", 0},
    {"magic_stinger", HyperTechnique::MagicNeedleReserve,
     "Below half mana, Magic Stinger costs 10% less mana to grow back.",
     "魔力低于一半时，魔法刺针重生所需魔力减少 10%。", 0.9},
    {"magnet", HyperTechnique::GuardMagnet,
     "Defending gives the strongest Hyper Magnet 12% more pickup range.",
     "防御时，最强的超凡磁铁额外增加其拾取距离的 12%。", 0.12},
    {"mana_orb", HyperTechnique::QuickCharge,
     "After reloading, charges in 1 second instead of 1.5 and can refill any missing mana.",
     "重装后蓄力由 1.5 秒缩短至 1 秒，只要有魔力缺口就能补蓝。", 2.0 / 3.0},
    {"mecha_missile", HyperTechnique::FastMecha,
     "Straight shots fly 30% faster. Observer-guided shots keep their current speed.",
     "直射弹速提高 30%，机械触角引导的弹速保持原值。", 1.3},
    {"meteor", HyperTechnique::LongMeteor,
     "The placed meteor lasts up to 22 seconds.",
     "放下的陨石最多持续 22 秒。", 22},
    {"mimic", HyperTechnique::Existing,
     "Hyper copies need a Hyper source. The sawblade technique requires the original.",
     "拟态须复制超凡原件才可继承机制，锯片的新增机制仅限原件。", 0},
    {"missile", HyperTechnique::MissileSpeed,
     "Fires 20% faster in flight at the same maximum distance.",
     "弹速提高 20%，最大射程相同。", 1.20},
    {"mjolnir", HyperTechnique::Existing,
     "The hammer strikes wild mobs harder in melee, takes 65% less recoil from those hits, and has a 4-second base reload.",
     "雷神之锤接触野怪时雷击更强，承受的接触反伤降低 65%，基础装填为 4 秒。", 0},
    {"monstera", HyperTechnique::WideMonstera,
     "Defending heals one nearby wounded ally for up to 1% of their health each second.",
     "防御时，每秒为附近一名受伤的友方恢复最多 1% 最大生命。", 0.01},
    {"moon_rock", HyperTechnique::MoonEase,
     "Defending gently reels the moon toward the flower.",
     "防御时，月岩会缓慢向花朵收回。", 90},
    {"mysterious_powder", HyperTechnique::Existing,
     "The movement-speed bonuses from equipped slots add together.",
     "每个已装备栏位的移速加成相加。", 0},
    {"mysterious_relic", HyperTechnique::WideRelic,
     "Defending shares incoming damage only with Relic allies within 600 units.",
     "防御时，只与 600 单位内持有遗物的队友分摊受到的伤害。", 600},
    {"mysterious_stick", HyperTechnique::Existing,
     "Hyper improves Sandstorm strength within the existing summon cap.",
     "超凡提高沙暴召唤物强度，仍受现有数量上限限制。", 0},
    {"nazar_amulet", HyperTechnique::NazarWard,
     "Defending cuts one wild physical hit of at least 30% max HP by 60%, once per 30 seconds.",
     "防御时，可把一次达到最大生命 30% 的野怪物理伤害削减 60%，每 30 秒一次。", 0.6},
    {"observer", HyperTechnique::Existing,
     "The wider Hyper scope still supports the Mecha Missile lock-on.",
     "超凡机械触角进一步扩大视野，并保留机甲导弹锁定。", 0},
    {"orange", HyperTechnique::AttackSpread,
     "Attacking spreads the orange segments 30% wider.",
     "攻击时，橙子瓣间距扩大 30%。", 1.3},
    {"paranormal_goggles", HyperTechnique::GhostSight,
     "See and hit ghosts at this rarity or below. Visible width and height are about 23% smaller.",
     "可看见并攻击同品质或更低品质的幽灵。可见范围的宽和高各缩小约 23%。", 1.3},
    {"pearl", HyperTechnique::QuickRecall,
     "Recalls to the ring in 80% of the usual time.",
     "收回珍珠时，回环所需时间缩短 20%。", 0.80},
    {"peas", HyperTechnique::SteadyPeas,
     "Defensive shots keep their course while you move.",
     "防御射击时，弹道不随自身移动方向偏移。", 0.0},
    {"pentagon", HyperTechnique::PentagonShove,
     "While defending, hits push armored wild mobs 30% harder.",
     "防御时，对带护甲的野怪击退提高 30%。", 1.3},
    {"pharaoh_s_crown", HyperTechnique::Existing,
     "The strongest equipped crown determines the mummy beetles' tier and lifetime. Extra crowns do not increase their spawn rate.",
     "按已装备的最强王冠决定木乃伊甲虫的品质和存活时间。多戴王冠不会提高召唤频率。", 0},
    {"pincer", HyperTechnique::WildSlow,
     "Slow lasts 30% longer against wild mobs.",
     "对野怪施加的减速延长 30%。", 1.3},
    {"plank", HyperTechnique::PlankIntercept,
     "Defending raises Plank’s multiplier against wild physical projectiles from 20× to 22×.",
     "防御时，木板对野怪物理弹幕的伤害倍率由 20 倍提高到 22 倍。", 1.10},
    {"poker_chip", HyperTechnique::PokerOdds,
     "Below 25% of its own durability, gains 2 percentage points of evasion against wild physical hits.",
     "筹码自身耐久低于 25% 时，闪避野怪物理伤害的概率提高 2 个百分点。", 0.02},
    {"pollen", HyperTechnique::BroadPollen,
     "Defending spreads a 20% wider pollen cloud for the usual duration.",
     "防御布置的花粉半径增加 20%，持续时间相同。", 1.20},
    {"poo", HyperTechnique::GuardAggro,
     "Defending makes its existing wild-mob aggro reduction 25% stronger.",
     "防御时，便便原有的减仇恨量提高 25%。", 1.25},
    {"privet_berry", HyperTechnique::CleanseBerry,
     "While defending, the berry shortens poison by up to 1.25 seconds when at least one second remains.",
     "防御且中毒还剩至少 1 秒时，消耗果实，将中毒缩短最多 1.25 秒。", 1250},
    {"ram", HyperTechnique::RamRecovery,
     "Original RAM reloads 10% faster after breaking when three distinct Hyper computer parts are equipped.",
     "装备至少三类超凡电脑部件时，内存原件碎裂后的装填时间缩短 10%。", 0.9},
    {"rice", HyperTechnique::RiceCleanup,
     "While actively attacking, Rice deals 25% more damage to wild mobs below 25% health.",
     "主动攻击时，米饭对血量低于 25% 的野怪伤害提高 25%。", 1.25},
    {"rock", HyperTechnique::RockBrace,
     "While defending, Rock loses 15% less durability to recoil from hitting wild mobs.",
     "防御时，石头接触野怪造成的耐久反伤降低 15%。", 0.85},
    {"root", HyperTechnique::RootRecovery,
     "The first armor layer builds 20% faster while defending with no layers.",
     "防御且没有护甲层时，根的首层护甲积攒速度提高 20%。", 1.2},
    {"rose", HyperTechnique::QuickCharge,
     "Charges its heal 25% sooner after reloading.",
     "重装后治疗蓄力时间缩短 25%。", 0.75},
    {"rubber", HyperTechnique::RubberGround,
     "While defending, Rubber loses 15% less durability to wild lightning.",
     "防御时，橡胶承受野怪闪电损失的耐久减少 15%。", 0.85},
    {"ruby", HyperTechnique::RubyEcho,
     "Lightning against wild mobs below half health has a 25% larger repeat chance with the same repeat cap.",
     "闪电打中生命低于一半的野怪时，红宝石重击概率相对提高 25%，次数上限相同。", 1.25},
    {"salt", HyperTechnique::SaltRetort,
     "Defending reflects 10% more damage back to same-tier or stronger wild mobs on direct hits.",
     "防御时，受到同阶或更高阶野怪的直接伤害，返还的伤害提高 10%。", 1.10},
    {"sand", HyperTechnique::GuardSpread,
     "Defending spreads this clump 20% wider.",
     "防御时，沙粒簇间距扩大 20%。", 1.2},
    {"sawblade", HyperTechnique::SawbladeNotch,
     "On contact, an original Sawblade cuts 10% of a wild mob’s armor for 1 second if it is not already shredded.",
     "原件锯片接触命中时能削去尚未破甲的野怪 10% 护甲，持续 1 秒。", 0.10},
    {"shell", HyperTechnique::QuickCharge,
     "Charges its shield refill 25% sooner after reloading.",
     "重装后补盾蓄力时间缩短 25%。", 0.75},
    {"shovel", HyperTechnique::QuickDig,
     "Charges burrowing 15% sooner after reloading.",
     "装填完成后的潜地准备时间缩短 15%。", 0.85},
    {"soil", HyperTechnique::SoilSettle,
     "Defending while stationary reduces the extra flower size from Soil by 15%.",
     "停步防御时，土额外增加的花朵体积减少 15%。", 0.85},
    {"spaceship", HyperTechnique::LongShip,
     "The carrier flies 30% farther before landing.",
     "飞船的飞行距离增加 30%。", 1.3},
    {"splitter", HyperTechnique::SplitRecovery,
     "The shared switch reload is shortened by 8%.",
     "两半共同的切换装填缩短 8%。", 0.92},
    {"sponge", HyperTechnique::LongSponge,
     "Defending spreads newly caught damage over 30% more time.",
     "防御时，新接下的伤害分摊时间延长 30%。", 1.3},
    {"square", HyperTechnique::EarlySummon,
     "The first square arrives 10% earlier after this petal loads.",
     "本花瓣装填后，第一只方块的召唤准备缩短 10%。", 0.9},
    {"starfish", HyperTechnique::StarfishWindow,
     "Recovery starts below 80% health instead of 75%.",
     "海星的恢复阈值从 75% 提高到 80%。", 0.8},
    {"stinger", HyperTechnique::StingerFocus,
     "While attacking, the cluster tightens by 20% when its slot passes within 45° of your aim.",
     "攻击时，刺针簇转过瞄准方向的 45° 范围内时，簇间距收紧 20%。", 0.8},
    {"talisman_of_evasion", HyperTechnique::EvasionWake,
     "While defending, dodging a wild body hit slows the unslowed attacker by up to 10% for 0.45 seconds.",
     "防御时闪开野怪体撞，会令尚未减速的攻击者减速最多 10%，持续 0.45 秒。", 0.9},
    {"third_eye", HyperTechnique::OpenEye,
     "Extends the attack ring 25% farther while attacking.",
     "主动攻击时，第三只眼提供的额外攻击环距离提高 25%。", 1.25},
    {"timed_mjolnir", HyperTechnique::Material,
     "The temporary hammer is an Eternal item with its own timer.",
     "限时锤属于永恒，使用独立计时。", 0},
    {"tomato", HyperTechnique::TomatoRipening,
     "Once it has been out for 5 seconds, Tomato ripens one step ahead against wild mobs, with the same maximum.",
     "上场满 5 秒后，番茄对野怪提前获得一档成熟伤害，成熟上限相同。", 1000},
    {"torch", HyperTechnique::TorchWildfire,
     "Hyper Torch burn on wild mobs deals 20% more damage per second.",
     "超凡火把对野怪的燃烧每秒伤害提高 20%。", 1.2, false},
    {"totem", HyperTechnique::LongTotem,
     "The recovery earned by a kill lasts 11 seconds.",
     "击杀触发的图腾恢复持续 11 秒。", 11000},
    {"triangle", HyperTechnique::TriangleStrike,
     "With another Hyper Triangle on the active bar, this one hits wild mobs 25% harder on attack.",
     "主槽还有另一枚超凡三角时，这枚超凡三角主动攻击野怪的伤害提高 25%。", 1.25},
    {"uranium", HyperTechnique::WideRadiation,
     "Radiation reaches 25% farther at the same self-damage.",
     "辐射半径增加 25%，自伤规则相同。", 1.25},
    {"void_powder", HyperTechnique::PowderRush,
     "Hyper Powder increases its flat speed bonus by 25%.",
     "超凡粉末的固定移速加成提高 25%。", 1.25},
    {"void_singularity", HyperTechnique::SingularityAnchor,
     "Hyper Singularity cuts monster gravity fields to 15% instead of 33%.",
     "超凡奇点将怪物引力场强度降到 15%（永恒为 33%）。", 0.15, false},
    {"wasp_missile", HyperTechnique::WaspWeave,
     "Attack fires a weaving dart up to 350 units for 55% base contact damage against wild mobs.",
     "攻击时发射一枚摆动弹，射程 350 单位，对野怪造成基础接触伤害的 55%。", 0.55},
    {"wax", HyperTechnique::LongWax,
     "Deployed wax is placed 25% farther from the flower.",
     "布置蜂蜡时，落点比原来远 25%。", 1.25},
    {"web", HyperTechnique::DefensiveWeb,
     "Planting with defend spreads the web 15% wider.",
     "防御布网时，蛛网半径扩大 15%。", 1.15},
    {"wing", HyperTechnique::WingReach,
     "Attack lunges extend 20% farther beyond the ring.",
     "攻击时，冲出环外的距离增加 20%。", 1.20},
    {"yggdrasil", HyperTechnique::RescueReach,
     "Extends revival reach by 25%. The extra reach needs a clear path.",
     "复活距离增加 25%。额外距离需要无遮挡。", 1.25},
    {"yin_yang", HyperTechnique::TameOrbit,
     "Defending softens this petal’s reverse-spin contribution by 15%.",
     "防御时，阴阳的反向转动贡献减弱 15%。", 0.85},
    {"yucca", HyperTechnique::YuccaEmergency,
     "Below 30% health, restores a quarter of its usual healing with the ring neutral.",
     "生命低于 30% 时，中立姿态也能获得正常防御治疗量的四分之一。", 0.25},
};

static_assert([] {
    for (std::size_t i = 1; i < std::size(kHyperTechniques); ++i)
        if (!(kHyperTechniques[i - 1].id < kHyperTechniques[i].id)) return false;
    return true;
}(), "Hyper technique IDs must be sorted and unique for binary search");

inline constexpr HyperTechniqueInfo kApexTechniqueOverrides[] = {
    {"cursor", HyperTechnique::CommandApex,
     "Your own summons up to and including Apex follow your pointer.",
     "自己的 Apex 及以下召唤物都能服从光标指挥。", 0},
    {"observer", HyperTechnique::Existing,
     "See 9.4 times the default width while retaining Mecha Missile tracking.",
     "可见范围宽度为默认的 9.4 倍，机甲导弹仍可锁定目标。", 9.4},
    {"clover", HyperTechnique::Existing,
     "Grants 1.15 Luck and has a 2-second base reload.",
     "三叶草提供 1.15 幸运，基础装填时间为 2 秒。", 2000},
    {"antennae", HyperTechnique::WideSight,
     "See 11.2 times the default width.",
     "可见范围宽度为默认的 11.2 倍。", 11.2},
    {"paranormal_goggles", HyperTechnique::GhostSight,
     "See and hit ghosts at this rarity or below. Visible width and height are about 22% smaller.",
     "可看见并击中同阶及以下的幽灵，可见宽高各缩小约 22%。", 1.28},
    {"cogwheel", HyperTechnique::CogwheelLock,
     "While defending, the ring pauses for 0.25 seconds every 2 seconds.",
     "防御时，花环每 2 秒暂停转动 0.25 秒。", 250},
    {"glitch", HyperTechnique::GlitchJam,
     "While defending, Glitch is used only when a wild mob enters its 75-unit reach. Its field slows wild mobs by up to 22% for 0.8 seconds.",
     "防御且 75 单位内有野怪时才消耗故障花瓣，布下持续 0.8 秒的干扰区，野怪减速最多 22%。", 0.78},
    {"leaf", HyperTechnique::LeafRecovery,
     "Standing still with a neutral ring below half health shortens active wild-mob poison by 0.45 seconds once per 8 seconds.",
     "生命低于一半时，停步并放松花环，叶会缩短野怪中毒 0.45 秒，每 8 秒一次。", 450},
    {"meteor", HyperTechnique::LongMeteor,
     "The placed meteor lasts up to 23 seconds.",
     "放下的陨石最多持续 23 秒。", 23},
    {"mysterious_relic", HyperTechnique::WideRelic,
     "Defending shares incoming damage only with Relic allies within 630 units.",
     "防御时，只与 630 单位内持有遗物的队友分摊受到的伤害。", 630},
    {"privet_berry", HyperTechnique::CleanseBerry,
     "While defending, the berry shortens poison by up to 1.35 seconds when at least one second remains.",
     "防御且中毒还剩至少 1 秒时，消耗果实，将中毒缩短最多 1.35 秒。", 1350},
    {"splitter", HyperTechnique::SplitRecovery,
     "The shared switch reload is shortened by 10%.",
     "两半共同的切换装填缩短 10%。", 0.90},
    {"icosahedron", HyperTechnique::LongRicochet,
     "Finds ricochet targets 18% farther from the petal.",
     "弹射时，可寻找距离花瓣远 18% 的目标。", 1.18},
    {"acid_bomb", HyperTechnique::AcidPoolBoost,
     "Acid pools from this bomb deal 23% more damage per second.",
     "该炸弹的酸池每秒伤害提高 23%。", 1.23},
    {"bubble", HyperTechnique::SteeredBubble,
     "While moving, the pop turns through 24% of the angle toward your movement.",
     "移动时，泡泡冲刺方向向移动方向偏转两者夹角的 24%。", 0.24},
    {"cutter", HyperTechnique::CutterShove,
     "Attacking body slams add 31 units of knockback against wild mobs.",
     "主动攻击时，花朵体撞野怪额外提供 31 单位击退。", 31},
    {"moon_rock", HyperTechnique::MoonEase,
     "Defending reels the moon in at up to 96 units per second.",
     "防御时，月岩以最高每秒 96 单位的速度向花朵收回。", 96},
    {"poker_chip", HyperTechnique::PokerOdds,
     "Below 25% durability, gains 2.2 percentage points of evasion against wild physical hits.",
     "筹码耐久低于 25% 时，闪避野怪物理伤害的概率提高 2.2 个百分点。", 0.022},
    {"yucca", HyperTechnique::YuccaEmergency,
     "Below 30% health, the neutral ring restores 28% of this petal's defending heal.",
     "生命低于 30% 时，中立姿态获得丝兰正常防御治疗量的 28%。", 0.28},
    {"tomato", HyperTechnique::TomatoRipening,
     "After 5 seconds, hits on wild mobs use growth 1.25 seconds ahead, capped at normal full ripeness.",
     "出现 5 秒后，对野怪命中按提前 1.25 秒的成熟度结算，上限为正常完全成熟。", 1250},
    {"basil", HyperTechnique::GuardBasil,
     "Below 35% health, defending improves the basil healing bonus by up to 28%.",
     "防御且生命低于 35% 时，罗勒提供的治疗加成最多提高 28%。", 1.28},
    {"champion_crown", HyperTechnique::CrownReach,
     "Hyper Basic loans reach allies 28% farther away.",
     "超凡基础花瓣可借给远 28% 的友方。", 1.28},
    {"dice", HyperTechnique::DiceFloor,
     "Non-critical contact hits on wild mobs deal 53% more damage.",
     "对野怪的非暴击接触伤害提高 53%。", 1.53},
    {"fang", HyperTechnique::FangRecovery,
     "While defending below 40% health, bites on wild mobs heal 17% more, with the extra healing capped at 2% max health per bite.",
     "生命低于 40% 且防御时，咬中野怪的吸血提高 17%，每次额外回复最多为自身最大生命的 2%。", 0.17},
    {"faster", HyperTechnique::FastOrbit,
     "Attacking improves the petal’s existing spin bonus by 28%.",
     "攻击时，加速花瓣原有的转速加成提高 28%。", 1.28},
    {"jelly", HyperTechnique::JellyWake,
     "While defending, Jelly slows a wild mob by up to 17% for 0.4 seconds if it survives and is not already slowed.",
     "防御时，果冻让撞到它后仍存活、且未被减速的野怪减速最多 17%，持续 0.4 秒。", 0.83},
    {"lightning", HyperTechnique::WideArc,
     "Lightning searches 33% farther for its next target.",
     "闪电寻找下一个目标的距离增加 33%。", 1.33},
    {"magic_eye", HyperTechnique::WideMagicEye,
     "Detects targets and casts in a 28% larger radius.",
     "魔眼侦测与施法半径增加 28%。", 1.28},
    {"orange", HyperTechnique::AttackSpread,
     "Attacking spreads the orange segments 33% wider.",
     "攻击时，橙子瓣间距扩大 33%。", 1.33},
    {"poo", HyperTechnique::GuardAggro,
     "Defending makes its existing wild-mob aggro reduction 28% stronger.",
     "防御时，便便原有的减仇恨量提高 28%。", 1.28},
    {"ram", HyperTechnique::RamRecovery,
     "Original RAM reloads 12% faster after breaking when three distinct Hyper computer parts are equipped.",
     "装备至少三类超凡电脑部件时，内存原件碎裂后的装填时间缩短 12%。", 0.88},
    {"third_eye", HyperTechnique::OpenEye,
     "Extends the attack ring 28% farther while attacking.",
     "主动攻击时，第三只眼提供的额外攻击环距离提高 28%。", 1.28},
    {"yin_yang", HyperTechnique::TameOrbit,
     "Defending softens this petal’s reverse-spin contribution by 17%.",
     "防御时，阴阳的反向转动贡献减弱 17%。", 0.83},
    {"talisman_of_evasion", HyperTechnique::EvasionWake,
     "While defending, dodging a wild body hit slows the unslowed attacker by up to 12% for 0.45 seconds.",
     "防御时闪开野怪体撞，会令尚未减速的攻击者减速最多 12%，持续 0.45 秒。", 0.88},
    {"magic_bubble", HyperTechnique::SteeredBubble,
     "Dashes in the movement direction with 12% more push.",
     "沿移动方向冲刺，推力提高 12%。", 1.12},
    {"iris", HyperTechnique::WildPoisonWindow,
     "Defending stretches wild-mob poison 22% longer at the same total dose.",
     "防御时，对野怪的毒伤在总量不变的前提下延长 22%。", 1.22},
    {"computer_chip", HyperTechnique::ChipTracking,
     "With three distinct Hyper computer parts, expands Hyper Spaceship tracking range by 28%.",
     "装备至少三类超凡电脑部件时，超凡飞船的锁定半径提高 28%。", 1.28},
    {"salt", HyperTechnique::SaltRetort,
     "Defending reflects 12% more damage back to same-tier or stronger wild mobs on direct hits.",
     "防御时，受到同阶或更高阶野怪的直接伤害，返还的伤害提高 12%。", 1.12},
    {"capacitor", HyperTechnique::CapacitorRelease,
     "Defending when contact ends early spreads the stored discharge 33% farther. A fully charged discharge is unchanged.",
     "防御时，提前脱离接触释放的未满电闪电范围扩大 33%，满电放电沿用原范围。", 1.33},
    {"heavy", HyperTechnique::WildShove,
     "Defending pushes wild mobs 28% harder.",
     "防御时，击中野怪的击退提高 28%。", 1.28},
    {"lotus", HyperTechnique::GuardLotus,
     "Defending shortens new poison from wild mobs by 12%.",
     "防御时，野怪新施加的中毒时间缩短 12%。", 0.88},
    {"magic_basil", HyperTechnique::ManaLeafRecovery,
     "While below half mana, this basil's passive mana recovery is 12% stronger.",
     "自身魔力低于一半时，这枚魔法罗勒的被动回蓝提高 12%。", 1.12},
    {"magic_cactus", HyperTechnique::MagicCactusReserve,
     "While defending below 25% mana, restores 0.45% of its own mana-capacity bonus each second.",
     "防御且魔力低于 25% 时，每秒回复魔法仙人掌自身提供的魔力上限的 0.45%。", 0.0045},
    {"magic_leaf", HyperTechnique::ManaLeafRecovery,
     "While below half mana, this leaf's passive mana recovery is 28% stronger.",
     "自身魔力低于一半时，这片叶子的被动回蓝提高 28%。", 1.28},
    {"magic_stinger", HyperTechnique::MagicNeedleReserve,
     "Below half mana, Magic Stinger costs 12% less mana to grow back.",
     "魔力低于一半时，魔法刺针重生所需魔力减少 12%。", 0.88},
    {"magnet", HyperTechnique::GuardMagnet,
     "Defending gives the strongest Hyper Magnet 14% more pickup range.",
     "防御时，最强的超凡磁铁额外增加其拾取距离的 14%。", 0.14},
    {"mecha_missile", HyperTechnique::FastMecha,
     "Straight shots fly 33% faster. Observer-guided shots keep their current speed.",
     "直射弹速提高 33%，机械触角引导的弹速保持原值。", 1.33},
    {"monstera", HyperTechnique::WideMonstera,
     "Defending heals one nearby wounded ally for up to 1.1% of their health each second.",
     "防御时，每秒为附近一名受伤的友方恢复最多 1.1% 最大生命。", 0.011},
    {"ruby", HyperTechnique::RubyEcho,
     "Lightning against wild mobs below half health has a 28% larger repeat chance with the same repeat cap.",
     "闪电打中生命低于一半的野怪时，红宝石重击概率相对提高 28%，次数上限相同。", 1.28},
    {"sand", HyperTechnique::GuardSpread,
     "Defending spreads this clump 22% wider.",
     "防御时，沙粒簇间距扩大 22%。", 1.22},
    {"spaceship", HyperTechnique::LongShip,
     "The carrier flies 33% farther before landing.",
     "飞船的飞行距离增加 33%。", 1.33},
    {"sponge", HyperTechnique::LongSponge,
     "Defending spreads newly caught damage over 33% more time.",
     "防御时，新接下的伤害分摊时间延长 33%。", 1.33},
    {"square", HyperTechnique::EarlySummon,
     "The first square arrives 15% earlier after this petal loads.",
     "本花瓣装填后，第一只方块的召唤准备缩短 15%。", 0.85},
    {"starfish", HyperTechnique::StarfishWindow,
     "Recovery starts below 82% health instead of 75%.",
     "海星的恢复阈值从 75% 提高到 82%。", 0.82},
    {"wax", HyperTechnique::LongWax,
     "Deployed wax is placed 28% farther from the flower.",
     "布置蜂蜡时，落点比原来远 28%。", 1.28},
    {"golden_leaf", HyperTechnique::GoldenRecovery,
     "When Golden Leaf breaks while defending, its own reload is 12% shorter.",
     "防御时金叶碎裂，自身装填时间缩短 12%。", 0.88},
    {"light", HyperTechnique::LightRecovery,
     "A broken Light grain reloads 10% sooner.",
     "光的一粒花瓣碎裂后，该粒装填缩短 10%。", 0.90},
    {"pentagon", HyperTechnique::PentagonShove,
     "While defending, hits push armored wild mobs 33% harder.",
     "防御时，对带护甲的野怪击退提高 33%。", 1.33},
    {"glass", HyperTechnique::GlassPhase,
     "While defending, the delay between Glass hits on wild mobs is 12% shorter.",
     "防御时，玻璃命中野怪后的伤害间隔缩短 12%。", 0.88},
    {"glasss", HyperTechnique::GlassPressure,
     "While attacking, a hit on an already slowed wild mob has a 14% shorter recovery.",
     "主动攻击时，玻璃命中已减速野怪后的伤害间隔缩短 14%。", 0.86},
    {"rice", HyperTechnique::RiceCleanup,
     "While actively attacking, Rice deals 28% more damage to wild mobs below 25% health.",
     "主动攻击时，米饭对血量低于 25% 的野怪伤害提高 28%。", 1.28},
    {"triangle", HyperTechnique::TriangleStrike,
     "With another Hyper Triangle on the active bar, this one hits wild mobs 28% harder on attack.",
     "主槽还有另一枚超凡三角时，这枚超凡三角主动攻击野怪的伤害提高 28%。", 1.28},
    {"magic_cotton", HyperTechnique::ManaCotton,
     "While defending, each point of mana absorbs 28% more damage from wild mob body contact.",
     "防御时，每点法力可多吸收 28% 的野怪体撞伤害。", 1.28},
    {"pincer", HyperTechnique::WildSlow,
     "Slow lasts 35% longer against wild mobs.",
     "对野怪施加的减速延长 35%。", 1.35},
    {"dandelion", HyperTechnique::WildNoHeal,
     "Healing lock lasts 35% longer against wild mobs.",
     "对野怪施加的禁疗延长 35%。", 1.35},
    {"lentil", HyperTechnique::GuardLentil,
     "Defending increases the existing attraction range by 30%.",
     "防御时，扁豆原有的牵引距离提高 30%。", 1.30},
    {"clay", HyperTechnique::ClayThrow,
     "Attack throws one heavy clay shot up to 250 units. It hits wild mobs for 58% of base contact damage.",
     "攻击时投出一颗沉重黏土弹，射程 250 单位，对野怪造成基础接触伤害的 58%。", 0.58},
    {"hornet_missile", HyperTechnique::HornetShot,
     "Attack fires a straight needle up to 425 units, for 68% of base contact damage against wild mobs.",
     "攻击时发射直线黄蜂导弹，射程 425 单位，对野怪造成基础接触伤害的 68%。", 0.68},
    {"javascript", HyperTechnique::ScriptCast,
     "With three distinct Hyper computer parts, attack fires one script bolt up to 330 units for 48% base contact damage against wild mobs.",
     "装备至少三类超凡电脑部件后，攻击会发射一枚脚本弹，射程 330 单位，对野怪造成基础接触伤害的 48%。", 0.48},
    {"laser", HyperTechnique::LaserPulse,
     "Attack fires a brief straight pulse up to 390 units, for 48% base contact damage against wild mobs.",
     "攻击时放出一道短促直线脉冲，射程 390 单位，对野怪造成基础接触伤害的 48%。", 0.48},
    {"wasp_missile", HyperTechnique::WaspWeave,
     "Attack fires a weaving dart up to 350 units for 58% base contact damage against wild mobs.",
     "攻击时发射一枚摆动弹，射程 350 单位，对野怪造成基础接触伤害的 58%。", 0.58},
    {"blood_stinger", HyperTechnique::BloodRecovery,
     "Attacking while below 30% health recovers 2.2% of the actual wild-mob damage, capped at 0.5% max health once per second.",
     "攻击且生命低于 30% 时，吸收对野怪实际伤害的 2.2%，每秒最多触发一次，额外回复不超过自身最大生命的 0.5%。", 0.022},
    {"broccoli", HyperTechnique::BroccoliBurst,
     "Breaks into a burst of seeds with 13% of its base contact damage within 80 units of the break.",
     "被打碎时，种子在破碎点周围 80 单位内迸发，对野怪造成基础接触伤害的 13%。", 0.13},
    {"bur", HyperTechnique::WildShred,
     "Armor shred lasts 25% longer against wild mobs.",
     "对野怪施加的破甲延长 25%。", 1.25},
    {"cactus", HyperTechnique::CactusThorns,
     "While defending below half health, returns 9% of health lost to a wild body hit. Uses the stronger reflection if Salt also applies.",
     "防御且生命低于一半时，将野怪体撞造成实际掉血的 9% 返还。与盐的反伤取较强者。", 0.09},
    {"claw", HyperTechnique::ClawFollowup,
     "On attack, wild targets at 75–80% health take 23% of Claw’s usual opening bonus.",
     "主动攻击时，对生命高于 75% 且不超过 80% 的野怪，额外造成原开场加成的 23%。", 0.23},
    {"corn", HyperTechnique::CornCover,
     "While defending, Corn itself takes 20% less physical damage from wild mob projectiles.",
     "防御时，玉米自身受到野怪弹幕的物理伤害降低 20%。", 0.80},
    {"plank", HyperTechnique::PlankIntercept,
     "Defending raises Plank’s multiplier against wild physical projectiles from 20× to 23×.",
     "防御时，木板对野怪物理弹幕的伤害倍率由 20 倍提高到 23 倍。", 1.15},
    {"rock", HyperTechnique::RockBrace,
     "While defending, Rock loses 17% less durability to recoil from hitting wild mobs.",
     "防御时，石头接触野怪造成的耐久反伤降低 17%。", 0.83},
    {"rubber", HyperTechnique::RubberGround,
     "While defending, Rubber loses 18% less durability to wild lightning.",
     "防御时，橡胶承受野怪闪电损失的耐久减少 18%。", 0.82},
    {"sawblade", HyperTechnique::SawbladeNotch,
     "On contact, an original Sawblade cuts 11% of a wild mob’s armor for 1 second if it is not already shredded.",
     "原件锯片接触命中时能削去尚未破甲的野怪 11% 护甲，持续 1 秒。", 0.11},
    {"soil", HyperTechnique::SoilSettle,
     "Defending while stationary reduces the extra flower size from Soil by 17%.",
     "停步防御时，土额外增加的花朵体积减少 17%。", 0.83},
    {"stinger", HyperTechnique::StingerFocus,
     "While attacking, the cluster tightens by 23% when its slot passes within 45° of your aim.",
     "攻击时，刺针簇转过瞄准方向的 45° 范围内时，簇间距收紧 23%。", 0.77},
    {"air", HyperTechnique::GuardAir,
     "Defending reduces Air’s extra flower size by 14%.",
     "防御时，空气附加的花朵体积缩小 14%。", 0.86},
    {"basic", HyperTechnique::BasicRally,
     "While defending, Basic takes 14% less contact recoil from wild mobs.",
     "防御时，基础花瓣承受的野怪接触反伤减少 14%。", 0.86},
    {"c++", HyperTechnique::CodeParity,
     "Defending with three distinct Hyper computer parts reduces its wild-mob contact recoil by 15%.",
     "装备至少三类超凡电脑部件并防御时，C++ 受到的野怪接触反伤减少 15%。", 0.85},
    {"card", HyperTechnique::CardLastStand,
     "While defending, takes 15% less wild physical projectile damage when the card is at or below half durability.",
     "防御且扑克牌耐久不超过一半时，野怪物理弹幕对它的伤害减少 15%。", 0.85},
    {"cube", HyperTechnique::CubeBracing,
     "With four distinct Hyper computer parts, defending makes Cube take 13% less damage from wild physical projectiles.",
     "装备至少四类超凡电脑部件并防御时，立方体承受的野怪物理弹幕伤害减少 13%。", 0.87},
    {"dead_leaf", HyperTechnique::DeadLeafShelter,
     "While defending, worn Dead Leaf reduces wild recoil on your Hyper leaf-family petals by 12%.",
     "防御时，装备枯叶会让自身超凡叶、魔法叶、金叶和枯叶承受的野怪接触反伤减少 12%。", 0.88},
    {"disc", HyperTechnique::GuardDisc,
     "While defending, takes 9% less remaining damage from wild body contact.",
     "防御时，野怪体撞造成的剩余伤害再降低 9%。", 0.91},
    {"coral", HyperTechnique::CoralFragments,
     "On breaking, scatters a 60-unit patch that slows wild mobs by up to 17% for a brief moment.",
     "被打碎时留下半径 60 单位的珊瑚碎片区，短暂让野怪减速最多 17%。", 0.83},
    {"dust", HyperTechnique::DustWake,
     "While moving, contact slows an unslowed wild mob by up to 12% for 0.35 seconds.",
     "移动时，尘埃触碰未减速的野怪，使其减速最多 12%，持续 0.35 秒。", 0.88},
    {"amulet", HyperTechnique::GuardOverheal,
     "While defending, converts 6 more percentage points of overheal into shields.",
     "防御时，溢出治疗转护盾的比例提高 6 个百分点。", 0.06},
    {"pearl", HyperTechnique::QuickRecall,
     "Returns to normal ring movement after 0.20 seconds.",
     "收回珍珠后，滑行 0.20 秒即恢复正常环绕。", 2.0 / 3.0},
    {"yggdrasil", HyperTechnique::RescueReach,
     "Extends revival reach by 30%. The extra reach needs a clear path.",
     "复活距离增加 30%。额外距离需要无遮挡。", 1.30},
    {"carrot", HyperTechnique::CarrotBank,
     "Bouncing shots travel 23% farther at their usual speed.",
     "反弹弹道的总射程增加 23%，弹速相同。", 1.23},
    {"grapes", HyperTechnique::PatientGrapes,
     "Attacking venom shots travel 32% farther at their usual speed.",
     "攻击射击时，毒弹射程增加 32%，弹速相同。", 1.32},
    {"magic_peas", HyperTechnique::StableBlueberry,
     "Defensive shots fly 18% faster without changing their range.",
     "防御射击时，弹速提高 18%，射程相同。", 1.18},
    {"wing", HyperTechnique::WingReach,
     "Attack lunges extend 23% farther beyond the ring.",
     "攻击时，冲出环外的距离增加 23%。", 1.23},
    {"dahlia", HyperTechnique::SwiftHeal,
     "Healing petals fly back 30% more strongly when called in.",
     "触发治疗后，回身加速度提高 30%。", 1.30},
    {"bomb", HyperTechnique::WideBlast,
     "The explosion covers 33% more radius at the same damage.",
     "炸弹爆炸半径增加 33%，单次伤害相同。", 1.33},
    {"electric_web", HyperTechnique::RapidWeb,
     "Thrown electric webs deploy in 0.26 seconds.",
     "投掷电网时，布网时间缩短到 0.26 秒。", 0.26},
    {"magic_missile", HyperTechnique::MagicMissileRange,
     "The charged shot flies 18% farther for the same mana.",
     "充能飞弹的射程增加 18%，魔耗相同。", 1.18},
    {"missile", HyperTechnique::MissileSpeed,
     "Fires 24% faster in flight at the same maximum distance.",
     "弹速提高 24%，最大射程相同。", 1.24},
    {"web", HyperTechnique::DefensiveWeb,
     "Planting with defend spreads the web 18% wider.",
     "防御布网时，蛛网半径扩大 18%。", 1.18},
    {"honey", HyperTechnique::DistantBait,
     "Throws the lure 30% farther with the same flight time.",
     "投掷诱饵的距离增加 30%，飞行时间相同。", 1.30},
    {"pollen", HyperTechnique::BroadPollen,
     "Defending increases the cloud radius by 22% for the usual duration.",
     "防御布置的花粉半径增加 22%，持续时间相同。", 1.22},
    {"shovel", HyperTechnique::QuickDig,
     "Charges burrowing 18% sooner after reloading.",
     "装填完成后的潜地准备时间缩短 18%。", 0.82},
    {"totem", HyperTechnique::LongTotem,
     "The recovery earned by a kill lasts 11.5 seconds.",
     "击杀触发的图腾恢复持续 11.5 秒。", 11500},
    {"coin", HyperTechnique::CoinSweep,
     "A wild-mob finishing blow adds 45 units of pickup range for 4 seconds. Each trigger replaces the previous bonus.",
     "用硬币击杀野怪后，拾取范围增加 45 单位，持续 4 秒。重复触发按本次硬币刷新。", 45},
    {"cotton", HyperTechnique::CottonPadding,
     "Defending reduces Cotton's wear by 15% when it catches a wild physical hit for you.",
     "防御时，棉花替花朵吸收野怪物理伤害所损失的耐久减少 15%。", 0.85},
    {"nazar_amulet", HyperTechnique::NazarWard,
     "Defending cuts one wild physical hit of at least 30% max HP by 62%, once per 30 seconds.",
     "防御时，可把一次达到最大生命 30% 的野怪物理伤害削减 62%，每 30 秒一次。", 0.62},
    {"battery", HyperTechnique::WideArc,
     "Each discharge searches 30% farther for its next target.",
     "每次放电寻找下一个目标的距离增加 30%。", 1.30},
    {"bean", HyperTechnique::BeanSolo,
     "On attack, hits 28% harder against wild mobs no other player has damaged.",
     "主动攻击时，对尚未被其他玩家打伤的野怪造成额外 28% 伤害。", 1.28},
    {"bulb", HyperTechnique::GuardAggro,
     "Defending makes the bulb's existing pull on wild mobs 30% stronger.",
     "防御时，灯泡原有的引怪增量提高 30%。", 1.30},
    {"bone", HyperTechnique::BoneGuard,
     "While defending, Bone uses 30% more armor against recoil from wild mob contact.",
     "防御时，骨头抵挡野怪体撞反伤的护甲效果提高 30%。", 1.30},
    {"mana_orb", HyperTechnique::QuickCharge,
     "After reloading, charges in 0.9 seconds instead of 1.5 and can refill any missing mana.",
     "重装后蓄力由 1.5 秒缩短至 0.9 秒，只要有魔力缺口就能补蓝。", 0.60},
    {"root", HyperTechnique::RootRecovery,
     "The first armor layer builds 25% faster while defending with no layers.",
     "防御且没有护甲层时，根的首层护甲积攒速度提高 25%。", 1.25},
    {"rose", HyperTechnique::QuickCharge,
     "Charges its heal 30% sooner after reloading.",
     "重装后治疗蓄力时间缩短 30%。", 0.70},
    {"shell", HyperTechnique::QuickCharge,
     "Charges its shield refill 30% sooner after reloading.",
     "重装后补盾蓄力时间缩短 30%。", 0.70},
};

inline constexpr HyperTechniqueInfo kUniqueTechniqueOverrides[] = {
    {"cursor", HyperTechnique::CommandApex,
     "Your own summons up to and including Unique follow your pointer.",
     "自己的唯一及以下召唤物都能服从光标指挥。", 0},
    {"antennae", HyperTechnique::WideSight, "See 11.6 times the default width.", "可见宽度提高到默认的 11.6 倍。", 11.6},
    {"observer", HyperTechnique::Existing, "See 10 times the default width.", "可见宽度提高到默认的 10 倍。", 10.0},
    {"paranormal_goggles", HyperTechnique::GhostSight, "Lose only 10% of your view.", "视野损失减至 10%。", 1.0 / 0.90},
    {"magic_bubble", HyperTechnique::SteeredBubble, "Dash with 20% more push.", "定向冲刺推力提高 20%。", 1.20},
    {"magic_eye", HyperTechnique::WideMagicEye, "Lightning searches 40% farther.", "闪电索敌范围增加 40%。", 1.40},
    {"third_eye", HyperTechnique::OpenEye, "Attacking extends the bonus reach by 35%.", "攻击时额外攻击距离提高 35%。", 1.35},
    {"shovel", HyperTechnique::QuickDig, "Burrow charge time is 30% shorter.", "潜地准备时间缩短 30%。", 0.70},
    {"magic_shovel", HyperTechnique::QuickDig, "Burrow charge time is 20% shorter.", "潜地准备时间缩短 20%。", 0.80},
    {"nazar_amulet", HyperTechnique::NazarWard,
     "Defending cuts one wild physical hit of at least 30% max HP by 68%, once per 30 seconds.",
     "防御时将一次达到最大生命 30% 的野怪物理伤害削减 68%，每 30 秒一次。", 0.68},
};

inline const HyperTechniqueInfo* hyperTechniqueInfo(std::string_view id, Rarity rarity,
                                                     bool copiedFromOtherTier = false) {
    if (!isHyperPetal(rarity) || copiedFromOtherTier) return nullptr;
    if (rarity == Rarity::Zenith) {
        for (const auto& unique : kUniqueTechniqueOverrides)
            if (unique.id == id) return &unique;
    }
    if (id == "magic_pearl") id = "pearl";
    if (id == "arctic_stick") id = "mysterious_stick";
    const auto* end = kHyperTechniques + sizeof(kHyperTechniques) / sizeof(*kHyperTechniques);
    const auto* entry = std::lower_bound(kHyperTechniques, end, id,
        [](const HyperTechniqueInfo& info, std::string_view key) { return info.id < key; });
    if (entry == end || entry->id != id || !entry->enabled) return nullptr;
    if (petalGameplayRarity(rarity) == Rarity::Ascendant) {
        for (const auto& apex : kApexTechniqueOverrides)
            if (apex.id == id) return &apex;
    }
    return entry;
}

inline HyperTechnique hyperTechnique(std::string_view id, Rarity rarity, bool copiedFromOtherTier) {
    const auto* info = hyperTechniqueInfo(id, rarity, copiedFromOtherTier);
    return info ? info->technique : HyperTechnique::None;
}

inline double hyperAmount(const HyperTechniqueInfo* info, HyperTechnique technique, double fallback = 1.0) {
    return info && info->technique == technique ? info->amount : fallback;
}

inline double voidPowderFlatSpeed(Rarity rarity) {
    constexpr std::array<double, kLadderRarityCount> speed{
        25, 50, 100, 200, 400, 800, 1600, 3200, 6400, 12800};
    return speed[ladderIndex(rarity)] *
        hyperAmount(hyperTechniqueInfo("void_powder", rarity), HyperTechnique::PowderRush) *
        (petalGameplayRarity(rarity) == Rarity::Ascendant ? 1.10 : 1.0);
}

inline const char* hyperMysteryHint(HyperTechnique technique, bool chinese) {
    switch (technique) {
        case HyperTechnique::BoneGuard:
            return chinese ? "收起花环，用骨头接住野怪的体撞，留意这一击挡下多少。"
                           : "Brace and let Bone take recoil from a wild mob, then watch how much it blocks.";
        case HyperTechnique::GuardSpread:
        case HyperTechnique::GuardAir:
        case HyperTechnique::GuardDisc:
        case HyperTechnique::RootRecovery:
            return chinese ? "收紧阵线时，仔细观察花朵身边。" : "Watch what happens close to the flower when you brace.";
        case HyperTechnique::AttackSpread:
        case HyperTechnique::WingReach:
        case HyperTechnique::OpenEye:
        case HyperTechnique::CutterShove:
            return chinese ? "把花环推出去，留意第一段交锋。" : "Send the ring outward and watch the first clash.";
        case HyperTechnique::SteeredBubble:
        case HyperTechnique::MoonEase:
        case HyperTechnique::QuickRecall:
            return chinese ? "试着走动，再改变手上的姿态。" : "Try moving, then change your stance.";
        case HyperTechnique::TameOrbit:
        case HyperTechnique::FastOrbit:
            return chinese ? "换个出手节奏，留意花环的走位。" : "Change your timing and watch how the ring moves.";
        case HyperTechnique::QuickCharge:
        case HyperTechnique::StarfishWindow:
        case HyperTechnique::GuardBasil:
        case HyperTechnique::ManaLeafRecovery:
        case HyperTechnique::NazarWard:
        case HyperTechnique::ManaCotton:
            return chinese ? "资源见底或危险逼近时，再看它会做什么。" : "Watch for its response when you are low or in danger.";
        case HyperTechnique::RescueReach:
        case HyperTechnique::WideMonstera:
        case HyperTechnique::CrownReach:
        case HyperTechnique::WideRelic:
        case HyperTechnique::CommandApex:
            return chinese ? "队友或召唤物在附近时，试着拉开一点距离。" : "With allies or summons nearby, try leaving a little room.";
        case HyperTechnique::DefensiveWeb:
        case HyperTechnique::RapidWeb:
        case HyperTechnique::BroadPollen:
        case HyperTechnique::DistantBait:
        case HyperTechnique::LongMeteor:
        case HyperTechnique::LongWax:
            return chinese ? "先挑好落点，再用地形限制敌人。" : "Choose where it lands and use the ground to restrict enemies.";
        case HyperTechnique::WideSight:
        case HyperTechnique::GhostSight:
        case HyperTechnique::LocalCompass:
            return chinese ? "看向原本视野之外的目标。" : "Look for what used to lie outside your view.";
        case HyperTechnique::Material:
        case HyperTechnique::Preserved:
            return chinese ? "先查看它在泰坦处或掉落图鉴里的来历。" : "Check its origin at the Titan or in the drop gallery.";
        case HyperTechnique::MissileSpeed:
        case HyperTechnique::MagicMissileRange:
        case HyperTechnique::CarrotBank:
        case HyperTechnique::SteadyPeas:
        case HyperTechnique::PatientGrapes:
        case HyperTechnique::StableBlueberry:
        case HyperTechnique::FastMecha:
        case HyperTechnique::LongShip:
            return chinese ? "换个开火距离，观察弹道何时到达。" : "Fire from a different distance and watch when the shot arrives.";
        case HyperTechnique::RockBrace:
            return chinese ? "让石头替你迎接撞来的野怪。" : "Let the rock meet a charging mob.";
        case HyperTechnique::CornCover:
        case HyperTechnique::PlankIntercept:
            return chinese ? "弹幕来时先收环，试着用这一格挡住它。" : "Pull the ring in and put this slot between you and an incoming shot.";
        case HyperTechnique::StingerFocus:
            return chinese ? "盯紧瞄准线，等针尖转到你想打的方向。" : "Watch your aim line and wait for the needles to come around.";
        case HyperTechnique::FangRecovery:
            return chinese ? "生命告急时，留意贴身咬中的那一口。" : "When health is low, watch what one close bite gives back.";
        case HyperTechnique::JellyWake:
            return chinese ? "被它弹开后，野怪会慢一拍。" : "After the shove, watch the mob’s next step.";
        case HyperTechnique::SawbladeNotch:
            return chinese ? "等带甲的野怪贴上来，再顺着锯痕进攻。" : "Let an armored mob approach, then follow the cut.";
        case HyperTechnique::SaltRetort:
            return chinese ? "对手越危险，越值得收环等它先出手。" : "Against a dangerous mob, brace and let it strike first.";
        case HyperTechnique::CapacitorRelease:
            return chinese ? "电未蓄满便拉开距离，看看火花能跳多远。" : "Break contact before the charge fills and watch how far the sparks go.";
        case HyperTechnique::TomatoRipening:
            return chinese ? "先把果实护在环上，等它变熟再靠近野怪。" : "Keep the fruit on the ring a little longer before fighting.";
        case HyperTechnique::BasicRally:
            return chinese ? "面对野怪时收起花环，留意基础花瓣的耐久。" : "Draw in the ring against wild mobs to protect Basic from recoil.";
        case HyperTechnique::BeanSolo:
            return chinese ? "试着独自接下一场战斗。" : "Try taking on a fresh opponent by yourself.";
        case HyperTechnique::BloodRecovery:
            return chinese ? "重伤时，刺入野怪的一针会带回一点生命。" : "At low health, see what the needle brings back from a hit.";
        case HyperTechnique::BroccoliBurst:
            return chinese ? "离野怪近一点，留意破碎时的种子。" : "Stay close to the mob and watch the seeds when Broccoli breaks.";
        case HyperTechnique::CodeParity:
            return chinese ? "组齐部件，再用它迎接撞来的野怪。" : "Complete the kit before bracing for a charging mob.";
        case HyperTechnique::CactusThorns:
            return chinese ? "危险时收环，看看谁先碰上尖刺。" : "Draw in the ring under pressure and see who touches the thorns first.";
        case HyperTechnique::CardLastStand:
            return chinese ? "留意半损的牌还能接下多少弹幕。" : "Watch how much fire a battered card can still take.";
        case HyperTechnique::ClawFollowup:
            return chinese ? "第一爪过后，再追一爪。" : "After the first scratch, go in for another.";
        case HyperTechnique::ClayThrow:
            return chinese ? "别贴得太近，沉重的弹丸需要一点飞行空间。" : "Give the heavy clay ball a little room to fly.";
        case HyperTechnique::CogwheelLock:
            return chinese ? "收环数一下齿轮停顿的节拍。" : "Draw in the ring and count the pause between turns.";
        case HyperTechnique::CoinSweep:
            return chinese ? "最后一击之后，留意地上的掉落。" : "After the finishing blow, watch the loot on the ground.";
        case HyperTechnique::ChipTracking:
            return chinese ? "飞船和芯片一起装，试试锁定更远的目标。" : "Equip a ship and a chip together, then try locking on from farther away.";
        case HyperTechnique::CoralFragments:
            return chinese ? "碎掉的珊瑚也能拖慢追兵。" : "Even broken coral can make pursuers slow down.";
        case HyperTechnique::CottonPadding:
            return chinese ? "收环后让棉花替你接住一击。" : "Draw in the ring and let Cotton catch the next hit.";
        case HyperTechnique::CubeBracing:
            return chinese ? "组装成套，再把这一面朝向弹幕。" : "Complete the kit, then turn this side toward incoming fire.";
        case HyperTechnique::DeadLeafShelter:
            return chinese ? "和其他叶片一起装备，防御时看谁留得更久。" : "Equip it beside other leaves and see which ones last longer when you guard.";
        case HyperTechnique::AcidPoolBoost:
            return chinese ? "酸池伤害独立于炸弹的接触伤害。" : "Pool damage is separate from the bomb's contact damage.";
        case HyperTechnique::TorchWildfire:
        case HyperTechnique::SingularityAnchor:
        case HyperTechnique::DiceFloor:
            return chinese ? "即使没掷出大奖，打野怪也有更高的底注。" : "Even a bad roll pays better against wild mobs.";
        case HyperTechnique::DustWake:
            return chinese ? "跑动起来，观察追兵穿过尘埃的一瞬。" : "Keep moving and watch what happens when pursuers cross the dust.";
        case HyperTechnique::PowderRush:
            return chinese ? "多装备一枚虚空粉末，试试叠加后的跑速。" : "Equip a second Void Powder to feel the stacked boost.";
        case HyperTechnique::GlassPhase:
            return chinese ? "把玻璃留在近处，看它穿过怪物时的节奏。" : "Keep the glass close and watch its rhythm as it passes through a mob.";
        case HyperTechnique::GlassPressure:
            return chinese ? "先拖慢目标，再让玻璃穿过去。" : "Slow the target first, then let the glass pass through.";
        case HyperTechnique::GlitchJam:
            return chinese ? "靠近野怪收起花环，再观察脚下。" : "Draw in the ring near a mob and watch the ground.";
        case HyperTechnique::GoldenRecovery:
            return chinese ? "守住这片金叶，留意它什么时候回环。" : "Guard the golden leaf and see when it comes back to the ring.";
        case HyperTechnique::HornetShot:
            return chinese ? "等针尖转到目标方向，再直线发射。" : "Wait for the point to line up with the target before you fire.";
        case HyperTechnique::ScriptCast:
            return chinese ? "程序齐备后，攻击键会执行新的指令。" : "With the kit assembled, the attack key runs a new command.";
        case HyperTechnique::LaserPulse:
            return chinese ? "等花瓣和目标排成一线。" : "Wait for the petal and target to line up.";
        case HyperTechnique::LeafRecovery:
            return chinese ? "先停下来，让花环松一口气。" : "Stop moving and give the ring a moment to rest.";
        case HyperTechnique::LightRecovery:
            return chinese ? "留意最先熄灭的那粒光。" : "Watch the first point of light that goes out.";
        case HyperTechnique::MagicCactusReserve:
            return chinese ? "蓝条快空时，收起花环再观察。" : "When the mana bar is nearly empty, draw in the ring.";
        case HyperTechnique::MagicNeedleReserve:
            return chinese ? "剩一小格魔力时，再等针尖回来。" : "Let the needle come back while you are running low on mana.";
        case HyperTechnique::PentagonShove:
            return chinese ? "把五个角留给带甲的对手。" : "Save those five corners for an armored opponent.";
        case HyperTechnique::PokerOdds:
            return chinese ? "只剩最后一点耐久时再看赔率。" : "Check the odds when the chip is almost out of durability.";
        case HyperTechnique::RamRecovery:
            return chinese ? "组装成套，观察内存原件重启。" : "Complete the kit and watch the memory reboot.";
        case HyperTechnique::RiceCleanup:
            return chinese ? "盯住快见底的血条，米饭擅长收尾。" : "Watch for a nearly empty health bar. Rice is quick to finish.";
        case HyperTechnique::RubberGround:
            return chinese ? "迎着闪电收环，听它接地的那一声。" : "Draw in the ring against lightning and listen for it to ground.";
        case HyperTechnique::RubyEcho:
            return chinese ? "野怪血条过半之后，再数闪电回响。" : "When the mob is below half health, count the lightning echoes.";
        case HyperTechnique::SoilSettle:
            return chinese ? "扎稳脚跟，观察土收紧花身。" : "Plant your feet and watch the soil settle around the flower.";
        case HyperTechnique::EvasionWake:
            return chinese ? "收环躲开体撞后，看追兵的下一步。" : "Guard through a charge and watch the pursuer's next step.";
        case HyperTechnique::TriangleStrike:
            return chinese ? "两枚同阶三角一起出击，留意叠装的变化。" : "Attack with two Hyper Triangles and see how they work together.";
        case HyperTechnique::WaspWeave:
            return chinese ? "绕一点角度，让摆动的毒针自己接近目标。" : "Aim a little off center and let the dart weave toward the target.";
        default:
            return chinese ? "先看它原有的用途，再试一次最适合它的时机。" : "Try it at the moment that best suits its original role.";
    }
}

} // namespace flix

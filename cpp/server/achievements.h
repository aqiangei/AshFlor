#pragma once
#include "server/db.h"
#include "shared/game/achievements.h"
#include "shared/game/constants.h"
#include <unordered_set>

namespace flix {
// Called only on demand. Never recalculate a profile on a simulation tick.
struct AchievementSnapshot {
    std::array<double,kAchievementCount> values{};
    int claimed = 0;
    int highestPetal = 0;
    explicit AchievementSnapshot(const PlayerRecord& r) {
        std::array<double,kRarityCount> kills{}, petals{};
        std::unordered_set<std::string> types;
        int species = 0;
        for (const auto& [mob,tiers] : r.mobKills.members()) {
            bool seen = false;
            for (const auto& [name,num] : tiers.members()) {
                Rarity tier;
                if (!tryParseRarity(name,tier) || tier == Rarity::Admin || num.asDouble() <= 0) continue;
                kills[rarityIndex(tier)] += num.asDouble();
                seen = true;
            }
            species += seen;
        }
        auto add = [&](Rarity tier,const std::string& id,double amount) {
            if (tier == Rarity::Admin || amount<=0 || id.empty()) return;
            highestPetal=std::max(highestPetal,petalRank(tier));
            petals[petalRank(tier)] += amount;
            types.insert(id);
        };
        for (const auto& [name,items] : r.inventory.members()) {
            Rarity tier;
            if (!tryParseRarity(name,tier)) continue;
            for (const auto& [key,n] : items.members())
                if (key.rfind("petal_",0)==0) add(tier,key.substr(6),n.asDouble());
        }
        for (const auto& slot:r.loadout)
            if (slot && slot->type=="petal") add(slot->rarity,slot->petalType,1);
        const auto& flags=r.extra["medals"];
        for (const auto& a:kAchievements)
            if (!a.secret && flags[a.id].asBool()) ++claimed;
        for (int i=kRarityCount-2;i>=0;--i) {
            kills[i]+=kills[i+1];
            petals[i]+=petals[i+1];
        }
        for (int i=0;i<kAchievementCount;++i) {
            const auto& a=kAchievements[i];
            double& v=values[i];
            using G=AchievementGoal;
            switch(a.goal) {
                case G::Level:v=levelFromTotalXp(r.totalXp).level;break;
                case G::TotalKills:v=kills[0];break;
                case G::KillsAtRarity:v=kills[rarityIndex(a.param)];break;
                case G::MobKills:
                    for (const auto& pair:r.mobKills[a.mob].members()) v+=pair.second.asDouble();
                    break;
                case G::SpeciesKilled:v=species;break;
                case G::PetalAtRarity:
                    v=petals[rarityIndex(a.param)];
                    if (a.param==Rarity::Universal) v-=petals[rarityIndex(Rarity::Universal)+1];
                    break;
                case G::PetalSpecies:v=types.size();break;
                case G::StarsHeld:v=r.stars;break;
                case G::DailyStreak:v=r.dailyStreak;break;
                case G::TalentPoints:v=r.skills.spent();break;
                case G::WaveFloors:v=r.extra["waveBestCleared"].asDouble();break;
                case G::MazeLevel:v=levelFromTotalXp(r.mazeTotalXp).level;break;
                case G::SkinEquipped:v=r.renderFlags || !r.equippedSkinId.empty();break;
                case G::AchievementsClaimed:v=claimed-flags[a.id].asBool();break;
                case G::CraftedAtRarity:v=r.extra["craftedUltra"].asBool();break;
            }
        }
    }
};

inline int unlockMedals(PlayerRecord& record,const AchievementSnapshot& snapshot) {
    int earned=0, changed=0;
    for (int pass=0;pass<2;++pass) for(int i=0;i<kAchievementCount;++i) {
        const auto& a=kAchievements[i];
        const bool meta=a.goal==AchievementGoal::AchievementsClaimed;
        if (meta!=(pass==1) || std::as_const(record.extra)["medals"][a.id].asBool()) continue;
        if ((meta?snapshot.claimed+earned:snapshot.values[i])<a.target) continue;
        record.extra["medals"][a.id]=true;
        ++changed;
        if (!a.secret) ++earned;
    }
    return changed;
}

inline int bountyValue(Rarity tier) {
    return tier==Rarity::Unique ? 1 : tier==Rarity::Apex ? 4 : tier==Rarity::Ascendant ? 10 : 0;
}
inline constexpr int kDailyHuntingCoins=50;
inline constexpr std::int64_t huntingDay(std::int64_t epochMillis) {
    return (epochMillis+8*3600000LL)/86400000LL;
}
inline int huntingEarned(const PlayerRecord& r,std::int64_t now) {
    const auto& ledger=r.extra["huntingDay"];
    if (ledger["day"].asInt64(-1)>huntingDay(now)) return kDailyHuntingCoins;
    return ledger["day"].asInt64(-1)==huntingDay(now)
        ? std::clamp(ledger["earned"].asInt(),0,kDailyHuntingCoins) : 0;
}
inline int huntingCoins(const PlayerRecord& r) {
    return std::clamp(r.extra["huntingCoins"].asInt(),0,1000000000);
}
inline int creditHunt(PlayerRecord& r,Rarity rarity,std::int64_t now) {
    const int earned=huntingEarned(r,now);
    const int delta=std::min(bountyValue(rarity),kDailyHuntingCoins-earned);
    if (delta<=0) return 0;
    auto& ledger=r.extra["huntingDay"];
    ledger["day"]=static_cast<double>(huntingDay(now));
    ledger["earned"]=earned+delta;
    r.extra["huntingCoins"]=std::min(1000000000,huntingCoins(r)+delta);
    return delta;
}
inline Rarity huntingReward(int roll,int highestPetal) {
    // Ceiling follows the owned collection. A roll never unlocks a new tier.
    const int tier=roll<2?8:roll<10?7:roll<30?6:roll<70?5:roll<130?4:
        roll<230?3:roll<400?2:roll<650?1:0;
    return static_cast<Rarity>(std::min(tier,std::max(0,highestPetal)));
}
}

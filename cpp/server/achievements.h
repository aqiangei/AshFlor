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
            if (countsForCompletion(a) && flags[a.id].asBool()) ++claimed;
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
                case G::RankHonor:v=r.extra["rankHonors"][a.id].asInt();break;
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
        if (countsForCompletion(a)) ++earned;
    }
    return changed;
}

inline int bountyValue(Rarity tier) {
    return tier==Rarity::Unique ? 1 : tier==Rarity::Apex ? 4 : tier==Rarity::Ascendant ? 10 : 0;
}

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
inline int huntingMisses(const PlayerRecord& r) {
    return std::clamp(r.extra["huntMisses"].asInt(),0,kHuntPity-1);
}
inline Rarity huntingReward(int roll,int highestPetal,int misses=0) {
    const auto weights=huntWeights(highestPetal);
    int tier=0;
    while (tier+1<kRarityCount && roll>=weights[tier]) roll-=weights[tier++];
    if (highestPetal>=7 && misses>=kHuntPity-1) tier=std::max(tier,7);
    return static_cast<Rarity>(tier);
}
inline int nextHuntMisses(int misses,int ceiling,Rarity tier) {
    if (ceiling<7) return misses;
    return tier>=Rarity::Super ? 0 : misses+1;
}
inline void recordRankHonor(PlayerRecord& record,int rank,std::int64_t day,bool global=false) {
    auto& h=record.extra["rankHonors"];
    if (global) { h["global1"]=1; return; }
    for (int bound : {100,50,10,3,1})
        if (rank<=bound) h["rank"+std::to_string(bound)]=1;
    if (rank!=1 || h["day"].asInt64(-1)>=day) return;
    const int streak=h["day"].asInt64(-1)==day-1 ? h["streak"].asInt()+1 : 1;
    h["day"]=static_cast<double>(day);
    h["streak"]=std::min(7,streak);
    h["rank7"]=std::max(h["rank7"].asInt(),std::min(7,streak));
    h["rank30"]=std::min(30,h["rank30"].asInt()+1);
}
} // namespace flix

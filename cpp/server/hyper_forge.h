#pragma once
#include "server/db.h"
#include "server/hyper_history.h"
#include "server/timed_hammers.h"
#include "shared/game/npc.h"
#include "shared/game/constants.h"
#include <map>

namespace flix {
inline constexpr char kHyperAbandonedRefusal[] =
    "你已主动放弃这份超凡。其他玩家接手后，你才能再次争夺。";

struct HyperForgeState {
    std::string owner;
    int claims = 0;
    std::int64_t protectedUntil = 0;
    std::string abandonedBy;
};
inline std::string hyperForgeKey(const std::string& petal,const std::string& titan={}, bool apexHammer=false) {
    const auto key = titan.empty() ? petal : titan + ":" + petal;
    return apexHammer ? "apex-hammer:" + key : key;
}
inline HyperForgeState hyperForgeState(const Database& db,const std::string& petal,const std::string& titan={}, bool apexHammer=false) {
    const auto& row=db.storedTable("hyperForges")[hyperForgeKey(petal,titan,apexHammer)];
    return {row["owner"].asString(),std::max(0,row["claims"].asInt()),
            row["protectedUntil"].asInt64(),row["abandonedBy"].asString()};
}
struct HyperForgeResult {
    bool ok=false;int consumed=0;std::string reason;std::vector<std::string> affected;
};
inline int physicalApexCount(const PlayerRecord& record,const std::string& petal){
    int n=static_cast<int>(std::max<std::int64_t>(0,record.itemCount(Rarity::Apex,"petal_"+petal)));
    for(const auto& slot:record.loadout)if(slot&&slot->rarity==Rarity::Apex&&slot->petalType==petal)++n;
    return n;
}
inline int hyperClaimCount(const Database& db, const std::string& userId,
                           const std::string& petal, Rarity rarity) {
    if (rarity != Rarity::Zenith && rarity != Rarity::Apex && rarity != Rarity::Ascendant) return 0;

    int count = 0;
    for (const auto& [key, row] : db.storedTable("hyperForges").members()) {
        if (row["owner"].asString() != userId) continue;
        if (key.rfind("apex-hammer:", 0) == 0) {
            if (rarity == Rarity::Ascendant && petal == "mjolnir") ++count;
            continue;
        }
        const auto colon = key.find(':');
        if (rarity == (zenithClaim(key) ? Rarity::Zenith : Rarity::Apex) &&
            (colon == std::string::npos ? key : key.substr(colon + 1)) == petal) ++count;
    }
    return count;
}
inline int hyperHoldingCount(const Database& db,const std::string& userId){
    std::map<std::string,std::int64_t> physical,claims;
    if(const auto* record=db.findProgress(userId)){
        // A coin paid out by the trader is not a forge holding, whether
        // it is in the bag or equipped.
        const std::string coinKey = std::string("petal_") + kTraderCoinPetal;
        for (const auto& [key, value] : record->inventory["apex"].members())
            if (key.rfind("petal_", 0) == 0 && key != coinKey)
                physical[key.substr(6)] += std::max(0, value.asInt());
        for (const auto& slot : record->loadout)
            if (slot && slot->rarity == Rarity::Apex && slot->petalType != kTraderCoinPetal)
                ++physical[slot->petalType];
    }
    int apexHammers = 0;
    for(const auto& [key,row]:db.storedTable("hyperForges").members())if(row["owner"].asString()==userId){
        if (key.rfind("apex-hammer:",0)==0) {
            ++apexHammers;
            continue;
        }
        if (zenithClaim(key)) continue;
        const auto colon=key.find(':');++claims[colon==std::string::npos?key:key.substr(colon+1)];
    }
    for(const auto& [petal,count]:claims)physical[petal]=std::max(physical[petal],count);
    std::int64_t total=apexHammers;for(const auto& [petal,count]:physical)total+=count;
    return static_cast<int>(std::min<std::int64_t>(kMaxStackCount,total));
}
inline bool discardForgeCopy(PlayerRecord& record, const std::string& forgeKey,
                             bool preserveTemporaryHammer = false) {
    const auto colon=forgeKey.find(':');
    const bool apexHammer = forgeKey.rfind("apex-hammer:",0)==0;
    const auto petal = apexHammer ? std::string("mjolnir")
        : colon==std::string::npos ? forgeKey : forgeKey.substr(colon+1);
    const auto outputTier = zenithClaim(forgeKey) ? Rarity::Zenith : apexHammer ? Rarity::Ascendant : Rarity::Apex;
    const auto key="petal_"+petal;
    const auto& lease = std::as_const(record.extra)["temporaryHyperHammer"];
    const bool leased = preserveTemporaryHammer && outputTier == Rarity::Apex && petal == "mjolnir" &&
                        lease["active"].asBool();
    const int leasedSlot = leased ? lease["slot"].asInt(-1) : -1;
    bool destroyed=false;
    const int reservedInBag = leased && leasedSlot < 0 ? 1 : 0;
    if(record.itemCount(outputTier,key)>reservedInBag){record.addItem(outputTier,key,-1);destroyed=true;}
    else {
        for (int i = 0; i < static_cast<int>(record.loadout.size()); ++i) {
            auto& slot = record.loadout[i];
            if (i != leasedSlot && slot && slot->rarity == outputTier && slot->petalType == petal) {
                slot.reset();
                destroyed = true;
                break;
            }
        }
    }
    bool remaining=record.itemCount(outputTier,key)>0;
    for(const auto& slot:record.loadout)remaining=remaining||(slot&&slot->rarity==outputTier&&slot->petalType==petal);
    if(!remaining)for(auto& [name,slots]:record.loadoutPresets)
        for(auto& slot:slots)if(slot&&slot->rarity==outputTier&&slot->petalType==petal)slot.reset();
    return destroyed;
}

// Relinquish exactly one registered claim, with no material refund. Keep
// claim history and let another account claim the released copy first.
// A missing physical copy (for example after an older trade for a coin) still
// clears the claim so the holding slot is not stuck forever.
inline HyperForgeResult abandonHyper(Database& db,const std::string& userId,const std::string& forgeKey) {
    HyperForgeResult out;
    if(db.deferredCommits()){out.reason="跨服超凡事务暂未就绪，请稍后重试。";return out;}
    const auto oldTable=db.storedTable("hyperForges");
    const auto* original=db.findProgress(userId);
    if(!original || oldTable[forgeKey]["owner"].asString()!=userId){out.reason="你未持有这份超凡。";return out;}
    const auto before=*original;
    auto& record=db.progress(userId);
    rememberHyperHoldings(record,static_cast<double>(db.nowMillis()));
    const bool destroyed = discardForgeCopy(record, forgeKey);
    auto& entry=db.rawTable("hyperForges")[forgeKey];
    entry["owner"]="";entry["protectedUntil"]=0;
    entry["abandonedBy"] = userId;
    db.markDirty();
    if(!db.save()){
        db.progress(userId)=before;db.rawTable("hyperForges")=oldTable;db.markDirty();
        out.reason="存档失败，未放弃超凡。";return out;
    }
    out.ok=true;out.affected.push_back(userId);
    out.reason=zenithClaim(forgeKey) ? "已放弃唯一，未返还材料。其他玩家接手后才能再次争夺。" : destroyed
        ?"已放弃所选1份超凡，持有名额已释放。其他玩家接手后，你才能再次争夺。"
        :"超凡花瓣已不在库存（例如已换成硬币），已释放持有名额。其他玩家接手后，你才能再次争夺。";
    return out;
}
inline HyperForgeResult grantTemporaryHyperHammer(Database& db,const std::string& userId,
                                                 std::int64_t now,const std::string& request) {
    HyperForgeResult out;const auto* original=db.findProgress(userId);
    if(db.deferredCommits()){out.reason="跨服超凡事务暂未就绪，请稍后重试。";return out;}
    if(!original){out.reason="账号不存在。";return out;}
    if(original->extra["temporaryHyperHammer"]["request"].asString()==request){out.ok=true;return out;}
    if(hyperHoldingCount(db,userId)>=kMaxHyperHoldings){out.reason="账号超凡持有已达5份上限，未新增。";return out;}
    if(original->itemCount(Rarity::Apex,"petal_mjolnir")>0){out.reason="账号已有超凡锤子，未重复补发。";return out;}
    for(const auto& slot:original->loadout)if(slot&&slot->rarity==Rarity::Apex&&slot->petalType=="mjolnir"){
        out.reason="账号已装备超凡锤子，未重复补发。";return out;
    }
    const auto before=*original;auto& record=db.progress(userId);
    record.addItem(Rarity::Apex,"petal_mjolnir",1);
    Json lease=Json::object();lease["request"]=request;lease["active"]=true;lease["slot"]=-1;
    lease["expiresAt"]=Json(static_cast<double>(now+15LL*3600000));
    record.extra["temporaryHyperHammer"]=lease;db.markDirty();
    if(!db.save()){db.progress(userId)=before;db.markDirty();out.reason="存档失败，未补发。";return out;}
    out.ok=true;out.affected.push_back(userId);return out;
}
struct HyperForgePlan {
    HyperForgeResult result;
    std::map<std::string,PlayerRecord> players;
    std::string forgeKey;
    Json entry;
};

// Prepare an isolated transfer. Inventory is the bag, worn slots are
// accounted separately, and presets are references only.
inline HyperForgePlan planHyperForge(const Database& db,const std::string& userId,
                                   const std::string& input,std::int64_t now,
                                   const std::string& operatorRequest = {},const std::string& titan={}, bool apexHammer=false, int quoted=0) {
    HyperForgePlan plan;
    auto& out=plan.result;
    if(db.deferredCommits()){out.reason="跨服超凡事务暂未就绪，请稍后重试。";return plan;}
    const bool q = zenithScope(titan);
    if (q && (apexHammer || input == "timed_mjolnir" || input == "mjolnir")) {
        out.reason="唯一争夺材料不正确。";return plan;
    }
    if(!q && (!hyperForgeEligible(input) || (apexHammer && input != "fragment"))){
        out.reason="超凡锤子只能使用10个永恒碎片，限时永恒锤不能用于争夺。";return plan;
    }
    const std::string petal=hyperForgeOutput(input);
    const auto forgeKey=hyperForgeKey(petal,titan,apexHammer);
    const auto state=hyperForgeState(db,petal,titan,apexHammer);
    const auto materialTier = q || apexHammer ? Rarity::Ascendant : Rarity::Unique;
    const auto outputTier = q ? Rarity::Zenith : apexHammer ? Rarity::Ascendant : Rarity::Apex;
    if(!q && hyperHoldingCount(db,userId)>=kMaxHyperHoldings){out.reason="账号超凡持有已达5份上限；已有物品保留，数量降低后才能继续锻造。";return plan;}
    const int cost=q ? zenithPrice(state.claims) : apexHammer ? kApexHammerForgeCost : hyperForgeCost(state.claims,input);
    if (q && (quoted != cost || state.claims >= 1000000)) {
        out.reason="唯一争夺价格已变，请重新确认。";return plan;
    }
    if (q && state.owner == userId) {out.reason="你已持有这份唯一。";return plan;}
    if(state.owner==userId){out.reason="你已经持有该超凡花瓣。";return plan;}
    if(state.abandonedBy==userId){
        out.reason=kHyperAbandonedRefusal;
        return plan;
    }
    if(state.protectedUntil>now){out.reason="保护期尚未结束，剩余"+
        std::to_string((state.protectedUntil-now+59999)/60000)+"分钟。";return plan;}
    const auto* original=db.findProgress(userId);const std::string key="petal_"+petal;
    const std::string material="petal_"+input;
    PlayerRecord available=original?*original:PlayerRecord{};
    if(input=="timed_mjolnir")expireHammerLeases(available,static_cast<double>(now));
    if (q) {
        bool owns = available.itemCount(Rarity::Zenith, key) > 0;
        for (const auto& slot : available.loadout)
            if (slot && slot->petalType == petal && slot->rarity == Rarity::Zenith) owns = true;
        if (owns) {out.reason="每个账号只能持有一份同种唯一。";return plan;}
        if (available.itemCount(materialTier, material) < cost) {
            out.reason="需要"+std::to_string(cost)+"个未装备的同种 Apex 材料。";return plan;
        }
    }
    if(!original || available.itemCount(materialTier,material)<cost){
        out.reason = apexHammer ? "需要5个未装备的Apex碎片。"
                                : "需要"+std::to_string(cost)+"个未装备的同种永恒材料。";
        return plan;}
    if (apexHammer && available.itemCount(outputTier,key) >= kMaxStackCount) {
        out.reason="Apex雷神之锤堆叠已满。";return plan;
    }
    // Only this titan's registered owner loses ONE copy. Another titan's
    // copy (including one held by the same account) is independent.
    if (!state.owner.empty()) {
        const auto& lock = db.storedTable("accountTransferUsers")[state.owner];
        const auto& transfer = db.storedTable("accountTransferOutgoing")[lock["operation"].asString()];
        for (const auto& slot : transfer["forgeClaimsToRelease"].items()) {
            if (slot.asString() != forgeKey) continue;
            out.reason = "当前持有者正在转服，请稍后再争夺。";
            return plan;
        }
    }
    const auto* previous=state.owner.empty()?nullptr:db.findProgress(state.owner);
    const Json& oldTable=db.storedTable("hyperForges");
    if (q && !state.owner.empty() && !previous) {out.reason="原持有人存档不可用。";return plan;}
    const auto previousInput=oldTable[forgeKey]["input"].asString(
        petal=="mjolnir"?"fragment":petal);
    const std::string refundMaterial="petal_"+previousInput;
    const int paid = std::max(1, oldTable[forgeKey]["paid"].asInt(5));
    const int refundPerCopy = q ? paid : hyperForgeRefund(paid);
    if(previous){
        auto& changed=plan.players.emplace(state.owner,*previous).first->second;int lost=0;
        rememberHyperHoldings(changed,static_cast<double>(now));
        // Only reuse the slot this transfer actually clears. If the player
        // already swapped the Hyper into the bag, their new loadout wins.
        int vacatedSlot = -1;
        if(changed.itemCount(outputTier,key)>0){changed.addItem(outputTier,key,-1);lost=1;}
        else {
            for (int i = 0; i < static_cast<int>(changed.loadout.size()); ++i) {
                auto& slot = changed.loadout[i];
                if (!slot || slot->rarity != outputTier || slot->petalType != petal) continue;
                slot.reset();
                vacatedSlot = i;
                lost = 1;
                break;
            }
        }
        bool remaining=changed.itemCount(outputTier,key)>0;
        for(const auto& slot:changed.loadout)remaining=remaining||(slot&&slot->rarity==outputTier&&slot->petalType==petal);
        if(!remaining)for(auto& [name,slots]:changed.loadoutPresets)
            for(auto& slot:slots)if(slot&&slot->rarity==outputTier&&slot->petalType==petal) {
                if (q && lost && refundPerCopy > 0 && previousInput == petal && previousInput != "fragment")
                    slot->rarity = materialTier;
                else slot.reset();
            }
        const int refund=static_cast<int>(std::min<std::int64_t>(
            static_cast<std::int64_t>(lost)*refundPerCopy,kMaxStackCount));
        if (q && (!lost || previousInput != input ||
                  changed.itemCount(materialTier, refundMaterial) > kMaxStackCount - refund)) {
            out.reason="无法安全回收唯一并返还材料。";return plan;
        }
        const bool timedRefund = previousInput == "timed_mjolnir";
        if (timedRefund) expireHammerLeases(changed, static_cast<double>(now));
        const int beforeRefund = changed.itemCount(materialTier, refundMaterial);
        if (timedRefund) {
            for (int n = 0; n < refund; ++n) addHammerLease(changed, static_cast<double>(now));
        } else {
            changed.addItem(materialTier, refundMaterial, refund);
        }

        // Move one newly credited same-type Apex or Eternal from the bag. Forge fragments are
        // materials only, and a capped stack may not have received a refund.
        if ((materialTier == Rarity::Unique || (q && previousInput == petal)) &&
            previousInput != "fragment" &&
            vacatedSlot >= 0 && vacatedSlot < kLoadoutSlots &&
            vacatedSlot % kLoadoutActiveSlots < changed.loadoutSlotCount() &&
            changed.itemCount(materialTier, refundMaterial) > beforeRefund) {
            StoredItem replacement;
            replacement.petalType = previousInput;
            replacement.rarity = materialTier;
            changed.addItem(materialTier, refundMaterial, -1);
            changed.loadout[vacatedSlot] = std::move(replacement);
            if (timedRefund) {
                auto& leases = changed.extra["titanHammerLeases"];
                leases[leases.size() - 1]["slot"] = vacatedSlot;
            }
        }
        out.affected.push_back(state.owner);
    }
    auto& winner=plan.players.emplace(userId,std::move(available)).first->second;
    winner.addItem(materialTier,material,-cost);winner.addItem(outputTier,key,1);
    if(input=="timed_mjolnir")expireHammerLeases(winner,static_cast<double>(now));
    Json entry=Json::object();entry["owner"]=userId;
    const int claims=std::min(1000000,state.claims+1);
    entry["claims"]=claims;entry["protectedUntil"]=Json(static_cast<double>(now+hyperProtectionMillis(claims)));
    entry["input"]=input;
    entry["paid"]=cost;
    if(!operatorRequest.empty())entry["operatorRequest"]=operatorRequest;
    plan.forgeKey=forgeKey;
    plan.entry=std::move(entry);
    out.affected.push_back(userId);out.consumed=cost;out.ok=true;
    return plan;
}

inline HyperForgeResult forgeHyper(Database& db,const std::string& userId,
                                   const std::string& input,std::int64_t now,
                                   const std::string& operatorRequest = {},const std::string& titan={}, bool apexHammer=false, int quoted=0) {
    auto plan=planHyperForge(db,userId,input,now,operatorRequest,titan,apexHammer,quoted);
    auto& out=plan.result;
    if(!out.ok) return std::move(out);
    const Json oldTable=db.storedTable("hyperForges");
    std::map<std::string,PlayerRecord> before;
    for(auto& [id,record]:plan.players) {
        auto& live=db.progress(id);
        before.emplace(id,std::move(live));
        live=std::move(record);
    }
    db.rawTable("hyperForges")[plan.forgeKey]=std::move(plan.entry);
    db.markDirty();
    if(!db.save()){
        out.ok=false;
        out.consumed=0;
        if (db.backgroundSaveEnabled() && db.commitUncertain()) {
            out.affected.clear();
            out.reason = "存档结果未确认，服务器将停止处理请求。";
            return std::move(out);
        }
        for(const auto& [id,record]:before)db.progress(id)=record;
        db.rawTable("hyperForges")=oldTable.isObject()?oldTable:Json::object();db.markDirty();
        out.affected.clear();out.reason="存档写入失败，未完成锻造，请稍后重试。";return std::move(out);
    }
    return std::move(out);
}
}

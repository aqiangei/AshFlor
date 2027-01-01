#include "test.h"
#include "test_data.h"
#include "server/hyper_forge.h"
#include "server/timed_hammers.h"
#include "shared/game/constants.h"
#include <cstdio>
#include <chrono>
#include <thread>
#include <sys/stat.h>
#include <unistd.h>
using namespace flix;
namespace {
struct Fixture {
    std::string path=testsupport::tempUnique("hyper-forge",".json");Database db;
    std::string a,b;
    Fixture(){std::string error;db.load(path,error);db.setPasswordCost(4);
        a=db.createUser("one","password8").account->id;
        b=db.createUser("two","password8").account->id;}
    ~Fixture(){db.save();std::remove(path.c_str());}
    void give(const std::string& id,const std::string& petal,int n=5){db.progress(id).addItem(Rarity::Unique,"petal_"+petal,n);}
};
}
TEST(hyper_temporary_hammer_preserves_protected_owner_and_materials_expires_and_cannot_regrant){
    Fixture f;f.give(f.a,"fragment",10);f.give(f.b,"timed_mjolnir");
    CHECK(forgeHyper(f.db,f.a,"fragment",1000).ok);
    const auto protectedState=f.db.storedTable("hyperForges").dump();
    CHECK(grantTemporaryHyperHammer(f.db,f.b,2000,"compensation").ok);
    CHECK_EQ(f.db.storedTable("hyperForges").dump(),protectedState);
    CHECK_EQ(f.db.progress(f.b).itemCount(Rarity::Unique,"petal_timed_mjolnir"),5);
    CHECK_EQ(f.db.progress(f.b).itemCount(Rarity::Apex,"petal_mjolnir"),1);
    CHECK(grantTemporaryHyperHammer(f.db,f.b,3000,"compensation").ok);
    CHECK_EQ(f.db.progress(f.b).itemCount(Rarity::Apex,"petal_mjolnir"),1);
    auto& record=f.db.progress(f.b);record.addItem(Rarity::Apex,"petal_mjolnir",-1);
    StoredItem hammer;hammer.petalType="mjolnir";hammer.rarity=Rarity::Apex;
    record.loadout.resize(20);record.loadout[4]=hammer;record.loadoutPresets["K1"]={hammer};
    CHECK(!expireTemporaryHyperHammer(record,2000+15LL*3600000-1));
    CHECK(expireTemporaryHyperHammer(record,2000+15LL*3600000));
    CHECK(!record.loadout[4]);CHECK(!record.loadoutPresets["K1"][0]);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Apex,"petal_mjolnir"),1);
    CHECK(grantTemporaryHyperHammer(f.db,f.b,2000+16LL*3600000,"compensation").ok);
    CHECK_EQ(record.itemCount(Rarity::Apex,"petal_mjolnir"),0);
}
TEST(hyper_abandon_destroys_one_claim_without_refund_and_preserves_other_titans){
    Fixture f;f.give(f.a,"rose",20);f.give(f.b,"rose",10);
    CHECK(forgeHyper(f.db,f.a,"rose",1000).ok);
    CHECK(forgeHyper(f.db,f.a,"rose",1000,{},"garden").ok);
    const auto untouched=f.db.storedTable("hyperForges")["garden:rose"].dump();
    CHECK(!abandonHyper(f.db,f.b,"rose").ok);
    CHECK(abandonHyper(f.db,f.a,"rose").ok);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Apex,"petal_rose"),1);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Unique,"petal_rose"),10);
    CHECK_EQ(hyperHoldingCount(f.db,f.a),1);
    CHECK_EQ(f.db.storedTable("hyperForges")["garden:rose"].dump(),untouched);
    CHECK_EQ(hyperForgeState(f.db,"rose").claims,1);
    CHECK(!abandonHyper(f.db,f.a,"rose").ok);
    const auto afterAbandon = f.db.serialise();
    CHECK(!forgeHyper(f.db,f.a,"rose",1001).ok);
    CHECK_EQ(f.db.serialise(),afterAbandon);
    Database restored; std::string error;
    CHECK(restored.load(f.path,error));
    CHECK(!forgeHyper(restored,f.a,"rose",24LL*3600000).ok);
    CHECK(forgeHyper(f.db,f.b,"rose",1001).ok);
    CHECK_EQ(hyperForgeState(f.db,"rose").claims,2);
    CHECK_EQ(hyperForgeState(f.db,"rose").protectedUntil,1001+14LL*3600000);
    CHECK(hyperForgeState(f.db,"rose").abandonedBy.empty());
    auto& record=f.db.progress(f.a);
    record.addItem(Rarity::Apex,"petal_rose",-1);
    StoredItem rose;rose.petalType="rose";rose.rarity=Rarity::Apex;
    record.loadout.resize(20);record.loadout[0]=rose;record.loadoutPresets["test"]={rose};
    CHECK(abandonHyper(f.db,f.a,"garden:rose").ok);
    CHECK(!record.loadout[0]);CHECK(!record.loadoutPresets["test"][0]);
    CHECK_EQ(hyperHoldingCount(f.db,f.a),0);
}
TEST(hyper_forge_price_and_protection_curve_match_the_requested_progression){
    for(int n=0;n<20;++n){CHECK_EQ(hyperForgeCost(n),5);CHECK_EQ(hyperForgeCost(n,"fragment"),10);}
    CHECK_EQ(hyperForgeRefund(5),4);CHECK_EQ(hyperForgeRefund(6),5);CHECK_EQ(hyperForgeRefund(10),9);
    CHECK_EQ(titanForgeCost(0,"rose"),10);CHECK_EQ(titanForgeCost(1,"rose"),15);CHECK_EQ(titanForgeCost(2000,"rose"),15);
    CHECK_EQ(titanForgeCost(0,"fragment"),15);CHECK_EQ(titanForgeCost(2000,"fragment"),15);
    CHECK_EQ(hyperProtectionMillis(1),15LL*3600000);CHECK_EQ(hyperProtectionMillis(2),14LL*3600000);
    CHECK_EQ(hyperProtectionMillis(15),3600000);CHECK_EQ(hyperProtectionMillis(10000),3600000);
}
TEST(hyper_forge_fixed_five_cost_and_four_refund_preserve_one_net_loss){
    Fixture f;f.give(f.a,"rose",200);f.give(f.b,"rose",200);
    std::string winner=f.a;std::int64_t now=0;int previousPaid=0;
    for(int n=0;n<10;++n){
        const auto previous=winner==f.a?f.b:f.a;
        const auto oldWinner=f.db.progress(winner).itemCount(Rarity::Unique,"petal_rose");
        const auto oldLoser=f.db.progress(previous).itemCount(Rarity::Unique,"petal_rose");
        const auto result=forgeHyper(f.db,winner,"rose",now);CHECK(result.ok);
        CHECK_EQ(result.consumed,5);
        CHECK_EQ(f.db.progress(winner).itemCount(Rarity::Unique,"petal_rose"),oldWinner-result.consumed);
        if(n>0)CHECK_EQ(f.db.progress(previous).itemCount(Rarity::Unique,"petal_rose"),oldLoser+4);
        CHECK_EQ(f.db.storedTable("hyperForges")["rose"]["paid"].asInt(),result.consumed);
        previousPaid=result.consumed;now=hyperForgeState(f.db,"rose").protectedUntil;winner=previous;
    }
    CHECK_EQ(hyperForgeState(f.db,"leaf").claims,0);
}
TEST(hyper_two_titans_are_independent_even_when_one_account_owns_both_copies){
    Fixture f;f.give(f.a,"rose",30);f.give(f.b,"rose",10);
    CHECK(forgeHyper(f.db,f.a,"rose",1000).ok);
    const auto jungle=f.db.storedTable("hyperForges")["rose"].dump();
    CHECK(forgeHyper(f.db,f.a,"rose",1000,{},"garden").ok);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Apex,"petal_rose"),2);
    CHECK_EQ(f.db.storedTable("hyperForges")["rose"].dump(),jungle);
    CHECK_EQ(hyperForgeCost(hyperForgeState(f.db,"rose","garden").claims),5);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Unique,"petal_rose"),20);
    const auto until=hyperForgeState(f.db,"rose","garden").protectedUntil;
    CHECK(forgeHyper(f.db,f.b,"rose",until,{},"garden").ok);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Apex,"petal_rose"),1);
    CHECK_EQ(f.db.progress(f.b).itemCount(Rarity::Apex,"petal_rose"),1);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Unique,"petal_rose"),24);
    CHECK_EQ(f.db.storedTable("hyperForges")["rose"].dump(),jungle);
    CHECK_EQ(hyperForgeState(f.db,"rose","garden").claims,2);
    CHECK_EQ(hyperForgeState(f.db,"rose").claims,1);
    Database restored;std::string error;CHECK(restored.load(f.path,error));
    CHECK_EQ(hyperForgeState(restored,"rose").owner,f.a);
    CHECK_EQ(hyperForgeState(restored,"rose","garden").owner,f.b);
}
TEST(hyper_two_titans_only_remove_one_equipped_copy_and_keep_presets_for_the_other){
    Fixture f;f.give(f.a,"rose",10);f.give(f.b,"rose",6);
    CHECK(forgeHyper(f.db,f.a,"rose",0).ok);CHECK(forgeHyper(f.db,f.a,"rose",0,{},"garden").ok);
    auto& owner=f.db.progress(f.a);owner.addItem(Rarity::Apex,"petal_rose",-2);
    StoredItem item;item.petalType="rose";item.rarity=Rarity::Apex;
    owner.loadout.resize(20);owner.loadout[0]=item;owner.loadout[1]=item;owner.loadoutPresets["K1"]={item};
    CHECK(forgeHyper(f.db,f.b,"rose",15LL*3600000,{},"garden").ok);
    int worn=0;for(const auto& slot:owner.loadout)if(slot&&slot->rarity==Rarity::Apex&&slot->petalType=="rose")++worn;
    CHECK_EQ(worn,1);CHECK(owner.loadoutPresets["K1"][0].has_value());
    CHECK_EQ(hyperForgeState(f.db,"rose").owner,f.a);CHECK_EQ(hyperForgeState(f.db,"rose","garden").owner,f.b);
}
TEST(hyper_forge_is_unique_blocks_early_theft_and_refunds_four_inputs){
    Fixture f;f.give(f.a,"rose");f.give(f.b,"rose",6);
    CHECK(forgeHyper(f.db,f.a,"rose",1000).ok);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Unique,"petal_rose"),0);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Apex,"petal_rose"),1);
    const auto until=hyperForgeState(f.db,"rose").protectedUntil;
    const auto before=f.db.serialise();CHECK(!forgeHyper(f.db,f.b,"rose",until-1).ok);
    CHECK_EQ(before,f.db.serialise());
    CHECK(forgeHyper(f.db,f.b,"rose",until).ok);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Apex,"petal_rose"),0);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Unique,"petal_rose"),4);
    CHECK_EQ(f.db.progress(f.b).itemCount(Rarity::Apex,"petal_rose"),1);
    CHECK_EQ(hyperForgeState(f.db,"rose").protectedUntil,until+14LL*3600000);
    CHECK(!forgeHyper(f.db,f.b,"rose",until+100000000).ok);
}
TEST(hyper_forge_removes_equipped_and_preset_copies_without_duplicate_refunds){
    Fixture f;f.give(f.a,"rose");f.give(f.b,"rose",6);CHECK(forgeHyper(f.db,f.a,"rose",0).ok);
    auto& record=f.db.progress(f.a);record.addItem(Rarity::Apex,"petal_rose",-1);
    StoredItem item;item.petalType="rose";item.rarity=Rarity::Apex;
    record.loadout.resize(kLoadoutSlots);
    const int slot = kLoadoutActiveSlots + 1;
    record.loadout[slot] = item;
    record.loadoutPresets["K1"] = {item};
    CHECK(forgeHyper(f.db,f.b,"rose",15LL*3600000).ok);
    const auto verify = [&](const PlayerRecord& saved) {
        CHECK(saved.loadout[slot] && saved.loadout[slot]->petalType == "rose" &&
              saved.loadout[slot]->rarity == Rarity::Unique);
        CHECK(!saved.loadoutPresets.at("K1")[0]);
        CHECK_EQ(saved.itemCount(Rarity::Unique,"petal_rose"),3);
        CHECK_EQ(saved.itemCount(Rarity::Apex,"petal_rose"),0);
    };
    verify(f.db.progress(f.a));
    Database reloaded;
    std::string error;
    CHECK(reloaded.load(f.path,error));
    if (const auto* saved = reloaded.findProgress(f.a)) verify(*saved);
    else CHECK(false);
}

TEST(hyper_refund_leaves_a_changed_slot_and_credits_the_complete_bag_refund) {
    Fixture f;
    f.give(f.a,"rose");
    f.give(f.b,"rose");
    CHECK(forgeHyper(f.db,f.a,"rose",0).ok);
    auto& previous = f.db.progress(f.a);
    previous.loadout.resize(kLoadoutSlots);
    previous.loadout[2] = StoredItem{"petal", Rarity::Rare, "leaf"};
    CHECK(forgeHyper(f.db,f.b,"rose",15LL*3600000).ok);
    CHECK(previous.loadout[2] && previous.loadout[2]->petalType == "leaf" &&
          previous.loadout[2]->rarity == Rarity::Rare);
    CHECK_EQ(previous.itemCount(Rarity::Unique,"petal_rose"),4);
    CHECK_EQ(previous.itemCount(Rarity::Apex,"petal_rose"),0);
}

TEST(hyper_legacy_timed_refund_attaches_one_lease_to_the_vacated_slot) {
    Fixture f;
    f.give(f.b,"fragment",10);
    auto& previous = f.db.progress(f.a);
    previous.loadout.resize(kLoadoutSlots);
    previous.loadout[1] = StoredItem{"petal", Rarity::Apex, "mjolnir"};
    auto& claim = f.db.rawTable("hyperForges")["mjolnir"];
    claim["owner"] = f.a;
    claim["input"] = "timed_mjolnir";
    claim["paid"] = 5;
    const std::int64_t now = 15LL * 3600000;
    CHECK(forgeHyper(f.db,f.b,"fragment",now).ok);
    CHECK(previous.loadout[1] && previous.loadout[1]->petalType == "timed_mjolnir" &&
          previous.loadout[1]->rarity == Rarity::Unique);
    CHECK_EQ(previous.itemCount(Rarity::Unique,"petal_timed_mjolnir"),3);
    CHECK_EQ(previous.extra["titanHammerLeases"].size(), std::size_t{4});
    CHECK_EQ(expireHammerLeases(previous, now + 3600000),4);
    CHECK(!previous.loadout[1]);
    CHECK_EQ(previous.itemCount(Rarity::Unique,"petal_timed_mjolnir"),0);
}
TEST(hyper_forge_persists_owner_counter_and_protection_across_restart){
    Fixture f;f.give(f.a,"rose");f.give(f.b,"rose",6);CHECK(forgeHyper(f.db,f.a,"rose",1000).ok);
    Database restored;std::string error;CHECK(restored.load(f.path,error));
    CHECK_EQ(hyperForgeState(restored,"rose").owner,f.a);
    CHECK_EQ(hyperForgeState(restored,"rose").claims,1);
    CHECK(!forgeHyper(restored,f.b,"rose",1001).ok);
    CHECK(forgeHyper(restored,f.b,"rose",1000+15LL*3600000).ok);
    CHECK_EQ(hyperForgeState(restored,"rose").claims,2);
}
TEST(apex_hammer_uses_five_apex_fragments_and_transfers_separately) {
    Fixture f;
    const auto tier = Rarity::Ascendant;
    const auto material = "petal_fragment";
    const auto hammer = "petal_mjolnir";
    auto& first = f.db.progress(f.a);
    first.addItem(Rarity::Unique, material, 10);
    first.addItem(Rarity::PermanentHyper, material, 5);
    first.addItem(tier, material, 4);
    CHECK(!forgeHyper(f.db, f.a, "fragment", 1, {}, "", true).ok);
    CHECK_EQ(first.itemCount(tier, material), 4);
    first.addItem(tier, material, 1);
    CHECK(forgeHyper(f.db, f.a, "fragment", 1).ok);
    CHECK(forgeHyper(f.db, f.a, "fragment", 1, {}, "", true).ok);
    CHECK_EQ(first.itemCount(Rarity::PermanentHyper, material), 5);
    CHECK_EQ(first.itemCount(tier, material), 0);
    CHECK_EQ(first.itemCount(tier, hammer), 1);
    CHECK_EQ(hyperHoldingCount(f.db, f.a), 2);
    auto& second = f.db.progress(f.b);
    second.addItem(tier, material, 5);
    const auto end = hyperForgeState(f.db, "mjolnir", "", true).protectedUntil;
    CHECK(!forgeHyper(f.db, f.b, "fragment", end - 1, {}, "", true).ok);
    CHECK_EQ(second.itemCount(tier, material), 5);
    CHECK(forgeHyper(f.db, f.b, "fragment", end, {}, "", true).ok);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Apex, hammer), 1);
    CHECK_EQ(f.db.progress(f.a).itemCount(tier, hammer), 0);
    CHECK_EQ(f.db.progress(f.a).itemCount(tier, material), 4);
    CHECK_EQ(f.db.progress(f.b).itemCount(tier, hammer), 1);
    CHECK_EQ(hyperForgeState(f.db, "mjolnir").owner, f.a);
    CHECK_EQ(hyperForgeState(f.db, "mjolnir", "", true).owner, f.b);
    CHECK(abandonHyper(f.db, f.b, hyperForgeKey("mjolnir", "", true)).ok);
    CHECK_EQ(f.db.progress(f.b).itemCount(tier, hammer), 0);
}
TEST(hyper_hammer_uses_ten_eternal_fragments_and_ignores_combat_hammer_expiry){
    Fixture f;f.give(f.a,"fragment",10);f.give(f.b,"fragment",10);
    for(int n=0;n<7;++n)addHammerLease(f.db.progress(f.a),0);
    CHECK(forgeHyper(f.db,f.a,"fragment",0).ok);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Apex,"petal_mjolnir"),1);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Unique,"petal_fragment"),0);
    CHECK_EQ(hyperForgeState(f.db,"mjolnir").protectedUntil,15LL*3600000);
    CHECK_EQ(expireHammerLeases(f.db.progress(f.a),3602000),7);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Apex,"petal_mjolnir"),1);
    CHECK(forgeHyper(f.db,f.b,"fragment",15LL*3600000).ok);
    CHECK_EQ(hyperForgeState(f.db,"mjolnir").protectedUntil,29LL*3600000);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Unique,"petal_fragment"),9);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Apex,"petal_mjolnir"),0);
}
TEST(hyper_hammer_rejects_timed_hammers_and_super_fragments_without_charging){
    Fixture f;f.give(f.a,"fragment",9);
    f.db.progress(f.a).addItem(Rarity::Super,"petal_fragment",25);
    for(int n=0;n<5;++n)addHammerLease(f.db.progress(f.a),0);
    const auto before=f.db.progress(f.a).inventory.dump();
    CHECK(!forgeHyper(f.db,f.a,"timed_mjolnir",0).ok);
    CHECK(!forgeHyper(f.db,f.a,"mjolnir",0).ok);
    CHECK(!forgeHyper(f.db,f.a,"fragment",0).ok);
    CHECK_EQ(f.db.progress(f.a).inventory.dump(),before);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Apex,"petal_mjolnir"),0);
}
TEST(hyper_hammer_legacy_holder_receives_original_material_without_opening_a_new_conversion){
    Fixture f;f.db.progress(f.a).addItem(Rarity::Apex,"petal_mjolnir",1);f.give(f.b,"fragment",10);
    Json entry=Json::object();entry["owner"]=f.a;entry["input"]="timed_mjolnir";
    entry["claims"]=1;entry["protectedUntil"]=Json(15.0*3600000);
    f.db.rawTable("hyperForges")["mjolnir"]=entry;
    CHECK(forgeHyper(f.db,f.b,"fragment",15LL*3600000).ok);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Unique,"petal_fragment"),0);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Unique,"petal_timed_mjolnir"),4);
    CHECK(!forgeHyper(f.db,f.a,"timed_mjolnir",30LL*3600000).ok);
}
TEST(hyper_forge_requires_five_inputs_and_keeps_unrelated_inventory_intact){
    Fixture f;f.give(f.a,"rose",4);f.give(f.a,"leaf",20);
    CHECK(!forgeHyper(f.db,f.a,"rose",0).ok);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Unique,"petal_rose"),4);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Unique,"petal_leaf"),20);
    CHECK_EQ(hyperForgeState(f.db,"rose").claims,0);
}
TEST(hyper_account_cap_counts_both_titans_equipment_and_unmatched_claims){
    Fixture f;f.give(f.a,"rose",50);
    CHECK(forgeHyper(f.db,f.a,"rose",0).ok);
    CHECK(forgeHyper(f.db,f.a,"rose",0,{},"garden").ok);
    CHECK_EQ(hyperHoldingCount(f.db,f.a),2);
    auto& record=f.db.progress(f.a);record.addItem(Rarity::Apex,"petal_leaf",2);
    StoredItem item;item.petalType="basic";item.rarity=Rarity::Apex;record.loadout.resize(20);record.loadout[11]=item;
    CHECK_EQ(hyperHoldingCount(f.db,f.a),5);
    f.give(f.a,"basic");const auto before=f.db.serialise();
    CHECK(!forgeHyper(f.db,f.a,"basic",0).ok);CHECK_EQ(before,f.db.serialise());
    // Discarding physical copies cannot erase a still-owned titan claim.
    record.addItem(Rarity::Apex,"petal_rose",-2);CHECK_EQ(hyperHoldingCount(f.db,f.a),5);
    record.addItem(Rarity::Apex,"petal_stinger",4);const auto old=f.db.serialise();
    CHECK_EQ(hyperHoldingCount(f.db,f.a),9);CHECK(!forgeHyper(f.db,f.a,"basic",0).ok);CHECK_EQ(old,f.db.serialise());
}
TEST(hyper_cap_reopens_after_one_copy_is_stolen_and_preserves_existing_five){
    Fixture f;f.give(f.a,"rose",10);f.give(f.a,"basic");f.give(f.b,"rose");
    CHECK(forgeHyper(f.db,f.a,"rose",0).ok);f.db.progress(f.a).addItem(Rarity::Apex,"petal_leaf",4);
    CHECK(!forgeHyper(f.db,f.a,"basic",0).ok);
    CHECK(forgeHyper(f.db,f.b,"rose",15LL*3600000).ok);CHECK_EQ(hyperHoldingCount(f.db,f.a),4);
    CHECK(forgeHyper(f.db,f.a,"basic",15LL*3600000).ok);CHECK_EQ(hyperHoldingCount(f.db,f.a),5);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Apex,"petal_leaf"),4);
}
TEST(contested_hyper_transfer_and_abandon_leave_permanent_items_alone) {
    Fixture f;
    f.give(f.a, "rose");
    f.give(f.b, "rose");
    CHECK(forgeHyper(f.db, f.a, "rose", 0).ok);
    auto& old = f.db.progress(f.a);
    const StoredItem contested{"petal", Rarity::Apex, "rose"};
    const StoredItem permanent{"petal", Rarity::PermanentHyper, "rose"};
    old.addItem(Rarity::Apex, "petal_rose", -1);
    old.addItem(Rarity::PermanentHyper, "petal_rose", 1);
    old.loadout = {permanent, contested};
    old.loadoutPresets["K1"] = {contested, permanent};
    CHECK_EQ(hyperHoldingCount(f.db, f.a), 1);
    CHECK(forgeHyper(f.db, f.b, "rose", 15LL * 3600000).ok);
    const auto& transferred = f.db.progress(f.a);
    CHECK_EQ(transferred.itemCount(Rarity::PermanentHyper, "petal_rose"), 1);
    CHECK(transferred.loadout[0] && transferred.loadout[0]->rarity == Rarity::PermanentHyper);
    // One of the four refunded Eternals fills the slot vacated by the contested Hyper.
    CHECK(transferred.loadout[1] && transferred.loadout[1]->rarity == Rarity::Unique &&
          transferred.loadout[1]->petalType == "rose");
    CHECK_EQ(transferred.itemCount(Rarity::Unique, "petal_rose"), 3);
    CHECK(!transferred.loadoutPresets.at("K1")[0]);
    CHECK(transferred.loadoutPresets.at("K1")[1] &&
          transferred.loadoutPresets.at("K1")[1]->rarity == Rarity::PermanentHyper);
    f.db.progress(f.b).addItem(Rarity::PermanentHyper, "petal_rose", 1);
    CHECK(abandonHyper(f.db, f.b, "rose").ok);
    CHECK_EQ(f.db.progress(f.b).itemCount(Rarity::PermanentHyper, "petal_rose"), 1);
    CHECK_EQ(f.db.progress(f.b).itemCount(Rarity::Apex, "petal_rose"), 0);
}
TEST(hyper_forge_race_has_one_winner_and_steals_reach_the_one_hour_floor){
    Fixture f;f.give(f.a,"rose",100);f.give(f.b,"rose",100);
    const auto third=f.db.createUser("three","password8").account->id;f.give(third,"rose",5);
    CHECK(forgeHyper(f.db,f.a,"rose",0).ok);
    auto now=hyperForgeState(f.db,"rose").protectedUntil;
    CHECK(forgeHyper(f.db,f.b,"rose",now).ok);
    CHECK(!forgeHyper(f.db,third,"rose",now).ok);
    CHECK_EQ(f.db.progress(third).itemCount(Rarity::Unique,"petal_rose"),5);
    std::string next=f.a;
    for(int claims=3;claims<=18;++claims){
        now=hyperForgeState(f.db,"rose").protectedUntil;
        CHECK(forgeHyper(f.db,next,"rose",now).ok);
        const auto state=hyperForgeState(f.db,"rose");
        CHECK_EQ(state.claims,claims);CHECK_EQ(state.protectedUntil-now,hyperProtectionMillis(claims));
        next=next==f.a?f.b:f.a;
    }
}
TEST(hyper_cannot_be_obtained_through_regular_crafting_or_oracle){
    CHECK(!craftsOutOf(Rarity::Super));CHECK(!craftsOutOf(Rarity::Unique));
    CHECK(!craftsOutOf(Rarity::Apex));CHECK_EQ(oracleCraftCost(Rarity::Unique),0);
}
TEST(hyper_forge_failed_save_rolls_back_inputs_output_and_protection){
    Database db;std::string error;db.load("/proc/florr-hyper-test-cannot-write.json",error);db.setPasswordCost(4);
    const auto id=db.createUser("unsaved","password8").account->id;
    db.progress(id).addItem(Rarity::Unique,"petal_rose",5);
    CHECK(!forgeHyper(db,id,"rose",1000).ok);
    CHECK_EQ(db.progress(id).itemCount(Rarity::Unique,"petal_rose"),5);
    CHECK_EQ(db.progress(id).itemCount(Rarity::Apex,"petal_rose"),0);
    CHECK_EQ(hyperForgeState(db,"rose").claims,0);
}

TEST(hyper_forge_failed_background_transfer_restores_both_players_and_can_retry) {
    Fixture f;
    f.give(f.a,"rose");
    f.give(f.b,"rose");
    CHECK(forgeHyper(f.db,f.a,"rose",1000).ok);
    const auto original=hyperForgeState(f.db,"rose");
    std::string error;
    const bool enabled=f.db.enableBackgroundSave(error);
    CHECK(enabled);
    if(!enabled) return;
    CHECK(f.db.save());

    const std::string saved=f.path+".before";
    const int moved=std::rename(f.path.c_str(),saved.c_str());
    CHECK_EQ(moved,0);
    if(moved!=0) return;
    const int blocked=::mkdir(f.path.c_str(),0700);
    CHECK_EQ(blocked,0);
    if(blocked==0) {
        CHECK(!forgeHyper(f.db,f.b,"rose",original.protectedUntil).ok);
        CHECK(!f.db.commitUncertain());
        CHECK_EQ(hyperForgeState(f.db,"rose").owner,f.a);
        CHECK_EQ(hyperForgeState(f.db,"rose").protectedUntil,original.protectedUntil);
        CHECK_EQ(f.db.findProgress(f.a)->itemCount(Rarity::Apex,"petal_rose"),1);
        CHECK_EQ(f.db.findProgress(f.a)->itemCount(Rarity::Unique,"petal_rose"),0);
        CHECK_EQ(f.db.findProgress(f.b)->itemCount(Rarity::Unique,"petal_rose"),5);
        CHECK_EQ(f.db.findProgress(f.b)->itemCount(Rarity::Apex,"petal_rose"),0);
        CHECK_EQ(::rmdir(f.path.c_str()),0);
    }
    const int restored=std::rename(saved.c_str(),f.path.c_str());
    CHECK_EQ(restored,0);
    if(restored!=0) return;
    CHECK(forgeHyper(f.db,f.b,"rose",original.protectedUntil).ok);
    Database reloaded;
    CHECK(reloaded.load(f.path,error));
    CHECK_EQ(hyperForgeState(reloaded,"rose").owner,f.b);
}

TEST(hyper_forge_plan_does_not_publish_the_ownership_transfer) {
    Fixture f;
    f.give(f.a,"rose");
    f.give(f.b,"rose");
    CHECK(forgeHyper(f.db,f.a,"rose",1000).ok);
    const auto state=hyperForgeState(f.db,"rose");
    const auto generation=f.db.mutationGeneration();
    const auto before=f.db.serialise();
    const auto plan=planHyperForge(f.db,f.b,"rose",state.protectedUntil);
    CHECK(plan.result.ok);
    CHECK_EQ(plan.entry["owner"].asString(),f.b);
    CHECK_EQ(plan.players.at(f.a).itemCount(Rarity::Unique,"petal_rose"),4);
    CHECK_EQ(plan.players.at(f.b).itemCount(Rarity::Apex,"petal_rose"),1);
    CHECK_EQ(f.db.mutationGeneration(),generation);
    CHECK_EQ(f.db.serialise(),before);
}

TEST(hyper_forge_staged_snapshot_can_cancel_fail_and_then_publish_atomically) {
    Fixture f;
    f.give(f.a,"rose");
    f.give(f.b,"rose");
    CHECK(forgeHyper(f.db,f.a,"rose",1000).ok);
    const auto state=hyperForgeState(f.db,"rose");
    const auto plan=planHyperForge(f.db,f.b,"rose",state.protectedUntil);
    CHECK(plan.result.ok);
    if(!plan.result.ok) return;
    auto forges=f.db.storedTable("hyperForges");
    forges[plan.forgeKey]=plan.entry;
    std::string error;
    const bool enabled=f.db.enableBackgroundSave(error);
    CHECK(enabled);
    if(!enabled) return;
    CHECK(f.db.save());

    using Save=Database::StagedSave;
    const auto prepare=[&] {
        if(!f.db.beginStagedForgeSave(plan.players,forges)) return false;
        for(int i=0;i<5000;++i) {
            const auto status=f.db.pollStagedForgeSave();
            if(status==Save::Ready) return true;
            if(status!=Save::Preparing) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    };
    const auto diskOwner=[&] {
        Database disk;
        CHECK(disk.load(f.path,error));
        return hyperForgeState(disk,"rose").owner;
    };
    const bool ready=prepare();
    CHECK(ready);
    if(!ready) return;
    CHECK_EQ(diskOwner(),f.a);
    CHECK_EQ(hyperForgeState(f.db,"rose").owner,f.a);
    f.db.decideStagedForgeSave(false);
    CHECK(f.db.pollStagedForgeSave(true)==Save::Failed);
    CHECK(f.db.save());
    CHECK_EQ(diskOwner(),f.a);

    const bool again=prepare();
    CHECK(again);
    if(!again) return;
    const auto saved=f.path+".before";
    const int moved=std::rename(f.path.c_str(),saved.c_str());
    CHECK_EQ(moved,0);
    if(moved!=0) return;
    const int blocked=::mkdir(f.path.c_str(),0700);
    CHECK_EQ(blocked,0);
    f.db.decideStagedForgeSave(blocked==0);
    CHECK(f.db.pollStagedForgeSave(true)==Save::Failed);
    if(blocked==0) CHECK_EQ(::rmdir(f.path.c_str()),0);
    const int restored=std::rename(saved.c_str(),f.path.c_str());
    CHECK_EQ(restored,0);
    if(restored!=0) return;
    CHECK(f.db.save());
    CHECK_EQ(diskOwner(),f.a);

    const bool retry=prepare();
    CHECK(retry);
    if(!retry) return;
    f.db.decideStagedForgeSave(true);
    CHECK(f.db.pollStagedForgeSave(true)==Save::Saved);
    CHECK_EQ(diskOwner(),f.b);
    CHECK_EQ(hyperForgeState(f.db,"rose").owner,f.a);
    for(const auto& [id,row]:plan.players) f.db.progress(id)=row;
    f.db.rawTable("hyperForges")=forges;
    f.db.markDirty();
    CHECK(f.db.save());
    CHECK_EQ(diskOwner(),f.b);
}

TEST(hyper_abandon_failed_save_restores_inventory_and_claim){
    Database db;std::string error;db.load("/proc/florr-hyper-test-cannot-write.json",error);db.setPasswordCost(4);
    const auto id=db.createUser("unsaved","password8").account->id;
    db.progress(id).addItem(Rarity::Apex,"petal_rose",1);
    Json row=Json::object();row["owner"]=id;row["claims"]=3;row["protectedUntil"]=12345;
    db.rawTable("hyperForges")["rose"]=row;
    CHECK(!abandonHyper(db,id,"rose").ok);
    CHECK_EQ(db.progress(id).itemCount(Rarity::Apex,"petal_rose"),1);
    CHECK_EQ(db.storedTable("hyperForges")["rose"].dump(),row.dump());
}

TEST(hyper_abandon_releases_claim_when_petal_already_gone){
    Fixture f;f.give(f.a,"rose",5);
    CHECK(forgeHyper(f.db,f.a,"rose",1000).ok);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Apex,"petal_rose"),1);
    f.db.progress(f.a).addItem(Rarity::Apex,"petal_rose",-1);
    CHECK_EQ(physicalApexCount(f.db.progress(f.a),"rose"),0);
    CHECK_EQ(hyperClaimCount(f.db,f.a,"rose",Rarity::Apex),1);
    CHECK(abandonHyper(f.db,f.a,"rose").ok);
    CHECK(hyperForgeState(f.db,"rose").owner.empty());
    CHECK_EQ(hyperForgeState(f.db,"rose").abandonedBy,f.a);
    CHECK_EQ(hyperClaimCount(f.db,f.a,"rose",Rarity::Apex),0);
    CHECK_EQ(hyperHoldingCount(f.db,f.a),0);
}

TEST(hyper_hammer_old_five_fragment_claim_refunds_only_its_actual_paid_minus_one){
    Fixture f;f.give(f.b,"fragment",10);f.db.progress(f.a).addItem(Rarity::Apex,"petal_mjolnir",1);
    Json old=Json::object();old["owner"]=f.a;old["input"]="fragment";old["paid"]=5;old["claims"]=1;old["protectedUntil"]=0;
    f.db.rawTable("hyperForges")["mjolnir"]=old;
    const auto result=forgeHyper(f.db,f.b,"fragment",1);CHECK(result.ok);CHECK_EQ(result.consumed,10);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Unique,"petal_fragment"),4);
    CHECK_EQ(f.db.storedTable("hyperForges")["mjolnir"]["paid"].asInt(),10);
}
TEST(hyper_hammer_ten_fragment_cost_applies_independently_to_both_titans_and_counts_in_cap){
    Fixture f;f.give(f.a,"fragment",20);
    CHECK(forgeHyper(f.db,f.a,"fragment",0).ok);CHECK(forgeHyper(f.db,f.a,"fragment",0,{},"garden").ok);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Unique,"petal_fragment"),0);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Apex,"petal_mjolnir"),2);CHECK_EQ(hyperHoldingCount(f.db,f.a),2);
    f.db.progress(f.a).addItem(Rarity::Apex,"petal_leaf",3);f.give(f.a,"rose");
    const auto before=f.db.serialise();CHECK(!forgeHyper(f.db,f.a,"rose",0).ok);CHECK_EQ(f.db.serialise(),before);
}

TEST(pure_ward_unique_requires_paid_apex_and_refunds_on_transfer) {
    Fixture f;
    const auto claim = [&](const std::string& id, int price, std::int64_t now) {
        return forgeHyper(f.db,id,"pure_ward",now,{},"zenith-garden",false,price).ok;
    };
    const char* key = "petal_pure_ward";
    f.db.progress(f.a).addItem(Rarity::Ascendant,key,4);
    CHECK(!claim(f.a,5,0));
    f.db.progress(f.a).addItem(Rarity::Ascendant,key,1);
    CHECK(claim(f.a,5,0));
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Ascendant,key),0);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Zenith,key),1);
    f.db.progress(f.b).addItem(Rarity::Ascendant,key,6);
    CHECK(!claim(f.b,6,1000));
    CHECK(claim(f.b,6,15LL*3600000));
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Ascendant,key),5);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Zenith,key),0);
}

TEST(zenith_each_titan_has_one_owner_and_reclaims_equipment_at_the_quoted_price) {
    Fixture f;
    const auto c=f.db.createUser("third","password8").account->id;
    for (const auto& id : {f.a,f.b,c}) f.db.progress(id).addItem(Rarity::Ascendant,"petal_rose",20);
    const auto take=[&](const std::string& id,int price,std::int64_t at,const std::string& scope="zenith-garden"){
        return forgeHyper(f.db,id,"rose",at,{},scope,false,price).ok;
    };
    CHECK(take(f.a,5,0));
    constexpr auto until=15LL*3600000;
    CHECK(!take(f.a,6,until));
    CHECK(!take(f.a,5,0,"zenith-jungle"));
    CHECK(take(c,5,0,"zenith-jungle"));
    CHECK(!take(f.b,6,until-1));
    CHECK(!take(f.b,5,until));
    CHECK_EQ(hyperHoldingCount(f.db,f.a),0);
    auto& p=f.db.progress(f.a);
    p.addItem(Rarity::Zenith,"petal_rose",-1);
    StoredItem item;item.petalType="rose";item.rarity=Rarity::Zenith;
    p.loadout.resize(20);p.loadout[0]=item;p.loadoutPresets["K1"]={item};
    CHECK(!take(f.a,6,until,"zenith-jungle"));
    CHECK(take(f.b,6,until));
    CHECK(f.db.progress(f.a).loadout[0] && f.db.progress(f.a).loadout[0]->rarity == Rarity::Ascendant);
    CHECK(f.db.progress(f.a).loadoutPresets["K1"][0] && f.db.progress(f.a).loadoutPresets["K1"][0]->rarity == Rarity::Ascendant);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Ascendant,"petal_rose"),19);
    CHECK_EQ(f.db.progress(f.b).itemCount(Rarity::Ascendant,"petal_rose"),14);
    const auto state=hyperForgeState(f.db,"rose","zenith-garden");
    CHECK_EQ(state.protectedUntil,until+14LL*3600000);
    CHECK_EQ(state.owner,f.b);
    CHECK_EQ(hyperForgeState(f.db,"rose","zenith-jungle").owner,c);
    CHECK(!take(f.a,6,state.protectedUntil));
    CHECK(take(f.a,7,state.protectedUntil));
    CHECK_EQ(f.db.progress(f.b).itemCount(Rarity::Ascendant,"petal_rose"),20);
    CHECK_EQ(f.db.progress(f.b).itemCount(Rarity::Zenith,"petal_rose"),0);
    CHECK_EQ(zenithPrice(20),25);
}

TEST(zenith_hammer_is_a_single_claim_from_apex_fragments) {
    Fixture f;
    for (const auto& id : {f.a,f.b}) f.db.progress(id).addItem(Rarity::Ascendant,"petal_fragment",6);
    CHECK(forgeHyper(f.db,f.a,"fragment",0,{},"zenith-garden",false,5).ok);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Zenith,"petal_mjolnir"),1);
    CHECK(forgeHyper(f.db,f.b,"fragment",15LL*3600000,{},"zenith-garden",false,6).ok);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Zenith,"petal_mjolnir"),0);
    CHECK_EQ(f.db.progress(f.a).itemCount(Rarity::Ascendant,"petal_fragment"),6);
}

TEST(zenith_failed_save_rolls_back_both_accounts_and_owner) {
    Database db;std::string error;
    // A chroot can have a writable /proc. Use a fresh directory as the
    // destination after load so a file rename must fail even under root.
    const auto path = testsupport::tempUnique("zenith-rollback", ".json");
    CHECK(db.load(path, error));
    db.setPasswordCost(4);
    CHECK_EQ(::mkdir(path.c_str(), 0700), 0);
    const auto a=db.createUser("former","password8").account->id;
    const auto b=db.createUser("challenger","password8").account->id;
    db.progress(a).addItem(Rarity::Zenith,"petal_rose",1);
    db.progress(b).addItem(Rarity::Ascendant,"petal_rose",6);
    Json row=Json::object();row["owner"]=a;row["claims"]=1;row["paid"]=5;
    db.rawTable("hyperForges")["zenith-garden:rose"]=row;
    CHECK(!forgeHyper(db,b,"rose",12345,{},"zenith-garden",false,6).ok);
    CHECK_EQ(db.progress(a).itemCount(Rarity::Zenith,"petal_rose"),1);
    CHECK_EQ(db.progress(a).itemCount(Rarity::Ascendant,"petal_rose"),0);
    CHECK_EQ(db.progress(b).itemCount(Rarity::Ascendant,"petal_rose"),6);
    CHECK_EQ(db.progress(b).itemCount(Rarity::Zenith,"petal_rose"),0);
    CHECK_EQ(db.storedTable("hyperForges")["zenith-garden:rose"].dump(),row.dump());
    CHECK_EQ(::rmdir(path.c_str()), 0);
}

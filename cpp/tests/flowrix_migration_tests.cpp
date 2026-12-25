#include "test.h"
#include "server/systems/combat.h"
#include "server_harness.h"
#include "server/achievements.h"
#include "shared/game/assembler.h"
#include "shared/game/shop.h"

using namespace flix;
using namespace flix::testsupport;

TEST(flow_hunt_caps_daily_grants_and_reward_tiers) {
    PlayerRecord r;
    constexpr std::int64_t midnight=16*3600000;
    for (int i=0;i<12;++i) creditHunt(r,Rarity::Ascendant,midnight-1);
    CHECK_EQ(huntingCoins(r),100);
    CHECK_EQ(creditHunt(r,Rarity::Apex,midnight),4);
    CHECK_EQ(creditHunt(r,Rarity::Apex,midnight-1),0);
    CHECK_EQ(huntingCoins(parsePlayerRecord(playerRecordJson(r))),104);
    for(int ceiling=0;ceiling<kRarityCount;++ceiling) {
        int eternal=0;
        for(int roll=0;roll<1000;++roll) {
            const auto reward=huntingReward(roll,ceiling);
            if (ceiling<8) CHECK(rarityIndex(reward)<=ceiling);
            else CHECK(reward==Rarity::Super || reward==Rarity::Unique ||
                       reward==Rarity::PermanentHyper || reward==Rarity::Ascendant);
            eternal+=reward==Rarity::Unique;
        }
        CHECK_EQ(eternal,ceiling>=8?250:0);
    }
}

TEST(flow_medals_restore_and_secret_goals) {
    PlayerRecord r;
    CHECK_EQ(kAchievementCount,58);
    CHECK_EQ(achievement_detail::publicCount(),46);
    r.recordKill("bee",Rarity::Common);
    r.addItem(Rarity::Rare,"petal_basic",1);
    r.extra["waveBestCleared"]=12;
    r.extra["huntingCoins"]=14;
    const AchievementSnapshot a(r);
    CHECK_EQ(a.values[achievementIndex("first_blood")],1);
    CHECK_EQ(a.values[achievementIndex("petal_rare")],1);
    CHECK_EQ(a.values[achievementIndex("trial_12")],12);
    unlockMedals(r,a);
    CHECK(r.extra["medals"]["first_blood"].asBool());
    CHECK(!r.extra["medals"].contains("apex_500"));
    r.extra["medalStyle"]="first_blood";
    auto copy=parsePlayerRecord(playerRecordJson(r));
    CHECK_EQ(huntingCoins(copy),14);
    CHECK_EQ(copy.extra["medalStyle"].asString(),"first_blood");
    CHECK_EQ(unlockMedals(copy,AchievementSnapshot(copy)),0);
    CHECK_EQ(bountyValue(Rarity::Super),0);
    CHECK_EQ(bountyValue(Rarity::Unique),1);
    CHECK_EQ(bountyValue(Rarity::Apex),4);
    CHECK_EQ(bountyValue(Rarity::Ascendant),10);
}

TEST(flow_collection_commands_and_new_content) {
    std::string user;
    Harness h("flow-collection",[&](const std::string& path){
        Database db;
        std::string err;
        db.load(path,err);
        db.setPasswordCost(4);
        auto result=db.createUser("hunter","hunter27");
        if(!result.ok()) return;
        user=result.account->id;
        auto& r=db.progress(user);
        r.extra["huntingCoins"]=55;
        r.extra["huntMisses"]=29;
        r.addItem(Rarity::Unique,"petal_basic",1);
        r.recordKill("bee",Rarity::Common);
        db.markDirty();
        db.save();
    },dataDir(),0);
    CHECK(h.ready);
    if (!h.ready) return;
    for (const auto* id:{"disguise","prism_mirror","guided_missile","magic_wand","fire_stick","ice_stick","lightning_stick","poison_stick","glitch_stick"}) {
        const auto index=content().petalIndex(id);
        CHECK(index!=kInvalidIndex);
        CHECK(!shopSellsPetal(index));
    }
    CHECK(content().mobIndex("lurker")!=kInvalidIndex);
    NetClient client;
    CHECK(loginAs(h,client,"hunter","hunter27"));
    client.sendChat("/collection");
    CHECK(h.stepUntil({&client},[&]{return client.collection.ready;},80));
    CHECK_EQ(client.collection.coins,55u);
    CHECK(client.collection.unlocked[0]);
    client.joinGame(1920,1080,{},"hunter");
    CHECK(h.stepUntil({&client},[&]{return client.status()==NetClient::Status::Playing;}));
    auto player=onlyPlayer(h.server.world());
    CHECK(player!=NULL_ENTITY);
    if (player==NULL_ENTITY) return;
    h.server.world().get<Health>(player).invulnerableUntilMillis=1e10;
    auto command=[&](std::string line,std::string answer) {
        h.step(22,{&client});
        const auto mark=client.chatSequence();
        client.sendChat(line);
        const bool replied=h.stepUntil({&client},[&]{return sawTextSince(client,mark,answer);},80);
        if(!replied) std::fprintf(stderr,"%s -> %s\n",line.c_str(),transcript(client).c_str());
        CHECK(replied);
    };
    auto& world=h.server.world();
    auto& slot=world.get<Loadout>(player).slots[0];
    slot=LoadoutSlot{content().petalIndex("disguise"),Rarity::Super,0.0,false};
    h.step(6,{&client});
    const auto disguise=world.get<PlayerVisuals>(player).disguise;
    CHECK(disguise>0);
    CHECK_EQ(world.get<PlayerModifiers>(player).disguise,disguise);
    world.get<Loadout>(player).slots[0]=LoadoutSlot{};
    h.step(6,{&client});
    CHECK_EQ(world.get<PlayerVisuals>(player).disguise,0);
    command("/ach","成就手册");
    command("/style 1","已佩戴");
    CHECK_EQ(world.get<PlayerVisuals>(player).medalStyle,1);
    command("/calamity","可手动开启");
    CHECK(client.collection.ready);
    CHECK_EQ(client.collection.style,1);
    CHECK_EQ(client.collection.coins,55u);
    command("/hunt ten","获得");
    CHECK_EQ(client.collection.coins,5u);
    CHECK_EQ(client.collection.rewards.size(),10u);
    if (!client.collection.rewards.empty()) CHECK(client.collection.rewards[0].tier>=Rarity::Super);
    for (auto prize:client.collection.rewards) {
        CHECK(huntWeights(8)[rarityIndex(prize.tier)]>0);
        CHECK(shopSellsPetal(prize.petal));
    }
    CHECK_EQ(client.collection.misses,0);
    command("/ach","成就手册");
    CHECK_EQ(client.collection.rewards.size(),10u);
    command("/hunt ten","余额 5");
    command("/hunt roll","获得");
    CHECK_EQ(client.collection.rewards.size(),1u);
    command("/hunt roll","余额 0");
    const auto* record=h.server.database().findProgress(user);
    CHECK(record!=nullptr);
    if(record) {
        CHECK_EQ(huntingCoins(*record),0);
        CHECK_EQ(record->extra["medalStyle"].asString(),"first_blood");
    }
    command("/wave start invalid","可选主题");
    command("/wave chaos","混沌试炼");
    command("/wave leave","离开");
    command("/wave start garden","主题 garden");
}

TEST(flow_calamity_grants_one_personal_bounty_and_charges_cooldown) {
    Harness h("flow-raid",[](const std::string& path){seedUser(path,"summoner","hunter27",true);},dataDir(),0);
    NetClient client;
    CHECK(h.ready);
    if (!h.ready || !loginAs(h,client,"summoner","hunter27")) { CHECK(false); return; }
    client.joinGame(1280,720,{},"summoner");
    CHECK(h.stepUntil({&client},[&]{return client.status()==NetClient::Status::Playing;}));
    auto* session=GameServerPeer::sessionOf(h.server,"summoner");
    CHECK(session!=nullptr);
    if (!session) return;
    auto& world=h.server.world();
    const auto player=session->entity;
    world.get<Health>(player).invulnerableUntilMillis=1e12;
    client.sendChat("/admin calamity bee");
    h.step(10,{&client});
    const auto ready=h.server.database().storedTable("calamity")["readyAt"].asDouble();
    if (!ready) std::fprintf(stderr,"admin response %s\n",transcript(client).c_str());
    CHECK(ready>0);
    if(!ready) return;
    auto query=[&](const std::string& expected) {
        h.step(22,{&client});
        auto mark=client.chatSequence();
        client.sendChat("/calamity");
        CHECK(h.stepUntil({&client},[&]{return sawTextSince(client,mark,expected);},60));
        CHECK_EQ(h.server.database().storedTable("calamity")["readyAt"].asDouble(),ready);
    };
    query("进行中");
    Entity boss=NULL_ENTITY;
    Query<MobType,Health,Transform>{world}.each([&](Entity e,MobType& t,Health& health,Transform& at) {
        if (t.rarity==Rarity::Ascendant && t.configIndex==content().mobIndex("bee") &&
            at.realm==world.get<Transform>(player).realm &&
            health.max>=content().mobStats(t.configIndex,t.rarity).health*8) boss=e;
    });
    CHECK(boss!=NULL_ENTITY);
    if(boss==NULL_ENTITY) return;
    auto& hp=world.get<Health>(boss);
    hp.invulnerableUntilMillis=0;
    const auto before=huntingCoins(*h.server.database().findProgress(session->userId));
    CHECK(GameServerPeer::practiceCombat(h.server).applyDamage(world,boss,player,hp.max*10,h.clock).killed);
    GameServerPeer::bankKills(h.server);
    CHECK_EQ(huntingCoins(*h.server.database().findProgress(session->userId)),before+20);
    h.step(4,{&client});
    query("冷却剩余");
    client.sendChat("/admin calamity ladybug");
    h.step(10,{&client});
    CHECK_EQ(h.server.database().storedTable("calamity")["readyAt"].asDouble(),ready);
}

TEST(flow_hunt_stages_exact_odds_and_pity_across_saves) {
    for (int i=0;i<=8;++i) {
        HuntWeights counts{};
        for (int roll=0;roll<1000;++roll) {
            ++counts[rarityIndex(huntingReward(roll,i))];
            if (i==8) CHECK_EQ(huntingReward(roll,i,29),huntingReward(roll,i));
            if (i>=7) CHECK(huntingReward(roll,i,29)>=Rarity::Super);
        }
        CHECK(counts==huntWeights(i));
        if (i==8) {
            CHECK_EQ(counts[rarityIndex(Rarity::Super)],690);
            CHECK_EQ(counts[rarityIndex(Rarity::Unique)],250);
            CHECK_EQ(counts[rarityIndex(Rarity::PermanentHyper)],50);
            CHECK_EQ(counts[rarityIndex(Rarity::Ascendant)],10);
            continue;
        }
        for (int j=0;j<=8;++j)
            if (j>i || (i>=5 && j<i-3)) CHECK_EQ(counts[j],0);
    }
    PlayerRecord r;
    for (int i=0;i<29;++i) {
        auto tier=huntingReward(0,7,huntingMisses(r));
        CHECK_EQ(tier,Rarity::Legendary);
        r.extra["huntMisses"]=nextHuntMisses(huntingMisses(r),7,tier);
    }
    const auto copy=parsePlayerRecord(playerRecordJson(r));
    CHECK_EQ(huntingMisses(copy),29);
    CHECK_EQ(huntingReward(0,7,huntingMisses(copy)),Rarity::Super);
    CHECK_EQ(huntingReward(999,8,huntingMisses(copy)),Rarity::Ascendant);
    CHECK_EQ(nextHuntMisses(29,8,Rarity::Super),0);
    CHECK_EQ(nextHuntMisses(17,6,Rarity::Mythic),17);
}

TEST(flow_honor_days_survive_transfer_and_do_not_gate_completion) {
    PlayerRecord r;
    recordRankHonor(r,51,1);
    CHECK_EQ(r.extra["rankHonors"]["rank100"].asInt(),1);
    CHECK_EQ(r.extra["rankHonors"]["rank50"].asInt(),0);
    for (int i=1;i<=6;++i) {
        recordRankHonor(r,1,i);
        recordRankHonor(r,1,i);
    }
    CHECK_EQ(r.extra["rankHonors"]["rank30"].asInt(),6);
    recordRankHonor(r,1,8);
    CHECK_EQ(r.extra["rankHonors"]["streak"].asInt(),1);
    for (int i=9;i<=31;++i) recordRankHonor(r,1,i);
    recordRankHonor(r,1,31,true);
    auto copy=parsePlayerRecord(playerRecordJson(r));
    const AchievementSnapshot a(copy);
    CHECK_EQ(a.values[achievementIndex("rank7")],7);
    CHECK_EQ(a.values[achievementIndex("rank30")],30);
    unlockMedals(copy,a);
    CHECK(copy.extra["medals"]["global1"].asBool());
    CHECK(!copy.extra["medals"]["completionist"].asBool());
    CHECK_EQ(AchievementSnapshot(copy).claimed,0);
}

TEST(flow_supporter_honor_is_independent) {
    PlayerRecord r;
    recordRankHonor(r,1,10,true);
    unlockMedals(r,AchievementSnapshot(r));
    CHECK(!r.extra["medals"]["supporter1"].asBool());
    r.extra["rankHonors"]["supporter1"]=1;
    auto copy=parsePlayerRecord(playerRecordJson(r));
    CHECK_EQ(unlockMedals(copy,AchievementSnapshot(copy)),1);
    CHECK(copy.extra["medals"]["supporter1"].asBool());
    CHECK_EQ(unlockMedals(copy,AchievementSnapshot(copy)),0);
    CHECK_EQ(AchievementSnapshot(copy).claimed,0);
}

TEST(flow_rank_excludes_admin_and_rejects_stale_awards) {
    Harness h("rank_honors");
    auto& db=GameServerPeer::authorityDb(h.server);
    db.setPasswordCost(4);
    auto make=[&](const char* name,double xp,bool admin) {
        auto user=db.createUser(name,"test-password");
        if (!user.account) return std::string();
        user.account->admin=admin;
        auto id=user.account->id;
        db.progress(id).totalXp=xp;
        return id;
    };
    auto staff=make("topstaff",90000,true);
    auto winner=make("firstplayer",20000,false);
    auto tied=make("tiedplayer",20000,false);
    CHECK(!staff.empty() && !winner.empty() && !tied.empty());
    h.step(5,{});
    Json req=Json::object();
    req["action"]="account-transfer-rank-read";
    const auto snap=GameServerPeer::transfer(h.server,"",req);
    CHECK_EQ(snap["xp"].asDouble(),20000);
    CHECK_EQ(db.progress(winner).extra["rankHonors"]["rank1"].asInt(),1);
    CHECK(!db.progress(staff).extra.contains("rankHonors"));
    CHECK_EQ(db.progress(tied).extra["rankHonors"]["rank1"].asInt(),0);
    req["action"]="account-transfer-rank-award";
    req["key"]=snap["key"];
    req["until"]=static_cast<double>(db.nowMillis()-1);
    CHECK(!GameServerPeer::transfer(h.server,"",req)["ok"].asBool());
    req["until"]=static_cast<double>(db.nowMillis()+30000);
    CHECK(GameServerPeer::transfer(h.server,"",req)["ok"].asBool());
    CHECK_EQ(db.progress(winner).extra["rankHonors"]["global1"].asInt(),1);
    CHECK_EQ(db.progress(winner).extra["rankHonors"]["rank30"].asInt(),1);
    db.rawTable("accountTransferUsers")[winner]["state"]="frozen";
    CHECK(!GameServerPeer::transfer(h.server,"",req)["ok"].asBool());
}

TEST(flow_hunt_top_pool_has_legal_permanent_rewards_that_survive_saves) {
    std::string err; CHECK(loadContent(dataDir(), err));
    PlayerRecord r;
    for (auto tier : {Rarity::Super,Rarity::Unique,Rarity::PermanentHyper,Rarity::Ascendant}) {
        int eligible=0;
        for (auto i : content().petalDisplayOrder()) {
            if (!shopSellsPetal(i) || !petalComesAt(content().petal(i),tier)) continue;
            ++eligible;
            const auto& id=content().petal(i).id;
            CHECK(id!="mjolnir" && id!="timed_mjolnir");
            r.addItem(tier,"petal_"+id,1);
        }
        CHECK(eligible>0);
    }
    const auto copy=parsePlayerRecord(playerRecordJson(r));
    for (auto tier : {Rarity::PermanentHyper,Rarity::Ascendant})
        for (auto i : content().petalDisplayOrder())
            if (shopSellsPetal(i) && petalComesAt(content().petal(i),tier))
                CHECK_EQ(copy.itemCount(tier,"petal_"+content().petal(i).id),1);
}

TEST(flow_hunt_full_bag_does_not_consume_pity_or_coins) {
    Harness h("full_hunt",[](const std::string& path){seedUser(path,"fullhunter","hunter27");},dataDir(),0);
    NetClient client;
    CHECK(loginAs(h,client,"fullhunter","hunter27"));
    auto& db=GameServerPeer::authorityDb(h.server);
    const auto* u=db.findUser("fullhunter");
    if (!u) { CHECK(false); return; }
    const auto id=u->id;
    auto& record=db.progress(id);
    record.extra["huntingCoins"]=50;
    record.extra["huntMisses"]=29;
    for (auto i:content().petalDisplayOrder()) if (shopSellsPetal(i))
        for (auto tier:{Rarity::Super,Rarity::Unique,Rarity::PermanentHyper,Rarity::Ascendant})
            record.addItem(tier,"petal_"+content().petal(i).id,kMaxStackCount);
    client.sendChat("/hunt ten");
    CHECK(h.stepUntil({&client},[&]{return sawTextSince(client,0,"背包已满");},80));
    CHECK_EQ(huntingCoins(db.progress(id)),50);
    CHECK_EQ(huntingMisses(db.progress(id)),29);
}

#include "shared/game/garbage_contents.h"
TEST(feedback10829_sources){
    std::string err;CHECK(loadContent(dataDir(),err));auto& c=content();
    auto fiss=c.petalIndex("fission");
    CHECK(shopSellsPetal(fiss));
    for(auto r:{Rarity::Common,Rarity::Ultra,Rarity::Super,Rarity::Unique,Rarity::Apex,Rarity::PermanentHyper,Rarity::Ascendant}){
        int hunt=0,tree=0,eggs=0;
        auto pool=garbageEligiblePetals(c,r);
        for(auto i:c.petalDisplayOrder()){
            auto& p=c.petal(i);
            if(shopSellsPetal(i)&&petalComesAt(p,r))++hunt;
            if(petalIsCanopyReward(p)){++tree;CHECK(!shopSellsPetal(i));}
        }
        for(auto i:pool)eggs+=petalIsEgg(c.petal(i));
        printf("POOL %d %d %d %d %zu %d %d\n",rarityIndex(r),hunt,tree,eggs,pool.size(),int(petalComesAt(c.petal(fiss),r)),int(std::count(pool.begin(),pool.end(),fiss)));
    }
    for(auto id:{"bee","ladybug","centipede","sandstorm","spider"}){
        auto i=c.mobIndex(id); if(i==kInvalidIndex)continue;
        printf("HEALTH %s",id);for(auto r:{Rarity::Unique,Rarity::Apex,Rarity::Ascendant})printf(" %.0f",c.mobStats(i,r).health);puts("");
    }
}

TEST(feedback10833_bag_comparison){
 std::string err;CHECK(loadContent(dataDir(),err));auto& c=content();
 for(auto id:{"mimic","arctic_fission","fission"}) printf("PRICE %s %.0f\n",id,shopPrice(c.petalIndex(id),Rarity::Unique));
 for(auto r:{Rarity::Common,Rarity::Super,Rarity::Ascendant}){
    auto full=garbageEligiblePetals(c,r);auto trim=full;
    trim.erase(std::remove_if(trim.begin(),trim.end(),[&](auto i){return petalIsEgg(c.petal(i));}),trim.end());
    for(auto& pool:{full,trim}){
        int total=0,eggs=0;
        for(unsigned i=1;i<=10000;++i)for(auto p:garbageContents(pool,i,{100,100},&c)){total++;eggs+=petalIsEgg(c.petal(p.index));}
        printf("DRAW %d %zu %d %d\n",rarityIndex(r),pool.size(),total,eggs);
    }
 }
}

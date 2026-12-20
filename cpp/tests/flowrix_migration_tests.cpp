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
    for (int i=0;i<6;++i) creditHunt(r,Rarity::Ascendant,midnight-1);
    CHECK_EQ(huntingCoins(r),50);
    CHECK_EQ(creditHunt(r,Rarity::Apex,midnight),4);
    CHECK_EQ(creditHunt(r,Rarity::Apex,midnight-1),0);
    CHECK_EQ(huntingCoins(parsePlayerRecord(playerRecordJson(r))),54);
    for(int ceiling=0;ceiling<kRarityCount;++ceiling) {
        int eternal=0;
        for(int roll=0;roll<1000;++roll) {
            const auto reward=huntingReward(roll,ceiling);
            CHECK(rarityIndex(reward)<=ceiling && reward<=Rarity::Unique);
            eternal+=reward==Rarity::Unique;
        }
        CHECK_EQ(eternal,ceiling>=8?2:0);
    }
}

TEST(flow_medals_restore_and_secret_goals) {
    PlayerRecord r;
    CHECK_EQ(kAchievementCount,49);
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
        r.extra["huntingCoins"]=5;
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
    CHECK_EQ(client.collection.coins,5u);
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
    CHECK(client.collection.ready);
    CHECK_EQ(client.collection.style,1);
    CHECK_EQ(client.collection.coins,5u);
    command("/hunt roll","获得");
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
    client.sendChat("/admin calamity ladybug");
    h.step(10,{&client});
    CHECK_EQ(h.server.database().storedTable("calamity")["readyAt"].asDouble(),ready);
}

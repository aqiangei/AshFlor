#include "test.h"
#include "server/council.h"
#include "server/shard_council.h"
#include "server_harness.h"
#include <cstdio>
using namespace flix;
namespace { std::int64_t councilNow=1000000; std::int64_t councilClock(){return councilNow;} }
TEST(council_weights_votes_snapshot_and_persistence) {
    const std::string path="/tmp/florr-council-test.json"; std::remove(path.c_str());
    Database db;std::string error;CHECK(db.load(path,error));db.setClock(councilClock);
    auto a=db.createUser("councilAlice","password123");auto b=db.createUser("councilBob","password123");auto admin=db.createUser("councilAdmin","password123");
    CHECK(a.ok());CHECK(b.ok());CHECK(admin.ok());
    a.account->admin=false;b.account->admin=false;admin.account->admin=true;
    const auto aid=a.account->id,bid=b.account->id;
    db.progress(aid).totalXp=1000;db.progress(bid).totalXp=1000;
    db.progress(aid).setItemCount(Rarity::Ascendant,"petal_basic",1);
    auto& kills = db.progress(aid).mobKills;
    kills["ant"][rarityName(Rarity::Apex)] = 30;
    kills["ant"][rarityName(Rarity::Ascendant)] = 3;
    kills["bee"][rarityName(Rarity::Ascendant)] = 4;
    Json detail=Json::object();detail["action"]="player";detail["id"]=aid;
    CHECK_EQ(council::request(db,"",detail)["apexKills"].asInt(),7);
    detail["id"]=bid;
    CHECK_EQ(council::request(db,"",detail)["apexKills"].asInt(),0);
    auto rows=council::weights(db);CHECK_EQ(rows.size(),2u);
    CHECK_EQ(rows[0]["units"].asInt()+rows[1]["units"].asInt(),1000000);
    CHECK(rows[0]["units"].asInt()>rows[1]["units"].asInt());
    const auto at=db.createSession(aid,"councilAlice"),mt=db.createSession(admin.account->id,"councilAdmin");
    Json view=Json::object();view["action"]="view";
    auto anonymous=council::request(db,"",view);CHECK_EQ(anonymous["me"].asString(),"");CHECK_EQ(anonymous["players"].size(),2u);
    auto signedIn=council::request(db,at,view);CHECK_EQ(signedIn["me"].asString(),aid);CHECK_EQ(signedIn["accountName"].asString(),"councilAlice");
    auto adminView=council::request(db,mt,view);CHECK_EQ(adminView["accountName"].asString(),"councilAdmin");CHECK(adminView["admin"].asBool());
    Json identity=Json::object();identity["action"]="identity";
    const auto councilIdentity=council::request(db,at,identity);
    CHECK_EQ(councilIdentity["me"].asString(),aid);
    CHECK_EQ(councilIdentity["accountName"].asString(),"councilAlice");
    CHECK(!councilIdentity["canClose"].asBool());
    CHECK(councilIdentity["players"].isNull());
    CHECK(councilIdentity["polls"].isNull());
    CHECK(council::request(db,mt,identity)["canClose"].asBool());
    CHECK_EQ(council::request(db,"invalid",identity)["me"].asString(),"");
    Json rankingData=Json::object();rankingData["action"]="ranking-data";
    const auto councilRanking=council::request(db,"",rankingData);
    CHECK_EQ(councilRanking["players"].size(),2u);
    for (const auto& row : councilRanking["players"].items()) {
        CHECK(row["id"].asString() == aid || row["id"].asString() == bid);
        CHECK_EQ(row["recordedSeconds"].asDouble(),0.0);
        CHECK(row["levelScore"].asDouble() > 0);
        CHECK(row["units"].isNull());
    }
    CHECK(councilRanking["polls"].isNull());
    Json create=Json::object();create["action"]="create";create["title"]="Balance update";
    CHECK(!council::request(db,mt,create)["error"].isNull());
    auto out=council::request(db,at,create);CHECK(out["error"].isNull());CHECK_EQ(out["polls"].size(),1u);
    CHECK_NEAR(out["polls"][0]["endsAt"].asDouble()-out["polls"][0]["createdAt"].asDouble(),86400000.0,1);
    Json vote=Json::object();vote["action"]="vote";vote["id"]=out["polls"][0]["id"];vote["choice"]="yes";
    const auto pollId=vote["id"].asString();
    CHECK_EQ(db.storedTable("councilPolls")[pollId]["weightRule"].asInt(),9);
    const std::string frozenSnapshot=db.storedTable("councilPolls")[pollId]["weights"].dump();
    // Simulate an existing v2 poll. Changing rankings or casting votes must not migrate it.
    db.rawTable("councilPolls")[pollId]["weightRule"]=2;
    CHECK(!council::request(db,"invalid",vote)["error"].isNull());
    out=council::request(db,at,vote);const int frozen=out["polls"][0]["yes"].asInt();CHECK(frozen>0);
    db.rawTable("councilActivity")[bid]=10000000;
    vote["choice"]="no";out=council::request(db,at,vote);
    CHECK_EQ(out["polls"][0]["yes"].asInt(),0);CHECK_EQ(out["polls"][0]["no"].asInt(),frozen);CHECK_EQ(out["polls"][0]["count"].asInt(),1);
    CHECK_EQ(db.storedTable("councilPolls")[pollId]["weights"].dump(),frozenSnapshot);
    CHECK_EQ(db.storedTable("councilPolls")[pollId]["weightRule"].asInt(),2);
    CHECK(out["polls"][0]["legacyWeights"].asBool());
    councilNow+=7LL*86400000;CHECK(!council::request(db,at,vote)["error"].isNull());
    CHECK(db.save());Database reloaded;CHECK(reloaded.load(path,error));CHECK_EQ(reloaded.storedTable("councilPolls").size(),1u);
}

TEST(council_empty_and_failed_save_do_not_accept_vote) {
    Database empty;CHECK_EQ(council::weights(empty).size(),0u);
    Database db;std::string error;CHECK(db.load("/tmp/florr-council-no-directory/db.json",error));
    auto a=db.createUser("councilFailure","password123");CHECK(a.ok());a.account->admin=false;
    const auto id=a.account->id;db.progress(id).totalXp=1000;
    auto token=db.createSession(id,a.account->username);
    Json p=Json::object();p["title"]="rollback";p["endsAt"]=static_cast<double>(db.nowMillis())+100000;
    p["weights"]=council::weights(db);p["votes"]=Json::object();db.rawTable("councilPolls")["1"]=p;
    Json vote=Json::object();vote["action"]="vote";vote["id"]="1";vote["choice"]="yes";
    CHECK(!council::request(db,token,vote)["error"].isNull());
    CHECK_EQ(db.storedTable("councilPolls")["1"]["votes"].size(),0u);
}

TEST(council_publish_checks_top_thirty_five_and_rate_limits) {
    const std::string path="/tmp/florr-council-ranks-test.json";std::remove(path.c_str());
    Database db;std::string error;CHECK(db.load(path,error));db.setClock(councilClock);councilNow=2000000;
    std::vector<std::string> ids,tokens;
    for(int i=0;i<36;++i){auto a=db.createUser("rankPlayer"+std::to_string(i),"password123");CHECK(a.ok());a.account->admin=false;ids.push_back(a.account->id);tokens.push_back(db.createSession(a.account->id,a.account->username));db.progress(a.account->id).totalXp=100000000.0 * std::pow(0.85, i);}
    Json view=Json::object();view["action"]="view";
    CHECK(council::request(db,tokens[34],view)["canPublish"].asBool());
    CHECK(!council::request(db,tokens[35],view)["canPublish"].asBool());
    Json create=Json::object();create["action"]="create";create["title"]="Top thirty-five proposal";
    CHECK(!council::request(db,tokens[35],create)["error"].isNull());
    CHECK(council::request(db,tokens[34],create)["error"].isNull());
    CHECK(!council::request(db,tokens[34],create)["error"].isNull());
    councilNow+=86400000;CHECK(council::request(db,tokens[34],create)["error"].isNull());
    councilNow+=86400000;CHECK(council::request(db,tokens[34],create)["error"].isNull());
    // Prior daily polls are now closed, so they do not consume active slots.
    councilNow+=86400000;CHECK(council::request(db,tokens[34],create)["error"].isNull());
    db.progress(ids[35]).totalXp=100000000;
    CHECK(!council::request(db,tokens[34],view)["canPublish"].asBool());
    CHECK(!council::request(db,tokens[34],create)["error"].isNull());
    CHECK(council::request(db,tokens[35],create)["error"].isNull());
    auto guest=db.findUserById(ids[35]);guest->guest=true;
    CHECK(!council::request(db,tokens[35],create)["error"].isNull());
}

TEST(council_cold_start_matches_public_rule_nine) {
    Database db;std::string error;const std::string path="/tmp/florr-council-cold.json";std::remove(path.c_str());CHECK(db.load(path,error));db.setPasswordCost(4);
    std::string first;
    for(int i=0;i<40;++i){auto a=db.createUser("cold"+std::to_string(i),"password123");CHECK(a.ok());a.account->admin=false;db.progress(a.account->id).totalXp=1000000;if(i==0)first=a.account->id;}
    db.rawTable("councilActivity")[first]=60;
    auto rows=council::weights(db);int total=0;for(const auto& row:rows.items()){total+=row["units"].asInt();CHECK_NEAR(row["units"].asInt(),row["id"].asString()==first?512500:12500,1);}CHECK_EQ(total,1000000);
}

TEST(council_weights_ignore_archived_legacy_level_credit) {
    Database db;std::string error;const std::string path="/tmp/florr-council-legacy.json";std::remove(path.c_str());CHECK(db.load(path,error));
    auto a=db.createUser("legacyPlayer","password123"),m=db.createUser("legacyAdmin","password123");CHECK(a.ok());CHECK(m.ok());a.account->admin=false;m.account->admin=true;
    const auto id=a.account->id;db.progress(id).totalXp=10000000;db.rawTable("councilActivity")[id]=120;
    CHECK(council::initializeLegacyActivity(db));const auto saved=db.storedTable("councilLegacyActivity");
    const int level=levelFromTotalXp(db.progress(id).totalXp).level;const double credit=9.0*(level-1)*(level-1);
    CHECK_NEAR(saved["accounts"][id]["seconds"].asDouble(),credit,0.001);CHECK(saved["accounts"][m.account->id].isNull());
    db.progress(id).totalXp=1e12;auto b=db.createUser("newPlayerLater","password123");b.account->admin=false;db.progress(b.account->id).totalXp=10000000;
    CHECK(council::initializeLegacyActivity(db));CHECK_EQ(db.storedTable("councilLegacyActivity").dump(),saved.dump());
    const auto rows=council::weights(db);for(const auto& row:rows.items())if(row["id"].asString()==id){CHECK_NEAR(row["recordedSeconds"].asDouble(),120,0.001);CHECK_NEAR(row["seconds"].asDouble(),120,0.001);CHECK(row["creditedSeconds"].isNull());}
    db.markDirty();CHECK(db.save());Database reload;CHECK(reload.load(path,error));CHECK(council::initializeLegacyActivity(reload));CHECK_EQ(reload.storedTable("councilLegacyActivity").dump(),saved.dump());
}

TEST(council_hyper_details_keep_history_without_presets_or_extra_copies) {
    Database db;std::string error;const std::string path="/tmp/florr-council-history.json";std::remove(path.c_str());CHECK(db.load(path,error));db.setClock(councilClock);councilNow=1000000000;
    auto a=db.createUser("historyPlayer","password123");CHECK(a.ok());a.account->admin=false;const auto id=a.account->id;
    auto& p=db.progress(id);p.setItemCount(Rarity::Apex,"petal_rose",2);p.loadout.resize(1);StoredItem worn;worn.rarity=Rarity::Apex;worn.petalType="egg";p.loadout[0]=worn;p.loadoutPresets["K1"]=p.loadout;
    CHECK(db.save());Json input=Json::object();input["action"]="player";input["id"]=id;
    auto out=council::request(db,"",input);CHECK_EQ(out["current"].size(),2u);CHECK_EQ(out["history"].size(),2u);
    int count=0;for(const auto& row:out["current"].items())count+=row["count"].asInt();CHECK_EQ(count,3);
    // Table caches serialized rows after save. Reacquire the mutable record,
    // as production mutations must, to invalidate that row before removing its last H.
    auto& updated=db.progress(id);updated.setItemCount(Rarity::Apex,"petal_rose",0);updated.loadout[0].reset();councilNow+=60000;db.markDirty();CHECK(db.save());
    Database reload;CHECK(reload.load(path,error));out=council::request(reload,"",input);CHECK_EQ(out["current"].size(),0u);CHECK_EQ(out["history"].size(),2u);
    CHECK_EQ(reload.findProgress(id)->itemCount(Rarity::Apex,"petal_rose"),0);
    CHECK(!reload.findProgress(id)->loadout[0].has_value());
    CHECK_EQ(reload.findProgress(id)->loadoutPresets.at("K1").size(),1u);
    for(const auto& row:out["history"].items()){CHECK(!row["holding"].asBool());CHECK_EQ(row["firstSeenAt"].asInt64(),1000000000);CHECK_EQ(row["lastSeenAt"].asInt64(),1000000000);}
    CHECK(out["inventory"].isNull());CHECK(out["sessions"].isNull());CHECK(out["passwordHash"].isNull());
}


TEST(council_counts_only_bag_and_equipped_apex_once) {
    Database db;
    db.setPasswordCost(4);
    auto account = db.createUser("holdingRanks", "password123");
    CHECK(account.ok());
    account.account->admin = false;
    auto& record = db.progress(account.account->id);
    record.totalXp = 1000;
    record.setItemCount(Rarity::PermanentHyper, "petal_rose", 2);
    record.setItemCount(Rarity::Ascendant, "petal_basic", 3);
    record.setItemCount(Rarity::Admin, "petal_rose", 20);
    StoredItem worn;
    worn.petalType = "egg";
    worn.rarity = Rarity::Ascendant;
    record.loadout = {worn};
    record.loadoutPresets["K1"] = record.loadout;

    auto rows = council::weightInputs(db);
    CHECK_EQ(rows.size(), 1u);
    CHECK_EQ(rows[0]["apexCount"].asInt(), 4);
    CHECK_EQ(rows[0]["qCount"].asInt(), 0);
    worn.rarity=Rarity::Zenith;
    record.loadout.push_back(worn);
    record.loadoutPresets["K1"]=record.loadout;
    record.setItemCount(Rarity::Zenith,"petal_rose",1);
    Json detail=Json::object();detail["action"]="player";detail["id"]=account.account->id;
    const auto out=council::request(db,"",detail);
    CHECK_EQ(out["qCount"].asInt(),2);
    CHECK_EQ(out["qHoldings"].size(),2u);
    CHECK_EQ(out["apexCount"].asInt(),4);
    CHECK_EQ(council::weightInputs(db)[0]["qCount"].asInt(),2);
}

TEST(council_level_time_and_apex_budgets) {
    Database db;std::string error;const std::string path="/tmp/florr-council-equal.json";std::remove(path.c_str());CHECK(db.load(path,error));db.setPasswordCost(4);
    auto a=db.createUser("equalA","password123"),b=db.createUser("equalB","password123");a.account->admin=false;b.account->admin=false;
    db.progress(a.account->id).totalXp=10000000;db.progress(b.account->id).totalXp=1000000;
    db.progress(b.account->id).setItemCount(Rarity::Ascendant,"petal_basic",1000);
    db.rawTable("councilActivity")[a.account->id]=3600;db.rawTable("councilActivity")[b.account->id]=3600;
    double level=0,time=0,petals=0;int total=0;
    const auto ranked=council::weights(db);for(const auto& row:ranked.items()) {
        level+=row["levelContribution"].asDouble();time+=row["activityContribution"].asDouble();petals+=row["apexContribution"].asDouble();total+=row["units"].asInt();
        CHECK_NEAR(row["levelScore"].asDouble(),row["level"].asInt()-1,0.00001);
    }
    CHECK_NEAR(level,.45,0.000001);CHECK_NEAR(time,.50,0.000001);CHECK_NEAR(petals,.05,0.000001);CHECK_EQ(total,1000000);
}

TEST(council_activity_credits_real_seconds_at_twenty_tps_and_stops_when_idle) {
    using namespace testsupport;
    const auto dir=twoMapDataDir("council-activity20");
    Harness h("council-activity20",[](const std::string& path){seedUser(path,"activePlayer","password123");},dir,0);
    CHECK(h.ready);if(!h.ready)return;
    NetClient c;CHECK(loginAs(h,c,"activePlayer","password123"));c.joinGame(1280,720);
    CHECK(h.stepUntil({&c},[&]{auto* s=GameServerPeer::sessionOf(h.server,"activePlayer");return s&&s->playing();}));
    auto* session=GameServerPeer::sessionOf(h.server,"activePlayer");if(!session||!session->playing())return;
    session->councilActiveUntil=h.clock+100000;const auto id=session->userId;
    h.step(net::kTicksPerSecond,{&c});const double before=h.server.database().findProgress(id)->extra["councilActiveSeconds"].asDouble();
    h.step(2*net::kTicksPerSecond,{&c});const double after=h.server.database().findProgress(id)->extra["councilActiveSeconds"].asDouble();
    CHECK_NEAR(after-before,2,0.001);
    session->councilActiveUntil=h.clock-1;h.step(2*net::kTicksPerSecond,{&c});
    CHECK_NEAR(h.server.database().findProgress(id)->extra["councilActiveSeconds"].asDouble(),after,0.001);
}

TEST(council_account_activity_preserves_historical_baseline_on_reload) {
    const std::string path="/tmp/florr-council-account-activity.json";std::remove(path.c_str());
    Database db;std::string error;CHECK(db.load(path,error));db.setPasswordCost(4);
    auto user=db.createUser("activityHistory","password123");CHECK(user.ok());if(!user.ok())return;
    user.account->admin=false;const auto id=user.account->id;
    db.progress(id).totalXp=1000;db.progress(id).extra["councilActiveSeconds"]=9.5;
    db.rawTable("councilActivity")[id]=120;db.markDirty();CHECK(db.save());
    Database loaded;CHECK(loaded.load(path,error));
    CHECK_NEAR(loaded.storedTable("councilActivity")[id].asDouble(),120,0.001);
    const auto rows=council::weights(loaded);bool found=false;
    for(const auto& row:rows.items())if(row["id"].asString()==id){found=true;CHECK_NEAR(row["recordedSeconds"].asDouble(),129.5,0.001);}
    CHECK(found);
}

TEST(council_early_close_requires_server_admin_and_freezes_votes) {
 const std::string path="/tmp/florr-council-close-test.json";std::remove(path.c_str());
 Database db;std::string error;CHECK(db.load(path,error));db.setClock(councilClock);
 auto a=db.createUser("aqa","password123");const auto aid=a.account->id;a.account->admin=false;
 auto m=db.createUser("operator","password123");const auto mid=m.account->id;m.account->admin=true;
 db.progress(aid).totalXp=1000;
 const auto at=db.createSession(aid,"aqa"),mt=db.createSession(mid,"operator");
 Json create=Json::object();create["action"]="create";create["title"]="Close test";
 auto out=council::request(db,at,create);CHECK(out["error"].isNull());
 Json close=Json::object();close["action"]="close";close["id"]=out["polls"][0]["id"];
 CHECK(!council::request(db,at,close)["error"].isNull());
 out=council::request(db,mt,close);CHECK(out["error"].isNull());CHECK(out["polls"][0]["closed"].asBool());
 CHECK_EQ(out["polls"][0]["result"].asString(),"tied");
 close["action"]="vote";close["choice"]="yes";CHECK(!council::request(db,at,close)["error"].isNull());
 std::remove(path.c_str());
}

TEST(council_delegated_account_can_close_after_reload_and_in_both_shard_views) {
 const std::string path="/tmp/florr-council-delegated-test.json";std::remove(path.c_str());
 Database db;std::string error;CHECK(db.load(path,error));
 auto a=db.createUser("designatedPlayer","password123");const auto id=a.account->id;a.account->admin=false;
 auto b=db.createUser("aqa","password123");const auto other=b.account->id;b.account->admin=false;
 db.progress(id).totalXp=1000;db.progress(other).totalXp=1000;
 const auto token=db.createSession(id,"designatedPlayer"),outsider=db.createSession(other,"aqa");
 Json view=Json::object();view["action"]="view";
 CHECK(!council::request(db,token,view)["canClose"].asBool());
 db.rawTable("councilManagers")[id]=true;db.markDirty();CHECK(db.save());
 Database loaded;CHECK(loaded.load(path,error));
 auto state=council::request(loaded,token,view);
 CHECK(state["canClose"].asBool());CHECK(!state["admin"].asBool());CHECK_EQ(state["players"].size(),2u);
 CHECK(!council::request(loaded,outsider,view)["canClose"].asBool());
 CHECK(!council::request(loaded,"",view)["canClose"].asBool());
 Json root;CHECK(Json::parseFile(path,root,error));
 Json shared=Json::object();shared["globals"]=root;shared["sequence"]=0;shared["accounts"]=Json::object();
 for(const auto& row:root["players"].members())shared["accounts"][row.first]["record"]=row.second;
 for(int shard=0;shard<2;++shard){shards::CouncilProjection projection;CHECK(projection.initialize(shared,error));
   CHECK(projection.view(token,view)["canClose"].asBool());}
 Json create=Json::object();create["action"]="create";create["title"]="Delegated close";
 auto out=council::request(loaded,token,create);CHECK(out["error"].isNull());
 Json close=Json::object();close["action"]="close";close["id"]=out["polls"][0]["id"];close["admin"]=true;
 CHECK(!council::request(loaded,outsider,close)["error"].isNull());
 out=council::request(loaded,token,close);CHECK(out["error"].isNull());CHECK(out["polls"][0]["closed"].asBool());
 CHECK(!loaded.findUserById(id)->admin);std::remove(path.c_str());
}


#include "test.h"
#include "server_harness.h"
#include "server/council.h"
#include <array>
#include <cmath>
#include <cstdio>
using namespace flix;
using namespace flix::testsupport;

TEST(playtime3756_real_input_idle_hold_disconnect_and_angle_seam) {
    const std::array<const char*,11> names{{"idle3756","move3756","attack3756","turn3756","left3756","seam3756","jitter3756","replay3756","view3756","nosend3756","moveSeam3756"}};
    const auto dir=twoMapDataDir("playtime3756");
    Harness h("playtime3756",[&](const std::string& path){for(auto n:names)seedUser(path,n,"testpassword");},dir,0);
    CHECK(h.ready);if(!h.ready)return;
    std::array<NetClient,11> clients;
    std::array<std::string,11> ids;
    std::vector<NetClient*> connected;
    for(std::size_t n=0;n<names.size();++n){
        CHECK(loginAs(h,clients[n],names[n],"testpassword"));
        clients[n].joinGame(1280,720);
        CHECK(h.stepUntil({&clients[n]},[&]{auto* s=GameServerPeer::sessionOf(h.server,names[n]);return s&&s->playing();}));
        auto* s=GameServerPeer::sessionOf(h.server,names[n]);
        if(!s||!s->playing())return;
        ids[n]=s->userId;connected.push_back(&clients[n]);
    }
    const auto seconds=[&](int n){return h.server.database().findProgress(ids[n])->extra["councilActiveSeconds"].asDouble();};
    std::array<double,11> initial{},at35{},at60{},final{};
    for(int n=0;n<11;++n)initial[n]=seconds(n);
    const double start=h.clock;
    for(int tick=0;tick<1800;++tick){
        if(tick%20==0){
            const int sec=tick/20;
            for(int n=0;n<11;++n){
                if((n==4&&sec>=10)||(n==9&&sec>0))continue;
                net::InputFrame in;in.sequence=static_cast<std::uint32_t>(sec+1);
                if(n==1||n==4||n==9)in.moveStrength=1;
                if(n==2)in.flags=net::InputAttack;
                if(n==3)in.aimAngle=(sec/20)%2?.5:0;
                if(n==5)in.aimAngle=sec%2?kPi-.001:-kPi+.001;
                if(n==6)in.aimAngle=sec%2?.001:-.001;
                if(n==7){in.sequence=1;in.flags=sec%2?net::InputAttack:0;}
                if(n==8){in.viewportWidth=sec%2?1280:1920;in.viewportHeight=720;in.flags=sec%2?net::InputHideForeignPets:0;}
                if(n==10)in.moveAngle=sec%2?kPi-.001:-kPi+.001;
                CHECK(clients[n].sendInput(in));
            }
            if(sec==10){clients[4].disconnect();connected.erase(std::find(connected.begin(),connected.end(),&clients[4]));}
        }
        h.step(1,connected);
        if(tick==699)for(int n=0;n<11;++n)at35[n]=seconds(n)-initial[n];
        if(tick==1199)for(int n=0;n<11;++n)at60[n]=seconds(n)-initial[n];
    }
    CHECK_NEAR((h.clock-start)/1000,90,.001);
    for(int n=0;n<11;++n){
        final[n]=seconds(n)-initial[n];
        std::printf("CASE %s at35=%.3f at60=%.3f at90=%.3f\n",names[n],at35[n],at60[n],final[n]);
        CHECK(final[n]<=91);
        if(n==3){CHECK(final[n]>=60);continue;}
        if(n==4){CHECK(final[n]<=11);CHECK_NEAR(final[n],at35[n],.001);continue;}
        if(n==1||n==2||n==5||n==9||n==10){CHECK(final[n]>=28);CHECK(final[n]<=31);CHECK_NEAR(final[n],at35[n],.001);continue;}
        CHECK_NEAR(final[n],0,.001);
    }
    CHECK(GameServerPeer::sessionOf(h.server,names[4])==nullptr);
}

TEST(council_one_q_equals_five_apex_with_square_root_after_addition) {
    Database db;db.setPasswordCost(4);
    for (const auto* name : {"qonly","apexonly","combined"}) {
        const auto account=db.createUser(name,"password123");
        CHECK(account.ok());
        if (!account.ok()) return;
        account.account->admin=false;
        auto& p=db.progress(account.account->id);
        p.totalXp=10000;
        if (account.account->username!="apexonly") p.setItemCount(Rarity::Zenith,"petal_rose",1);
        if (account.account->username!="qonly") p.setItemCount(Rarity::Ascendant,"petal_rock",
            account.account->username=="combined"?15:5);
    }
    const auto rows=council::weights(db);
    CHECK_EQ(rows.size(),3u);
    int total=0;
    for (const auto& row : rows.items()) {
        const int units=row["units"].asInt();
        CHECK_NEAR(units,row["name"].asString()=="combined"?341667:329167,1);
        total+=units;
    }
    CHECK_EQ(total,1000000);
}

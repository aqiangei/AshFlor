#include "test.h"
#include "server_harness.h"
using namespace flix;
using namespace flix::testsupport;
namespace {
void seed(const std::string& path){
 for(const char* name:{"leader","member","deputy","outsider"})seedUser(path,name,"password7");
 Database db;std::string error;CHECK(db.load(path,error));
 auto& g=db.rawTable("guilds")["OLD"];g["name"]="OLD";g["leaderUsername"]="leader";g["memberUsernames"].push("leader");g["memberUsernames"].push("member");g["memberUsernames"].push("deputy");g["deputyUsernames"].push("deputy");
 auto& other=db.rawTable("guilds")["OTHER"];other["name"]="OTHER";other["leaderUsername"]="outsider";other["memberUsernames"].push("outsider");db.markDirty();db.save();
}
bool saw(const NetClient& c,const std::string& text){for(const auto& line:c.chat())if(line.text.find(text)!=std::string::npos)return true;return false;}
bool muted(Harness& h,const char* name){auto& db=GameServerPeer::authorityDb(h.server);auto account=std::as_const(db).findUser(name);return account&&db.storedTable("guilds")["OLD"]["mutedUntilMillis"][account->id].asDouble()>db.nowMillis();}
}
TEST(guild_channel_mute_blocks_only_guild_and_can_be_reversed_and_saved){
 Harness h("guild-channel-scope",seed,dataDir(),0);CHECK(h.ready);if(!h.ready)return;
 NetClient leader,member;CHECK(loginAs(h,leader,"leader","password7"));CHECK(loginAs(h,member,"member","password7"));
 leader.sendChat("/guild-mute MEMBER");CHECK(h.stepUntil({&leader,&member},[&]{return muted(h,"member");},60));
 if(!muted(h,"member"))return;
 member.sendChat("/g blocked-guild-line");h.step(12,{&leader,&member});CHECK(!saw(leader,"blocked-guild-line"));CHECK(saw(member,"暂时不能"));
 member.sendChat("global-still-works");CHECK(h.stepUntil({&leader,&member},[&]{return saw(leader,"global-still-works");},60));
 auto& db=GameServerPeer::authorityDb(h.server);CHECK(!std::as_const(db).findUser("member")->muted);CHECK(db.save());
 Database reload;std::string error;CHECK(reload.load(h.dbPath,error));auto id=std::as_const(reload).findUser("member")->id;CHECK(reload.storedTable("guilds")["OLD"]["mutedUntilMillis"][id].asDouble()>reload.nowMillis());
 leader.sendChat("/guild-unmute member");CHECK(h.stepUntil({&leader,&member},[&]{return !muted(h,"member");},60));
 member.sendChat("/g guild-restored");CHECK(h.stepUntil({&leader,&member},[&]{return saw(leader,"guild-restored");},60));
}
TEST(guild_channel_mute_requires_its_leader_and_same_guild_membership){
 Harness h("guild-channel-permissions",seed,dataDir(),0);CHECK(h.ready);if(!h.ready)return;
 NetClient leader,member,deputy,outsider;for(auto entry:{std::pair<NetClient*,const char*>{&leader,"leader"},{&member,"member"},{&deputy,"deputy"},{&outsider,"outsider"}})CHECK(loginAs(h,*entry.first,entry.second,"password7"));
 auto clients=std::vector<NetClient*>{&leader,&member,&deputy,&outsider};
 member.sendChat("/guild-mute deputy");h.step(12,clients);CHECK(!muted(h,"deputy"));CHECK(saw(member,"仅会长"));
 deputy.sendChat("/guild-mute member");h.step(12,clients);CHECK(!muted(h,"member"));CHECK(saw(deputy,"仅会长"));
 outsider.sendChat("/guild-mute member");h.step(12,clients);CHECK(!muted(h,"member"));CHECK(saw(outsider,"请选择"));
 leader.sendChat("/guild-mute leader");h.step(12,clients);CHECK(!muted(h,"leader"));CHECK(saw(leader,"不能对自己"));
 leader.sendChat("/guild-mute member");CHECK(h.stepUntil(clients,[&]{return muted(h,"member");},60));
 deputy.sendChat("/guild-unmute member");h.step(12,clients);CHECK(!muted(h,"member"));
}
TEST(guild_channel_mute_keeps_legacy_guild_records_working){
 Harness h("guild-channel-legacy",seed,dataDir(),0);CHECK(h.ready);if(!h.ready)return;
 NetClient leader,member;CHECK(loginAs(h,leader,"leader","password7"));CHECK(loginAs(h,member,"member","password7"));
 member.sendChat("/g legacy-guild-chat");CHECK(h.stepUntil({&leader,&member},[&]{return saw(leader,"legacy-guild-chat");},60));CHECK(!muted(h,"member"));
}

TEST(guild_channel_mute_new_leader_can_restore_own_chat_after_transfer){
 Harness h("guild-channel-transfer",seed,dataDir(),0);CHECK(h.ready);if(!h.ready)return;
 NetClient leader,member;CHECK(loginAs(h,leader,"leader","password7"));CHECK(loginAs(h,member,"member","password7"));
 leader.sendChat("/guild-mute member");CHECK(h.stepUntil({&leader,&member},[&]{return muted(h,"member");},60));
 leader.sendChat("/guild-transfer member");CHECK(h.stepUntil({&leader,&member},[&]{return GameServerPeer::authorityDb(h.server).storedTable("guilds")["OLD"]["leaderUsername"].asString()=="member";},60));
 member.sendChat("/guild-unmute member");CHECK(h.stepUntil({&leader,&member},[&]{return !muted(h,"member");},60));
 member.sendChat("/g new-leader-restored");CHECK(h.stepUntil({&leader,&member},[&]{return saw(leader,"new-leader-restored");},60));
 leader.sendChat("/guild-mute member");h.step(12,{&leader,&member});CHECK(!muted(h,"member"));CHECK(saw(leader,"仅会长"));
}

namespace {std::int64_t guildTestNow=0;std::int64_t guildClock(){return guildTestNow;}}
TEST(guild_channel_mute_expires_and_stacks_only_to_sixty_minutes){
 Harness h("guild-channel-expiry",seed,dataDir(),0);CHECK(h.ready);if(!h.ready)return;
 NetClient leader,member;CHECK(loginAs(h,leader,"leader","password7"));CHECK(loginAs(h,member,"member","password7"));
 auto& db=GameServerPeer::authorityDb(h.server);guildTestNow=db.nowMillis();db.setClock(guildClock);const auto start=guildTestNow;
 const auto id=std::as_const(db).findUser("member")->id;auto until=[&]{return db.storedTable("guilds")["OLD"]["mutedUntilMillis"][id].asDouble();};
 leader.sendChat("/guild-mute member 30");CHECK(h.stepUntil({&leader,&member},[&]{return until()==start+30*60000.0;},60));
 leader.sendChat("/guild-mute member 30");CHECK(h.stepUntil({&leader,&member},[&]{return until()==start+60*60000.0;},60));
 leader.sendChat("/guild-mute member 30");h.step(12,{&leader,&member});CHECK_EQ(until(),start+60*60000.0);
 leader.sendChat("/guild-mute member 31");h.step(12,{&leader,&member});CHECK_EQ(until(),start+60*60000.0);CHECK(saw(leader,"用法"));
 guildTestNow=start+60*60000-1;member.sendChat("/g before-expiry");h.step(12,{&leader,&member});CHECK(!saw(leader,"before-expiry"));
 guildTestNow+=1;member.sendChat("/g after-expiry");CHECK(h.stepUntil({&leader,&member},[&]{return saw(leader,"after-expiry");},60));CHECK(!muted(h,"member"));
}

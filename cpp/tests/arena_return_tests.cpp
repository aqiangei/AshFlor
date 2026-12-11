
#include "tests/test.h"
#include "tests/server_harness.h"
using namespace flix;
using namespace flix::testsupport;
static bool returning(const NetClient& c) { return c.returnPending(); }
static bool busy(const NetClient& c) { return c.lobbyBusy(); }
TEST(classic_exit_waits_for_the_restored_profile_before_showing_lobby_loadout) {
 Harness h("arena-return-fence",[](const std::string& path){
  seedUser(path,"fighter","password7");Database db;std::string error;db.load(path,error);
  const auto* user=std::as_const(db).findUser("fighter");if(!user)return;
  auto& progress=db.progress(user->id);progress.skills.set(SkillId::Loadout,4);
  for(int level=1;level<100;++level)progress.totalXp+=xpForNextLevel(level);
  db.markDirty();db.save();
 });
 CHECK(h.ready);if(!h.ready)return;
 NetClient client;CHECK(loginAs(h,client,"fighter","password7"));
 const int accountSlots=client.profile().loadoutSlotCount();CHECK_EQ(accountSlots,10);
 client.joinGame(900,720);
 CHECK(h.stepUntil({&client},[&]{return client.status()==NetClient::Status::Playing&&client.view().realm()!=Realm::Arena;}));
 const auto worldRevision=client.profile().revision;
 client.leaveGame();CHECK(!returning(client));CHECK(!busy(client));
 CHECK(h.stepUntil({&client},[&]{return client.profile().revision>worldRevision;}));
 const auto enterArena=[&]{
  client.joinGame(900,720,kClassicArenaSpawnChoice,"Fighter");
  return h.stepUntil({&client},[&]{return client.status()==NetClient::Status::Playing&&client.view().realm()==Realm::Arena&&client.profile().loadoutSlotCount()==5;});
 };
 CHECK(enterArena());
 client.sendPing();h.step(4,{&client});const auto pingBefore=client.averagePingMillis();
 client.leaveGame();
 CHECK_EQ(client.status(),NetClient::Status::LoggedIn);CHECK(returning(client));CHECK(busy(client));
 // The temporary profile may still exist internally, but must never render.
 CHECK_EQ(client.profile().loadoutSlotCount(),5);
 client.joinGame(900,720);CHECK(!client.joinPending());
 CHECK(h.stepUntil({&client},[&]{return !returning(client)&&client.profile().loadoutSlotCount()==accountSlots;}));
 CHECK(!busy(client));CHECK_EQ(client.averagePingMillis(),pingBefore);
 CHECK(enterArena());client.leaveGame();CHECK(returning(client));
 client.logout();CHECK(!returning(client));CHECK(!busy(client));h.step(4,{&client});
 client.requestLogin("fighter","password7");
 CHECK(h.stepUntil({&client},[&]{return client.status()==NetClient::Status::LoggedIn&&client.profile().loadoutSlotCount()==accountSlots;}));
 CHECK(enterArena());client.leaveGame();CHECK(returning(client));client.disconnect();CHECK(!returning(client));CHECK(!busy(client));
}

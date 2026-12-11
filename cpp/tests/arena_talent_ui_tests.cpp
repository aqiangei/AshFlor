
#include "client/ui/menus.h"
#include "client/ui/text.h"
#include "tests/test.h"
#include "tests/server_harness.h"
#include "client/ui/text_select.h"
#include <iostream>
using namespace flix;
using namespace flix::testsupport;
TEST(classic_arena_talent_panel_explains_disabled_talents_and_restores_account_after_exit) {
 Harness h("classic-talents-ui",[](const std::string& path){
  seedUser(path,"fighter","password7");Database db;std::string error;db.load(path,error);
  const auto* user=std::as_const(db).findUser("fighter");if(!user)return;
  auto& record=db.progress(user->id);
  for(int level=1;level<100;++level)record.totalXp+=xpForNextLevel(level);
  record.skills.set(SkillId::Loadout,4);db.markDirty();db.save();
 });
 CHECK(h.ready);if(!h.ready)return;
 std::string fontError;CHECK(ui::Fonts::init(dataDir(),fontError));
 NetClient client;CHECK(loginAs(h,client,"fighter","password7"));
 const int originalSlots=client.profile().loadoutSlotCount();CHECK(originalSlots>5);
 client.joinGame(900,720,kClassicArenaSpawnChoice,"Fighter");
 CHECK(h.stepUntil({&client},[&]{return client.status()==NetClient::Status::Playing&&client.view().realm()==Realm::Arena&&client.profile().loadoutSlotCount()==5;}));
 CHECK(client.profile().talentPoints()>0);
 Canvas canvas=Canvas::createVirtual(900,980);Window window;SpriteCache sprites;WorldRenderer renderer;ClientSettings settings;DragState drag;
 for(auto lang:{ui::Language::Zh,ui::Language::En})for(auto size:{Vec2{900,720},Vec2{745,980}}){
  ui::setLanguage(lang);TalentsPanel panel;MenuContext ctx{canvas,window,client,sprites,renderer,settings,drag};
  ctx.bounds=TalentsPanel::bounds(int(size.x),int(size.y));ctx.dt=.016;
  auto& select=ui::TextSelect::instance();select.beginFrame();ui::TextCaptureScope capture(true);
  CHECK(panel.render(ctx));bool sawDisabled=false,sawTP=false;
  for(const auto& run:select.runs()){
   sawDisabled|=run.text.find("本模式不使用常规天赋")!=std::string::npos||run.text.find("does not use ordinary talents")!=std::string::npos;
   sawTP|=run.text=="TP";
  }
  CHECK(sawDisabled);CHECK(!sawTP);
 }
 const auto revision=client.profile().revision;
 client.leaveGame();
 std::cout<<"8680 diagnostic: immediately after LeaveGame slots="<<client.profile().loadoutSlotCount()<<", account slots="<<originalSlots<<"\n";
 CHECK(h.stepUntil({&client},[&]{return client.profile().revision>revision&&client.profile().loadoutSlotCount()==originalSlots;}));
 CHECK_EQ(client.profile().skills.level(SkillId::Loadout),4);
 std::cout<<"8675: four language/viewport states checked; account talents restored by server\n";
}

TEST(rift_talent_panel_uses_the_disabled_run_view) {
 Harness h("rift-talents-ui",[](const std::string& path){
  seedUser(path,"riftreader","password7");Database db;std::string error;db.load(path,error);
  const auto* user=std::as_const(db).findUser("riftreader");if(!user)return;
  auto& progress=db.progress(user->id);for(int level=1;level<100;++level)progress.totalXp+=xpForNextLevel(level);
  db.markDirty();db.save();
 },dataDir(),0);
 CHECK(h.ready);if(!h.ready)return;
 std::string error;CHECK(ui::Fonts::init(dataDir(),error));
 NetClient client;client.setWorldMaps(&h.server.worldMaps());CHECK(loginAs(h,client,"riftreader","password7"));
 client.joinGame(900,720);
 CHECK(h.stepUntil({&client},[&]{return client.status()==NetClient::Status::Playing;}));
 const auto* map=h.server.worldMaps().forRealm(Realm::Overworld);const MapElement* pad=nullptr;
 for(const auto& element:map->elements())if(element.padId=="rift")pad=&element;
 CHECK(pad!=nullptr);if(!pad)return;
 Entity body=NULL_ENTITY;Query<PlayerTag,Transform>{h.server.world()}.each([&](Entity e,PlayerTag&,Transform&){body=e;});
 CHECK(body!=NULL_ENTITY);if(body==NULL_ENTITY)return;
 h.server.world().get<Health>(body).invulnerableUntilMillis=std::numeric_limits<double>::infinity();
 h.clock+=4.0*60*60*1000;CHECK(h.stepUntil({&client},[&]{return client.riftOpen();}));
 for(int attempt=0;attempt<100&&!client.inRiftMap();++attempt){
  if(auto* at=h.server.world().tryGet<Transform>(body))at->position=pad->centre();
  h.step(1,{&client});
 }
 CHECK(client.inRiftMap());if(!client.inRiftMap())return;
 CHECK(client.profile().talentPoints()>0);
 Canvas canvas=Canvas::createVirtual(900,980);Window window;SpriteCache sprites;WorldRenderer renderer;ClientSettings settings;DragState drag;
 for(auto lang:{ui::Language::Zh,ui::Language::En})for(auto size:{Vec2{900,720},Vec2{745,980}}){
  ui::setLanguage(lang);TalentsPanel panel;MenuContext ctx{canvas,window,client,sprites,renderer,settings,drag};ctx.bounds=TalentsPanel::bounds(size.x,size.y);
  auto& select=ui::TextSelect::instance();select.beginFrame();ui::TextCaptureScope capture(true);CHECK(panel.render(ctx));
  bool explanation=false,points=false;
  for(const auto& run:select.runs()){explanation|=run.text.find("本模式不使用常规天赋")!=std::string::npos||run.text.find("does not use ordinary talents")!=std::string::npos;points|=run.text=="TP";}
  CHECK(explanation);CHECK(!points);
 }
}

#include "test.h"
#include "test_data.h"
#include "server/systems/loot.h"
using namespace flix;
namespace flix {
struct MixedDropGradingTestPeer {
 static std::size_t choose(LootSystem& loot,const std::vector<DropTables::Entry>& rows,Rng& rng) {
  loot.selected_.clear();for(const auto& row:rows)loot.selected_.push_back(&row);
  return loot.pickFeatured(rng);
 }
};
}
namespace {
DropTables::Entry legacy(double weight){DropTables::Entry e;e.probability=weight;return e;}
DropTables::Entry cdf(double weight){auto e=legacy(weight);e.rates={{{Rarity::Common,1.0}}};return e;}
}
TEST(mixed_drop_grading_cdf_rows_cannot_consume_the_legacy_slot){
 LootSystem loot;Rng rng{724};
 for(auto rows:{std::vector<DropTables::Entry>{cdf(1),legacy(.0125)},std::vector<DropTables::Entry>{legacy(.0125),cdf(1)}}){
  int wrong=0;for(int i=0;i<1000;++i){auto n=MixedDropGradingTestPeer::choose(loot,rows,rng);wrong+=!rows[n].rates.empty();}CHECK_EQ(wrong,0);
 }
}
TEST(mixed_drop_grading_preserves_legacy_weights_and_zero_fallback){
 LootSystem loot;Rng rng{725};int a=0,b=0;
 std::vector<DropTables::Entry> rows{cdf(10),legacy(1),cdf(10),legacy(3)};
 for(int i=0;i<8000;++i){auto n=MixedDropGradingTestPeer::choose(loot,rows,rng);a+=n==1;b+=n==3;}
 CHECK_EQ(a+b,8000);CHECK_NEAR(a/8000.0,.25,.025);
 rows={legacy(0),cdf(1),legacy(0),cdf(1)};CHECK_EQ(MixedDropGradingTestPeer::choose(loot,rows,rng),2u);
 rows={cdf(1)};CHECK_EQ(MixedDropGradingTestPeer::choose(loot,rows,rng),rows.size());
 rows={};CHECK_EQ(MixedDropGradingTestPeer::choose(loot,rows,rng),0u);
}
TEST(mixed_drop_grading_rare_cactus_can_drop_its_golden_petal){
 ContentRegistry c;std::string error;CHECK(c.loadFiles(testsupport::dataFile("mobs.json"),testsupport::dataFile("petals.json"),error));
 World w;CommandBuffer commands{w};EventQueue events;SpatialGrid grid;Rng rng{81927};LootSystem loot;
 CHECK(loot.loadTables(c,testsupport::dataFile("mob_drops.json"),error));
 Entity player=w.create();w.add<PlayerTag>(player);w.add<Transform>(player,Transform{{10000,10000},0});w.add<Health>(player,Health{100,100,0,0});w.add<PlayerAccount>(player,PlayerAccount{"audit","audit",77,false});
 for(int i=0;i<200;++i){auto corpse=w.create();w.add<MobTag>(corpse);w.add<MobType>(corpse,MobType{c.mobIndex("cactus"),Rarity::Rare,1});w.add<Transform>(corpse,Transform{{1000,1000},0});w.add<Health>(corpse,Health{0,100,0,0});Bounty bounty;bounty.credit(player,100,77);w.add<Bounty>(corpse,bounty);w.add<Dead>(corpse,Dead{NULL_ENTITY});loot.run(w,grid,c,rng,i,0,commands,events);commands.flush();w.destroy(corpse);}
 int golden=0,ordinary=0,goldenAboveChaff=0;Query<DropTag,DropItem>{w}.each([&](Entity,DropTag&,DropItem& drop){if(c.petal(drop.configIndex).id=="golden_cactus"){golden+=drop.quantity;if(rarityIndex(drop.rarity)>rarityIndex(Rarity::Common))goldenAboveChaff+=drop.quantity;}if(c.petal(drop.configIndex).id=="cactus")ordinary+=drop.quantity;});
 std::printf("rare cactus 200 kills: golden=%d ordinary=%d goldenAboveChaff=%d\n",golden,ordinary,goldenAboveChaff);CHECK_EQ(golden,6000);CHECK(ordinary>0);CHECK(goldenAboveChaff>3000);
}

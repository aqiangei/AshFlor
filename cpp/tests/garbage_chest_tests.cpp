#include "client/render/sprites.h"
#include "client/render/world_renderer.h"
#include "client/world_view.h"
#include "render_rig.h"
#include "test.h"
#include "test_data.h"
#include "server/systems/loot.h"
#include "shared/game/garbage_contents.h"
#include <cmath>
#include <map>
#include <set>
#include <filesystem>
using namespace flix;
namespace {
const ContentRegistry& garbageRegistry(){static ContentRegistry c;static bool loaded=false;if(!loaded){std::string e;CHECK(c.load(testsupport::dataDir(),e));loaded=true;}return c;}
struct GarbageKill {std::vector<GarbagePetal> visible;std::vector<std::map<std::uint16_t,unsigned>> loot;unsigned entities=0;std::set<Rarity> squareRarities;};
GarbageKill openBag(const ContentRegistry& c,Rarity rarity,std::uint32_t seed,int people=1,int bonus=1,bool orb=false){
    World w;CommandBuffer commands{w};EventQueue events;SpatialGrid grid;Rng rng{713+seed};LootSystem loot;loot.bonusMultiplier=[bonus](Entity){return bonus;};
    std::vector<Entity> players;
    for(int i=0;i<people;++i){const auto p=w.create();players.push_back(p);w.add<PlayerTag>(p);w.add<Transform>(p,Transform{{10000.0+i*100,10000},0});w.add<Health>(p,Health{100,100});w.add<Body>(p,Body{25,1});if(orb){w.add<Loadout>(p);w.get<Loadout>(p).slots[0].configIndex=c.petalIndex("mana_orb");w.get<Loadout>(p).slots[0].rarity=Rarity::Common;}}
    const auto corpse=w.create();const Vec2 at{1000,1000};w.add<MobTag>(corpse);w.add<MobType>(corpse,MobType{c.mobIndex("garbage"),rarity,1});w.add<Transform>(corpse,Transform{at,0});w.add<Health>(corpse,Health{0,100});w.add<NetId>(corpse,NetId{seed});
    Bounty bounty;for(auto p:players)bounty.credit(p,100);w.add<Bounty>(corpse,bounty);w.add<Dead>(corpse,Dead{players.front()});
    GarbageKill result;result.visible=garbageContents(garbageEligiblePetals(c,rarity),seed,at,&c);result.loot.resize(players.size());
    loot.run(w,grid,c,rng,1000,0,commands,events);commands.flush();
    const auto square = c.petalIndex("square");
    auto gather=[&](){std::vector<std::map<std::uint16_t,unsigned>> found(players.size());Query<DropTag,DropItem> drops{w};result.entities=0;drops.each([&](Entity,DropTag&,DropItem& item){++result.entities;CHECK(petalComesAt(c.petal(item.configIndex),item.rarity));CHECK(!c.petal(item.configIndex).isAdminPetal);if(item.configIndex==square)result.squareRarities.insert(item.rarity);for(std::size_t i=0;i<players.size();++i)if(LootSystem::mayPickUp(item,players[i],0))found[i][item.configIndex]+=item.quantity;});return found;};
    result.loot=gather();loot.run(w,grid,c,rng,1100,0,commands,events);commands.flush();CHECK(gather()==result.loot);
    return result;
}
}
TEST(garbage_excludes_tree_sea_rewards_at_every_tier) {
    const auto& c = garbageRegistry();
    for (int tier = 0; tier < kRarityCount; ++tier) {
        const auto pool = garbageEligiblePetals(c, static_cast<Rarity>(tier));
        for (const auto index : pool) CHECK(!petalIsCanopyReward(c.petal(index)));
    }
    const auto pool = garbageEligiblePetals(c, Rarity::Ascendant);
    for (const auto* id : {"bud_1_1", "grove_dew", "realm2_float", "realm6_kite"}) {
        const auto index = c.petalIndex(id);
        CHECK(index != kInvalidIndex);
        CHECK(std::find(pool.begin(), pool.end(), index) == pool.end());
    }
    for (const auto* id : {"leaf", "mana_orb", "splitter", "c++"})
        CHECK(std::find(pool.begin(), pool.end(), c.petalIndex(id)) != pool.end());
}

TEST(garbage_preview_is_stable_unique_and_covers_playable_types){
    const auto& c=garbageRegistry();std::set<std::uint16_t> seen;
    const auto pool=garbageEligiblePetals(c,Rarity::Super);CHECK(pool.size()>50);
    for(unsigned seed=1;seed<=2000;++seed){const auto a=garbageContents(pool,seed,{10,20},&c),b=garbageContents(pool,seed,{9000,8000},&c);CHECK(a.size()>=5&&a.size()<=9);CHECK_EQ(a.size(),b.size());std::set<std::uint16_t> unique;for(std::size_t i=0;i<a.size();++i){CHECK_EQ(a[i].index,b[i].index);CHECK_EQ(a[i].poseSeed,b[i].poseSeed);unique.insert(a[i].index);seen.insert(a[i].index);}CHECK_EQ(unique.size(),a.size());}
    CHECK_EQ(seen.size(),pool.size());CHECK(seen.count(c.petalIndex("leaf")));CHECK(seen.count(c.petalIndex("mana_orb")));CHECK(seen.count(c.petalIndex("splitter")));CHECK(!seen.count(c.petalIndex("timed_mjolnir")));
}

TEST(garbage_cpp_is_rarer_but_visible_cpp_still_really_drops) {
    const auto& c=garbageRegistry();
    const auto cpp=c.petalIndex("c++"); const auto pool=garbageEligiblePetals(c,Rarity::Super);
    int before=0,after=0; unsigned visibleSeed=0,hiddenSeed=0;
    for(unsigned seed=1;seed<=50000;++seed) {
        const auto old=garbageContents(pool,seed,{1000,1000},nullptr);
        const auto now=garbageContents(pool,seed,{1000,1000},&c);
        const auto has=[&](const auto& items){return std::any_of(items.begin(),items.end(),[&](const auto& item){return item.index==cpp;});};
        before+=has(old); after+=has(now);
        if(has(now))visibleSeed=seed; else if(has(old))hiddenSeed=seed;
    }
    CHECK(before>100); CHECK(after>0);
    CHECK(after>before*.55 && after<before*.65);
    for(int bonus:{1,2,3}) {
        auto shown=openBag(c,Rarity::Super,visibleSeed,1,bonus);
        auto hidden=openBag(c,Rarity::Super,hiddenSeed,1,bonus);
        CHECK(shown.loot[0][cpp]>0); CHECK_EQ(hidden.loot[0][cpp],0u);
    }
    for(auto tier:{Rarity::Ultra,Rarity::Super,Rarity::Unique,Rarity::Apex}) {
        const auto a=c.petalStats(cpp,tier), b=c.petalStats(c.petalIndex("sawblade"),tier);
        // Sawblade rounds its boosted Eternal damage before scaling to Hyper.
        const double expectedSaw = tier == Rarity::Apex ? 1328604.0 :
                                   tier == Rarity::Unique ? 442868.0 : 40.0 * std::pow(3.0, rarityIndex(tier));
        CHECK_NEAR(b.damage, expectedSaw, 1e-9);
        CHECK_NEAR(a.damage, 42.0 * std::pow(3.0, rarityIndex(tier)), 1e-9);
        CHECK(a.health>=b.health && a.health<=b.health*1.13);
        CHECK_NEAR(a.reloadMillis,2500.0,1e-9);
        CHECK_NEAR(b.reloadMillis,1400.0,1e-9);
    }
}
TEST(todo1107_garbage_rare_items_remain_visible_but_less_frequent) {
    const auto& c = garbageRegistry();
    const auto pool = garbageEligiblePetals(c, Rarity::Super);
    std::array<int, 5> before{}, after{};
    const auto ruby = c.petalIndex("ruby");
    const std::array ids{c.petalIndex("mimic"), c.petalIndex("sawblade"),
                         c.petalIndex("golden_leaf"), ruby, c.petalIndex("magic_mimic")};
    unsigned visibleRuby = 0;
    unsigned hiddenRuby = 0;
    const auto magic = c.petalIndex("magic_mimic");
    unsigned visibleMagic = 0;
    unsigned hiddenMagic = 0;
    for (unsigned seed = 1; seed <= 50000; ++seed) {
        const auto original = garbageContents(pool, seed, {1000, 1000}, nullptr);
        const auto adjusted = garbageContents(pool, seed, {1000, 1000}, &c);
        for (std::size_t i = 0; i < ids.size(); ++i) {
            const auto matches = [&](const GarbagePetal& petal) { return petal.index == ids[i]; };
            const bool originallyShown = std::any_of(original.begin(), original.end(), matches);
            const bool shown = std::any_of(adjusted.begin(), adjusted.end(), matches);
            before[i] += originallyShown;
            after[i] += shown;
            if (ids[i] == magic) {
                if (shown) visibleMagic = seed;
                if (originallyShown && !shown) hiddenMagic = seed;
            }
            if (ids[i] == ruby) {
                if (shown) visibleRuby = seed;
                if (originallyShown && !shown) hiddenRuby = seed;
            }
        }
    }
    for (std::size_t i = 0; i < ids.size(); ++i) {
        const bool isRuby = ids[i] == ruby;
        CHECK(after[i] > before[i] * (isRuby ? 0.54 : 0.77));
        CHECK(after[i] < before[i] * (isRuby ? 0.67 : 0.93));
    }
    CHECK(visibleMagic != 0 && hiddenMagic != 0);
    if (visibleMagic && hiddenMagic) {
        const auto shown = openBag(c, Rarity::Super, visibleMagic, 1, 1);
        const auto hidden = openBag(c, Rarity::Super, hiddenMagic, 1, 1);
        CHECK(shown.loot[0].count(magic) == 1);
        CHECK(hidden.loot[0].count(magic) == 0);
    }
    CHECK(visibleRuby != 0 && hiddenRuby != 0);
    for (const int bonus : {1, 3}) {
        auto shown = openBag(c, Rarity::Super, visibleRuby, 1, bonus);
        auto hidden = openBag(c, Rarity::Super, hiddenRuby, 1, bonus);
        CHECK(shown.loot[0].count(ruby) == 1);
        CHECK(hidden.loot[0].count(ruby) == 0);
    }
}

TEST(garbage_every_visible_type_drops_and_no_hidden_types_appear_with_or_without_orbs){
    const auto& c=garbageRegistry();
    for(const auto rarity:{Rarity::Common,Rarity::Ultra,Rarity::Super,Rarity::Unique})for(const bool orb:{false,true})for(unsigned seed=1;seed<=8;++seed){
        const auto result=openBag(c,rarity,seed,rarity==Rarity::Common?1:2,1,orb);std::set<std::uint16_t> expected;for(const auto& p:result.visible)expected.insert(p.index);
        for(const auto& player:result.loot){CHECK_EQ(player.size(),expected.size());for(const auto&[id,n]:player){CHECK(expected.count(id));CHECK(n>=1);}}
        CHECK(result.entities<=result.visible.size()*3);
    }
}
TEST(garbage_bonus_adds_trials_without_changing_preview_or_removing_guarantees){
    const auto& c=garbageRegistry();
    for(const auto rarity:{Rarity::Ultra,Rarity::Super}){const auto base=openBag(c,rarity,271,1,1),bonus=openBag(c,rarity,271,1,3);unsigned a=0,b=0;CHECK_EQ(base.visible.size(),bonus.visible.size());for(std::size_t i=0;i<base.visible.size();++i)CHECK_EQ(base.visible[i].index,bonus.visible[i].index);for(const auto&[id,n]:base.loot[0])a+=n;for(const auto&[id,n]:bonus.loot[0])b+=n;CHECK(b>a);}
}
TEST(garbage_squares_drop_only_as_common_when_visible) {
    const auto& content = garbageRegistry();
    const auto square = content.petalIndex("square");
    for (const auto rarity : {Rarity::Super, Rarity::Unique, Rarity::Apex, Rarity::Ascendant}) {
        const auto pool = garbageEligiblePetals(content, rarity);
        std::uint32_t seed = 1;
        for (; seed <= 1000; ++seed) {
            const auto visible = garbageContents(pool, seed, {1000, 1000}, &content);
            if (std::any_of(visible.begin(), visible.end(), [square](const auto& item) {
                return item.index == square;
            })) break;
        }
        CHECK(seed <= 1000);
        const auto result = openBag(content, rarity, seed, 2, 3);
        CHECK(result.squareRarities == std::set{Rarity::Common});
        for (const auto& items : result.loot) CHECK(items.count(square) == 1);
    }
}
TEST(garbage_guarantee_pays_each_type_when_all_normal_trials_miss){
    const auto dir=std::filesystem::temp_directory_path()/"florr-garbage-guarantee";std::filesystem::create_directories(dir);
    for(const auto* file:{"mobs.json","petals.json"})std::filesystem::copy_file(testsupport::dataFile(file),dir/file,std::filesystem::copy_options::overwrite_existing);
    std::ofstream(dir/"mob_drops.json")<<R"({"garbage":{"autoEggDrops":false,"drops":[{"type":"petal","itemType":"poo","rarity":"common","probability":1,"minQuantity":1,"maxQuantity":1,"rarityChances":[[[0,0.000001]]]}]}})";
    ContentRegistry c;std::string error;CHECK(c.load(dir.string(),error));const auto result=openBag(c,Rarity::Common,27);
    CHECK_EQ(result.loot[0].size(),result.visible.size());for(const auto&[id,n]:result.loot[0])CHECK_EQ(n,1u);
    std::filesystem::remove(dir/"mobs.json");std::filesystem::remove(dir/"petals.json");std::filesystem::remove(dir/"mob_drops.json");std::filesystem::remove(dir);
}

TEST(garbage_compact_preview_only_applies_to_distant_bags_in_simplified_mode) {
    const auto& registry = testsupport::shippedContent();
    SpriteCache sprites;
    CHECK(sprites.build(registry, testsupport::dataDir()));
    WorldRenderer renderer;
    renderer.setContent(&registry);
    renderer.setSprites(&sprites);
    const auto camera = testsupport::frameCamera(160, {});
    const auto draw = [&](double diameter, bool simplified) {
        WorldView view;
        view.setRealm(Realm::Overworld);
        RemoteEntity bag;
        bag.kind = net::EntityKind::Mob;
        bag.netId = 4;
        bag.typeIndex = registry.mobIndex("garbage");
        bag.rarity = Rarity::Super;
        bag.radius = diameter * 0.5 / camera.zoom();
        bag.needsSnap = false;
        view.seedForTest(bag);
        renderer.options.simplifyCombatEffects = simplified;
        Canvas canvas = Canvas::createVirtual(160, 160);
        renderer.draw(canvas, view, camera, {}, 0.0);
        return canvas.getImageData(0, 0, 160, 160);
    };
    for (double diameter : {20., 31., 32., 64., 120.}) {
        const auto detailed = draw(diameter, false);
        CHECK((draw(diameter, true) != detailed) == (diameter < 32.));
        CHECK(draw(diameter, false) == detailed);
    }
}

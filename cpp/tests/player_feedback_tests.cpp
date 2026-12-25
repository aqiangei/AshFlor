#include <map>
#include "test.h"
#include "test_data.h"
#include "client/ui/menus.h"
#include "server/systems/combat.h"
#include "server/systems/dungeons.h"
#include "server/systems/petals.h"
#include "server/systems/movement.h"
#include "server/systems/spawning.h"
#include "server/systems/npcs.h"
#include "server/systems/loot.h"
#include "server/loot_eligibility.h"
#include "shared/game/config.h"
#include "shared/game/shop.h"
#include "client/camera.h"
using namespace flix;
TEST(feedback_departed_top_contributor_does_not_erase_remaining_split_owner_loot){
    const auto& c=testsupport::shippedContent();World w;CommandBuffer commands{w};EventQueue events;SpatialGrid grid;Rng rng{82};LootSystem loot;
    const auto gone=w.create();w.add<PlayerTag>(gone);w.destroy(gone);
    const auto living=w.create();w.add<PlayerTag>(living);w.add<Transform>(living,Transform{{10000,10000},0});w.add<Health>(living,Health{100,100});
    const auto corpse=w.create();w.add<MobTag>(corpse);w.add<MobType>(corpse,MobType{c.mobIndex("sandstorm"),Rarity::Super,1});
    w.add<Transform>(corpse,Transform{{1000,1000},0});w.add<Health>(corpse,Health{0,100});
    Bounty tally;tally.credit(gone,90,41);tally.credit(living,10,42);w.add<Bounty>(corpse,tally);w.add<Dead>(corpse,Dead{gone});
    loot.run(w,grid,c,rng,0,0,commands,events);commands.flush();int drops=0;
    Query<DropTag,DropItem> all{w};all.each([&](Entity,DropTag&,DropItem& d){if(LootSystem::mayPickUp(d,living,42))drops+=d.quantity;});CHECK(drops>0);
}
TEST(feedback_hyper_loot_accepts_a_single_effective_hit_below_one_percent){
    const auto& c=testsupport::shippedContent();World w;CommandBuffer commands{w};EventQueue events;SpatialGrid grid;Rng rng{29};LootSystem loot;
    const auto player=w.create();w.add<PlayerTag>(player);w.add<Transform>(player,Transform{{10000,10000},0});w.add<Health>(player,Health{100,100});
    const auto corpse=w.create();w.add<MobTag>(corpse);w.add<MobType>(corpse,MobType{c.mobIndex("sandstorm"),Rarity::Apex,1});
    w.add<Transform>(corpse,Transform{{1000,1000},0});w.add<Health>(corpse,Health{0,1e12});Bounty tally;tally.credit(player,1);w.add<Bounty>(corpse,tally);w.add<Dead>(corpse,Dead{player});
    loot.run(w,grid,c,rng,0,0,commands,events);commands.flush();int count=0;Query<DropTag,DropItem> drops{w};drops.each([&](Entity,DropTag&,DropItem& d){count+=d.quantity;});CHECK(count>0);
}
TEST(feedback_ant_holes_use_lower_tier_soldiers_and_one_same_tier_queen_below_half){
    const auto& c=testsupport::shippedContent();
    for(int tier=0;tier<kLadderRarityCount;++tier){World w;CommandBuffer commands{w};SpawnSystem spawn;Terrain terrain;Rng rng{71};
        const auto rarity=static_cast<Rarity>(tier);const auto nest=spawn.spawnMob(w,terrain,c,c.mobIndex("ant_hole"),rarity,{1000,1000},Realm::Overworld,0,rng);
        CHECK(nest!=NULL_ENTITY);if(nest==NULL_ENTITY)continue;
        auto inspect=[&](){int queens=0;Query<HoleTether,MobType> children{w};children.each([&](Entity,HoleTether& link,MobType& type){
            if(link.hole!=nest)return;const bool queen=c.mob(type.configIndex).id=="queen_ant";
            if(queen)++queens;CHECK(type.rarity==(queen?rarity:downgradeRarity(rarity)));
        });return queens;};
        CHECK_EQ(inspect(),0);auto step=[&](double at){spawn.run(w,terrain,c,std::vector<RealmPoint>{{{1000,1000},Realm::Overworld}},rng,at,net::kTickSeconds,commands);commands.flush();};
        w.get<Health>(nest).current=w.get<Health>(nest).max*.51;step(1);CHECK_EQ(inspect(),0);
        w.get<Health>(nest).current=w.get<Health>(nest).max*.49;step(34);CHECK_EQ(inspect(),1);
        step(1000);CHECK_EQ(inspect(),1);
    }
}
TEST(feedback_ant_hole_wave_retries_when_the_live_cap_has_room_again){
    const auto& c=testsupport::shippedContent();World w;CommandBuffer commands{w};SpawnSystem spawn;Terrain terrain;Rng rng{11};
    const auto nest=spawn.spawnMob(w,terrain,c,c.mobIndex("ant_hole"),Rarity::Super,{1000,1000},Realm::Overworld,0,rng);
    spawn.mobCap=7;w.get<Health>(nest).current*=.99;
    auto step=[&](double now){spawn.run(w,terrain,c,std::vector<RealmPoint>{{{1000,1000},Realm::Overworld}},rng,now,net::kTickSeconds,commands);commands.flush();};
    step(1);CHECK(!w.get<NestWaves>(nest).pending.empty());spawn.mobCap=40;step(34);
    CHECK(w.get<NestWaves>(nest).pending.empty());CHECK(!w.get<NestWaves>(nest).children.empty());
}
TEST(feedback_one_shot_super_and_higher_ant_holes_still_release_their_brood){
    const auto& c=testsupport::shippedContent();
    for(const auto rarity:{Rarity::Super,Rarity::Unique,Rarity::Apex}){
        World w;CommandBuffer commands{w};SpawnSystem spawn;Terrain terrain;Rng rng{29};
        const auto nest=spawn.spawnMob(w,terrain,c,c.mobIndex("ant_hole"),rarity,{1000,1000},Realm::Overworld,0,rng);
        w.get<Health>(nest).current=0;w.add<Dead>(nest);
        spawn.run(w,terrain,c,std::vector<RealmPoint>{{{1000,1000},Realm::Overworld}},rng,1,net::kTickSeconds,commands);commands.flush();
        int queens=0,ants=0;Query<HoleTether,MobType> children{w};children.each([&](Entity,HoleTether& link,MobType& type){
            if(link.hole!=nest)return;if(c.mob(type.configIndex).id=="queen_ant"){++queens;CHECK(type.rarity==rarity);}else{++ants;CHECK(type.rarity==downgradeRarity(rarity));}
        });CHECK_EQ(queens,1);CHECK(ants>6);
    }
}
TEST(feedback_computer_is_a_separate_map_with_art_spawn_bands_and_assembler){
    WorldMaps maps;Terrain terrain;std::string error;CHECK(maps.load(testsupport::dataDir(),&terrain,error));
    bool found=false;const auto realm=maps.realmOfId("cyberspace",found);CHECK(found);if(!found)return;
    const auto* map=maps.forRealm(realm);CHECK(map!=nullptr);if(!map)return;
    CHECK_EQ(map->displayName(),std::string("Computer"));CHECK_EQ(map->width(),108);CHECK_EQ(map->height(),108);
    CHECK(map->usesReferenceSpawnCurve());CHECK(!map->playerSpawns().empty());CHECK(!map->artFiles().empty());
    CHECK(!terrain.blocked({25984,2240},realm));
    const auto factory=maps.realmOfId("computer",found);CHECK(found);CHECK(factory!=realm);
    CHECK_EQ(maps.forRealm(factory)->displayName(),std::string("Factory"));
    const auto& c=testsupport::shippedContent();const auto assembler=c.mobIndex("cyber_assembler");CHECK(assembler!=kInvalidIndex);
    const auto& cyber=c.mobGroup(c.mobGroupIndex("cyberspace"));CHECK_EQ(cyber.members.size(),std::size_t(8));
    for(const auto& member:cyber.members){const auto& id=c.mob(member.mob).id;
        CHECK(id=="javascript"||id=="c++"||id=="dust"||id=="glitch"||id=="glitch_flower"||id=="cube"||id=="sun"||id=="server");}
    if(assembler!=kInvalidIndex){CHECK(c.mob(assembler).npc.still);CHECK(c.mob(assembler).npc.recipes.size()>=10);}
    NpcSystem npcs;std::vector<std::string> warnings;npcs.loadSites(maps,c,warnings);World world;npcs.placeMissing(world,terrain,c,0);
    int converters=0;Query<Npc,Transform> services{world};services.each([&](Entity e,Npc& npc,Transform& at){
        if(at.realm!=realm||npc.configIndex!=assembler)return;++converters;
        CHECK(npc.rarity==Rarity::Unique);
        CHECK(!terrain.blocked(at.position,realm));CHECK(npc.recipe<c.mob(assembler).npc.recipes.size());
        const auto attacker=world.create();world.add<PlayerTag>(attacker);world.add<Faction>(attacker,Faction{Team::Players,false});
        CombatSystem combat;CHECK(combat.applyDamage(world,e,attacker,1e20,0).refused);
    });CHECK_EQ(converters,1);
    for(const char* id:{"javascript","c++","bomb","glitch","ram","cursor","computer_chip","cube","icosahedron","spaceship","capacitor","ruby"})
        CHECK(c.petalIndex(id)!=kInvalidIndex);
}
TEST(feedback_splitter_rewards_keep_the_contributing_body_and_refresh_only_after_removal) {
    World world;
    const Entity left=world.create(),right=world.create();
    for(const Entity body:{left,right}) {
        world.add<PlayerTag>(body);
        world.add<PlayerAccount>(body,PlayerAccount{"same-account","test",17,false});
    }
    Bounty bounty;bounty.credit(left,10,17);bounty.credit(right,20,17);
    CHECK_EQ(bounty.contributors.size(),std::size_t(1));
    const auto share=refreshedShare(world,bounty.contributors.front());
    CHECK(share.player==right);CHECK_NEAR(share.damage,30,1e-12);
    world.add<Health>(right,Health{0,100});
    CHECK(liveContributorBody(world,share)==left);
    world.destroy(right);
    CHECK(liveContributorBody(world,share)==left);
}
TEST(feedback_both_sticks_are_unbreakable_in_shipped_content) {
    std::string error;CHECK(loadContent(testsupport::dataDir(),error));
    for(const char* id:{"mysterious_stick","magic_stick"}) {
        const auto& config=content().petal(content().petalIndex(id));
        CHECK(!config.breakable);
    }
}
TEST(feedback_golden_leaf_duplicate_reduces_real_shared_reload_multiplicatively) {
    std::string error;CHECK(loadContent(testsupport::dataDir(),error));
    const auto leaf=content().petalIndex("golden_leaf");
    EquippedPetal equipped;equipped.configIndex=leaf;equipped.rarity=Rarity::Super;
    auto at=[&](int i){return i==0?equipped:EquippedPetal{};};
    const double single=barReloadCut(content(),at);
    SkillSet skills;skills.set(SkillId::Loadout,4);skills.set(SkillId::Duplicator,2);
    CHECK_NEAR(barReloadCut(content(),at,&skills),1-(1-single)*(1-single),1e-12);
    skills.set(SkillId::Duplicator,1);
    CHECK_NEAR(barReloadCut(content(),at,&skills),single,1e-12);
    CHECK_EQ(content().petal(content().petalIndex("magic_stick")).petCount,2);
    CHECK_NEAR(content().petal(content().petalIndex("magic_stick")).petLifetimeMillis,20000,1e-9);
}
TEST(feedback_public_guild_tags_follow_roster_and_zoom_reaches_quarter_scale) {
    WorldView view;RemoteEntity player;player.netId=9;player.name="Visitor";
    player.kind=net::EntityKind::Player;
    view.setGuildNames({{"Visitor","TestGuild"}});view.seedForTest(player);
    CHECK_EQ(view.entities().at(9).guildName,std::string("TestGuild"));
    view.setGuildNames({{"Visitor","NewGuild"}});
    CHECK_EQ(view.entities().at(9).guildName,std::string("NewGuild"));
    view.setGuildNames({});CHECK(view.entities().at(9).guildName.empty());
    Camera camera;camera.userZoom=kMinZoom;
    CHECK_NEAR(camera.zoom(),0.25,1e-12);
    camera.loadoutZoom=0.5;CHECK_NEAR(camera.zoom(),0.125,1e-12);
}
namespace {
bool feedbackContent(){std::string error;return loadContent(testsupport::dataDir(),error);}
int antFamily(const std::string& id){return id.find("fire_ant")!=std::string::npos?1:id.find("termite")!=std::string::npos?2:id.find("ant")!=std::string::npos?0:-1;}
int familyOf(const MapElement& e){double weights[3]={};for(const auto& row:e.mobDistribution){const int f=antFamily(row.name);if(f>=0)weights[f]+=row.weight;}int best=-1;for(int n=0;n<3;++n)if(weights[n]>0&&(best<0||weights[n]>weights[best]))best=n;return best;}
}
TEST(feedback_corruption_and_pharaoh_are_worn_and_clear_on_unequip) {
    CHECK(feedbackContent());
    World w; CommandBuffer commands{w}; PetalSystem petals;
    const auto p=w.create();
    w.add<PlayerTag>(p);w.add<Transform>(p,Transform{{10000,10000},0});
    w.add<Motion>(p);w.add<Body>(p,Body{25,1});w.add<Health>(p,Health{1000,1000});
    w.add<Faction>(p,Faction{Team::Players,false});w.add<PlayerProgress>(p);
    w.add<PlayerInput>(p);w.add<PlayerModifiers>(p);w.add<Loadout>(p);
    w.add<PetalRing>(p);w.add<Afflictions>(p);w.add<HitCooldowns>(p);w.add<PlayerVisuals>(p);
    w.get<PlayerProgress>(p).level=100;
    auto& load=w.get<Loadout>(p);
    load.slots[0].configIndex=content().petalIndex("corruption");load.slots[0].rarity=Rarity::Unique;
    load.slots[1].configIndex=content().petalIndex("pharaoh_s_crown");load.slots[1].rarity=Rarity::Unique;
    petals.run(w,content(),1000,net::kTickSeconds,commands);commands.flush();
    CHECK(w.get<PlayerVisuals>(p).equippedCorruption);
    CHECK((w.get<PlayerVisuals>(p).equipFlags & EquipPharaohCrown)!=0);
    w.get<Loadout>(p).slots[2]=w.get<Loadout>(p).slots[1];
    for(int second=2;second<=14;++second){
        petals.run(w,content(),second*1000.0,net::kTickSeconds,commands);commands.flush();
    }
    int mummies=0;
    Query<Pet,MobType> summoned{w};
    summoned.each([&](Entity e,Pet& pet,MobType& type){
        if(pet.owner==p && !w.has<Dead>(e) && type.configIndex==content().mobIndex("mummy_beetle")){
            ++mummies;CHECK(type.rarity==Rarity::Super);CHECK(w.has<RisesUndead>(e));
            CHECK(w.get<ContactDamage>(e).amount>0);
        }
    });
    CHECK_EQ(mummies,6);
    const auto other=w.create();
    w.add<PlayerTag>(other);w.add<Faction>(other,Faction{Team::Players,false});
    w.add<PlayerProgress>(other);w.add<PlayerVisuals>(other);
    w.get<PlayerProgress>(other).level=20;
    CHECK(!CombatSystem::canDamage(w,p,other));
    CHECK(!CombatSystem::canDamage(w,other,p));
    w.get<PlayerVisuals>(other).equippedCorruption=true;
    CHECK(CombatSystem::canDamage(w,p,other));
    CHECK(CombatSystem::canDamage(w,other,p));
    w.get<PlayerProgress>(other).level=19;
    CHECK(!CombatSystem::canDamage(w,p,other));
    CHECK(!CombatSystem::canDamage(w,other,p));
    w.get<Loadout>(p).slots[0]=LoadoutSlot{};
    w.get<Loadout>(p).slots[1]=LoadoutSlot{};
    w.get<Loadout>(p).slots[2]=LoadoutSlot{};
    w.get<PlayerVisuals>(p).corrupted=true;
    petals.run(w,content(),15000,net::kTickSeconds,commands);commands.flush();
    CHECK(!w.get<PlayerVisuals>(p).equippedCorruption);
    CHECK((w.get<PlayerVisuals>(p).equipFlags & EquipPharaohCrown)==0);
    CHECK(w.get<PlayerVisuals>(p).corrupted);
    w.get<PlayerVisuals>(p).corrupted=false;
    w.get<PlayerProgress>(other).level=20;
    CHECK(!CombatSystem::canDamage(w,p,other));
}
static Entity makeAuraPlayer(World& world, Vec2 position, int level, Realm realm = Realm::Overworld) {
    const Entity player = world.create();
    world.add<PlayerTag>(player);
    world.add<Transform>(player, Transform{position, 0.0, realm});
    world.add<Motion>(player);
    world.add<Body>(player, Body{25, 1});
    world.add<Health>(player, Health{1000, 1000});
    world.add<Faction>(player, Faction{Team::Players, false});
    world.add<PlayerProgress>(player).level = level;
    world.add<PlayerInput>(player);
    world.add<PlayerModifiers>(player);
    world.add<Loadout>(player);
    world.add<PetalRing>(player);
    world.add<Afflictions>(player);
    world.add<HitCooldowns>(player);
    world.add<PlayerVisuals>(player);
    return player;
}

TEST(pure_ward_aura_matches_each_source_and_clears_on_exit) {
    CHECK(feedbackContent());
    World world;
    CommandBuffer commands{world};
    PetalSystem petals;
    const auto add = [&](double x, const char* id, Rarity tier) {
        auto e = makeAuraPlayer(world, {x, 10000}, 25);
        world.get<Loadout>(e).slots[0] = {content().petalIndex(id), tier};
        return e;
    };
    add(10000, "corruption", Rarity::Ascendant);
    const auto apex = add(10100, "pure_ward", Rarity::Ascendant);
    const auto unique = add(12200, "pure_ward", Rarity::Zenith);
    const auto source = add(11200, "corruption", Rarity::Zenith);
    const auto step = [&](double t, bool exposed) {
        petals.run(world, content(), t, net::kTickSeconds, commands);
        commands.flush();
        CHECK(world.get<PlayerVisuals>(source).zenithCorruption);
        CHECK(world.get<PlayerVisuals>(apex).nearbyCorruption == exposed);
        CHECK(world.get<PlayerVisuals>(unique).zenithWard);
        CHECK(!world.get<PlayerVisuals>(unique).nearbyCorruption);
    };
    step(1000, false);
    world.get<Transform>(source).position.x = 10300;
    step(1050, true);
    world.get<Transform>(source).position.x = 11200;
    step(1100, false);
}

TEST(pure_ward_unique_truce_is_local_two_way_and_living_only) {
    CHECK(feedbackContent());
    World world;
    CommandBuffer commands{world};
    PetalSystem petals;
    const auto ward = makeAuraPlayer(world, {10000, 10000}, 25);
    const auto edge = makeAuraPlayer(world, {11200, 10000}, 25);
    const auto outside = makeAuraPlayer(world, {11201, 10000}, 25);
    const auto source = makeAuraPlayer(world, {11400, 10000}, 25);
    auto& slot = world.get<Loadout>(ward).slots[0];
    slot = {content().petalIndex("pure_ward"), Rarity::Zenith};
    world.get<Loadout>(source).slots[0] = {content().petalIndex("corruption"), Rarity::Zenith};
    const auto step = [&](double t, bool protectedNow) {
        petals.run(world, content(), t, net::kTickSeconds, commands);
        commands.flush();
        CHECK_EQ(world.get<PlayerVisuals>(edge).nearbyCorruption, !protectedNow);
        CHECK_EQ(CombatSystem::canDamage(world, source, edge), !protectedNow);
        CHECK_EQ(CombatSystem::canDamage(world, edge, source), !protectedNow);
        CHECK(CombatSystem::canDamage(world, source, outside));
    };
    step(1000, true);
    world.get<Transform>(ward).realm = Realm::Maze;
    step(1050, false);
    world.get<Transform>(ward).realm = Realm::Overworld;
    world.get<Loadout>(ward).slots[0].rarity = Rarity::Ascendant;
    step(1100, false);
    world.get<Loadout>(ward).slots[0].rarity = Rarity::Zenith;
    step(1150, true);
    world.add<Dead>(ward);
    step(1200, false);
}

TEST(pure_ward_blocks_status_and_owned_damage_but_not_normal_hazards) {
    CHECK(feedbackContent());
    for (bool q : {false, true}) {
        World world;
        CommandBuffer commands{world};
        PetalSystem petals;
        CombatSystem combat;
        EventQueue events;
        const auto attacker = makeAuraPlayer(world, {10000, 10000}, 25);
        const auto victim = makeAuraPlayer(world, {10100, 10000}, 25);
        const auto ally = makeAuraPlayer(world, {10200, 10000}, 25);
        const auto tier = q ? Rarity::Zenith : Rarity::Ascendant;
        world.get<Loadout>(attacker).slots[0] = {content().petalIndex("corruption"), tier};
        world.get<Loadout>(victim).slots[0] = {content().petalIndex("pure_ward"), tier};
        auto& prior = world.get<PlayerVisuals>(victim);
        prior.corrupted = prior.activatedMagicCorruption = true;
        prior.hyperCorruptionExposureUntilMillis = 3000;
        const auto tick = [&](double t) {
            petals.run(world, content(), t, net::kTickSeconds, commands);
            commands.flush();
            combat.beginTick(world, content(), t, net::kTickSeconds, events);
        };
        tick(1000);
        const auto& v = world.get<PlayerVisuals>(victim);
        CHECK(!v.corrupted && !v.activatedMagicCorruption && !v.nearbyCorruption && !v.hyperCorruptionExposed);
        CHECK_EQ(world.get<PlayerVisuals>(ally).nearbyCorruption, !q);
        const auto pet = world.create();
        world.add<Pet>(pet, Pet{attacker});
        const auto shot = world.create();
        world.add<Projectile>(shot, Projectile{pet, attacker});
        const auto mob = world.create();
        world.add<MobTag>(mob);
        world.add<Faction>(mob, Faction{Team::Hostiles, false});
        for (auto target : {victim, ally}) {
            if (target == ally && !q) continue;
            const auto before = world.get<Health>(target).current;
            for (auto source : {attacker, pet, shot}) {
                for (auto kind : {DamageKind::Direct, DamageKind::Periodic, DamageKind::Burn})
                    CHECK(combat.applyDamage(world, target, source, 10, 1000, kind).refused);
            }
            CHECK_NEAR(world.get<Health>(target).current, before, 1e-8);
            CHECK(combat.applyDamage(world, target, mob, 10, 1000).applied > 0);
            CHECK(combat.applyDamage(world, target, NULL_ENTITY, 10, 2000).applied > 0);
        }
        world.get<Faction>(attacker).friendlyFireEnabled = true;
        world.get<Faction>(victim).friendlyFireEnabled = true;
        CHECK(combat.applyDamage(world, victim, attacker, 10, 3000).applied > 0);
        world.get<Faction>(attacker).friendlyFireEnabled = false;
        world.get<Faction>(victim).friendlyFireEnabled = false;
        world.get<Loadout>(victim).slots[0] = {};
        tick(4000);
        CHECK(world.get<PlayerVisuals>(victim).nearbyCorruption);
        CHECK(world.get<PlayerVisuals>(ally).nearbyCorruption);
        CHECK(combat.applyDamage(world, victim, attacker, 10, 4000).applied > 0);
    }
}

TEST(apex_corruption_aura_is_local_and_does_not_relay) {
    CHECK(feedbackContent());
    World world;
    CommandBuffer commands{world};
    PetalSystem petals;
    const Vec2 center{10000, 10000};
    const Entity wearer = makeAuraPlayer(world, center, 25);
    const Entity near = makeAuraPlayer(world, center + Vec2{599, 0}, 25);
    const Entity alsoNear = makeAuraPlayer(world, center + Vec2{300, 0}, 25);
    const Entity outside = makeAuraPlayer(world, center + Vec2{601, 0}, 25);
    const Entity underleveled = makeAuraPlayer(world, center + Vec2{100, 0}, 19);
    const Entity otherRealm = makeAuraPlayer(world, center, 25, Realm::Maze);
    const auto exposed = [&](Entity player) { return world.get<PlayerVisuals>(player).nearbyCorruption; };
    const auto step = [&](double now) {
        petals.run(world, content(), now, net::kTickSeconds, commands);
        commands.flush();
    };
    const auto equip = [&](Rarity rarity) {
        world.get<Loadout>(wearer).slots[0] = {content().petalIndex("corruption"), rarity};
    };
    equip(Rarity::Apex);
    step(1000);
    CHECK(!exposed(near));

    equip(Rarity::Ascendant);
    step(1050);
    CHECK(exposed(near));
    CHECK(exposed(alsoNear));
    CHECK(!exposed(outside));
    CHECK(!exposed(underleveled));
    CHECK(!exposed(otherRealm));
    CHECK(!world.get<PlayerVisuals>(near).optedIntoCorruptionPvp());
    CHECK(world.get<PlayerVisuals>(near).corruptionShortensBandage());
    CHECK(CombatSystem::canDamage(world, wearer, near));
    CHECK(CombatSystem::canDamage(world, near, wearer));
    CHECK(!CombatSystem::canDamage(world, near, alsoNear));
    CHECK(!CombatSystem::canDamage(world, near, outside));
    CHECK(!CombatSystem::canDamage(world, wearer, outside));
    CombatSystem combat;
    EventQueue events;
    combat.beginTick(world, content(), 1050, net::kTickSeconds, events);
    const auto outward = combat.applyDamage(world, near, wearer, 100.0, 1050.0);
    const auto reply = combat.applyDamage(world, wearer, near, 100.0, 1050.0);
    CHECK_NEAR(outward.applied, 80.0, 1e-9);
    CHECK_NEAR(reply.applied, 100.0, 1e-9);

    const auto boss = world.create();
    world.add<MobTag>(boss);
    world.add<MobType>(boss, MobType{content().mobIndex("bee"), Rarity::Ascendant, 1.0});
    world.add<Transform>(boss, Transform{center, 0.0, Realm::Overworld});
    step(1075);
    CHECK(world.get<PlayerVisuals>(wearer).inApexHuntTruce);
    CHECK(world.get<PlayerVisuals>(near).inApexHuntTruce);
    CHECK(!exposed(near));
    CHECK(!CombatSystem::canDamage(world, wearer, near));
    CHECK(!CombatSystem::canDamage(world, near, wearer));
    world.destroy(boss);
    step(1090);
    CHECK(exposed(near));
    CHECK(CombatSystem::canDamage(world, wearer, near));

    world.get<Transform>(near).position = center + Vec2{601, 0};
    CHECK(!CombatSystem::canDamage(world, wearer, near));
    step(1100);
    CHECK(!exposed(near));
    CHECK(exposed(alsoNear));
    world.get<Loadout>(wearer).slots[0] = {};
    world.get<PlayerVisuals>(wearer).corrupted = true;
    step(1150);
    CHECK(!exposed(alsoNear));
    CHECK(!CombatSystem::canDamage(world, wearer, alsoNear));
}
TEST(feedback_talent_vision_changes_camera_and_does_not_stack_with_antennae) {
    CHECK(feedbackContent());Profile p;
    CHECK_NEAR(loadoutCameraZoom(p,content()),1,1e-9);
    p.skills.set(SkillId::Loadout,0);
    const double expected[]={.8,2.0/3.0,.5};
    for(int tier=0;tier<3;++tier){p.skills.set(SkillId::Antennae,tier);CHECK_NEAR(loadoutCameraZoom(p,content()),expected[tier],1e-9);}
    p.loadout.resize(kLoadoutSlots);p.loadout[0].petalIndex=content().petalIndex("antennae");p.loadout[0].rarity=Rarity::Super;
    CHECK_NEAR(loadoutCameraZoom(p,content()),std::min(.5,petalCameraZoom(content(),p.loadout[0].petalIndex,Rarity::Super)),1e-9);
}
TEST(feedback_shop_each_hour_has_five_offers_per_tier_at_the_shared_price) {
    CHECK(feedbackContent());
    for (int rotation=0;rotation<200;++rotation) {
        const auto offers=shopOffers(rotation);
        CHECK_EQ(offers.size(),static_cast<std::size_t>(kShopOfferCount));
        for (std::size_t i = 0; i < offers.size(); ++i) {
            const auto& offer = offers[i];
            CHECK(offer.rarity == (i < kShopTierOfferCount ? Rarity::Super : Rarity::Unique));
            CHECK(shopSellsPetal(offer.petalIndex));
            CHECK(shopSellsRarity(offer.rarity));
            CHECK_NEAR(offer.price,shopOfferPrice(offer.petalIndex,offer.rarity,offer.discountPercent),1e-9);
        }
        CHECK_EQ(shopRotationEnd(rotation)-shopRotationEnd(rotation-1),3600);
    }
}
TEST(feedback_scarce_shop_petals_keep_their_authored_price_premium) {
    CHECK(feedbackContent());
    const auto mimic=content().petalIndex("mimic");
    const auto basic=content().petalIndex("basic");
    const double price=shopPrice(mimic,Rarity::Super);
    CHECK_NEAR(price,45000,1e-9);CHECK(price>shopPrice(basic,Rarity::Super)*6);
    CHECK(shopSellsRarity(Rarity::Unique));
    CHECK(shopPrice(mimic,Rarity::Ultra)>shopPrice(basic,Rarity::Ultra)*4);
    const auto nuke = content().petalIndex("arctic_nuke");
    const auto egg = content().petalIndex("arctic_nuke_egg");
    CHECK_NEAR(shopPrice(nuke, Rarity::Super), 36000.0, 1e-9);
    CHECK_NEAR(shopOfferPrice(nuke, Rarity::Super, 10), 32400.0, 1e-9);
    CHECK_NEAR(shopPrice(nuke, Rarity::Unique), 540000.0, 1e-9);
    CHECK_NEAR(shopPrice(egg, Rarity::Super), 45000.0, 1e-9);
}
TEST(feedback_talent_wiki_values_and_duplicator_eligibility) {
    SkillSet s;s.set(SkillId::Loadout,4);s.set(SkillId::Magnetism,0);CHECK_NEAR(s.magnetismBonus(),1000,1e-9);
    s.set(SkillId::Luck,8);CHECK_NEAR(s.luck(),2.7,1e-9);
    s.set(SkillId::Summoner,0);CHECK_NEAR(s.summonerScale(),1.075,1e-9);
    s.set(SkillId::Summoner,8);CHECK_NEAR(s.summonerScale(),2.5228,1e-9);
    s.set(SkillId::SharpEdges,5);s.set(SkillId::BodyToxicity,0);CHECK(!s.bodyToxicity());s.set(SkillId::SharpEdges,6);CHECK(s.bodyToxicity());
    s.set(SkillId::Duplicator,2);CHECK_EQ(s.petalCopies(1,0,7,true),2);CHECK_EQ(s.petalCopies(1,1,7,true),1);CHECK_EQ(s.petalCopies(1,0,8,true),1);CHECK_EQ(s.petalCopies(1,0,7,false),1);
    s.set(SkillId::Duplicator,3);CHECK_EQ(s.petalCopies(1,0,8,true),2);CHECK_EQ(s.petalCopies(4,1,8,true),6);
    s.set(SkillId::Reload,0);CHECK_NEAR(s.equipReloadFloorMillis(),2000,1e-9);s.set(SkillId::Reload,4);CHECK_NEAR(s.equipReloadFloorMillis(),0,1e-9);
}
TEST(feedback_double_tp_covers_existing_levels_and_keeps_spending_and_fixed_credit) {
    SkillSet skills;
    CHECK_EQ(availableTalentPoints(1,skills),2);
    CHECK_EQ(availableTalentPoints(100,skills),200);
    skills.set(SkillId::Health,2);
    CHECK_EQ(availableTalentPoints(100,skills,7),207-skills.spent());
    const int before=availableTalentPoints(100,skills,7);
    CHECK_EQ(availableTalentPoints(101,skills,7)-before,2);
    skillRefundTo(skills,SkillId::Health,-1);
    CHECK_EQ(availableTalentPoints(100,skills,7),207);
    Profile profile;profile.level=100;profile.talentPointBonus=7;
    CHECK_EQ(profile.talentPoints(),207);
}

TEST(feedback_petal_health_talent_updates_live_shared_and_independent_pools_without_reset) {
    CHECK(feedbackContent());
    for(const auto* id:{"basic","sand"}) {
        World w;CommandBuffer commands{w};PetalSystem petals;const auto player=w.create();
        w.add<PlayerTag>(player);w.add<Transform>(player,Transform{{10000,10000},0});
        w.add<Motion>(player);w.add<Body>(player,Body{25,1});w.add<Health>(player,Health{1000,1000});
        w.add<Faction>(player,Faction{Team::Players,false});w.add<PlayerProgress>(player);
        w.add<PlayerInput>(player);w.add<PlayerModifiers>(player);w.add<Loadout>(player);
        w.add<PetalRing>(player);w.add<Afflictions>(player);w.add<HitCooldowns>(player);w.add<PlayerSkillTree>(player);
        const auto index=content().petalIndex(id);auto& slot=w.get<Loadout>(player).slots[0];
        slot.configIndex=index;slot.rarity=Rarity::Super;
        double now=1000;
        auto tick=[&](int n){for(int i=0;i<n;++i){now+=net::kTickMillis;petals.run(w,content(),now,net::kTickSeconds,commands);commands.flush();}};
        auto live=[&](){std::vector<Entity> out;Query<PetalInstance,Health> q{w};q.each([&](Entity e,PetalInstance& p,Health&){if(p.owner==player&&p.slot==0)out.push_back(e);});return out;};
        tick(400);auto instances=live();CHECK(!instances.empty());if(instances.empty())continue;
        const Entity first=instances.front();const double base=w.get<Health>(first).max;CHECK(base>1);
        w.get<Health>(first).current=base*.5;tick(1);
        const double fraction=w.get<Health>(first).current/base;
        auto& skills=w.get<PlayerSkillTree>(player).skills;skills.set(SkillId::PetalHealth,8);tick(1);
        const double boosted=std::round(content().petalStats(index,Rarity::Super).health*skills.petalHealthScale());
        CHECK(w.isAlive(first));CHECK_NEAR(w.get<Health>(first).max,boosted,1e-8);
        CHECK_NEAR(w.get<Health>(first).current,boosted*fraction,1e-8);
        skills.set(SkillId::PetalHealth,-1);tick(1);
        CHECK_NEAR(w.get<Health>(first).max,base,1e-8);
        CHECK_NEAR(w.get<Health>(first).current,base*fraction,1e-8);
        // A talent change cannot revive broken petals or shorten their timers.
        for(const auto e:live())w.get<Health>(e).current=0;
        tick(1);CHECK(live().empty());const double deadline=w.get<Loadout>(player).slots[0].reloadReadyAtMillis;
        CHECK(deadline>now);skills.set(SkillId::PetalHealth,8);tick(1);
        CHECK(live().empty());CHECK_NEAR(w.get<Loadout>(player).slots[0].reloadReadyAtMillis,deadline,1e-8);
        tick(400);instances=live();CHECK(!instances.empty());
        for(const auto e:instances){CHECK_NEAR(w.get<Health>(e).max,boosted,1e-8);CHECK_NEAR(w.get<Health>(e).current,boosted,1e-8);}
    }
}
TEST(feedback_poison_and_concentrated_poison_affect_real_poison_status) {
    World w;const auto player=w.create(),victim=w.create();w.add<PlayerTag>(player);auto& tree=w.add<PlayerSkillTree>(player);
    tree.skills.set(SkillId::Poison,8);tree.skills.set(SkillId::ConcentratedPoison,0);w.add<Health>(victim,Health{1000,1000});
    CombatSystem combat;combat.applyPoison(w,victim,player,100,1200,1000);
    const auto& status=w.get<Afflictions>(victim);CHECK_NEAR(status.poisonPerSecond,187.5,1e-8);CHECK_NEAR(status.poisonUntilMillis,2000,1e-8);
}
TEST(feedback_static_holes_and_tomb_stay_fixed_while_bush_yields_to_contact) {
    CHECK(feedbackContent());World w;Terrain terrain;SpawnSystem spawns;Rng rng{91};MovementSystem movement;
    Entity bush = NULL_ENTITY;
    std::vector<std::pair<Entity,Vec2>> fixed;
    for(const auto* id:{"fire_ant_hole","ant_hole","bush","tomb"}){
        const auto index=content().mobIndex(id);CHECK(index!=kInvalidIndex);CHECK(content().mob(index).ai==AiKind::Stationary);
        Vec2 at{10000.0+fixed.size()*2000.0,10000};const auto e=spawns.spawnMob(w,terrain,content(),index,Rarity::Common,at,Realm::Overworld,0,rng);CHECK(e!=NULL_ENTITY);
        if(e==NULL_ENTITY)continue;if (std::string(id) == "bush") bush = e;
        fixed.push_back({e,w.get<Transform>(e).position});w.get<Motion>(e).velocity={500,0};w.ensure<Knockback>(e).impulse={800,600};
        const auto other=spawns.spawnMob(w,terrain,content(),content().mobIndex("ladybug"),Rarity::Common,at+Vec2{5,0},Realm::Overworld,0,rng);CHECK(other!=NULL_ENTITY);
    }
    for(int tick=0;tick<120;++tick)movement.run(w,terrain,tick*net::kTickMillis,net::kTickSeconds);
    CHECK(bush != NULL_ENTITY);
    for (const auto& [e,at] : fixed) {
        const auto pos = w.get<Transform>(e).position;
        if (e == bush) {
            // Contact moves the bush away from the ladybug. Neither the
            // injected velocity nor the combat impulse may carry it away.
            CHECK(pos.x < at.x);
            CHECK(distance(pos, at) <= 40.0001);
        } else {
            CHECK_NEAR(distance(pos,at),0,1e-8);
        }
    }
}
TEST(feedback_mound_interiors_scale_by_rarity_with_safe_spawns) {
    CHECK(feedbackContent());WorldMaps maps;Terrain terrain;std::string error;CHECK(maps.load(testsupport::dataDir(),&terrain,error));
    CHECK(maps.maps().size()<kMaxWorldMaps);Rng rng{121};
    for(int tier=0;tier<kRarityCount;++tier){const auto id=tier==0?std::string("termite_mound"):"termite_mound_t"+std::to_string(tier);
        const auto copies=maps.copiesOf(id);CHECK_EQ(copies.size(),8u);if(copies.empty())continue;
        const auto* map=maps.forRealm(copies.front());CHECK(map);if(!map)continue;CHECK_EQ(map->width(),16+2*tier);
        CHECK_NEAR(terrain.realmExtent(copies.front()).x,(16+2*tier)*256.0,1e-8);
        int blocked=0,open=0;
        for(int y=1;y<map->width()-1;++y)for(int x=1;x<map->width()-1;++x){
            const Vec2 probe{(x+.5)*256,(y+.5)*256};
            if(terrain.blocked(probe,copies.front())){
                ++blocked;CHECK(distance(terrain.resolveCircle(probe,25,copies.front()),probe)>1);
            }else ++open;
        }
        CHECK(blocked>0);CHECK(open>0);
        const auto at=map->defaultSpawn(rng,terrain);CHECK(!terrain.blocked(at,copies.front()));CHECK_NEAR(distance(terrain.resolveCircle(at,25,copies.front()),at),0,1e-6);
    }
}
TEST(feedback_pharaoh_has_no_low_rarity_ambient_variants) {
    CHECK(feedbackContent());const auto id=content().mobIndex("pharaoh_beetle");CHECK(id!=kInvalidIndex);
    for(int tier=0;tier<rarityIndex(Rarity::Super);++tier)CHECK(!content().mobStats(id,static_cast<Rarity>(tier)).ambient);
    CHECK(content().mobStats(id,Rarity::Super).ambient);
}
TEST(feedback_ant_hell_supers_cover_black_fire_and_termite_habitats) {
    CHECK(feedbackContent());WorldMaps maps;Terrain terrain;std::string error;CHECK(maps.load(testsupport::dataDir(),&terrain,error));bool found=false;
    const auto realm=maps.realmOfId("ant_hell",found);CHECK(found);const auto* map=maps.forRealm(realm);CHECK(map);if(!map)return;
    std::vector<RealmPoint> viewers;Rng rng{129};
    for(const auto& e:map->elements())if(e.isSpawnBand()&&!e.singular&&familyOf(e)>=0){
        for(int n=0;n<1000;++n){Vec2 at{rng.range(e.bounds.x,e.bounds.right()),rng.range(e.bounds.y,e.bounds.bottom())};if(e.contains(at)&&!terrain.blocked(at,realm)){viewers.push_back({at,realm});break;}}
    }
    CHECK(!viewers.empty());World w;CommandBuffer commands{w};SpawnSystem spawns;spawns.worldMaps=&maps;
    for(int tick=0;tick<100;++tick){spawns.run(w,terrain,content(),viewers,rng,tick*net::kTickMillis,net::kTickSeconds,commands);commands.flush();}
    int supers=0,farms=0,habitats[3]={};Query<MobTag,MobType,Transform> mobs{w};
    mobs.each([&](Entity entity,MobTag&,MobType& type,Transform& at){if(at.realm!=realm||type.rarity!=Rarity::Super)return;++supers;if(w.has<SuperFarmMob>(entity))++farms;
        for(const auto& e:map->elements())if(e.isSpawnBand()&&e.contains(at.position)){const int f=familyOf(e);if(f>=0){++habitats[f];break;}}
    });
    std::printf("Ant Hell Supers %d; black %d fire %d termite %d\n",supers,habitats[0],habitats[1],habitats[2]);
    CHECK_EQ(supers - farms, 2 * SuperPopulation::target);
    CHECK_EQ(farms, 2 * kSuperFarmPopulation);
    for (const auto count : habitats) CHECK(count > 0);
}

TEST(feedback_mound_entry_selects_tier_map_and_exposes_exterior_marker) {
    CHECK(feedbackContent());WorldMaps maps;Terrain terrain;std::string error;CHECK(maps.load(testsupport::dataDir(),&terrain,error));
    bool found=false;const auto home=maps.realmOfId("jungle",found);CHECK(found);if(!found)return;Rng rng{88};
    for (int i = 0; i <= kLadderRarityCount; ++i) {
        const auto tier = i == kLadderRarityCount ? Rarity::Ascendant : static_cast<Rarity>(i);
        World w;CommandBuffer commands{w};SpawnSystem spawn;CombatSystem combat;DungeonSystem dungeon;dungeon.worldMaps=&maps;
        const auto at=maps.forRealm(home)->defaultSpawn(rng,terrain);
        const auto nest=spawn.spawnMob(w,terrain,content(),content().mobIndex("termite_mound"),tier,at,home,0,rng);CHECK(nest!=NULL_ENTITY);if(nest==NULL_ENTITY)continue;
        CHECK(!w.has<Spawner>(nest));CHECK(!w.has<NestWaves>(nest));CHECK(!w.has<AmbushNest>(nest));
        const auto entrance=w.get<Transform>(nest).position;const auto player=w.create();
        w.add<PlayerTag>(player);w.add<Transform>(player,Transform{entrance,0,home});w.add<Body>(player,Body{25,1});w.add<Health>(player,Health{1000,1000});
        dungeon.moveToRealm=[&](Entity e,Realm realm,Vec2 p){auto& t=w.get<Transform>(e);t.realm=realm;t.position=p;};
        dungeon.run(w,terrain,content(),spawn,combat,rng,900,commands);commands.flush();
        CHECK(w.get<Transform>(player).realm==home);
        dungeon.requestEntry(player,1000);
        dungeon.run(w,terrain,content(),spawn,combat,rng,1000,commands);commands.flush();
        dungeon.run(w,terrain,content(),spawn,combat,rng,1700,commands);commands.flush();
        const auto inside=w.get<Transform>(player).realm;CHECK(inside!=home);CHECK(dungeon.isInstance(inside));
        std::map<std::string, int> counts;
        Query<DungeonDweller, Transform, MobType, Health, ContactDamage> insideMobs{w};
        insideMobs.each([&](Entity, DungeonDweller& dweller, Transform& at, MobType& mob,
                            Health& health, ContactDamage& contact) {
            CHECK(dweller.entrance == nest);
            CHECK(at.realm == inside);
            const auto& id = content().mob(mob.configIndex).id;
            const bool highMound = tier == Rarity::Apex || tier == Rarity::Ascendant;
            const auto expected = highMound && id != "termite_overmind" ? Rarity::Unique : tier;
            CHECK(mob.rarity == expected);
            ++counts[id];
            const auto stats = content().mobStats(mob.configIndex, expected);
            CHECK_NEAR(health.max, stats.health, 1e-6);
            CHECK_NEAR(contact.amount, stats.damage * mobContactScale(expected), 1e-6);
        });
        CHECK_EQ(counts["termite_overmind"], 1);
        CHECK_EQ(counts["worker_termite"], 10);
        CHECK_EQ(counts["baby_termite"], 10);
        CHECK_EQ(counts["soldier_termite"], 10);
        CHECK_EQ(counts.size(), 4u);
        const int layoutTier = tier == Rarity::Ascendant ? 11 : rarityIndex(tier);
        CHECK_EQ(maps.forRealm(inside)->width(), 16 + 2 * layoutTier);
        Realm exterior;Vec2 projected;
        CHECK(dungeon.exteriorForRealm(inside,exterior,projected));CHECK(exterior==home);CHECK_NEAR(distance(projected,entrance),0,1e-6);
        NetClient::OnlineRosterEntry row;row.placed=true;row.realm=static_cast<std::uint8_t>(inside);row.x=100;row.y=200;
        row.insideDungeon=true;row.exteriorRealm=static_cast<std::uint8_t>(home);row.exteriorX=projected.x;row.exteriorY=projected.y;
        Vec2 marker;bool outside=false;CHECK(row.mapPosition(static_cast<std::uint8_t>(home),marker,outside));CHECK(outside);CHECK_NEAR(distance(marker,entrance),0,.01);
        CHECK(row.mapPosition(static_cast<std::uint8_t>(inside),marker,outside));CHECK(!outside);CHECK_NEAR(marker.x,100,1e-6);
    }
}

TEST(feedback_talent_effects_reach_live_petals_and_locked_slots_stay_owned) {
    CHECK(feedbackContent());World w;CommandBuffer commands{w};PetalSystem petals;const auto player=w.create();
    w.add<PlayerTag>(player);w.add<Transform>(player,Transform{{10000,10000},0});w.add<Motion>(player);w.add<Body>(player,Body{25,1});
    w.add<Health>(player,Health{1000,1000});w.add<Faction>(player,Faction{Team::Players,false});w.add<PlayerProgress>(player);
    w.add<PlayerInput>(player);w.add<PlayerModifiers>(player);w.add<Loadout>(player);w.add<PetalRing>(player);w.add<Afflictions>(player);w.add<HitCooldowns>(player);w.add<PlayerSkillTree>(player);
    const auto basic=content().petalIndex("basic");w.get<Loadout>(player).slots[0].configIndex=basic;w.get<Loadout>(player).slots[5].configIndex=basic;
    double now=1000;auto tick=[&](int count){for(int i=0;i<count;++i){now+=net::kTickMillis;petals.run(w,content(),now,net::kTickSeconds,commands);commands.flush();}};
    auto countSlot=[&](int slot){int n=0;Query<PetalInstance> q{w};q.each([&](Entity,PetalInstance& p){if(p.owner==player&&p.slot==slot)++n;});return n;};
    tick(100);CHECK(countSlot(0)>0);CHECK_EQ(countSlot(5),0);CHECK_EQ(w.get<Loadout>(player).slots[5].configIndex,basic);
    w.get<PlayerSkillTree>(player).skills.set(SkillId::Loadout,0);tick(100);CHECK(countSlot(5)>0);
    auto& skills=w.get<PlayerSkillTree>(player).skills;skills.set(SkillId::Loadout,4);skills.set(SkillId::Magnetism,0);skills.set(SkillId::Rotation,0);skills.set(SkillId::Reach,2);skills.set(SkillId::Luck,8);skills.set(SkillId::SharpEdges,0);
    const auto spin=w.get<PetalRing>(player).spin;tick(1);
    const auto mods=w.get<PlayerModifiers>(player);CHECK_NEAR(mods.damageScale,1.38,1e-8);CHECK_NEAR(mods.luck,3.7,1e-8);CHECK_NEAR(mods.attackRange,150,1e-8);
    CHECK_NEAR(mods.magnetism-kBaseMagnetism,1000,1e-8);CHECK_NEAR(wrapAngle(w.get<PetalRing>(player).spin-spin),3.1*net::kTickSeconds,1e-8);
    w.get<PlayerSkillTree>(player).skills.set(SkillId::PetalHealth,8);const auto stinger=content().petalIndex("stinger");w.get<Loadout>(player).slots[0].configIndex=stinger;tick(400);
    int checked=0;Query<PetalInstance,Health> q{w};q.each([&](Entity,PetalInstance& p,Health& health){if(p.owner==player&&p.configIndex==stinger){++checked;CHECK_NEAR(health.max,1,1e-8);}});CHECK(checked>0);
}

TEST(feedback_flowers_can_stand_inside_moon_without_shoving_it) {
    World w;Terrain terrain;MovementSystem movement;const auto player=w.create(),moon=w.create();
    const Vec2 start{5000,5000},moonAt{5010,5000};
    w.add<PlayerTag>(player);w.add<Transform>(player,Transform{start,0});w.add<Motion>(player);
    w.add<Body>(player,Body{25,1});w.add<PlayerInput>(player);w.add<PlayerModifiers>(player);w.add<Health>(player,Health{100,100});
    w.add<LoosePetal>(moon);w.add<RingAnchor>(moon);w.add<Transform>(moon,Transform{moonAt,0});w.add<Body>(moon,Body{100,10});
    for(int i=0;i<120;++i)movement.run(w,terrain,i*net::kTickMillis,net::kTickSeconds);
    CHECK_NEAR(distance(w.get<Transform>(player).position,start),0,1e-6);
    CHECK_NEAR(distance(w.get<Transform>(moon).position,moonAt),0,1e-6);
}
TEST(feedback_bubble_momentum_and_changed_equipment_hull_do_not_trap_a_player_in_wall) {
    World w;Terrain terrain;MovementSystem movement;
    const double wall=10*kTileSize;
    for(int y=0;y<terrain.tileRows();++y)terrain.setTile(10,y,Tile::Solid);
    const auto p=w.create();
    w.add<PlayerTag>(p);w.add<Transform>(p,Transform{{wall-90,5000},0});
    w.add<Motion>(p,Motion{{20000,0}});w.add<Body>(p,Body{10,1});
    w.add<PlayerInput>(p);w.add<PlayerModifiers>(p);w.add<Health>(p,Health{100,100});
    movement.run(w,terrain,0,net::kTickSeconds);
    // A different loadout grows the hull while the burst still has momentum.
    w.get<Body>(p).radius=45;
    for(int n=1;n<=30;++n){
        movement.run(w,terrain,n*net::kTickMillis,net::kTickSeconds);
        const auto at=w.get<Transform>(p).position;
        CHECK(at.x<=wall-45+1e-6);CHECK(!terrain.resolveWall(at,45,Realm::Overworld).unresolved);
    }
    w.get<PlayerInput>(p).current.moveAngle=kPi;
    w.get<PlayerInput>(p).current.moveStrength=1;
    const auto before=w.get<Transform>(p).position;
    for(int n=31;n<=90;++n)movement.run(w,terrain,n*net::kTickMillis,net::kTickSeconds);
    CHECK(w.get<Transform>(p).position.x<before.x-100);
}

TEST(feedback_chip_has_independent_ninety_percent_self_evasion_but_not_lightning){
    CHECK(feedbackContent());const auto chipIndex=content().petalIndex("poker_chip");
    for(int tier=0;tier<kLadderRarityCount;++tier){const auto stats=content().petalStats(chipIndex,static_cast<Rarity>(tier));CHECK_NEAR(stats.petalEvasion,.9,1e-12);CHECK(stats.petalPoisonImmune);}
    World w;CommandBuffer commands{w};PetalSystem petals;CombatSystem combat;const auto player=w.create();
    w.add<PlayerTag>(player);w.add<Transform>(player,Transform{{10000,10000},0});w.add<Motion>(player);w.add<Body>(player,Body{25,1});
    w.add<Health>(player,Health{1000,1000});w.add<Faction>(player,Faction{Team::Players,false});w.add<PlayerProgress>(player);
    w.add<PlayerInput>(player);w.add<PlayerModifiers>(player);w.add<Loadout>(player);w.add<PetalRing>(player);w.add<Afflictions>(player);w.add<HitCooldowns>(player);w.add<PlayerSkillTree>(player);
    w.get<Loadout>(player).slots[0].configIndex=chipIndex;double now=1000;
    for(int n=0;n<100;++n){now+=net::kTickMillis;petals.run(w,content(),now,net::kTickSeconds,commands);commands.flush();}
    Entity chip=NULL_ENTITY;Query<PetalInstance,Health> q{w};q.each([&](Entity e,PetalInstance& p,Health&){if(p.owner==player&&p.configIndex==chipIndex)chip=e;});
    CHECK(chip!=NULL_ENTITY);if(chip==NULL_ENTITY)return;
    CHECK_NEAR(w.get<Evasion>(chip).chance,.9,1e-12);CHECK(w.has<PoisonImmune>(chip));CHECK_NEAR(w.get<PlayerModifiers>(player).evasion,0,1e-12);
    const auto enemy=w.create();w.add<MobTag>(enemy);w.add<Health>(enemy,Health{1e8,1e8});w.add<Faction>(enemy,Faction{Team::Hostiles,false});
    w.get<Health>(chip).current=1e8;w.get<Health>(chip).max=1e8;
    int dodges=0;for(int n=0;n<20000;++n){now+=1000;const auto hit=combat.applyDamage(w,chip,enemy,1,now,DamageKind::Recoil);CHECK(!hit.refused);if(hit.dodged)++dodges;}
    CHECK(dodges>17600&&dodges<18400);
    dodges=0;for(int n=0;n<2000;++n){now+=1000;const auto hit=combat.applyDamage(w,chip,enemy,1,now,DamageKind::Direct);if(hit.dodged)++dodges;}
    CHECK(dodges>1720&&dodges<1880);
    for(int n=0;n<100;++n){now+=1000;const auto hit=combat.applyDamage(w,chip,enemy,1,now,DamageKind::Lightning);CHECK(!hit.dodged);CHECK_NEAR(hit.applied,1,1e-12);}
    const auto poison=combat.applyDamage(w,chip,enemy,10,now+1000,DamageKind::Poison);CHECK(poison.refused);CHECK_NEAR(poison.applied,0,1e-12);
    combat.applyPoison(w,chip,enemy,10,1000,now+2000);const auto* status=w.tryGet<Afflictions>(chip);CHECK(!status||status->poisonPerSecond==0);
    const auto ownerHit=combat.applyDamage(w,player,enemy,1,now+3000,DamageKind::Direct);CHECK(!ownerHit.dodged);CHECK_NEAR(ownerHit.applied,1,1e-12);
}

TEST(feedback_bubble_speed_pea_bursts_cannot_accumulate_unbounded_mob_push){
    World w;CombatSystem combat;const auto mob=w.create();w.add<MobTag>(mob);w.add<Transform>(mob);w.add<Motion>(mob);w.add<Body>(mob,Body{30,2});w.add<Knockback>(mob);
    for(int n=0;n<100;++n)combat.pushFromImpact(w,mob,{1,0},20,12000);
    CHECK(w.get<Knockback>(mob).carry.length()<=8.000001);
    w.get<Knockback>(mob).carry={100,0};combat.pushFromImpact(w,mob,{1,0},20,12000);
    CHECK_NEAR(w.get<Knockback>(mob).carry.length(),100,1e-8);
    combat.applyKnockback(w,mob,{1,0},2000);
    CHECK_NEAR(w.get<Knockback>(mob).impulse.length(),1000,1e-8);
}
TEST(feedback_wild_mob_size_scales_all_tiers_to_the_previous_eternal_limit) {
    const auto& content = testsupport::shippedContent();
    World world;
    SpawnSystem spawner;
    Terrain terrain;
    const auto mobIndex = content.mobIndex("cactus"); // Includes a random size roll.
    const double previousEternal = content.mobStats(mobIndex, Rarity::Unique).radius * 0.75;
    const double previousHyper = content.mobStats(mobIndex, Rarity::Apex).radius * 0.75;
    double previousRadius = 0.0;
    for (int tier = 0; tier < kLadderRarityCount; ++tier) {
        const auto rarity = clampRarity(tier);
        const auto stats = content.mobStats(mobIndex, rarity);
        Rng rng{452}; // Compare tiers using the same size roll.
        const auto mob = spawner.spawnMob(world, terrain, content, mobIndex, rarity,
                                          {2000, 2000}, Realm::Overworld, 0, rng);
        CHECK(mob != NULL_ENTITY);
        if (mob == NULL_ENTITY) continue;
        const auto& body = world.get<Body>(mob);
        const double roll = world.get<MobType>(mob).sizeJitter;
        CHECK_NEAR(body.radius, stats.radius * roll * 0.75 * previousEternal / previousHyper, 1e-7);
        CHECK(body.radius > previousRadius);
        if (rarity == Rarity::Apex) CHECK_NEAR(body.radius, previousEternal * roll, 1e-7);
        CHECK_NEAR(body.mass, stats.mass, 1e-8);
        CHECK_NEAR(world.get<Health>(mob).max, stats.health, 1e-7);
        CHECK_NEAR(world.get<ContactDamage>(mob).amount, stats.damage * mobContactScale(rarity), 1e-7);
        previousRadius = body.radius;
    }
}

TEST(unique_forge_auras_require_living_wearers_and_restore_size_health_and_sharing) {
    CHECK(feedbackContent());
    World world;
    CommandBuffer commands{world};
    PetalSystem petals;
    const auto source = makeAuraPlayer(world, {10000, 10000}, 25);
    const auto peer = makeAuraPlayer(world, {10600, 10000}, 25);
    const auto relay = makeAuraPlayer(world, {11199, 10000}, 25);
    const auto remote = makeAuraPlayer(world, {10000, 10000}, 25, Realm::Maze);
    double now = 1000;
    const auto step = [&] {
        petals.run(world, content(), now, net::kTickSeconds, commands);
        commands.flush();
        now += 50;
    };
    step();
    const auto radius = world.get<Body>(peer).radius;
    const auto hp = world.get<Health>(peer).max;
    const auto equip = [&](Entity p, Rarity tier) {
        auto& slots = world.get<Loadout>(p).slots;
        slots[0] = {content().petalIndex("air"), tier};
        slots[1] = {content().petalIndex("mysterious_relic"), tier};
    };
    equip(source, Rarity::Ascendant);
    step();
    CHECK_NEAR(world.get<Body>(peer).radius, radius, 1e-9);
    CHECK(!world.get<PlayerModifiers>(peer).sharesDamage);
    equip(source, Rarity::Zenith);
    step();
    const auto enlarged = world.get<Body>(peer).radius;
    CHECK(enlarged > radius);
    CHECK(world.get<Health>(peer).max > hp);
    CHECK(world.get<PlayerModifiers>(peer).sharesDamage);
    for (auto excluded : {relay, remote}) {
        CHECK(!world.get<PlayerModifiers>(excluded).sharesDamage);
        CHECK_NEAR(world.get<Body>(excluded).radius, radius, 1e-9);
    }
    SquadEntityIndex squad;
    squad.groups.push_back({SquadBody{source, 1}, SquadBody{peer, 2}, SquadBody{relay, 3}});
    for (Entity player : {source, peer, relay}) squad.group[player] = 0;
    CombatSystem combat;
    combat.squads = &squad;
    const Entity hostile = world.create();
    world.add<MobTag>(hostile);
    world.add<Faction>(hostile, Faction{Team::Hostiles, false});
    world.add<Health>(hostile, Health{100, 100});
    const auto beforeSource = world.get<Health>(source).current;
    const auto beforePeer = world.get<Health>(peer).current;
    const auto beforeRelay = world.get<Health>(relay).current;
    const auto hit = combat.applyDamage(world, peer, hostile, 30, now);
    CHECK(!hit.refused);
    CHECK_NEAR(beforePeer - world.get<Health>(peer).current, 15.0, 1e-9);
    CHECK_NEAR(beforeSource - world.get<Health>(source).current, 15.0, 1e-9);
    CHECK_NEAR(beforeRelay, world.get<Health>(relay).current, 1e-9);
    equip(peer, Rarity::Zenith);
    step();
    CHECK_NEAR(world.get<Body>(peer).radius, enlarged, 1e-9);
    CHECK_NEAR(world.get<Health>(source).max, world.get<Health>(peer).max, 1e-9);
    auto& slots = world.get<Loadout>(peer).slots;
    slots[0] = {}; slots[1] = {};
    world.get<Transform>(peer).position.x += 1;
    step();
    CHECK_NEAR(world.get<Body>(peer).radius, radius, 1e-9);
    CHECK_NEAR(world.get<Health>(peer).max, hp, 1e-9);
    CHECK(!world.get<PlayerModifiers>(peer).sharesDamage);
    world.get<Transform>(peer).position.x -= 1;
    world.add<Dead>(source);
    step();
    CHECK(!world.get<PlayerModifiers>(peer).sharesDamage);
    CHECK_NEAR(world.get<Body>(peer).radius, radius, 1e-9);
}

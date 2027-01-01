#include "test.h"
#include "test_data.h"
#include "server/systems/loot.h"
#include "server/systems/spawning.h"
#include "server/systems/combat.h"
#include "shared/game/drop_rates.h"
#include "shared/game/hyper_petal_techniques.h"
#include <map>

using namespace flix;
TEST(hyper_drop_payout_preserves_rolled_rarity_instead_of_promoting_super_to_eternal){
    for(int i=0;i<rarityIndex(Rarity::Apex);++i){const auto rarity=static_cast<Rarity>(i);CHECK_EQ(payoutDropRarity(rarity,Rarity::Apex),rarity);}
    CHECK_EQ(payoutDropRarity(Rarity::Apex,Rarity::Apex),Rarity::Unique);
    CHECK_EQ(payoutDropRarity(Rarity::Super,Rarity::Super),Rarity::Super);
}
namespace {
const ContentRegistry& registry(){static ContentRegistry c;static bool loaded=false;if(!loaded){std::string e;CHECK(c.loadFiles(testsupport::dataFile("mobs.json"),testsupport::dataFile("petals.json"),e));loaded=true;}return c;}
using Counts=std::map<std::pair<std::string,int>,int>;
struct BossFloorAudit {
    bool enabled;
    std::vector<int> meaningfulByKill;
    std::vector<int> floorCopiesByKill;
};
Counts kills(const char* id,Rarity rarity,int count,bool orb=false,int bonus=1,int* maxEternal=nullptr,bool splitAccount=false,double damage=100.0,
             BossFloorAudit* audit=nullptr, bool finisher=false,Rarity orbTier=Rarity::Mythic,std::vector<int>* eternalPerKill=nullptr, Counts* personal=nullptr){
    const auto& c=registry();World w;CommandBuffer commands{w};EventQueue events;SpatialGrid grid;Rng rng{81927};LootSystem loot;loot.bonusMultiplier=[bonus](Entity){return bonus;};
    if (audit) loot.allowsBossParticipationFloor = [audit](Realm) { return audit->enabled; };
    int priorMeaningful = 0;
    int priorPrivateFloor = 0;
    const auto floor = rarity == Rarity::Ascendant ? Rarity::Unique : Rarity::Super;
    const Entity p=w.create();w.add<PlayerTag>(p);w.add<Transform>(p,Transform{{10000,10000},0});w.add<Body>(p,Body{25,1});w.add<Health>(p,Health{100,100,0,0});
    w.add<PlayerAccount>(p,PlayerAccount{"audit-user","audit",77,false});
    Entity sibling=NULL_ENTITY;
    if(splitAccount){sibling=w.create();w.add<PlayerTag>(sibling);w.add<PlayerAccount>(sibling,PlayerAccount{"audit-user","audit",77,false});w.add<Transform>(sibling,Transform{{10000,10000},0});w.add<Health>(sibling,Health{100,100,0,0});}
    int previousEternal=0;
    if(orb){w.add<Loadout>(p);auto& s=w.get<Loadout>(p).slots[0];s.configIndex=c.petalIndex("mana_orb");s.rarity=orbTier;}
    for(int i=0;i<count;++i){const Entity corpse=w.create();w.add<MobTag>(corpse);w.add<MobType>(corpse,MobType{c.mobIndex(id),rarity,1});w.add<Transform>(corpse,Transform{{1000,1000},0});w.add<Health>(corpse,Health{0,100,0,0});Bounty b;b.credit(p,damage,77);if(splitAccount)b.credit(sibling,damage,77);w.add<Bounty>(corpse,b);w.add<Dead>(corpse,Dead{finisher ? (splitAccount ? sibling : p) : NULL_ENTITY});loot.run(w,grid,c,rng,i,0,commands,events);commands.flush();w.destroy(corpse);
        if (audit) {
            int meaningful = 0, privateFloor = 0;
            Query<DropTag,DropItem>{w}.each([&](Entity, DropTag&, DropItem& d) {
                if (!LootSystem::mayPickUp(d,p,77) || rarityIndex(d.rarity) < rarityIndex(floor)) return;
                meaningful += static_cast<int>(d.quantity);
                if (d.rarity == floor && d.singleCopy && d.humansOnly) {
                    CHECK_EQ(d.eligible.size(), 1u);
                    CHECK_EQ(d.quantity, 1u);
                    ++privateFloor;
                }
            });
            audit->meaningfulByKill.push_back(meaningful - priorMeaningful);
            audit->floorCopiesByKill.push_back(privateFloor - priorPrivateFloor);
            priorMeaningful = meaningful;
            priorPrivateFloor = privateFloor;
        }
        if(maxEternal||eternalPerKill){int now=0;Query<DropTag,DropItem> q{w};q.each([&](Entity,DropTag&,DropItem& d){if(d.rarity==Rarity::Unique&&LootSystem::mayPickUp(d,p,77))now+=static_cast<int>(d.quantity);});if(maxEternal)*maxEternal=std::max(*maxEternal,now-previousEternal);if(eternalPerKill)eternalPerKill->push_back(now-previousEternal);previousEternal=now;}
    }
    Counts out;
    Query<DropTag,DropItem> drops{w};
    drops.each([&](Entity,DropTag&,DropItem& d){
        auto& dest = personal && d.singleCopy && d.humansOnly ? *personal : out;
        dest[{c.petal(d.configIndex).id,rarityIndex(d.rarity)}]+=static_cast<int>(d.quantity);
    });
    return out;
}
int total(const Counts& counts,const std::string& name){int n=0;for(const auto&[key,value]:counts)if(key.first==name)n+=value;return n;}
}
TEST(wild_eternal_has_one_rare_shared_eternal_roll) {
    constexpr int trials = 24000;
    int largest = 0;
    const auto drops = kills("ladybug", Rarity::Unique, trials, false, 3, &largest, true);
    int eternal = 0;
    for (const auto& [key, count] : drops) {
        if (key.second != rarityIndex(Rarity::Unique)) continue;
        CHECK(key.first == "rose" || key.first == "light");
        eternal += count;
    }
    CHECK_EQ(largest, 1);
    CHECK(eternal > 0);
    CHECK(eternal <= 18);
}

TEST(apex_reward_roll_is_personal_and_independent_of_drop_bonus) {
    constexpr int trials = 1200;
    for (int bonus : {1, 3}) {
        const auto result = kills("crab", Rarity::Ascendant, trials, false, bonus, nullptr, true);
        int apex = 0;
        for (const auto& [key, count] : result) {
            if (key.second == rarityIndex(Rarity::Ascendant)) apex += count;
        }
        CHECK_NEAR(static_cast<double>(apex) / trials, 0.02, 0.012);
    }
}

TEST(apex_reward_roll_increases_for_a_qualified_finisher) {
    constexpr int trials = 3200;
    const auto countApex = [](const Counts& drops) {
        int count = 0;
        for (const auto& [key, quantity] : drops) {
            if (key.second == rarityIndex(Rarity::Ascendant)) count += quantity;
        }
        return count;
    };
    const int normal = countApex(kills("crab", Rarity::Ascendant, trials, false, 1, nullptr, true));
    const int finisher = countApex(kills("crab", Rarity::Ascendant, trials, false, 1,
                                        nullptr, true, 100, nullptr, true));
    CHECK(finisher > normal);
    CHECK_NEAR(static_cast<double>(finisher) / trials, kApexFinisherPetalDropChance, 0.009);
    CHECK_EQ(countApex(kills("crab", Rarity::Ascendant, 240, false, 1, nullptr,
                             false, 0.49, nullptr, true)), 0);
}

TEST(hyper_personal_permanent_drop_matches_the_apex_rate_and_damage_floor) {
    constexpr int trials = 1500;
    const auto countPermanent = [](const Counts& drops) {
        int total = 0;
        for (const auto& [key, count] : drops) {
            if (key.second != rarityIndex(Rarity::PermanentHyper)) continue;
            CHECK(key.first == "rose" || key.first == "light");
            total += count;
        }
        return total;
    };
    for (const int bonus : {1, 3}) {
        const auto drops = kills("ladybug", Rarity::Apex, trials, false, bonus, nullptr, true);
        CHECK_NEAR(static_cast<double>(countPermanent(drops)) / trials, kApexPetalDropChance, 0.011);
    }
    CHECK_EQ(countPermanent(kills("ladybug", Rarity::Apex, trials, false, 3, nullptr, false, 0.49)), 0);
    const auto atFloor = kills("ladybug", Rarity::Apex, trials, false, 1, nullptr, false, 0.5);
    CHECK_NEAR(static_cast<double>(countPermanent(atFloor)) / trials, kApexPetalDropChance, 0.011);
}

TEST(boss_participation_floor_only_tops_up_empty_qualified_kills) {
    constexpr int trials = 240;
    for (const Rarity mob : {Rarity::Apex, Rarity::Ascendant}) {
        BossFloorAudit baseline{false}, candidate{true}, lowBaseline{false}, lowCandidate{true};
        const Rarity floor = mob == Rarity::Ascendant ? Rarity::Unique : Rarity::Super;
        const auto old = kills("ladybug", mob, trials, false, 1, nullptr, true, 1.0, &baseline);
        const auto now = kills("ladybug", mob, trials, false, 1, nullptr, true, 1.0, &candidate);
        int misses = 0;
        for (int i = 0; i < trials; ++i) {
            misses += baseline.meaningfulByKill[i] == 0;
            CHECK_EQ(candidate.meaningfulByKill[i], std::max(1, baseline.meaningfulByKill[i]));
            CHECK_EQ(candidate.floorCopiesByKill[i], baseline.meaningfulByKill[i] == 0 ? 1 : 0);
        }
        CHECK(misses > 0);
        CHECK(misses < trials);
        std::printf("boss floor %s: zero-result kills %d -> 0 of %d\n", rarityName(mob), misses, trials);
        // Diff only the requested floor grade; jackpot and all other grades
        // are byte-for-byte identical in the fixed-seed aggregate.
        auto withoutFloor = [floor](Counts drops) {
            for (auto it = drops.begin(); it != drops.end();) {
                if (it->first.second == rarityIndex(floor)) it = drops.erase(it);
                else ++it;
            }
            return drops;
        };
        CHECK(withoutFloor(old) == withoutFloor(now));
        const auto beforeLow = kills("ladybug", mob, 60, false, 1, nullptr, false, 0.49, &lowBaseline);
        const auto afterLow = kills("ladybug", mob, 60, false, 1, nullptr, false, 0.49, &lowCandidate);
        CHECK(beforeLow == afterLow);
    }
}

TEST(apex_uses_the_mobs_normal_petal_table) {
    const auto result = kills("ladybug", Rarity::Ascendant, 1200);
    int roses = 0;
    int lights = 0;
    for (const auto& [key, count] : result) {
        if (key.second != rarityIndex(Rarity::Ascendant)) continue;
        CHECK(key.first == "rose" || key.first == "light");
        if (key.first == "rose") roses += count;
        if (key.first == "light") lights += count;
    }
    CHECK(roses > 0);
    CHECK(lights > 0);
    CHECK_NEAR((roses + lights) / 1200.0, 0.02, 0.012);
}

TEST(apex_desert_centipede_body_keeps_the_existing_personal_roll) {
    constexpr int trials = 2400;
    const auto drops = kills("desert_centipede_body", Rarity::Ascendant, trials);
    int personal = 0;
    for (const auto& [key, count] : drops) {
        if (key.second != rarityIndex(Rarity::Ascendant)) continue;
        CHECK(key.first == "salt" || key.first == "mysterious_powder");
        personal += count;
    }
    CHECK_NEAR(static_cast<double>(personal) / trials, kApexPetalDropChance, 0.009);
}

TEST(apex_white_hole_rewards_come_from_its_void_table) {
    constexpr int trials = 2400;
    const auto result = kills("void_white_hole", Rarity::Ascendant, trials, false, 3);
    const std::vector<std::string> expected = {
        "void_dark_matter", "void_gamma_ray", "void_antimatter", "void_void_mark",
        "void_stardust", "void_singularity", "void_relativity", "void_white_hole_egg"
    };
    int apex = 0;
    for (const auto& [key, count] : result) {
        if (key.second != rarityIndex(Rarity::Ascendant)) continue;
        CHECK(std::find(expected.begin(), expected.end(), key.first) != expected.end());
        apex += count;
    }
    CHECK_NEAR(static_cast<double>(apex) / trials, kApexPetalDropChance, .009);
    CHECK(result.count({"void_white_hole_egg", rarityIndex(Rarity::Ascendant)}) > 0);
}

TEST(apex_rarity_preserves_legacy_names_and_sets_craft_terms) {
    CHECK_EQ(parseRarity("apex"), Rarity::Apex);
    CHECK_EQ(parseRarity("permanent_hyper"), Rarity::PermanentHyper);
    CHECK_EQ(parseRarity("ascendant"), Rarity::Ascendant);
    CHECK_EQ(rarityColor(Rarity::Ascendant), 0xFF00FFu);
    CHECK_EQ(upgradeRarity(Rarity::PermanentHyper), Rarity::Ascendant);
    CHECK(!craftsOutOf(Rarity::Ascendant));
    CHECK_NEAR(craftSuccessChance(Rarity::PermanentHyper), 0.025, 1e-12);
    CHECK_NEAR(equippedCraftChance(Rarity::PermanentHyper, 13), 0.025, 1e-12);
    CHECK_NEAR(equippedCraftChance(Rarity::Ultra, 0), 0.01, 1e-12);
    CHECK_NEAR(equippedCraftChance(Rarity::Ultra, 1), 0.0101, 1e-12);
    CHECK_NEAR(equippedCraftChance(Rarity::Ultra, 13), 0.0113, 1e-12);
    CHECK_NEAR(equippedCraftChance(Rarity::Mythic, 13), 0.0213, 1e-12);
    CHECK_EQ(oracleCraftCost(Rarity::PermanentHyper), 120);
    const auto& c = registry();
    const auto index = c.petalIndex("missile");
    const auto hyper = c.petalStats(index, Rarity::PermanentHyper);
    const auto apex = c.petalStats(index, Rarity::Ascendant);
    CHECK_NEAR(apex.damage / hyper.damage, 2.0, 1e-12);
    CHECK_NEAR(apex.health / hyper.health, 2.0, 1e-12);
    CHECK_EQ(apex.reloadMillis, hyper.reloadMillis);
    CHECK_NEAR(petalDamageScale(Rarity::Ascendant) / petalDamageScale(Rarity::PermanentHyper),
               2.0, 1e-12);
    CHECK_NEAR(petalStrengthScale(Rarity::Ascendant) / petalStrengthScale(Rarity::PermanentHyper),
               1.25, 1e-12);
    const auto glitch = c.petalIndex("glitch");
    CHECK_EQ(c.petalStats(glitch, Rarity::Ascendant).damage,
             c.petalStats(glitch, Rarity::PermanentHyper).damage);
    CHECK(hyperTechnique("missile", Rarity::Ascendant, false) == HyperTechnique::MissileSpeed);
    const auto hornet = c.mobIndex("hornet");
    CHECK_NEAR(c.mobStats(hornet, Rarity::Ascendant).health /
               c.mobStats(hornet, Rarity::Apex).health, 12.5, 1e-12);
}

double expectedHyperEternals(const char* id) {
    const auto& c=registry();DropTables tables;tables.link(c);std::vector<HyperEternalDropWeight> weights;
    for(const auto& e:tables.guaranteedForMob(c.mobIndex(id)))
        if(e.petalIndex!=kInvalidIndex&&petalComesAt(c.petal(e.petalIndex),Rarity::Unique))weights.push_back(hyperEternalDropWeight(e.rates,c.petal(e.petalIndex).minRarity));
    double expected=0;for(double chance:hyperEternalChances(weights,kHyperEternalDropBudget/kLootFeelCopies))expected+=chance*kLootFeelCopies;
    return expected;
}
TEST(hyper_drop_budget_is_shared_across_rows_and_scales_for_the_top_contributor){
    for(const auto id:{"ladybug","bee","beetle"}){
        const auto result=kills(id,Rarity::Apex,2000);int eternal=0;
        for(const auto& [key,n]:result)if(key.second==rarityIndex(Rarity::Unique))eternal+=n;
        CHECK_NEAR(eternal/2000.0,expectedHyperEternals(id)*1.3,0.08);
    }
}
TEST(hyper_drop_budget_bonus_uses_one_point_four_and_one_point_eight_rates){
    for(int bonus=2;bonus<=3;++bonus){
        const auto result=kills("ladybug",Rarity::Apex,2000,false,bonus);int eternal=0;
        for(const auto& [key,n]:result)if(key.second==rarityIndex(Rarity::Unique))eternal+=n;
        CHECK_NEAR(eternal/2000.0,expectedHyperEternals("ladybug")*1.3*(bonus==2?1.4:1.8),0.1);
    }
}
TEST(reference_pharaoh_crown_regular_drops_are_eternal_from_super_eternal_and_hyper_beetles) {
    for (const auto tier : {Rarity::Super, Rarity::Unique, Rarity::Apex}) {
        const auto result = kills("pharaoh_beetle", tier, 1000);
        int eternalCrowns = 0;
        for (const auto& [key, count] : result) {
            if (key.first != "pharaoh_s_crown") continue;
            if (key.second == rarityIndex(Rarity::Unique)) {
                eternalCrowns += count;
            } else {
                // The personal roll on a Hyper kill has a separate reward tier.
                CHECK(tier == Rarity::Apex);
                CHECK_EQ(key.second, rarityIndex(Rarity::PermanentHyper));
            }
        }
        CHECK(eternalCrowns > 20 && eternalCrowns < 110);
    }
}

TEST(reference_drop_cdf_preserves_no_drop_and_clips_rounding_without_renormalizing){
    Json json;std::string error;CHECK(Json::parse("[[[0,59.8],[1,16.4]],[[0,60],[1,40.1]]]",json,error));DropRates rates;CHECK(parseDropRates(json,rates));
    CHECK_EQ(rollDropRates(rates,Rarity::Common,.597999),0);CHECK_EQ(rollDropRates(rates,Rarity::Common,.598),1);CHECK_EQ(rollDropRates(rates,Rarity::Common,.762),-1);
    CHECK_EQ(rollDropRates(rates,Rarity::Super,.999999),1);CHECK_NEAR(rates[1][1].probability,.4,1e-12);
}

TEST(all_imported_mob_tables_link_without_obsolete_generated_eggs){
    const auto& c=registry();DropTables tables;std::string error;CHECK(tables.load(c,testsupport::dataFile("mob_drops.json"),error));CHECK(tables.unresolved().empty());
    Json json;CHECK(Json::parseFile(testsupport::dataFile("mob_drops.json"),json,error));int imported=0;
    for(const auto& id:json.keys())if(json[id].contains("referenceMob")){
        ++imported;const auto& entries=tables.guaranteedForMob(c.mobIndex(id));CHECK_EQ(entries.size(),json[id]["drops"].size());
        for (const auto& e : entries) {
            CHECK(e.petalIndex != kNoPetal);
            if (e.petalIndex == kNoPetal) continue;
            const auto& petal = c.petal(e.petalIndex);
            CHECK(!petal.isAdminPetal);
            if (id == "cactus" && petal.id == "golden_cactus") {
                // This row uses the legacy weighted draw, not a tier CDF.
                CHECK(e.rates.empty());
                CHECK_NEAR(e.probability, 0.0125, 1e-10);
                continue;
            }
            CHECK(!e.rates.empty());
            for (int tier = 0; tier < kLadderRarityCount; ++tier) {
                double sum = 0;
                for (const auto& r : ratesFor(e.rates, static_cast<Rarity>(tier)))
                    sum += r.probability;
                CHECK(sum <= 1.0000000001);
            }
        }
    }
    CHECK_EQ(imported,249); // Current imported definitions and corrected body aliases
}

TEST(waterspout_drops_all_five_ocean_petals_without_dropping_its_ammo) {
    for (const auto tier : {Rarity::Common, Rarity::Super, Rarity::Ascendant}) {
        const auto drops = kills("waterspout", tier, 300);
        for (const auto* id : {"bubble", "wind", "bubble_bomb", "cucumber", "water_stick"})
            CHECK(total(drops, id) > 0);
        CHECK_EQ(total(drops, "waterspout_spray"), 0);
        CHECK_EQ(total(kills("jellyfish", tier, 100), "cucumber"), 0);
    }
}

TEST(arctic_stick_drops_from_snowman_and_snow_stick_drops_from_snowstorm) {
    const auto snowman = kills("arctic_snowman", Rarity::Common, 20);
    const auto snowstorm = kills("arctic_snowstorm", Rarity::Common, 20);
    CHECK(total(snowman, "arctic_stick") > 0);
    CHECK_EQ(total(snowman, "arctic_snow_stick"), 0);
    CHECK(total(snowstorm, "arctic_snow_stick") > 0);
    CHECK_EQ(total(snowstorm, "arctic_stick"), 0);
    CHECK_EQ(total(snowman, "mysterious_stick"), 0);
    const auto magicSnowman = kills("arctic_snowman", Rarity::Common, 20, true);
    const auto magicSnowstorm = kills("arctic_snowstorm", Rarity::Common, 20, true);
    CHECK_EQ(total(magicSnowman, "arctic_stick"), 0);
    CHECK_EQ(total(magicSnowstorm, "arctic_snow_stick"), 0);
    CHECK_EQ(total(magicSnowman, "magic_stick"), total(snowman, "arctic_stick"));
    CHECK_EQ(total(magicSnowstorm, "magic_stick"), total(snowstorm, "arctic_snow_stick"));
}

TEST(super_sandstorm_drops_sand_glass_stick_and_marble_at_reference_tiers){
    const auto counts=kills("sandstorm",Rarity::Super,100);const int rolls=100*baseLootTrialsForRarity(Rarity::Super);
    CHECK_EQ(total(counts,"sand"),rolls);CHECK_EQ(total(counts,"glass"),rolls);CHECK_EQ(total(counts,"mysterious_stick"),rolls);
    CHECK_EQ(total(counts,"marble"),rolls);
    CHECK_EQ(total(counts,"rock"),0);CHECK(counts.size()>=std::size_t(6));
    for(const auto&[key,n]:counts){CHECK(key.second==5||key.second==6||key.second==7);if(key.first=="sand"&&key.second==6)CHECK_NEAR(static_cast<double>(n)/rolls,.461*.995,.03);}
}

TEST(queen_ant_and_beetle_drop_pools_match_reference_in_actual_kills){
    const auto queen=kills("queen_ant",Rarity::Super,30);const int rolls=30*baseLootTrialsForRarity(Rarity::Super);
    CHECK_EQ(total(queen,"egg"),rolls);CHECK_EQ(total(queen,"basil"),rolls);CHECK(queen.size()>=std::size_t(4));
    const auto beetle=kills("beetle",Rarity::Super,30);
    CHECK_EQ(total(beetle,"beetle_egg"),rolls);CHECK_EQ(total(beetle,"privet_berry"),rolls);CHECK(beetle.size()>=std::size_t(4));
    const auto common=kills("queen_ant",Rarity::Common,100);CHECK_EQ(total(common,"basil"),0);
}

TEST(ant_egg_trials_and_golden_leafbug_orb_conversion_use_reference_probabilities){
    const auto common=kills("ant_egg",Rarity::Common,200);const int rolls=200*kLootFeelCopies;
    CHECK_EQ(total(common,"egg"),rolls);
    const auto super=kills("ant_egg",Rarity::Super,100);const int supers=100*baseLootTrialsForRarity(Rarity::Super);
    CHECK_EQ(total(super,"egg"),supers);CHECK_EQ(super.size(),std::size_t(3));CHECK_NEAR(static_cast<double>(super.at({"egg",5}))/supers,.357,.03);
    const auto ordinary=kills("golden_leafbug",Rarity::Super,100);CHECK_EQ(total(ordinary,"magic_golden_leaf"),0);CHECK_EQ(total(ordinary,"golden_leaf"),supers);
    const auto magic=kills("golden_leafbug",Rarity::Super,30,true);CHECK_EQ(total(magic,"golden_leaf"),0);CHECK_EQ(total(magic,"magic_golden_leaf"),30*baseLootTrialsForRarity(Rarity::Super));
    for(const auto&[key,n]:magic)if(key.first=="magic_golden_leaf")CHECK_EQ(key.second,5);
}

TEST(daily_bonus_adds_independent_trials_and_reduced_super_bonus){
    const auto plain=kills("sandstorm",Rarity::Ultra,20);
    const auto twice=kills("sandstorm",Rarity::Ultra,20,false,2);
    const auto triple=kills("sandstorm",Rarity::Ultra,20,false,3);
    CHECK_EQ(total(twice,"sand"),2*total(plain,"sand"));
    CHECK_EQ(total(triple,"sand"),3*total(plain,"sand"));
    const auto base=kills("sandstorm",Rarity::Super,20);
    CHECK_EQ(total(kills("sandstorm",Rarity::Super,20,false,2),"sand"),total(base,"sand")*3/2);
    CHECK_EQ(total(kills("sandstorm",Rarity::Super,20,false,3),"sand"),total(base,"sand")*2);
    const auto eternal=kills("sandstorm",Rarity::Unique,20);
    CHECK_EQ(total(eternal,"sand"),20*38);
    CHECK_EQ(total(kills("sandstorm",Rarity::Unique,20,false,2),"sand"),20*(38*16/10));
    CHECK_EQ(total(kills("sandstorm",Rarity::Unique,20,false,3),"sand"),20*(38*22/10));
}
TEST(daily_bonus_mixed_claimants_keep_only_their_own_super_eternal_and_hyper_trials){
    const auto& c=registry();
    for(const auto rarity:{Rarity::Super,Rarity::Unique,Rarity::Apex}) {
        World w;CommandBuffer commands{w};EventQueue events;SpatialGrid grid;Rng rng{81927};LootSystem loot;
        std::vector<Entity> players;
        for(int i=0;i<3;++i){const auto p=w.create();players.push_back(p);w.add<PlayerTag>(p);
            w.add<Transform>(p,Transform{{10000,10000},0});w.add<Body>(p,Body{25,1});w.add<Health>(p,Health{100,100});
            w.add<PlayerAccount>(p,PlayerAccount{"bonus-"+std::to_string(i),"bonus",static_cast<std::uint32_t>(70+i),false});}
        loot.bonusMultiplier=[&](Entity p){for(int i=0;i<3;++i)if(players[i]==p)return i+1;return 1;};
        const auto corpse=w.create();w.add<MobTag>(corpse);w.add<MobType>(corpse,MobType{c.mobIndex("sandstorm"),rarity,1});
        w.add<Transform>(corpse,Transform{{1000,1000},0});w.add<Health>(corpse,Health{0,100});Bounty bounty;
        for(int i=0;i<3;++i)bounty.credit(players[i],100,70+i);
        w.add<Bounty>(corpse,bounty);w.add<Dead>(corpse,Dead{players[0]});
        loot.run(w,grid,c,rng,1000,0,commands,events);commands.flush();
        int counts[3]={};Query<DropTag,DropItem> drops{w};
        drops.each([&](Entity,DropTag&,DropItem& item){if(c.petal(item.configIndex).id!="sand")return;
            for(int i=0;i<3;++i)if(LootSystem::mayPickUp(item,players[i],70+i))counts[i]+=static_cast<int>(item.quantity);});
        for(int i=0;i<3;++i) {
            const int expected = bonusLootTrialsForRarity(rarity,i+1);
            CHECK_EQ(counts[i], rarity == Rarity::Apex && i == 0 ? expected * 13 / 10 : expected);
        }
    }
}

TEST(hyper_rewards_follow_personal_damage_and_km_wins_ties_before_the_finisher) {
    const auto& content = registry();
    for (const double maxHealth : {100000.0, 200000.0, 1000000.0}) {
        World world;
        CommandBuffer commands{world};
        EventQueue events;
        SpatialGrid grid;
        Rng rng{8157};
        LootSystem loot;
        CombatSystem combat;
        std::array<Entity, 4> players{};
        for (Entity& player : players) {
            player = world.create();
            world.add<PlayerTag>(player);
            world.add<Health>(player, Health{100, 100});
            world.add<Transform>(player, Transform{{10000, 10000}, 0});
            world.add<Faction>(player, Faction{Team::Players});
            world.add<PlayerProgress>(player);
        }

        constexpr int kills = 100;
        for (int i = 0; i < kills; ++i) {
            const Entity corpse = world.create();
            world.add<MobTag>(corpse);
            world.add<MobType>(corpse, MobType{content.mobIndex("sandstorm"), Rarity::Apex, 1});
            world.add<Transform>(corpse, Transform{{1000, 1000}, 0});
            world.add<Faction>(corpse, Faction{Team::Hostiles});
            world.add<Health>(corpse, Health{2999, maxHealth});
            world.add<Bounty>(corpse).xp = 1000;
            const double now = i * 100.0 + 1000.0;
            combat.applyDamage(world, corpse, players[0], 1000, now);
            combat.applyDamage(world, corpse, players[1], 1000, now);
            CHECK(combat.applyDamage(world, corpse, players[2], 999, now).killed);
            loot.run(world, grid, content, rng, now, 0.0, commands, events);
            commands.flush();
            world.destroy(corpse);
        }

        std::array<int, 4> sand{};
        Query<DropTag, DropItem>{world}.each([&](Entity, DropTag&, DropItem& item) {
            if (content.petal(item.configIndex).id != "sand" || item.rarity == Rarity::Unique)
                return;
            for (std::size_t i = 0; i < players.size(); ++i)
                if (LootSystem::mayPickUp(item, players[i], 0)) sand[i] += item.quantity;
        });
        // At 200k HP the 0.5% threshold lies between the tied leaders and the finisher.
        const bool secondMeetsFloor = maxHealth <= 200000.0;
        const bool thirdMeetsFloor = maxHealth == 100000.0;
        CHECK_EQ(sand[0], kills * 39);
        CHECK_NEAR(sand[1], kills * (secondMeetsFloor ? 30 : 15), secondMeetsFloor ? 0 : 100);
        CHECK_NEAR(sand[2], kills * (thirdMeetsFloor ? 30 : 15), thirdMeetsFloor ? 0 : 100);
        CHECK_EQ(sand[3], 0);
        CHECK_EQ(world.get<PlayerProgress>(players[0]).totalXp, kills * 2600.0);
        CHECK_EQ(world.get<PlayerProgress>(players[1]).totalXp,
                 kills * (secondMeetsFloor ? 2000.0 : 1000.0));
        CHECK_EQ(world.get<PlayerProgress>(players[2]).totalXp, kills * (thirdMeetsFloor ? 2000.0 : 1000.0));
        CHECK_EQ(world.get<PlayerProgress>(players[3]).totalXp, 0.0);
    }
}
TEST(magic_variant_crab_pays_claws_through_normal_loot_with_equipped_orb) {
    const auto plain = kills("crab", Rarity::Ultra, 128, false);
    const auto enchanted = kills("crab", Rarity::Ultra, 128, true);
    CHECK(total(plain, "claw") > 0);
    CHECK_EQ(total(plain, "magic_claw"), 0);
    CHECK(total(enchanted, "magic_claw") > 0);
}
TEST(centipede_segments_drop_leaf_and_convert_it_with_mana_orb){
    const auto normal=kills("centipede_body",Rarity::Super,30);
    CHECK(total(normal,"leaf")>0);CHECK(total(normal,"peas")>0);
    const auto magic=kills("centipede_body",Rarity::Super,30,true);
    CHECK_EQ(total(magic,"leaf"),0);CHECK(total(magic,"magic_leaf")>0);
}
TEST(super_and_eternal_actual_kills_restore_super_petals_without_quantity_inflation){
    const auto super=kills("ladybug",Rarity::Super,1000);
    const auto eternal=kills("ladybug",Rarity::Unique,1000);
    int superS=0,eternalS=0;
    for(const auto&[key,n]:super)if(key.second==7)superS+=n;
    for(const auto&[key,n]:eternal){if(key.second==7)eternalS+=n;CHECK(key.second<=rarityIndex(Rarity::Unique));}
    CHECK(superS>0);CHECK(eternalS>superS*2);
    CHECK_NEAR(static_cast<double>(superS)/(1000*baseLootTrialsForRarity(Rarity::Super)*2),.643*.005,.0008);
    CHECK_NEAR(static_cast<double>(eternalS)/(1000*38*2),.643*.015,.0015);
    for (const char* id : {"light", "rose"}) {
        const auto extra = eternal.find({id, rarityIndex(Rarity::Unique)});
        const int sharedRewards = extra == eternal.end() ? 0 : extra->second;
        CHECK_EQ(total(super, id), 1000 * 20);
        CHECK_EQ(total(eternal, id) - sharedRewards, 1000 * 38);
    }
}
TEST(every_restored_super_table_retains_a_positive_same_tier_tail){
    Json json;std::string error;CHECK(Json::parseFile(testsupport::dataFile("mob_drops.json"),json,error));int checked=0;
    for(const auto& id:json.keys())if(json[id]["highTierPolicy"].isString())
      for(const auto& row:json[id]["drops"].items())for(const auto* key:{"rarityChances","magicRarityChances"}){
        if(row["itemType"].asString()=="splitter")continue; // Its authored rare source is deliberately unchanged.
        if(!row.contains(key))continue;DropRates rates;CHECK(parseDropRates(row[key],rates));
        double super=0,eternal=0;for(const auto& rate:ratesFor(rates,Rarity::Super))if(rate.rarity==Rarity::Super)super+=rate.probability;
        if(super<=0)continue;++checked;for(const auto& rate:ratesFor(rates,Rarity::Unique))if(rate.rarity==Rarity::Super)eternal+=rate.probability;
        CHECK_NEAR(eternal,super*3,1e-9);
      }
    CHECK(checked>=180);
}

TEST(computer_hyper_actual_kills_share_one_eternal_budget_and_standard_super_tails){
    for(const char* id:{"javascript","c++","dust","glitch","glitch_flower","cube","sun","server","mecha_flower","mecha_wasp","mecha_spider","mecha_crab","barrel"})
    for(int bonus=1;bonus<=3;++bonus){
        int maximum=0;const auto result=kills(id,Rarity::Apex,300,false,bonus,&maximum);int eternal=0,super=0;
        for(const auto&[key,n]:result){
            if(key.second==rarityIndex(Rarity::Unique))eternal+=n;
            if(key.second==rarityIndex(Rarity::Super))super+=n;
            // Ordinary rows stop at Eternal; the independent personal Hyper
            // reward is a PermanentHyper and is not an inflated table roll.
            CHECK(key.second<=rarityIndex(Rarity::Unique) ||
                  key.second==rarityIndex(Rarity::PermanentHyper));
        }
        const double trialScale = static_cast<double>(bonusLootTrialsForRarity(Rarity::Apex,bonus)) /
            baseLootTrialsForRarity(Rarity::Apex);
        CHECK_NEAR(eternal/300.0,expectedHyperEternals(id)*1.3*trialScale,.18);
        CHECK(super/300.0<4.0); // Previously glitch 60, glitch_flower 107 at base bonus.
        CHECK(maximum<10);
        std::printf("  COMPUTER_H %s bonus=%d meanE=%.4f meanS=%.4f maxE=%d\n",id,bonus,eternal/300.0,super/300.0,maximum);
    }
}
TEST(computer_hyper_soul_split_account_does_not_duplicate_eternal_entitlement){
    const auto ordinary=kills("server",Rarity::Apex,300);const auto split=kills("server",Rarity::Apex,300,false,1,nullptr,true);
    CHECK(ordinary==split);
}

TEST(all_three_ladybugs_convert_to_mana_orbs_only_for_orb_wearers){
 for(const char* mob:{"ladybug","jungle_ladybug","desert_ladybug"}){
  CHECK_EQ(total(kills(mob,Rarity::Apex,80,false),"mana_orb"),0);
  // Conversion caps ordinary drops. Personal boss rewards retain their own grade.
  Counts personal;
  const auto withOrb=kills(mob,Rarity::Apex,80,true,1,nullptr,false,100.0,
                           nullptr,false,Rarity::Mythic,nullptr,&personal);
  for(const auto& [key,n]:personal) if(key.first=="mana_orb")
      CHECK_EQ(key.second,rarityIndex(personalBossRewardRarity(Rarity::Apex)));
  CHECK_EQ(total(personal,std::string(mob)=="jungle_ladybug"?"dahlia":"rose"),0);
  std::printf("%s ordinary=%d personal=%d\n",mob,total(withOrb,"mana_orb"),total(personal,"mana_orb"));
  CHECK(total(withOrb,"mana_orb")>0);
  for(const auto& [key,n]:withOrb)if(key.first=="mana_orb")CHECK(key.second<=5);
  // The separate H->E pool must convert too, not leak ordinary source petals.
  CHECK_EQ(total(withOrb,std::string(mob)=="jungle_ladybug"?"dahlia":"rose"),0);
 }
}

TEST(reported_hyper_screen_and_sandstorm_keep_split_account_loot) {
    for (const char* id : {"server", "sandstorm"}) {
        const auto ordinary = kills(id, Rarity::Apex, 300);
        const auto split = kills(id, Rarity::Apex, 300, false, 1, nullptr, true);
        CHECK(ordinary == split);
        int normal = 0;
        for (const auto& [key, count] : split) if (key.second < rarityIndex(Rarity::Unique)) normal += count;
        CHECK(normal >= 300);
        std::printf("  SPLIT_H %s normal=%d across 300 kills\n", id, normal);
        // A single qualifying kill is not an empty drop just because its
        // independent eternal roll failed.
        for (bool splitBody : {false, true}) {
            const auto single = kills(id, Rarity::Apex, 1, false, 1, nullptr, splitBody);
            CHECK(!single.empty());
        }
    }
}

TEST(hyper_hammer_buff_preserves_reload_and_temporary_eternal_hammer) {
    const auto& c = registry();
    const auto hammer = c.petalIndex("mjolnir");
    const auto timed = c.petalIndex("timed_mjolnir");
    CHECK(hammer != kInvalidIndex); CHECK(timed != kInvalidIndex);
    if (hammer == kInvalidIndex || timed == kInvalidIndex) return;
    const auto h = c.petalStats(hammer, Rarity::Apex);
    const auto e = c.petalStats(hammer, Rarity::Unique);
    const auto temporary = c.petalStats(timed, Rarity::Unique);
    CHECK_NEAR(h.lightningDamagePerHit, 60 * petalStrengthScale(Rarity::Apex), 1e-8);
    CHECK_NEAR(h.health, e.health * 3.0, 1e-8);
    CHECK_NEAR(h.reloadMillis, 4000, 1e-8);
    CHECK_EQ(h.lightningBounces, 0);
    CHECK_NEAR(temporary.lightningDamagePerHit, 12 * petalStrengthScale(Rarity::Unique), 1e-8);
    CHECK_NEAR(temporary.reloadMillis, 5000, 1e-8);
}

TEST(carrot_projectile_speed_keeps_range_and_reload) {
    const auto& c=registry();const auto index=c.petalIndex("carrot");
    CHECK(index!=kInvalidIndex);if(index==kInvalidIndex)return;
    CHECK_NEAR(c.petal(index).projectile.speed,450,1e-9);
    CHECK_NEAR(c.petal(index).projectile.distance,500,1e-9);
    for(int tier=0;tier<kLadderRarityCount;++tier)
        CHECK_NEAR(c.petalStats(index,static_cast<Rarity>(tier)).reloadMillis,1000,1e-9);
}

TEST(centipede_body_kills_award_loot_without_soul_splitter) {
    const auto& c=registry();
    for(const char* name:{"hel_centipede","jungle_centipede","centipede","desert_centipede","evil_centipede"})
    for(const auto rarity:{Rarity::Super,Rarity::Unique,Rarity::Apex,Rarity::Ascendant}) {
        World w;Terrain terrain;SpawnSystem spawn;CombatSystem combat;LootSystem loot;
        CommandBuffer commands{w};EventQueue events;SpatialGrid grid;Rng rng{91};
        const auto player=w.create();w.add<PlayerTag>(player);w.add<PlayerAccount>(player,PlayerAccount{"body-loot","body-loot",77,false});
        w.add<Health>(player,Health{100,100});w.add<Transform>(player,Transform{{10000,10000},0});w.add<Faction>(player,Faction{Team::Players});
        const auto head=spawn.spawnMob(w,terrain,c,c.mobIndex(name),rarity,{3000,3000},Realm::Overworld,0,rng);
        CHECK(head!=NULL_ENTITY);if(head==NULL_ENTITY)continue;
        const auto body=w.get<BodySegment>(head).behind;CHECK(body!=NULL_ENTITY);if(body==NULL_ENTITY)continue;
        CHECK(w.get<MobType>(body).rarity == rarity);
        CHECK(!w.get<BodySegment>(body).sharedHealth);
        const double afterProtection = 11000;
        const auto hit=combat.applyDamage(w,body,player,w.get<Health>(body).max*2,afterProtection);
        CHECK(hit.killed);CHECK(w.has<Dead>(body));CHECK(!w.has<Dead>(head));
        CHECK(!w.get<Bounty>(body).contributors.empty());
        loot.run(w,grid,c,rng,afterProtection,net::kTickSeconds,commands,events);commands.flush();
        std::uint32_t quantity=0;Query<DropTag,DropItem> drops{w};drops.each([&](Entity,DropTag&,DropItem& drop){if(LootSystem::mayPickUp(drop,player,77))quantity+=drop.quantity;});
        CHECK(quantity>0);
    }
}

TEST(hyper_eternal_allocations_do_not_exceed_super_chances) {
    const auto& c=registry();DropTables tables;tables.link(c);
    for(std::uint16_t mob=0;mob<c.mobCount();++mob){
        std::vector<HyperEternalDropWeight> weights;
        for(const auto& row:tables.guaranteedForMob(mob))
            if(row.petalIndex!=kInvalidIndex&&petalComesAt(c.petal(row.petalIndex),Rarity::Unique))
                weights.push_back(hyperEternalDropWeight(row.rates,c.petal(row.petalIndex).minRarity));
        const auto chances=hyperEternalChances(weights,kHyperEternalDropBudget/kLootFeelCopies);
        double sum = 0.0;
        for (std::size_t i = 0; i < weights.size(); ++i) {
            sum += chances[i];
            if (weights[i].superChance >= 0.0)
                CHECK(chances[i] <= weights[i].superChance * 0.5 + weights[i].eternalOnlyChance + 1e-12);
        }
        CHECK(sum<=kHyperEternalDropBudget/kLootFeelCopies+1e-12);
    }
    const auto result=kills("mecha_flower",Rarity::Apex,4000);
    for(const char* id:{"battery","cogwheel","fragment","mimic"}){
        auto number=[&](Rarity rarity){auto i=result.find({id,rarityIndex(rarity)});return i==result.end()?0:i->second;};
        CHECK(number(Rarity::Super)>number(Rarity::Unique));
    }
}

TEST(ordinary_and_void_ghosts_drop_splitter_with_the_existing_high_tier_rates) {
    const auto& c = registry();
    DropTables tables;
    std::string error;
    CHECK(tables.load(c, testsupport::dataFile("mob_drops.json"), error));
    const auto splitter = c.petalIndex("splitter");
    for (const char* id : {"ghost", "void_ghost"}) {
        const auto& rows = tables.guaranteedForMob(c.mobIndex(id));
        const auto row = std::find_if(rows.begin(), rows.end(), [&](const auto& entry) {
            return entry.petalIndex == splitter;
        });
        CHECK(row != rows.end());
        if (row == rows.end()) continue;
        CHECK(ratesFor(row->rates, Rarity::Mythic).empty());
        for (const auto tier : {Rarity::Ultra, Rarity::Super, Rarity::Unique}) {
            const auto& rates = ratesFor(row->rates, tier);
            CHECK_EQ(rates.size(), std::size_t(1));
            if (rates.empty()) continue;
            CHECK_EQ(rarityIndex(rates[0].rarity), rarityIndex(tier));
            CHECK_NEAR(rates[0].probability, 0.0017083156, 1e-12);
        }
        CHECK(total(kills(id, Rarity::Super, 600), "splitter") > 0);
    }
}

TEST(veil_magic_sacrifice_keeps_low_rolls_at_their_original_rarity) {
    const auto ordinary=kills("void_grave_digger",Rarity::Rare,100);
    const auto magic=kills("void_grave_digger",Rarity::Rare,100,true,1,nullptr,false,100.0,nullptr,false,Rarity::Apex);
    CHECK(total(ordinary,"void_cross")>0);
    CHECK_EQ(total(magic,"void_cross"),total(ordinary,"void_cross"));
    CHECK_EQ(total(magic,"magic_blood_sacrifice"),0);
}

TEST(veil_magic_catalog_has_obtainable_orb_drops) {
    CHECK(total(kills("magic_firefly",Rarity::Common,4,false),"mana_orb")>0);
    const std::map<std::string,std::vector<std::string>> routes{
        {"ant_hole", {"magic_soil", "magic_shovel"}},
        {"arctic_centipede", {"magic_arctic_blueberries"}},
        {"arctic_frost_digger", {"magic_arctic_sapphire", "magic_topaz"}},
        {"arctic_ice_cube", {"magic_arctic_nitrogen"}},
        {"arctic_nuke", {"magic_arctic_fission", "magic_arctic_splitter"}},
        {"arctic_snowbush", {"magic_arctic_banana"}},
        {"arctic_spider_digger", {"magic_arctic_emerald"}},
        {"arctic_stalagmite", {"magic_arctic_nitro"}},
        {"arctic_tick", {"magic_arctic_ice_rose"}},
        {"bee", {"magic_stinger", "magic_honey", "magic_pollen"}},
        {"beetle", {"magic_cherry"}},
        {"bio_atom", {"magic_electron_missile", "magic_fire"}},
        {"bio_bacteriophage", {"magic_pill"}},
        {"bio_biologist", {"magic_cancer", "magic_job_application", "magic_microplastics"}},
        {"bio_parasite", {"magic_chromosome"}},
        {"bio_red_blood_cell", {"magic_hemoglobin"}},
        {"bio_stem_cell", {"magic_dna", "magic_iodine", "magic_rna"}},
        {"bio_virus", {"magic_bubonic_plague"}},
        {"bubble", {"magic_bubble", "magic_air", "magic_bubble_bomb"}},
        {"bush", {"magic_cotton"}},
        {"cactus", {"magic_cactus"}},
        {"crab", {"magic_claw"}},
        {"cube", {"magic_rocket"}},
        {"desert_ladybug", {"magic_yggdrasil", "magic_dahlia"}},
        {"digger", {"magic_cutter"}},
        {"evil_centipede", {"magic_grapes"}},
        {"firefly", {"magic_wing", "magic_battery"}},
        {"fly", {"magic_poo"}},
        {"gambler", {"magic_dice", "magic_corruption", "magic_dollar", "magic_yuan"}},
        {"golden_leafbug", {"magic_golden_leaf"}},
        {"hel_centipede", {"magic_gas_bomb"}},
        {"hel_spider", {"magic_gas", "magic_hel_lightning", "magic_latrine"}},
        {"hel_wasp", {"magic_hel_missile", "magic_viper"}},
        {"hornet", {"magic_missile", "magic_orange"}},
        {"javascript", {"magic_bomb"}},
        {"jellyfish", {"magic_lightning"}},
        {"jurassic_ankylosaurus", {"magic_citron"}},
        {"jurassic_fern", {"magic_sunflower", "magic_lily_pad"}},
        {"jurassic_fossil", {"magic_crystal_leaf", "magic_quartz"}},
        {"jurassic_nigersaurus", {"magic_blood_stinger"}},
        {"jurassic_stegosaurus", {"magic_palm_leaf", "magic_bloom"}},
        {"jurassic_tyrannosaurus", {"magic_tooth"}},
        {"jurassic_volcano", {"magic_torch"}},
        {"ladybug", {"mana_orb"}},
        {"leafbug", {"magic_leaf"}},
        {"leech", {"magic_fang", "magic_vampire_fang"}},
        {"mantis", {"magic_peas", "magic_bur"}},
        {"mecha_flower", {"magic_mimic"}},
        {"mecha_spider", {"magic_usain_bolt"}},
        {"moth", {"magic_candlestick"}},
        {"nazar_beetle", {"magic_nazar_amulet"}},
        {"pharaoh_beetle", {"magic_aztec_coin"}},
        {"queen_ant", {"magic_basil"}},
        {"roach", {"magic_antennae"}},
        {"rock", {"magic_rock", "magic_marble"}},
        {"scorpion", {"magic_iris"}},
        {"server", {"magic_bitcoin", "magic_ruby"}},
        {"shell", {"magic_pearl"}},
        {"soldier_termite", {"magic_bone"}},
        {"spider", {"magic_web"}},
        {"sponge", {"magic_sponge", "magic_coral"}},
        {"starfish", {"magic_salt", "magic_starfish"}},
        {"termite_mound", {"magic_rubber", "magic_mysterious_relic"}},
        {"termite_overmind", {"magic_tomato", "magic_compass"}},
        {"tomb", {"magic_agarbatti"}},
        {"void_alien", {"magic_void_slime", "magic_void_nut"}},
        {"void_alien_digger", {"magic_void_opal"}},
        {"void_angel", {"magic_void_halo"}},
        {"void_black_hole", {"magic_void_singularity", "magic_void_relativity"}},
        {"void_eye", {"magic_void_blood_scythe"}},
        {"void_ghost", {"magic_void_balloon"}},
        {"void_grave_digger", {"magic_blood_sacrifice"}},
        {"void_illuminati", {"magic_void_scar"}},
        {"void_momy", {"magic_void_scythe", "magic_void_zodiac"}},
        {"void_rain_frog", {"magic_neurotoxin"}},
        {"void_tesla_coil", {"magic_void_copper_rod"}},
        {"void_troll", {"magic_void_sad"}},
        {"void_unabomber", {"magic_void_cryo_bomb", "magic_void_gunpowder", "magic_void_pipe_bomb", "magic_void_mask"}},
        {"void_white_hole", {"magic_void_antimatter", "magic_void_stardust"}},
        {"void_zatan", {"magic_void_fire_bomb", "magic_void_trident"}},
        {"worker_ant", {"magic_pumpkin_seed"}},
        {"worker_fire_ant", {"magic_fries"}},
    };
    int observed = 0;
    for (const auto& [mob,expected] : routes) {
        const int trials = (mob == "arctic_nuke" || mob == "void_grave_digger") ? 6000 :
            (mob == "jurassic_fern" ? 1000 : 160);
        auto rewards = kills(mob.c_str(), Rarity::Apex, trials, true, 1, nullptr, false, 100.0, nullptr, false, Rarity::Apex);
        for (const auto& id : expected) {
            if (!total(rewards,id)) {
                std::printf("  missing magic reward: %s / %s\n",mob.c_str(),id.c_str());
                CHECK(false);
            } else ++observed;
        }
    }
    CHECK_EQ(observed,122);
}

TEST(base_loot_uses_thirty_trials_and_preserves_personal_apex_rewards) {
    const auto eggDrops = [](Rarity rarity, int bonus) {
        return kills("ant_egg", rarity, 1, false, bonus);
    };
    CHECK_EQ(total(eggDrops(Rarity::Common, 1), "egg"), 30);
    CHECK_EQ(total(eggDrops(Rarity::Common, 2), "egg"), 60);
    CHECK_EQ(total(eggDrops(Rarity::Common, 3), "egg"), 90);
    CHECK_EQ(total(eggDrops(Rarity::Super, 1), "egg"), 20);

    CHECK_EQ(baseLootTrialsForRarity(Rarity::Unique, true), 16);
    CHECK_EQ(baseLootTrialsForRarity(Rarity::Super, true), 16);
    CHECK_EQ(bonusLootTrialsForRarity(Rarity::Unique, 2, true), 25);

    constexpr int count = 2000;
    const auto apex = [](int count) {
        return kills("crab", Rarity::Ascendant, count, false, 1, nullptr, true,
                     100.0);
    };
    int paid = 0;
    for (const auto& [key, number] : apex(count)) {
        if (key.second == rarityIndex(Rarity::Ascendant)) paid += number;
    }
    CHECK_NEAR(static_cast<double>(paid) / count, 0.02, 0.01);
}

TEST(feedback258_actual_hyper_eternal_per_kill_sample) {
 for(const char* id:{"ladybug","bee","pharaoh_beetle"}){
  std::vector<int> perKill;const auto result=kills(id,Rarity::Apex,500,false,1,nullptr,false,100,nullptr,false,Rarity::Mythic,&perKill);
  int totalE=0,successful=0;for(int n:perKill){totalE+=n;successful+=n>0;}
  std::printf("feedback258 mob=%s kills=%zu eternalCopies=%d killsWithEternal=%d baseExpected=%g topContributorExpected=%g\n",id,perKill.size(),totalE,successful,expectedHyperEternals(id),expectedHyperEternals(id)*1.3);
  CHECK_EQ(perKill.size(),500u);CHECK(totalE>0);CHECK(successful>0);CHECK_NEAR(totalE/500.0,expectedHyperEternals(id)*1.3,0.12);
 }
}

TEST(expansion_group_overflow_preserves_early_and_late_drops) {
    for (const auto tier : {Rarity::Super, Rarity::Unique}) {
        const auto dodo = kills("jurassic_dodo", tier, 200);
        CHECK(total(dodo, "feather") > 0);
        CHECK(total(dodo, "rice") > 0);
        CHECK(total(dodo, "jurassic_dodo_egg") > 0);
        const auto atom = kills("bio_atom", tier, 200);
        CHECK(total(atom, "electron_missile") > 0);
        CHECK(total(atom, "fire") > 0);
        CHECK(total(atom, "bio_atom_egg") > 0);
    }
}

TEST(arctic_web_matches_spider_at_super_and_eternal) {
    CHECK_EQ(baseLootTrialsForRarity(Rarity::Super), 20);
    for (Rarity tier : {Rarity::Super, Rarity::Unique}) {
        auto ultraWeb = [tier](const char* mob) {
            auto drops = kills(mob, tier, 100);
            return drops[{"web", rarityIndex(Rarity::Ultra)}];
        };
        const int reference = ultraWeb("spider");
        CHECK(reference > 0);
        CHECK_NEAR(ultraWeb("arctic_spider"), reference, reference * 0.12);
    }
}

TEST(void_and_arctic_high_tier_rates_survive_table_loading) {
    const auto& c = registry();
    DropTables tables;
    std::string error;
    CHECK(tables.load(c, testsupport::dataFile("mob_drops.json"), error));
    auto chance = [&](const char* mob, const char* item, Rarity tier, Rarity quality) {
        for (const auto& e : tables.guaranteedForMob(c.mobIndex(mob))) {
            if (e.petalIndex != c.petalIndex(item)) continue;
            for (const auto& r : ratesFor(e.rates, tier))
                if (r.rarity == quality) return r.probability;
        }
        return 0.0;
    };
    CHECK_NEAR(chance("void_white_hole", "void_gamma_ray", Rarity::Super, Rarity::Ultra), 0.1796884385, 1e-10);
    for (auto tier : {Rarity::Super,Rarity::Unique,Rarity::Apex}) {
        CHECK_NEAR(chance("void_alien", "void_slime", tier, Rarity::Ultra), .392225895, 1e-10);
        CHECK_NEAR(chance("void_alien", "void_void_mark", tier, Rarity::Ultra), tier==Rarity::Super ? .0064564667 : .02105, 1e-10);
        CHECK_NEAR(chance("void_angel", "void_halo", tier, Rarity::Ultra), tier==Rarity::Super ? .0018 : .04785, 1e-10);
    }
    for (auto tier : {Rarity::Unique, Rarity::Apex}) {
        CHECK_NEAR(chance("void_white_hole", "void_gamma_ray", tier, Rarity::Super), 0.00555, 1e-10);
        CHECK_NEAR(chance("arctic_ice_dragon", "arctic_frost", tier, Rarity::Super), 0.00735, 1e-10);
        CHECK_NEAR(chance("arctic_ice_cube", "arctic_sapphire", tier, Rarity::Ultra), 0.0161, 1e-10);
    }
}

TEST(void_and_arctic_bosses_pay_ordinary_drops_alongside_boss_rewards) {
    for (auto tier : {Rarity::Apex, Rarity::Ascendant}) {
        const auto hole = kills("void_white_hole", tier, 300);
        const auto ice = kills("arctic_ice_cube", tier, 300);
        CHECK(hole.count({"void_gamma_ray", rarityIndex(Rarity::Super)}) > 0);
        CHECK(ice.count({"arctic_sapphire", rarityIndex(Rarity::Ultra)}) > 0);
    }
}

TEST(expansion_drop_progression_covers_every_void_and_arctic_row) {
    const auto& c = registry();
    DropTables tables;
    std::string error;
    CHECK(tables.load(c, testsupport::dataFile("mob_drops.json"), error));
    int covered = 0;
    for (unsigned i = 0; i < c.mobCount(); ++i) {
        const auto& id = c.mob(i).id;
        if (id.find("void_") != 0 && id.find("arctic_") != 0) continue;
        for (const auto& e : tables.guaranteedForMob(i)) {
            if (e.rates.empty() || c.petal(e.petalIndex).id == "splitter") continue;
            ++covered;
            const auto chance = [&](Rarity mob, Rarity quality) {
                double p = 0;
                for (const auto& rate : ratesFor(e.rates, mob))
                    if (rate.rarity == quality && petalComesAt(c.petal(e.petalIndex), quality))
                        p += rate.probability;
                return p;
            };
            for (auto tier : {Rarity::Super, Rarity::Unique, Rarity::Apex}) {
                CHECK(chance(tier, Rarity::Ultra) > 0);
                CHECK(chance(tier, Rarity::Super) > 0);
            }
            for (int bonus : {1, 2, 3}) {
                const auto expected = [&](Rarity tier) {
                    return bonusLootTrialsForRarity(tier, bonus) *
                           (chance(tier, Rarity::Ultra) + chance(tier, Rarity::Super));
                };
                // Compare the same item using Oracle costs and equal damage per second.
                if (id.find("void_") == 0) {
                    auto perHealth = [&](Rarity tier) {
                        const double u = chance(tier, Rarity::Ultra) +
                            chance(tier, Rarity::Mythic) / oracleCraftCost(Rarity::Mythic);
                        const double value = chance(tier, Rarity::Super) + u / oracleCraftCost(Rarity::Ultra);
                        return value * bonusLootTrialsForRarity(tier, bonus) / c.mobStats(i, tier).health;
                    };
                    CHECK(perHealth(Rarity::Unique) >= perHealth(Rarity::Super));
                }
                CHECK(expected(Rarity::Super) + 1e-9 >= expected(Rarity::Ultra));
                CHECK(expected(Rarity::Unique) + 1e-9 >= expected(Rarity::Super));
            }
        }
    }
    CHECK_EQ(covered, 206);
}

TEST(expansion_drop_progression_pays_both_grades_in_combat) {
    for (auto tier : {Rarity::Super, Rarity::Unique, Rarity::Apex, Rarity::Ascendant}) {
        const auto drops = kills("void_white_hole", tier, 500);
        CHECK(drops.count({"void_gamma_ray", rarityIndex(Rarity::Ultra)}) > 0);
        CHECK(drops.count({"void_gamma_ray", rarityIndex(Rarity::Super)}) > 0);
        CHECK(drops.count({"void_void_mark", rarityIndex(Rarity::Ultra)}) > 0);
    }
}

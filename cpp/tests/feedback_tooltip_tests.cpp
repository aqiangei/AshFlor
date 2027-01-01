#include "client/ui/egg_preview.h"
#include "test.h"
#include "test_data.h"
#include "font.h"
#include "client/ui/text.h"
#include "client/ui/menu_widgets.h"
#include "client/ui/menus.h"
#include "client/ui/i18n.h"
#include "client/ui/content_i18n.h"
#include "shared/game/config.h"
#include "shared/game/hyper_petal_techniques.h"
using namespace flix;

TEST(craft_english_order_uses_display_names_after_filtering) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto stick = content().petalIndex("mysterious_stick");
    const auto rock = content().petalIndex("rock");
    const auto basic = content().petalIndex("basic");
    for (auto lang : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(lang);
        std::vector<std::uint16_t> types{rock, stick, basic};
        orderCraftTypes(types, CraftOrder::Default);
        CHECK(types.front() == rock);
        orderCraftTypes(types, CraftOrder::Quantity);
        CHECK(types.front() == rock);
        orderCraftTypes(types, CraftOrder::EnglishName);
        CHECK(types[0] == basic && types[1] == stick && types[2] == rock);
        filterSlotTypes(types, "stick");
        orderCraftTypes(types, CraftOrder::EnglishName);
        CHECK(types.size() == 1 && types.front() == stick);
    }
    ui::setLanguage(ui::Language::En);
}

TEST(void_horn_tooltip_tracks_grades_beyond_hyper) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto index = content().petalIndex("void_horn");
    const auto previous = ui::language();
    for (auto language : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(language);
        auto check = [&](Rarity tier, const char* bonus) {
            const auto lines = ui::petalTooltipLines(index, tier, {}, 1.0);
            CHECK(std::any_of(lines.begin(), lines.end(), [&](const auto& line) {
                return line.text.find(bonus) != std::string::npos;
            }));
        };
        check(Rarity::Apex, "+14.8%");
        check(Rarity::PermanentHyper, "+14.8%");
        check(Rarity::Ascendant, "+16.0%");
        check(Rarity::Zenith, "+17.2%");
    }
    ui::setLanguage(previous);
}

TEST(petal_timer_badge_keeps_millisecond_precision_in_seconds) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto petal = content().petalIndex("c++");
    const auto saved = ui::language();
    for (auto lang : {ui::Language::Zh, ui::Language::En}) {
        ui::setLanguage(lang);
        const auto verify = [&](double base, const char* expected) {
            const auto lines = ui::petalTooltipLines(petal, Rarity::Common, {}, 1, -1, 0, true, base);
            CHECK(!lines.empty());
            if (lines.empty()) return;
            const auto& badges = lines.front().badges;
            CHECK(std::any_of(badges.begin(), badges.end(), [&](const auto& badge) {
                return badge.icon == ui::TooltipIcon::Reload && badge.text == expected;
            }));
        };
        verify(10, "0.05s");
        verify(198, "0.099s");
        verify(200, "0.1s");
        verify(1999.4, "1.0s");
        verify(2500, "1.25s");
    }
    ui::setLanguage(saved);
}

TEST(meteor_tooltip_shows_base_reload_beside_the_scaled_header) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto index = content().petalIndex("meteor");
    if (index == kInvalidIndex) return;
    const auto previousLanguage = ui::language();
    for (const auto language : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(language);
        const auto lines = ui::petalTooltipLines(index, Rarity::Common, {}, 0.5);
        const auto expected = language == ui::Language::Zh ? "基础装填：6s" : "Base reload: 6s";
        CHECK(std::any_of(lines.begin(), lines.end(), [expected](const auto& line) {
            return line.text == expected;
        }));
        CHECK(!lines.front().badges.empty());
    }
    ui::setLanguage(previousLanguage);
}

TEST(reported_inventory_petals_use_their_english_descriptions) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto previous = ui::language();
    ui::setLanguage(ui::Language::En);
    for (const char* id : {"fragment", "mysterious_relic", "shovel", "bean", "ankh",
                           "blood_stinger", "broccoli", "card", "cogwheel", "dice",
                           "domino", "electric_web", "heavy", "magic_blood_stinger",
                           "mecha_missile", "monstera"}) {
        const auto index = content().petalIndex(id);
        CHECK(index != kInvalidIndex);
        if (index == kInvalidIndex) continue;
        const auto& petal = content().petal(index);
        const std::string_view text = ui::petalDescTr(petal.id, petal.description.c_str());
        CHECK(!text.empty());
        CHECK(std::all_of(text.begin(), text.end(),
                          [](unsigned char byte) { return byte < 0x80; }));
    }
    ui::setLanguage(previous);
}

TEST(equipped_card_shows_magic_golden_leaf_mana_cost_after_loadout_changes) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto previous = ui::language();
    ui::setLanguage(ui::Language::En);
    const auto marble = content().petalIndex("magic_marble");
    const auto leaf = content().petalIndex("magic_golden_leaf");
    const auto stick = content().petalIndex("magic_stick");
    const EquippedPetal equipped{marble, Rarity::Ascendant, Rarity::Ascendant};
    const EquippedPetal summon{stick, Rarity::Ascendant, Rarity::Ascendant};
    const EquippedPetal support{leaf, Rarity::Unique, Rarity::Unique};
    const SkillSet skills;
    const auto read = [&](int addLeaf, bool timedSummon) {
        const auto source = timedSummon ? summon : equipped;
        const double scale = barManaCostScale(content(), [&](int slot) {
            if (slot == 0) return source;
            if (slot > 0 && slot <= addLeaf) return support;
            return EquippedPetal{};
        }, 5, &skills);
        const auto lines = ui::equippedPetalTooltipLines(source.configIndex, source, skills, 1.0,
                                                        0, 0.0, -1.0, nullptr, scale);
        const std::string prefix = timedSummon ? "Summon mana with loadout: " :
                                                  "Formation mana with loadout: ";
        for (const auto& line : lines) {
            if (line.altText.compare(0, prefix.size(), prefix) == 0) {
                std::string number = line.altText.substr(prefix.size());
                number.erase(std::remove(number.begin(), number.end(), ','), number.end());
                return std::stod(number);
            }
        }
        return 0.0;
    };
    const auto leafStats = equippedPetalStats(content(), support);
    const double expected = 1.0 - leafStats.reloadCut / kMagicGoldenLeafReloadShare;
    CHECK_NEAR(read(true, false), equippedPetalStats(content(), equipped).requiredMana * expected, 0.01);
    CHECK_NEAR(read(true, true), equippedPetalStats(content(), summon).petManaCost * expected, 0.01);
    CHECK_NEAR(read(2, false), equippedPetalStats(content(), equipped).requiredMana * expected * expected, 0.01);
    CHECK_NEAR(read(2, true), equippedPetalStats(content(), summon).petManaCost * expected * expected, 0.01);
    CHECK_EQ(read(false, false), 0.0);
    CHECK_EQ(read(false, true), 0.0);
    ui::setLanguage(previous);
}

TEST(magic_stick_and_sacrifice_report_the_displayed_summon_rarity) {
    std::string error;
    if (!loadContent(testsupport::dataDir(), error)) { CHECK(false); return; }
    const auto previous = ui::language();
    for (const auto language : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(language);
        const std::string label = language == ui::Language::Zh ? "召唤物稀有度：" : "Summon rarity: ";
        for (std::uint16_t i = 0; i < content().petalCount(); ++i) {
            const auto& config = content().petal(i);
            if (config.petMobIndex == kInvalidIndex && config.projectile.summonMobIndex == kInvalidIndex &&
                config.id != "pharaoh_s_crown" && config.id != "magic_blood_sacrifice") continue;
            const auto lines = ui::petalTooltipLines(i, Rarity::Zenith, {}, 1.0);
            CHECK(std::any_of(lines.begin(), lines.end(), [&](const auto& line) {
                return line.text == label + ui::rarityTr(Rarity::Zenith);
            }));
        }
        for (const auto rarity : {Rarity::Unique, Rarity::PermanentHyper, Rarity::Ascendant}) {
            for (const std::string_view id : {"magic_stick", "magic_blood_sacrifice"}) {
                const auto summonRarity = id == "magic_blood_sacrifice" && rarity == Rarity::PermanentHyper
                    ? Rarity::Apex : rarity;
                const auto index = content().petalIndex(std::string(id));
                const auto lines = ui::petalTooltipLines(index, rarity, {}, 1.0);
                const auto expected = label + ui::rarityTr(summonRarity);
                CHECK(std::count_if(lines.begin(), lines.end(), [&](const auto& line) {
                    return line.text == expected;
                }) == 1);
            }
        }
    }
    ui::setLanguage(previous);
}

TEST(fusion_radiation_tooltip_matches_fused_plutonium_and_marks_absorbed_mimics) {
    std::string error;
    if (!loadContent(testsupport::dataDir(), error)) { CHECK(false); return; }
    const auto oldLanguage = ui::language();
    const auto plutonium = content().petalIndex("arctic_plutonium");
    const auto mimic = content().petalIndex("mimic");
    const EquippedPetal petal{plutonium, Rarity::Unique, Rarity::Unique};
    const ArcticCombination fused{1, 3.0};
    const ArcticCombination absorbed{0, 1.0};
    for (auto language : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(language);
        const bool zh = language == ui::Language::Zh;
        const std::string label = zh ? "辐射灼烧强度（含伤害天赋）：" : "Radiation burn strength with talents: ";
        const auto readBurn = [&](const auto& lines) {
            for (const auto& line : lines)
                if (line.text.rfind(label, 0) == 0) return std::stod(line.text.substr(label.size()));
            return 0.0;
        };
        const auto base = ui::equippedPetalTooltipLines(plutonium, petal, {}, 1.0);
        const auto combined = ui::equippedPetalTooltipLines(plutonium, petal, {}, 1.0, 1, 0, -1, &fused);
        const auto consumed = ui::equippedPetalTooltipLines(mimic, petal, {}, 1.0, 2, 0, -1, &absorbed);
        CHECK(readBurn(base) > 0.0);
        CHECK_NEAR(readBurn(combined), 3 * readBurn(base), 2.0);
        const std::string note = zh ? "不会单独释放辐射" : "emits no radiation on its own";
        CHECK(std::any_of(consumed.begin(), consumed.end(), [&](const auto& line) {
            return line.text.find(note) != std::string::npos;
        }));
    }
    ui::setLanguage(oldLanguage);
}

TEST(frozen_mark_explains_activation_and_all_marks_show_target_restrictions) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto saved = ui::language();
    for (const auto language : {ui::Language::Zh, ui::Language::En}) {
        ui::setLanguage(language);
        const bool zh = language == ui::Language::Zh;
        const std::string desc = ui::petalDescTr("arctic_frozen_mark", "");
        CHECK(desc.find(zh ? "按攻击" : "Attack") != std::string::npos);
        CHECK(desc.find(zh ? "霜脊" : "Frostridge") != std::string::npos);
        for (const auto id : {"dark_mark", "void_mark", "void_void_mark", "arctic_frozen_mark"}) {
            std::string card;
            for (const auto& line : ui::petalTooltipLines(content().petalIndex(id), Rarity::Zenith, {}, 1.0))
                card += line.text;
            CHECK(card.find(zh ? "20级" : "level 20") != std::string::npos);
            CHECK(card.find(zh ? "免疫" : "immunity") != std::string::npos);
        }
    }
    ui::setLanguage(saved);
}

TEST(laser_and_void_tooltips_explain_the_available_effects) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    ui::setLanguage(ui::Language::En);
    const auto laser = content().petalIndex("laser");
    const auto hasLine = [&](Rarity rarity, const char* text) {
        const auto lines = ui::petalTooltipLines(laser, rarity, {}, 1.0);
        for (const auto& line : lines) if (line.text.find(text) != std::string::npos) return true;
        return false;
    };
    CHECK(hasLine(Rarity::Unique, "fires a continuous lightning beam."));
    CHECK(!hasLine(Rarity::Unique, "390 units"));
    CHECK(hasLine(Rarity::PermanentHyper, "390 units"));
    CHECK(std::string(ui::petalDescTr("void_singularity", "")).find("33%") != std::string::npos);
    CHECK(std::string(ui::petalDescTr("void_void_mark", "")).find("Mirrordeep") != std::string::npos);
    ui::setLanguage(ui::Language::Zh);
    CHECK(std::string(ui::petalDescTr("void_gamma_ray", "")).find("攻击") != std::string::npos);
}

TEST(void_cross_and_copper_rod_cards_explain_defense_and_lightning_in_both_languages) {
    std::string error;
    if (!loadContent(testsupport::dataDir(), error)) { CHECK(false); return; }
    const auto previous = ui::language();
    for (auto language : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(language);
        const bool zh = language == ui::Language::Zh;
        const auto hasText = [](const char* id, const char* text) {
            const auto lines = ui::petalTooltipLines(content().petalIndex(id), Rarity::Common, {}, 1.0);
            for (const auto& line : lines)
                if (line.text.find(text) != std::string::npos) return true;
            return false;
        };
        CHECK(hasText("void_cross", zh ? "防御时会将你传送" : "defending teleports you"));
        CHECK(hasText("void_copper_rod", zh ? "雷电伤害" : "lightning hit"));
        CHECK(hasText("void_copper_rod", zh ? "取最高值" : "strongest equipped rod"));
    }
    ui::setLanguage(previous);
}

TEST(void_halo_card_explains_which_flowers_receive_healing) {
    std::string error;
    if (!loadContent(testsupport::dataDir(), error)) { CHECK(false); return; }
    const auto previous = ui::language();
    for (auto lang : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(lang);
        const auto lines = ui::petalTooltipLines(content().petalIndex("void_halo"), Rarity::Common, {}, 1.0);
        const bool zh = lang == ui::Language::Zh;
        for (const char* text : {zh ? "视野内的友方花朵" : "allied flowers in your view",
                                 zh ? "最强光环" : "only your strongest"}) {
            CHECK(std::any_of(lines.begin(), lines.end(), [&](const auto& line) {
                return line.text.find(text) != std::string::npos;
            }));
        }
    }
    ui::setLanguage(previous);
}

TEST(magic_bone_equipped_card_shows_the_server_multiplier_in_both_languages) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto previous = ui::language();
    const auto bone = content().petalIndex("magic_bone");
    const auto mimic = content().petalIndex("mimic");
    const EquippedPetal resolved{bone, Rarity::Apex, Rarity::Apex};
    for (auto lang : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(lang);
        const std::string label = lang == ui::Language::En
            ? "Current bone multiplier (wild mobs / training dummies): " : "当前骨头倍率（野怪／训练木桩）：";
        for (auto original : {bone, mimic}) {
            for (int bonus : {-1, 0, 50, 250, 300}) {
                const auto lines = ui::equippedPetalTooltipLines(original, resolved, {}, 1.0, 1, 0.0, bonus);
                const auto row = std::find_if(lines.begin(), lines.end(), [&](const auto& line) {
                    return line.text.find(label) == 0;
                });
                if (bonus < 0) { CHECK(row == lines.end()); continue; }
                CHECK(row != lines.end());
                if (row != lines.end())
                    CHECK_EQ(row->text, label + (bonus == 0 ? "1x" : bonus == 50 ? "1.5x" : bonus == 250 ? "3.5x" : "4x"));
            }
        }
    }
    ui::setLanguage(previous);
}

TEST(fang_and_tooth_tooltips_report_their_mana_refunds) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    ui::setLanguage(ui::Language::En);
    const auto hasLine = [&](const char* petal, Rarity rarity, const char* expected) {
        const auto lines = ui::petalTooltipLines(content().petalIndex(petal), rarity, {}, 1.0);
        for (const auto& line : lines) if (line.text == expected) return true;
        return false;
    };
    CHECK(hasLine("magic_fang", Rarity::Common, "Mana per damaging wild mob / dummy bite: 1.2"));
    CHECK(hasLine("magic_fang", Rarity::Rare, "Mana per damaging wild mob / dummy bite: 4.8"));
    CHECK(hasLine("magic_tooth", Rarity::Common, "Mana restored at most once per reload: 0.3"));
    CHECK(hasLine("jurassic_fossil_egg", Rarity::Common, "Summon contact damage: 16"));
    CHECK(hasLine("jurassic_fern_egg", Rarity::Common, "Summon contact damage: 20"));
    CHECK(hasLine("void_ghost_egg", Rarity::Common, "Summon contact damage: 28"));
    for (auto lang : {ui::Language::En,ui::Language::Zh}) {
        ui::setLanguage(lang);
        for (auto egg : {"jurassic_fossil_egg","jurassic_volcano_egg"}) {
            auto lines=ui::petalTooltipLines(content().petalIndex(egg),Rarity::PermanentHyper,{},1.);
            CHECK(std::any_of(lines.begin(),lines.end(),[&](auto& l){return l.text.find(lang==ui::Language::En?"decorative":"仅作装饰")!=std::string::npos;}));
        }
    }
    ui::setLanguage(ui::Language::En);
}

TEST(magic_blood_stinger_tooltip_matches_mana_and_contact_damage) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto index = content().petalIndex("magic_blood_stinger");
    CHECK(index != kInvalidIndex);
    const auto& config = content().petal(index);
    CHECK_NEAR(config.contactSelfDamage, 0.0, 1e-9);
    CHECK(config.requiredMana > 0.0);
    CHECK(content().petalStats(index, Rarity::Common).damage > 0.0);
    ui::setLanguage(ui::Language::En);
    CHECK_EQ(std::string(ui::petalDescTr(config.id, "")), "Costs mana and hurts your flower when it forms.");
    ui::setLanguage(ui::Language::Zh);
    CHECK_EQ(std::string(ui::petalDescTr(config.id, "")), "生成时消耗法力并对自己的花朵造成自伤。");
}

TEST(mimic_tooltip_shows_eternal_cpp_stats_and_copied_reload){
    std::string error;CHECK(loadContent(testsupport::dataDir(),error));ui::setLanguage(ui::Language::Zh);
    const auto mimic=content().petalIndex("mimic"),cpp=content().petalIndex("c++");
    CHECK(mimic!=kInvalidIndex);CHECK(cpp!=kInvalidIndex);
    for(const auto sourceRarity:{Rarity::Common,Rarity::Unique}){
        auto slotAt=[&](int i){return i==0?EquippedPetal{cpp,sourceRarity,sourceRarity}:EquippedPetal{mimic,Rarity::Unique,Rarity::Unique};};
        const auto effective=resolveEquippedPetal(content(),1,slotAt);
        CHECK_EQ(effective.configIndex,cpp);CHECK(effective.rarity==Rarity::Unique);
        const auto lines=ui::equippedPetalTooltipLines(mimic,effective,{},1.0);
        const auto stats=equippedPetalStats(content(),effective);
        CHECK(stats.damage>0);CHECK(stats.health>0);
        const auto base=content().petalStats(cpp,Rarity::Unique);
        const auto expected=ui::petalTooltipLines(cpp,Rarity::Unique,{},stats.reloadMillis/base.reloadMillis);
        CHECK_EQ(lines.size(),expected.size());CHECK_EQ(lines.front().text,"拟态");
        for(std::size_t i=1;i<lines.size()&&i<expected.size();++i){CHECK_EQ(lines[i].text,expected[i].text);CHECK_EQ(lines[i].altText,expected[i].altText);}
        CHECK_EQ(lines.front().badges.size(),expected.front().badges.size());
        for(std::size_t i=0;i<lines.front().badges.size();++i)CHECK_EQ(lines.front().badges[i].text,expected.front().badges[i].text);
        ui::setLanguage(ui::Language::En);
        CHECK_EQ(ui::equippedPetalTooltipLines(mimic,effective,{},1.0).front().text,"Mimic");
        ui::setLanguage(ui::Language::Zh);
    }
}
TEST(ant_and_beetle_tooltips_match_the_buffed_summon_stats){
    std::string error;CHECK(loadContent(testsupport::dataDir(),error));ui::setLanguage(ui::Language::En);
    for(const auto* id:{"egg","beetle_egg"})for(int tier=0;tier<kRarityCount;++tier){
        const auto rarity=clampRarity(tier);const auto index=content().petalIndex(id);const auto& config=content().petal(index);
        const auto lines=ui::petalTooltipLines(index,rarity,{},1.0);bool health=false,damage=false;
        for(const auto& line:lines){health|=line.text.find("Summon health: ")==0;damage|=line.text.find("Summon contact damage: ")==0;}
        CHECK(health);CHECK(damage);CHECK_NEAR(eggSummonCombatScale(config),2.0,1e-9);
    }
}

TEST(hammer_tooltip_matches_wild_lightning_recoil_and_reload) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    ui::setLanguage(ui::Language::En);
    for (const auto rarity : {Rarity::Unique, Rarity::Apex}) {
        const bool hyper = rarity == Rarity::Apex;
        const auto index = content().petalIndex(hyper ? "mjolnir" : "timed_mjolnir");
        const auto stats = content().petalStats(index, rarity);
        CHECK_NEAR(stats.lightningDamagePerHit * stats.wildLightningScale,
                   (hyper ? 80.0 : 70.0) * petalStrengthScale(rarity), 1e-6);
        CHECK_NEAR(stats.wildRecoilScale, hyper ? 0.35 : 0.5, 1e-9);
        CHECK_NEAR(stats.reloadMillis, hyper ? 4000.0 : 5000.0, 1e-6);
        CHECK_EQ(stats.lightningBounces, 0);
        const auto lines = ui::petalTooltipLines(index, rarity, {}, 1.0);
        bool lightning = false, recoil = false;
        for (const auto& line : lines) {
            lightning |= line.text.find("Lightning per hit on wild mobs: ") == 0;
            recoil |= line.text.find(hyper ? "65%" : "50%") != std::string::npos;
        }
        CHECK(lightning);
        CHECK(recoil);
    }
}

TEST(cpp_uses_42_damage_28_health_and_2500ms_reload_on_every_ladder_tier){
    std::string error;CHECK(loadContent(testsupport::dataDir(),error));ui::setLanguage(ui::Language::En);
    const auto cpp=content().petalIndex("c++"),saw=content().petalIndex("sawblade");
    for(int tier=0;tier<kLadderRarityCount;++tier){const auto rarity=static_cast<Rarity>(tier);
        const auto stats=content().petalStats(cpp,rarity),blade=content().petalStats(saw,rarity);
        const double damageScale = rarity == Rarity::Apex
            ? 3.0 * petalStrengthScale(Rarity::Unique) : petalStrengthScale(rarity);
        CHECK_NEAR(stats.damage,42 * damageScale,1e-6);
        const double healthScale = rarity == Rarity::Apex
            ? 2.0 * petalStrengthScale(Rarity::Unique) : petalStrengthScale(rarity);
        CHECK_NEAR(stats.health,28*healthScale,1e-6);CHECK_NEAR(stats.reloadMillis,2500,1e-8);
        CHECK_NEAR(stats.health/blade.health,28.0/25,1e-9);
        const auto lines=ui::petalTooltipLines(cpp,rarity,{},1);bool reload=false;
        for(const auto& badge:lines.front().badges)reload|=badge.icon==ui::TooltipIcon::Reload && badge.text=="1.25s";CHECK(reload);
        const auto mimic=content().petalIndex("mimic");
        const auto copied=ui::equippedPetalTooltipLines(mimic,EquippedPetal{cpp,rarity,rarity},{},1);
        CHECK_EQ(copied.size(),lines.size());for(std::size_t i=1;i<copied.size();++i)CHECK_EQ(copied[i].altText,lines[i].altText);
    }
}

TEST(goggles_reduce_visible_width_by_twenty_percent_without_stacking){
    std::string error;CHECK(loadContent(testsupport::dataDir(),error));Profile p;p.loadout.resize(kLoadoutSlots);
    const double normal=loadoutCameraZoom(p,content());const auto goggles=content().petalIndex("paranormal_goggles");
    p.loadout[0]={goggles,Rarity::Common};CHECK_NEAR(loadoutCameraZoom(p,content()),normal*1.25,1e-9);
    p.loadout[1]={goggles,Rarity::Apex};CHECK_NEAR(loadoutCameraZoom(p,content()),normal*1.25,1e-9);
    p.loadout[0]={};p.loadout[1]={};CHECK_NEAR(loadoutCameraZoom(p,content()),normal,1e-9);
}

TEST(goggles_tooltip_explains_ghost_tiers_and_actual_view_penalty) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto goggles = content().petalIndex("paranormal_goggles");
    const auto oldLanguage = ui::language();
    Profile profile;
    profile.loadout.resize(kLoadoutSlots);
    for (const auto language : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(language);
        for (const auto rarity : {Rarity::Common, Rarity::PermanentHyper, Rarity::Ascendant}) {
            profile.loadout[0] = {goggles, rarity};
            const double zoom = loadoutCameraZoom(profile, content());
            const double expectedZoom = rarity == Rarity::Ascendant ? 1.28 : (rarity == Rarity::PermanentHyper ? 1.30 : 1.25);
            CHECK_NEAR(zoom, expectedZoom, 1e-9);
            const auto text = ui::petalTooltipLines(goggles, rarity, {}, 1);
            const std::string loss = rarity == Rarity::Ascendant ? "22%" : (rarity == Rarity::PermanentHyper ? "23%" : "20%");
            bool explainsGhosts = false;
            for (const auto& line : text) {
                const auto tierExplanation = language == ui::Language::Zh ? "同品质或更低品质" : "rarity or below";
                explainsGhosts |= line.text.find(tierExplanation) != std::string::npos &&
                                  line.text.find(loss) != std::string::npos;
                CHECK(line.text.find("Mysterious hint") == std::string::npos);
                CHECK(line.text.find("神秘提示") == std::string::npos);
            }
            CHECK(explainsGhosts);
        }
    }
    ui::setLanguage(oldLanguage);
}

TEST(mimic_wraps_within_its_row_and_all_mimic_rows_terminate) {
    std::string error; CHECK(loadContent(testsupport::dataDir(),error));
    Loadout row; const auto mimic=content().petalIndex("mimic");
    const auto egg=content().petalIndex("egg");
    row.slots[0]={mimic,Rarity::Unique};
    row.slots[kLoadoutActiveSlots-1]={egg,Rarity::Super};
    auto copy=equippedPetal(content(),row,0);
    CHECK_EQ(copy.configIndex,egg); CHECK(copy.rarity==Rarity::Unique);
    CHECK(copy.reloadRarity==Rarity::Super);
    for(int i=0;i<kLoadoutActiveSlots;++i)row.slots[i]={mimic,Rarity::Unique};
    CHECK_EQ(equippedPetal(content(),row,0).configIndex,mimic);
    row.slots[kLoadoutActiveSlots-1]={};
    CHECK_EQ(equippedPetal(content(),row,0).configIndex,mimic);
}

#include "server/shop_lock.h"
TEST(shop_locked_quotes_apply_current_price_without_unlocking) {
    std::string error; CHECK(loadContent(testsupport::dataDir(),error));
    PlayerRecord record; const auto rotation=shopRotation(1234567890);
    record.extra["lockedShopRotation"]=static_cast<double>(rotation);
    captureShopLock(record,rotation);
    const auto rows=record.extra.dump();
    for(const auto& offer:lockedShopOffers(record)) {
        CHECK_NEAR(offer.price, shopOfferPrice(offer.petalIndex, offer.rarity, offer.discountPercent), 1e-9);
    }
    CHECK_EQ(record.extra.dump(),rows);
}

TEST(peas_full_volley_is_weaker_and_reloads_slower_than_sawblade) {
 std::string error;CHECK(loadContent(testsupport::dataDir(),error));
 for(int tier=0;tier<kLadderRarityCount;++tier){auto r=static_cast<Rarity>(tier);
  auto peas=content().petalStats(content().petalIndex("peas"),r),saw=content().petalStats(content().petalIndex("sawblade"),r);
  CHECK(peas.damage*peas.count < saw.damage);
  CHECK(peas.health*peas.count < saw.health);
  CHECK(peas.reloadMillis > saw.reloadMillis);
 }
}

#include "client/ui/content_i18n.h"
TEST(feedback294_chinese_tooltips_translate_authored_petal_descriptions) {
    std::string error;
    if (!loadContent(testsupport::dataDir(), error)) { CHECK(false); return; }
    const auto oldLanguage = ui::language();
    ui::setLanguage(ui::Language::Zh);
    std::size_t descriptions = 0;
    for (std::size_t index = 0; index < content().petalCount(); ++index) {
        const auto& config = content().petal(static_cast<std::uint16_t>(index));
        if (config.description.empty()) continue;
        const std::string translated = ui::petalDescTr(config.id, config.description.c_str());
        bool containsHan = false;
        for (std::size_t offset = 0; offset < translated.size();) {
            const auto cp = Font::nextCodepoint(translated, offset);
            if (cp >= 0x4e00 && cp <= 0x9fff) {
                containsHan = true;
                break;
            }
        }
        if (!containsHan) {
            std::printf("[tooltip] no Chinese description for %s\n", config.id.c_str());
        }
        CHECK(containsHan);
        ++descriptions;
    }
    const auto& spray = content().petal(content().petalIndex("waterspout_spray"));
    CHECK_EQ(std::string(ui::petalDescTr(spray.id, spray.description.c_str())), "水龙卷喷出的水流。");
    ui::setLanguage(ui::Language::En);
    CHECK_EQ(std::string(ui::petalDescTr(spray.id, spray.description.c_str())), spray.description);
    ui::setLanguage(oldLanguage);
    std::printf("[tooltip] audited %zu authored descriptions\n", descriptions);
    CHECK(descriptions > 400);
}

TEST(chinese_inventory_names_are_available_in_both_ui_languages) {
 auto previous=ui::language();
 for(auto language:{ui::Language::Zh,ui::Language::En}) {
  ui::setLanguage(language);
  CHECK_EQ(std::string(ui::petalNameZh("magic_peas")),std::string("蓝莓"));
  CHECK(std::string(ui::petalNameZh("peas")).find("豌豆")!=std::string::npos);
 }
 ui::setLanguage(previous);
}

TEST(mimic_ram_shows_mimic_identity_and_effective_sawblade) {
    std::string error;
    if (!loadContent(testsupport::dataDir(), error)) { CHECK(false); return; }
    const auto ram = content().petalIndex("ram");
    const auto mimic = content().petalIndex("mimic");
    Loadout loadout;
    loadout.slots[0] = {ram, Rarity::Common};
    loadout.slots[1] = {mimic, Rarity::Rare};
    const auto copy = equippedPetal(content(), loadout, 1);
    CHECK_EQ(copy.configIndex, content().petalIndex("sawblade"));
    CHECK(copy.rarity == Rarity::Rare);
    CHECK(copy.reloadRarity == Rarity::Common);
    const auto oldLanguage = ui::language();
    ui::setLanguage(ui::Language::En);
    const auto en = ui::equippedPetalTooltipLines(mimic, copy, {}, 1.0);
    CHECK_EQ(en.front().text, "Mimic");
    CHECK_EQ(en.back().text, "Effective copy: Sawblade");
    ui::setLanguage(ui::Language::Zh);
    const auto zh = ui::equippedPetalTooltipLines(mimic, copy, {}, 1.0);
    CHECK_EQ(zh.front().text, "拟态");
    CHECK_EQ(zh.back().text, "实际复制效果：锯片");
    ui::setLanguage(oldLanguage);
}


TEST(a_long_unspaced_tooltip_description_stays_within_its_wrap_width) {
    std::string text;
    for (int i = 0; i < 16; ++i) text += u8"这行花瓣说明需要正确换行";
    flix::ui::TooltipLine line{text, 14.0};
    line.maxWidth = 180.0;
    const auto size = flix::ui::measureTooltip({line});
    CHECK(size.x < 205.0);
    CHECK(size.y > 30.0);
}

TEST(fission_tooltips_split_the_real_chinese_description_into_bounded_rows) {
    std::string error;
    if (!loadContent(testsupport::dataDir(), error)) { CHECK(false); return; }
    ui::setLanguage(ui::Language::Zh);
    for (const char* id : {"fission", "arctic_fission"}) {
        const auto index = content().petalIndex(id);
        const auto lines = ui::petalTooltipLines(index, Rarity::Unique, {}, 1.0);
        CHECK(lines.size() >= 3u);
        if (lines.size() < 3) continue;
        CHECK(lines[2].text.find('\n') != std::string::npos);
        const auto size = ui::measureTooltip({lines[2]});
        CHECK(size.x < 255.0);
        CHECK(size.y > 60.0);
    }
    ui::setLanguage(ui::Language::En);
}

TEST(palm_leaf_tooltip_matches_the_live_shield_rate_and_cap) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto saved = ui::language();
    for (const char* id : {"palm_leaf", "magic_palm_leaf"}) {
        for (const auto lang : {ui::Language::En, ui::Language::Zh}) {
            ui::setLanguage(lang);
            bool rate = false, cap = false;
            const auto index = content().petalIndex(id);
            for (const auto& line : ui::petalTooltipLines(index, Rarity::Common, {}, 1.0)) {
                rate |= line.text == (lang == ui::Language::En
                    ? "Shield restored per second: 1.25" : "回盾/秒：1.25");
                cap |= line.text == (lang == ui::Language::En
                    ? "Shield recovery cap (% of max health): 30%" : "回盾上限（最大生命）：30%");
            }
            CHECK(rate);
            CHECK(cap);
        }
    }
    ui::setLanguage(saved);
}

TEST(crystal_leaf_tooltips_report_pet_healing) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto saved = ui::language();
    const auto hasLine = [](const char* petal, Rarity rarity, const char* expected) {
        const auto lines = ui::petalTooltipLines(content().petalIndex(petal), rarity, {}, 1.0);
        for (const auto& line : lines) if (line.text == expected) return true;
        return false;
    };
    ui::setLanguage(ui::Language::En);
    CHECK(hasLine("crystal_leaf", Rarity::Common, "Healing per summon per second: 8"));
    CHECK(hasLine("magic_crystal_leaf", Rarity::Common, "Healing per summon per second: 10"));
    CHECK(!hasLine("leaf", Rarity::Common, "Healing per summon per second: 8"));
    ui::setLanguage(ui::Language::Zh);
    CHECK(hasLine("crystal_leaf", Rarity::Ascendant, "每只召唤物回血/秒：17496"));
    ui::setLanguage(saved);
}


TEST(petal_effect_panels_show_precise_effects_and_caps) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto saved = ui::language();
    const auto hasLine = [](const char* petal, std::string_view expected, const SkillSet& skills = {}) {
        const auto lines = ui::petalTooltipLines(content().petalIndex(petal), Rarity::Common, skills, 1.0);
        for (const auto& line : lines) if (line.text == expected) return true;
        return false;
    };
    ui::setLanguage(ui::Language::En);
    CHECK(hasLine("magic_crystal_leaf", "Shield per summon: 4"));
    CHECK(hasLine("magic_crystal_leaf", "Shield cap (% of summon max HP): 15%"));
    CHECK(hasLine("magic_crystal_leaf", "Shield duration: 1.5s"));
    CHECK(hasLine("magic_chromosome", "Shield per petal per charge: 2.2"));
    CHECK(hasLine("magic_chromosome", "Mana per shield charge: 0.75"));
    CHECK(hasLine("magic_chromosome", "Shield cap (% of petal max HP): 20%"));
    CHECK(hasLine("chloroplast", "Shield gain: +5%"));
    CHECK(hasLine("stem_cell", "Base heal chance per HP threshold: 2%"));
    CHECK(hasLine("dna", "Base mutation chance per hatch with one DNA: 1%"));
    CHECK(!hasLine("dna", "Hatch mutation chance cap: 5%"));
    CHECK(hasLine("oxygen", "Existing burn extension per hit: 0.1s"));
    CHECK(hasLine("void_cyanide", "Existing poison extension per hit: 0.15s"));
    CHECK(hasLine("fire", "Base burn damage per second: 9"));
    CHECK(hasLine("fire", "Burn duration: 2.6s"));
    CHECK(hasLine("acid", "Pool charge time: 1s"));
    CHECK(hasLine("acid", "Pool lifetime: 3.15s"));
    CHECK(!hasLine("acid_bomb", "Pool charge time: 1s"));
    CHECK(hasLine("void_pipe_bomb", "Explosion chance: 50%"));
    CHECK(hasLine("void_pipe_bomb", "Blast radius with talents: 60"));
    SkillSet skills;
    skills.set(SkillId::ExplosionReach, 0);
    CHECK(hasLine("void_pipe_bomb", "Blast radius with talents: 135", skills));
    ui::setLanguage(ui::Language::Zh);
    CHECK(hasLine("dna", "单片每次孵化基础突变概率：1%"));
    CHECK(hasLine("void_knife", "每次有效接触的基础自伤：1"));
    CHECK(hasLine("antler", "额外伤害（野怪有效护甲）：25%"));
    CHECK(hasLine("arctic_snowball", "穿甲：直接命中无视护甲。"));
    ui::setLanguage(saved);
}

TEST(petal_effect_panels_cover_the_shipped_catalog) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto saved = ui::language();
    constexpr Rarity rarities[]{Rarity::Common, Rarity::Uncommon, Rarity::Rare, Rarity::Epic,
        Rarity::Legendary, Rarity::Mythic, Rarity::Ultra, Rarity::Super, Rarity::Unique,
        Rarity::PermanentHyper, Rarity::Ascendant};
    for (auto language : {ui::Language::Zh, ui::Language::En}) {
        ui::setLanguage(language);
        const bool en = language == ui::Language::En;
        for (std::uint16_t index = 0; index < content().petalCount(); ++index) {
            const auto& config = content().petal(index);
            for (const auto rarity : rarities) {
                const auto lines = ui::petalTooltipLines(index, rarity, {}, 1.0);
                const auto count = [&](std::string_view label) {
                    return std::count_if(lines.begin(), lines.end(), [&](const auto& line) {
                        return line.text.compare(0, label.size(), label) == 0;
                    });
                };
                CHECK(!lines.empty());
                CHECK_EQ(count(en ? "Healing per summon per second: " : "每只召唤物回血/秒："),
                         config.passivePetHeal > 0.0 ? 1 : 0);
                CHECK_EQ(count(en ? "Base maximum pool radius: " : "基础最大半径："),
                         config.spill.kind != SpillKind::None ? 1 : 0);
                CHECK_EQ(count(en ? "Pool lifetime: " : "液池持续："),
                         config.spill.kind != SpillKind::None ? 1 : 0);
                CHECK_EQ(count(en ? "Base burn damage per second: " : "基础灼烧伤害/秒："),
                         (config.burnPerSecond > 0.0 && config.burnMillis > 0.0) ||
                         (config.id == "pyrite" && config.radiation.burnDamage > 0.0) ? 1 : 0);
                CHECK_EQ(count(en ? "Base self-damage per landed contact: " : "每次有效接触的基础自伤："),
                         config.contactSelfDamage > 0.0 ? 1 : 0);
            }
        }
    }
    std::printf("catalog petals=%zu tests=%zu\n", content().petalCount(),
                content().petalCount() * std::size(rarities) * 2);
    ui::setLanguage(saved);
}

TEST(blueberry_chain_burn_tooltip_includes_rate_and_duration) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto index = content().petalIndex("magic_arctic_blueberries");
    if (index == kInvalidIndex) return;
    const auto previousLanguage = ui::language();
    for (const auto language : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(language);
        const auto lines = ui::petalTooltipLines(index, Rarity::Common, {}, 1.0);
        const bool chinese = language == ui::Language::Zh;
        const auto hasLine = [&](const char* expected) {
            return std::any_of(lines.begin(), lines.end(), [&](const auto& line) {
                return line.text == expected;
            });
        };
        CHECK(hasLine(chinese ? "连锁闪电基础灼烧伤害/秒：2" : "Chain lightning base burn damage per second: 2"));
        CHECK(hasLine(chinese ? "连锁闪电灼烧持续：3s" : "Chain lightning burn duration: 3s"));
    }
    ui::setLanguage(previousLanguage);
}

TEST(void_fire_tooltip_uses_the_current_burn_curve) {
    std::string error;
    if (!loadContent(testsupport::dataDir(), error)) { CHECK(false); return; }
    const auto id = content().petalIndex("void_fire");
    const auto& fire = content().petal(id);
    const auto eternal = petalBaseBurnRate(fire, Rarity::Unique);
    CHECK_NEAR(petalBaseBurnRate(fire, Rarity::PermanentHyper), eternal * 3.0, 1e-8);
    CHECK_NEAR(petalBaseBurnRate(fire, Rarity::Ascendant), eternal * 6.0, 1e-8);
    const auto previous = ui::language();
    for (const auto language : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(language);
        const std::string description = ui::petalDescTr("void_fire", fire.description.c_str());
        CHECK(description.find("1.5") == std::string::npos);
        const auto lines = ui::petalTooltipLines(id, Rarity::PermanentHyper, {}, 1.0);
        const std::string label = language == ui::Language::Zh
            ? "基础灼烧伤害/秒：" : "Base burn damage per second: ";
        CHECK(std::any_of(lines.begin(), lines.end(), [&](const auto& line) {
            return line.text.find(label) == 0;
        }));
    }
    ui::setLanguage(previous);
}

TEST(bur_tooltip_reports_its_wild_armor_shred_duration) {
    std::string error;
    if (!loadContent(testsupport::dataDir(), error)) { CHECK(false); return; }
    const auto id = content().petalIndex("bur");
    const auto previous = ui::language();
    for (const auto language : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(language);
        const std::string label = language == ui::Language::Zh
            ? "对野怪破甲持续：" : "Armor shred duration against wild mobs: ";
        for (const auto& [tier, seconds] : {
                 std::pair{Rarity::Unique, "5s"}, std::pair{Rarity::PermanentHyper, "6s"},
                 std::pair{Rarity::Ascendant, "6.25s"}}) {
            const auto lines = ui::petalTooltipLines(id, tier, {}, 1.0);
            const auto expected = label + seconds;
            CHECK(std::any_of(lines.begin(), lines.end(), [&](const auto& line) {
                return line.text == expected;
            }));
        }
    }
    ui::setLanguage(previous);
}

TEST(petal_tooltip_lists_possible_drop_sources_in_both_languages) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    CHECK(ui::Fonts::init(testsupport::dataDir(), error));
    const auto previous = ui::language();
    for (auto lang : {ui::Language::Zh, ui::Language::En}) {
        ui::setLanguage(lang);
        const auto lines = ui::petalTooltipLines(content().petalIndex("egg"), Rarity::Super, {}, 1.0);
        const auto label = lang == ui::Language::Zh ? "可能来源" : "Possible sources";
        CHECK(std::count_if(lines.begin(), lines.end(), [&](const auto& line) {
            return line.text.find(label) != std::string::npos && line.text.size() > 18;
        }) == 1);
    }
    ui::setLanguage(previous);
}

TEST(blood_rose_self_blindness_tooltip_all_tiers) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto previous = ui::language();
    for (auto lang : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(lang);
        for (int i = 0; i < kLadderRarityCount; ++i) {
            auto lines = ui::petalTooltipLines(content().petalIndex("blood_rose"), static_cast<Rarity>(i), {}, 1.0);
            const auto expected = std::to_string(2+i) + (lang == ui::Language::Zh ? " 秒基础时长（黑屏）" : "s base (black screen)");
            CHECK(std::any_of(lines.begin(), lines.end(), [&](const auto& l) {return l.text.find(expected) != std::string::npos;}));
        }
    }
    ui::setLanguage(previous);
}

TEST(clover_crafting_tooltip_matches_primary_slots_and_excludes_special_recipes) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    CHECK(ui::Fonts::init(testsupport::dataDir(), error));
    const auto previous = ui::language();
    for (auto language : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(language);
        for (int n=0; n<kRarityCount; ++n) {
            const auto tier = static_cast<Rarity>(n);
            const auto lines = ui::petalTooltipLines(content().petalIndex("clover"), tier, {}, 1.0);
            auto has = [&](const std::string& text) {
                return std::any_of(lines.begin(), lines.end(), [&](const auto& l) {
                    return l.text.find(text)!=std::string::npos;
                });
            };
            if (n<=rarityIndex(Rarity::Ultra)) {
                CHECK(has(std::string(ui::rarityTr(tier)) + " → " + ui::rarityTr(upgradeRarity(tier))));
                CHECK(has("+0.01") && has("+0.13"));
                for (int k=0;k<=kLoadoutActiveSlots;++k)
                    CHECK_NEAR(equippedCraftChance(tier,k), craftSuccessChance(tier)+0.0001*k, 1e-10);
            } else {
                CHECK(has(language==ui::Language::Zh ? "本品质不增加" : "No crafting bonus"));
            }
            auto size=ui::measureTooltip(lines);
            CHECK(size.x>0 && size.x<500 && size.y>0 && size.y<720);
            Canvas canvas=Canvas::createVirtual(512,768);
            ui::paintTooltip(canvas,4,4,lines);
            const auto pixels=canvas.getImageData(0,0,512,768);
            int painted=0;
            for (std::size_t i=3;i<pixels.size();i+=4) painted+=pixels[i]>160;
            CHECK(painted>100);
        }
    }
    ui::setLanguage(previous);
}

TEST(hb1442_bulb_tooltip) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto previous = ui::language();
    for (auto lang : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(lang);
        for (auto tier : {Rarity::Common, Rarity::Super, Rarity::Ascendant, Rarity::Zenith}) {
            auto lines = ui::petalTooltipLines(content().petalIndex("bulb"), tier, {}, 1.0);
            CHECK(std::any_of(lines.begin(), lines.end(), [&](const auto& line) {
                return line.text.find(lang == ui::Language::Zh ? "遁地" : "burrow") != std::string::npos;
            }));
        }
    }
    ui::setLanguage(previous);
}

TEST(hb0845_egg_cards) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(),error));
    auto old=ui::language();
    SkillSet skills;
    skills.set(SkillId::Loadout,4);
    skills.set(SkillId::Duplicator,3);
    for(auto lang:{ui::Language::Zh,ui::Language::En}) {
        ui::setLanguage(lang);
        const bool zh=lang==ui::Language::Zh;
        int tested=0;
        for(std::uint16_t i=0;i<content().petalCount();++i) {
            const auto& c=content().petal(i);
            if(c.id!="mimic" && (c.petMobIndex==kInvalidIndex || c.petLifetimeMillis>0))continue;
            for(auto r:{Rarity::Super,Rarity::Unique,Rarity::PermanentHyper}) {
                std::string t;
                for(auto& l:ui::petalTooltipLines(i,r,skills,1.0))t+=l.text+"\n";
                if(c.id=="mimic")CHECK(t.find(zh?"连续拟态":"Mimics chain")!=std::string::npos);
                else if(summonUsesDuplicator(c))CHECK(t.find(zh?"每次基础孵化":"Base hatch count")!=std::string::npos);
                else if(c.id.find("_egg")!=std::string::npos)CHECK(t.find(zh?"重瓣不增加":"Duplicator does not increase")!=std::string::npos);
                const bool single = t.find(zh ? "单枚蛋" : "Single egg:") != std::string::npos;
                if (summonUsesDuplicator(c) && c.id != "egg" && c.id != "void_momy_egg") {
                    CHECK(single);
                    CHECK(t.find(zh ? (r == Rarity::Super ? "三级起" : "四级") :
                                      (r == Rarity::Super ? "III+" : "IV,")) != std::string::npos);
                } else CHECK(!single);
                if(ui::fixedBroodEgg(c)) {
                    CHECK_EQ(ui::previewPetalCopies(c,1,&skills,0,r),1);
                    CHECK_EQ(configuredSummonCount(c,r,&skills,0),configuredSummonCount(c,r,&skills,1));
                }
                if(c.id=="beetle_egg" && r==Rarity::Unique) {
                    CHECK_EQ(ui::previewPetalCopies(c,1,&skills,0,r),2);
                    CHECK_EQ(ui::previewPetalCopies(c,1,&skills,1,r),1);
                }
                ++tested;
            }
        }
        std::printf("cards %d\n",tested);
    }
    ui::setLanguage(old);
}

#include "client/ui/mimic_art.h"
TEST(hb0845_mimic_tile) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(),error));
    const auto idx=content().petalIndex("mimic");
    for(int width:{9,10}) for(const char* id:{"void_eye_egg","jurassic_ankylosaurus_egg","void_scythe"}) {
        Profile profile;
        profile.loadout.resize(kLoadoutSlots);
        profile.skills.set(SkillId::Loadout,width-6);
        profile.skills.set(SkillId::Duplicator,3);
        CHECK_EQ(profile.loadoutSlotCount(),width);
        profile.loadout[0]={idx,Rarity::Unique};
        const auto target=content().petalIndex(id);
        profile.loadout[width-1]={target,Rarity::Unique};
        auto art=mimicArt(profile,0,idx,true);
        CHECK_EQ(art,target);
        CHECK_EQ(ui::previewPetalCopies(content().petal(art),1,&profile.skills,0,Rarity::Unique),
                 std::string(id)=="void_eye_egg"?1:2);
        profile.loadout[width-1]={};
        CHECK_EQ(mimicArt(profile,0,idx,true),idx);
    }
}

TEST(hb0447_numbers) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(),error));
    const auto old=ui::language();
    for(auto lang:{ui::Language::Zh,ui::Language::En}) {
        ui::setLanguage(lang);
        int rows=0, abbreviated=0;
        SkillSet skills;
        skills.set(SkillId::PetDamage, 4);
        for(std::uint16_t i=0;i<content().petalCount();++i)
        for(auto r:{Rarity::Common,Rarity::Super,Rarity::Unique,Rarity::Ascendant,Rarity::Zenith})
        for(const auto& l:ui::petalTooltipLines(i,r,skills,1.0)) {
            for(auto label:{"召唤物生命：","召唤物接触伤害：","召唤物伤害：","单只沙暴生命：","毒气基础伤害/秒：","Summon health: ","Summon contact damage: ","Summon damage: ","HP per storm: ","Base gas poison per second: "}) {
                if(l.text.find(label)!=0) continue;
                ++rows;
                CHECK(l.altText.find(label)==0);
                const double exact = std::stod(l.altText.substr(std::string(label).size()));
                const bool chinese = lang == ui::Language::Zh;
                const double threshold = chinese ? 9999.5 : 1000.0;
                if (exact >= threshold) {
                    if (chinese) CHECK(l.text == std::string(label) + ui::abbreviate(exact));
                    else CHECK(l.text.find_first_of("KMBT",std::string(label).size())!=std::string::npos);
                }
                if(exact >= 0.01 && exact < threshold - 0.01) {
                    const auto numeric = l.text.substr(std::string(label).size());
                    CHECK_NEAR(std::stod(numeric),exact,0.005001);
                    CHECK(numeric.find('.')==std::string::npos || numeric.size()-numeric.find('.')<=3);
                }
                if(l.text!=l.altText && ++abbreviated<=4)
                    std::printf("%s -> %s\n",l.text.c_str(),l.altText.c_str());
            }
        }
        std::printf("rows=%d compact=%d\n",rows,abbreviated);
        CHECK(abbreviated>10);
    }
    ui::setLanguage(old);
}

TEST(hb0547_bubble_cards) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(),error));
    auto old=ui::language();
    for(auto lang:{ui::Language::Zh,ui::Language::En}) {
        ui::setLanguage(lang);
        for(auto id:{"bubble","magic_bubble"})
        for(auto rarity:{Rarity::Common,Rarity::Super,Rarity::Unique,Rarity::PermanentHyper,Rarity::Ascendant}) {
            const bool magic=id[0]=='m';
            std::string expected=rarity==Rarity::Common ? (magic?"1.2s":"1.05s") :
                rarity==Rarity::Super ? "0.2s" : (magic?"0.05s":"0.1s");
            bool found=false;
            for(const auto& line:ui::petalTooltipLines(content().petalIndex(id),rarity,{},1.0))
                if(line.text.find(lang==ui::Language::Zh?"破裂后重新生成":"Reforms ")!=std::string::npos) {
                    CHECK(line.text.substr(line.text.size()-expected.size())==expected);
                    found=true;
                }
            CHECK(found);
        }
    }
    ui::setLanguage(old);
}

TEST(hb0650_berry_cards) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(),error));
    const auto old=ui::language();
    SkillSet skills;
    skills.set(SkillId::Reload,8);
    for(auto lang:{ui::Language::Zh,ui::Language::En}) {
        ui::setLanguage(lang);
        for(auto id:{"magic_peas","arctic_blueberries","magic_arctic_blueberries","grapes","peas"})
        for(auto r:{Rarity::Common,Rarity::Super,Rarity::PermanentHyper})
        for(int leaves:{0,1,3}) {
            auto scale=skills.reloadScale()*std::pow(.75,leaves);
            std::string body;
            for(auto& l:ui::petalTooltipLines(content().petalIndex(id),r,skills,scale)) body+=l.text+"\n";
            const std::string key=id;
            const std::string expected=key=="magic_peas"?"0.25s":
                key=="arctic_blueberries"?(leaves==3?"0.1s":"0.15s"):
                key=="magic_arctic_blueberries"?(leaves?"0.15s":"0.2s"):
                key=="grapes"?(leaves==0?"0.45s":leaves==1?"0.4s":"0.3s"):"0.15s";
            const std::string label=key=="peas"?(lang==ui::Language::Zh?"生成后基础准备时间：":"Base preparation after spawning: "):
                (lang==ui::Language::Zh?"持续发射间隔（资源充足时）：":"Volley interval with sufficient resources: ");
            CHECK(body.find(label+expected)!=std::string::npos);
        }
    }
    ui::setLanguage(old);
}

TEST(hb0650_leaf_scope) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(),error));
    const auto old=ui::language();
    for(auto lang:{ui::Language::Zh,ui::Language::En}) {
        ui::setLanguage(lang);
        for(auto id:{"magic_golden_leaf","golden_leaf"})
        for(auto r:{Rarity::Common,Rarity::Super,Rarity::PermanentHyper}) {
            const auto idx=content().petalIndex(id);
            std::string body;
            for(auto& l:ui::petalTooltipLines(idx,r,{},1.0)) body+=l.text+"\n";
            CHECK((body.find(lang==ui::Language::Zh?"不减佩戴时的持续耗魔":"not ongoing upkeep")!=std::string::npos)==(id[0]=='m'));
            std::printf("%s %d cut=%.6f\n",id,int(r),content().petalStats(idx,r).reloadCut);
        }
    }
    ui::setLanguage(old);
}

TEST(hb0748_low_mana_cards) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(),error));
    auto previous=ui::language();
    for(auto lang:{ui::Language::Zh,ui::Language::En}) {
        ui::setLanguage(lang);
        for(auto id:{"magic_leaf","magic_basil","mana_orb"})
        for(auto r:{Rarity::Super,Rarity::PermanentHyper,Rarity::Ascendant}) {
            std::string body;
            for(const auto& l:ui::petalTooltipLines(content().petalIndex(id),r,{},1.0))body+=l.text+"\n";
            const std::string k=id;
            CHECK((body.find("25%")!=std::string::npos || k!="magic_basil"));
            if(k=="magic_leaf" && r==Rarity::Ascendant)CHECK(body.find("1921.8432")!=std::string::npos);
            if(k=="magic_leaf" && r==Rarity::PermanentHyper)CHECK(body.find("1632")!=std::string::npos);
            if(k=="mana_orb")CHECK(body.find("Mana/s below")==std::string::npos && body.find("魔力不足")==std::string::npos);
        }
    }
    ui::setLanguage(previous);
}

TEST(hb1254_view) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(),error));
    auto old=ui::language();
    for(auto lang:{ui::Language::Zh,ui::Language::En}) {
        ui::setLanguage(lang);
        int seen=0;
        for(auto id:{"antennae","observer","magic_antennae","magic_void_sad","basic"}) {
            auto idx=content().petalIndex(id);
            CHECK(idx!=kInvalidIndex);
            if(idx==kInvalidIndex)continue;
            for(auto r:{Rarity::Rare,Rarity::Ultra,Rarity::Super,Rarity::Unique,Rarity::PermanentHyper,Rarity::Ascendant}) {
                std::string t;
                for(auto& l:ui::petalTooltipLines(idx,r,SkillSet{},1.0)) t+=l.text;
                bool note=t.find(lang==ui::Language::Zh?"大视野下":"smoother wide views")!=std::string::npos;
                const double zoom=petalCameraZoom(content(),idx,r);
                std::printf("%s %d %.5f %d\n",id,int(r),zoom,note);
                CHECK_EQ(note,zoom<=0.2);
                if(note)++seen;
            }
        }
        CHECK(seen>=4);
    }
    ui::setLanguage(old);
}

TEST(hb1557_corruption_tip) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(),error));
    auto old=ui::language();
    for(auto lang:{ui::Language::Zh,ui::Language::En}) {
        ui::setLanguage(lang);
        for(auto id:{"corruption","magic_corruption"}) for(auto r:{Rarity::Super,Rarity::Unique,Rarity::Apex,Rarity::PermanentHyper,Rarity::Ascendant,Rarity::Zenith}) {
            std::string t;
            for(auto& l:ui::petalTooltipLines(content().petalIndex(id),r,SkillSet{},1.0)) t+=l.text;
            const bool aura=std::string(id)=="corruption" && petalGameplayRarity(r)==Rarity::Ascendant;
            CHECK_EQ(t.find(lang==ui::Language::Zh?"光环来源":"Bystanders")!=std::string::npos,aura);
            CHECK_EQ(t.find(lang==ui::Language::Zh?"腐化对战暂停":"Corruption PvP pauses")!=std::string::npos,aura);
        }
    }
    ui::setLanguage(old);
}

TEST(board270100_tooltip) {
    using namespace flix;
    std::string error;
    CHECK(loadContent(testsupport::dataDir(),error));
    const auto saved = ui::language();
    for (auto lang : {ui::Language::En,ui::Language::Zh}) {
        ui::setLanguage(lang);
        bool zh = lang == ui::Language::Zh;
        CHECK(ui::abbreviate(12300)==(zh?"1.2万":"12.3K"));
        CHECK(ui::abbreviate(99999999)==(zh?"1亿":"100M"));
        CHECK(ui::abbreviate(-1e12)==(zh?"-1万亿":"-1T"));
        SkillSet skills;
        skills.set(SkillId::Loadout,4);
        skills.set(SkillId::Duplicator,3);
        for(auto r:{Rarity::Super,Rarity::Unique,Rarity::PermanentHyper}) {
            for(auto id:{"jurassic_tyrannosaurus_egg","jurassic_raptor_egg","egg"}) {
                auto index=content().petalIndex(id);
                auto& cfg=content().petal(index);
                int base=configuredSummonCount(cfg,r,nullptr,0), count=configuredSummonCount(cfg,r,&skills,0);
                if (zh) printf("brood %d %s %d %d\n",int(r),id,base,count);
                if (std::string(id)!="jurassic_tyrannosaurus_egg") continue;
                CHECK(base==count);
                bool fixed=false; int rows=0;
                for(auto& line:ui::petalTooltipLines(index,r,skills,1.)) {
                    if(line.text.find(zh?"重瓣不增加":"Duplicator does not")!=std::string::npos)fixed=true;
                    if(line.text.find(zh?"召唤物生命":"Summon health")!=std::string::npos || line.text.find(zh?"召唤物接触伤害":"Summon contact damage")!=std::string::npos) {
                        printf("card %s\n",line.text.c_str()); ++rows;
                    }
                }
                CHECK(fixed); CHECK_EQ(rows,2);
            }
        }
    }
    ui::setLanguage(saved);
}

TEST(disc_resistance_is_an_absolute_percentage_in_both_languages) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto index = content().petalIndex("disc");
    const auto previous = ui::language();
    for (auto language : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(language);
        const std::string prefix = language == ui::Language::Zh ? "碰撞伤害减免：" : "Collision Damage Resistance: ";
        for (auto tier : {Rarity::Common, Rarity::Super, Rarity::PermanentHyper, Rarity::Ascendant}) {
            auto lines = ui::petalTooltipLines(index, tier, {}, 1.0);
            CHECK(std::count_if(lines.begin(), lines.end(), [&](const auto& line) {
                return line.text.find(prefix) == 0 && line.text.size() > prefix.size() &&
                       line.text[prefix.size()] >= '0' && line.text[prefix.size()] <= '9' && line.text.back() == '%';
            }) == 1);
        }
    }
    ui::setLanguage(previous);
}

TEST(cutter_tooltip_distinguishes_separate_magic_bonus) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto previous = ui::language();
    for (auto language : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(language);
        for (auto id : {"cutter", "magic_cutter"}) {
            for (auto tier : {Rarity::Super, Rarity::Unique, Rarity::PermanentHyper, Rarity::Ascendant}) {
                auto lines = ui::petalTooltipLines(content().petalIndex(id), tier, {}, 1.0);
                CHECK(std::count_if(lines.begin(), lines.end(), [&](const auto& line) {
                    return line.text.find(language == ui::Language::Zh ? "另取最高值" : "highest bonus separately") != std::string::npos;
                }) == 1);
            }
        }
    }
    ui::setLanguage(previous);
}

TEST(ruby_and_blueberry_repeat_tooltips_follow_lightning_damage) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto previous = ui::language();
    for (auto language : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(language);
        const bool zh = language == ui::Language::Zh;
        for (auto tier : {Rarity::Common, Rarity::Mythic, Rarity::PermanentHyper, Rarity::Ascendant}) {
            const auto has = [&](const char* id, const char* term) {
                const auto lines = ui::petalTooltipLines(content().petalIndex(id), tier, {}, 1.0);
                return std::any_of(lines.begin(), lines.end(), [&](const auto& line) {
                    return line.maxWidth > 0 && line.text.find(term) != std::string::npos;
                });
            };
            CHECK(content().petal(content().petalIndex("magic_peas")).lightningDamage);
            CHECK(has("magic_peas", zh ? "单发伤害" : "shown per hit"));
            CHECK(has("ruby", zh ? "训练木桩" : "training dummies"));
            CHECK(!has("magic_ruby", zh ? "训练木桩" : "training dummies"));
            CHECK(!has("arctic_blueberries", zh ? "单发伤害" : "shown per hit"));
        }
    }
    ui::setLanguage(previous);
}

TEST(passive_mana_tooltips_explain_when_recovery_stops) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto previous = ui::language();
    for (auto language : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(language);
        const auto term = language == ui::Language::Zh ? "主栏被动回魔" : "Passive mana recovery";
        for (int i = 0; i < content().petalCount(); ++i) {
            if (!content().petal(i).passiveMana && content().petal(i).id != "basic") continue;
            for (auto tier : {Rarity::Common, Rarity::Mythic, Rarity::Super, Rarity::Unique,
                              Rarity::Apex, Rarity::PermanentHyper, Rarity::Ascendant, Rarity::Zenith}) {
                const auto lines = ui::petalTooltipLines(i, tier, {}, 1.0);
                const auto matches = std::count_if(lines.begin(), lines.end(), [&](const auto& line) {
                    return line.maxWidth > 0 && line.text.find(term) != std::string::npos;
                });
                CHECK_EQ(matches, content().petalStats(i, tier).passiveManaPerSecond > 0 ? 1 : 0);
            }
        }
    }
    ui::setLanguage(previous);
}

TEST(elemental_recovery_and_damage_match_equipped_tier) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto index = content().petalIndex("void_elemental");
    const auto previous = ui::language();
    for (auto language : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(language);
        const bool zh = language == ui::Language::Zh;
        for (auto tier : {Rarity::Common, Rarity::Uncommon, Rarity::Super, Rarity::Unique,
                          Rarity::PermanentHyper, Rarity::Ascendant, Rarity::Zenith}) {
            const auto lines = ui::petalTooltipLines(index, tier, {}, 1.0);
            const auto has = [&](const std::string& text) {
                return std::any_of(lines.begin(), lines.end(), [&](const auto& line) {
                    return line.text.find(text) != std::string::npos;
                });
            };
            CHECK(has(zh ? "单片护盾回复" : "Shield recovery per source"));
            CHECK_EQ(has(zh ? "单片花瓣伤害加成" : "Petal damage bonus per source"), tier != Rarity::Common);
            if (tier == Rarity::Super) CHECK(has(zh ? "单片花瓣伤害加成：7%" : "Petal damage bonus per source: 7%"));
            if (tier == Rarity::Unique) CHECK(has(zh ? "单片花瓣伤害加成：14%" : "Petal damage bonus per source: 14%"));
        }
    }
    ui::setLanguage(previous);
}

#include "client/ui/mimic_art.h"
TEST(board08_magic_fission_preview_requires_break) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto& r = content();
    EquippedPetal mod{r.petalIndex("magic_arctic_fission")};
    CHECK(!showMagicFissionTarget(r, mod, {}));
    CHECK(!showMagicFissionTarget(r, mod, {r.petalIndex("basic"), Rarity::Rare}));
    for (auto id : {"mana_orb", "magic_cotton", "magic_arctic_fission"})
        CHECK(!showMagicFissionTarget(r, mod, {r.petalIndex(id)}));
    for (auto id : {"basic", "magic_leaf", "rose"})
        CHECK(showMagicFissionTarget(r, mod, {r.petalIndex(id)}));
    auto old = ui::language();
    for (auto lang : {ui::Language::Zh, ui::Language::En}) {
        ui::setLanguage(lang);
        const auto lines = ui::petalTooltipLines(mod.configIndex, Rarity::Common, {}, 1.0);
        CHECK(std::any_of(lines.begin(), lines.end(), [&](const auto& line) {
            return line.text.find(lang == ui::Language::Zh ? "宝珠回蓝" : "Mana Orb delivery") != std::string::npos;
        }));
    }
    ui::setLanguage(old);
}

TEST(blood_sacrifice_explains_priority_prestige_and_summoned_tier) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto old = ui::language();
    for (auto lang : {ui::Language::Zh, ui::Language::En}) {
        ui::setLanguage(lang);
        const bool zh = lang == ui::Language::Zh;
        const std::string description = ui::petalDescTr("blood_sacrifice", "");
        for (auto word : {zh ? "最左" : "leftmost", zh ? "史诗" : "Epic",
                          zh ? "仅允许超级" : "only Super", zh ? "永久超凡召唤超凡" : "Permanent Hyper summons Hyper",
                          zh ? "召唤当地合格唯一怪" : "Unique summons a local Unique",
                          zh ? "不退材料" : "without refund"})
            CHECK(description.find(word) != std::string::npos);
        const std::string magic = ui::petalDescTr("magic_blood_sacrifice", "");
        CHECK(magic.find(zh ? "稀有" : "Rare") != std::string::npos);
        CHECK(magic.find(zh ? "仅允许超级" : "only Super") == std::string::npos);
    }
    ui::setLanguage(old);
}

TEST(feedback_rift_auto_absorption_and_burrow_limits) {
    const auto previous = ui::language();
    for (auto lang : {ui::Language::Zh, ui::Language::En}) {
        ui::setLanguage(lang);
        const bool zh = lang == ui::Language::Zh;
        const std::string emerald = ui::petalDescTr("magic_arctic_emerald", "");
        CHECK(emerald.find(zh ? "装填" : "reload") != std::string::npos);
        CHECK(emerald.find(zh ? "裂隙" : "Rift") != std::string::npos);
        for (const auto* id : {"shovel", "magic_shovel"}) {
            const std::string desc = ui::petalDescTr(id, "");
            CHECK(desc.find(std::string_view(id) == "shovel" ? "2" : "0.45") != std::string::npos);
            CHECK(desc.find(zh ? "双方同时潜地" : "two burrowed players") != std::string::npos);
            CHECK(desc.find(zh ? "闪电" : "lightning") != std::string::npos);
        }
    }
    ui::setLanguage(previous);
}

TEST(feedback9297_jelly_wake_names_the_petal_and_preserves_the_tier) {
    for (auto tier : {Rarity::Apex, Rarity::PermanentHyper, Rarity::Ascendant, Rarity::Zenith}) {
        const auto* info = hyperTechniqueInfo("jelly", tier);
        CHECK(info != nullptr);
        if (!info) continue;
        const std::string_view zh = info->chinese;
        CHECK(zh.find("果冻") != std::string_view::npos);
        CHECK(zh.find("水母") == std::string_view::npos);
        CHECK(zh.find(info->amount == 0.85 ? "15%" : "17%") != std::string_view::npos);
        CHECK(zh.find("0.4") != std::string_view::npos);
    }
    CHECK_EQ(std::string(ui::petalNameZh("jelly")), std::string("果冻"));
    CHECK_EQ(std::string(ui::mobNameZh("jellyfish")), std::string("水母"));
    CHECK_EQ(std::string(ui::petalNameZh("jellyfish_egg")), std::string("水母蛋"));
}

TEST(mana20_badge_tracks_spawn_cost) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto old = ui::language();
    for (auto lang : {ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(lang);
        int checked = 0, wrong = 0;
        for (int i = 0; i < content().petalCount(); ++i) {
            if (content().petal(i).noPhysics) continue;
            for (int tier = 0; tier < kRarityCount; ++tier) {
                const auto rarity = static_cast<Rarity>(tier);
                const auto mana = content().petalStats(i, rarity).requiredMana;
                if (mana <= 0) continue;
                const auto lines = ui::petalTooltipLines(i, rarity, {}, 1.0);
                if (lines.empty()) { CHECK(false); continue; }
                bool found = false;
                for (const auto& b : lines.front().badges) {
                    if (b.icon != ui::TooltipIcon::Mana) continue;
                    found = true;
                    if (std::abs(std::stod(b.text) - mana) > 0.000001) {
                        ++wrong;
                        std::printf("cost %s %d actual %.7f shown %s\n", content().petal(i).id.c_str(), tier, mana, b.text.c_str());
                    }
                }
                CHECK(found);
                ++checked;
            }
        }
        std::printf("badges %d wrong %d\n", checked, wrong);
        CHECK(checked > 0);
        CHECK_EQ(wrong, 0);
    }
    ui::setLanguage(old);
}

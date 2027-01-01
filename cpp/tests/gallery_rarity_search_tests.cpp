#include "client/ui/content_i18n.h"
#include "test.h"
#include "client/ui/item_tile.h"
#include <map>
#include "test_data.h"
#include "client/ui/menus.h"
#include "client/ui/text.h"
#include "client/ui/text_select.h"
#include "client/ui/i18n.h"
#include <SDL.h>
#include <cstring>
#include <algorithm>

using namespace flix;

TEST(feedback_8630_gallery_rarity_search_filters_actual_rendered_kill_cells) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    CHECK(ui::Fonts::init(testsupport::dataDir(), error));
    struct Query { const char* text; int cells; };
    const Query queries[] = {{"ladybug", 11}, {"瓢虫", 11}, {"Common ladybug", 1},
        {"ladybug Common", 1}, {"普通 瓢虫", 1}, {"瓢虫 超凡", 1},
        {"Apex ladybug", 1}, {"ladybug Apex", 1}, {"Admin ladybug", 0}};
    for (auto lang : {ui::Language::Zh, ui::Language::En}) {
        ui::setLanguage(lang);
        for (auto size : {Vec2{900, 720}, Vec2{500, 850}}) {
            for (const auto& query : queries) {
                Window window;
                CHECK(window.open(int(size.x), int(size.y), "gallery rarity regression", error, false));
                auto canvas = Canvas::createVirtual(int(size.x), int(size.y));
                NetClient net;
                auto& profile = const_cast<Profile&>(net.profile());
                profile.mobKills.resize(content().mobCount() * kRarityCount);
                const auto mob = content().mobIndex("ladybug");
                CHECK(mob != kInvalidIndex);
                for (int tier = 0; tier < kRarityCount; ++tier)
                    profile.mobKills[mob * kRarityCount + tier] = tier + 1;
                SpriteCache sprites;
                WorldRenderer renderer;
                ClientSettings settings;
                DragState drag;
                GalleryPanel panel;
                MenuContext ctx{canvas, window, net, sprites, renderer, settings, drag};
                ctx.bounds = GalleryPanel::bounds(int(size.x), int(size.y));
                ctx.dt = .016;
                ctx.timeSeconds = 1;
                CHECK(panel.render(ctx));
                // Real search-field click, followed by the platform text event.
                const int x = int(ctx.bounds.x + 50), y = int(ctx.bounds.y + 103);
                SDL_Event event{};
                event.type = SDL_MOUSEMOTION; event.motion.x = x; event.motion.y = y;
                SDL_PushEvent(&event);
                event = {}; event.type = SDL_MOUSEBUTTONDOWN;
                event.button.button = SDL_BUTTON_LEFT; event.button.x = x; event.button.y = y;
                SDL_PushEvent(&event);
                event.type = SDL_MOUSEBUTTONUP; SDL_PushEvent(&event);
                CHECK(window.pump()); CHECK(panel.render(ctx));
                event = {}; event.type = SDL_TEXTINPUT;
                std::strncpy(event.text.text, query.text, sizeof(event.text.text) - 1);
                SDL_PushEvent(&event); CHECK(window.pump());
                auto& capture = ui::TextSelect::instance();
                capture.beginFrame(); ui::TextCaptureScope scope(true);
                CHECK(panel.render(ctx));
                int cells = 0;
                for (const auto& run : capture.runs()) cells += run.text.size() > 1 && run.text[0] == 'x' &&
                    std::all_of(run.text.begin() + 1, run.text.end(), [](char c) { return c >= '0' && c <= '9'; });
                std::printf("gallery %s %.0fx%.0f %s: %d expected %d\n",
                    lang == ui::Language::Zh ? "zh" : "en", size.x, size.y, query.text, cells, query.cells);
                CHECK_EQ(cells, query.cells);
            }
        }
    }
}

TEST(previous_names_keep_both_search_terms) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    auto lang = ui::language();
    const bool previous = ui::usePreviousPetalNames();
    for (bool enabled : {true, false}) {
        ui::usePreviousPetalNames() = enabled;
        ui::setLanguage(ui::Language::Zh);
        CHECK(std::string(ui::petalNameTr("void_powder", "Powder")) == (enabled ? "虚空粉末" : "月尘"));
        for (std::uint16_t i = 0; i < content().petalCount(); ++i) {
            const auto& id = content().petal(i).id;
            for (auto term : {ui::previousPetalName(id), ui::petalNameZh(id)}) {
                if (!*term) continue;
                std::vector<std::uint16_t> ids{i};
                filterSlotTypes(ids, term);
                CHECK_EQ(ids.size(), 1u);
            }
        }
        ui::setLanguage(ui::Language::En);
        CHECK(std::string(ui::petalNameTr("void_powder", "Powder")) == "Powder");
    }
    ui::setLanguage(lang);
    ui::usePreviousPetalNames() = previous;
}

TEST(legacy_void_powder_search_keeps_current_name_and_excludes_unrelated_powder) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto powder = content().petalIndex("void_powder");
    const auto original = ui::language();
    for (auto lang : {ui::Language::Zh, ui::Language::En}) {
        ui::setLanguage(lang);
        for (const auto* term : {"虚空粉末", "月尘", "void_powder"}) {
            std::vector<std::uint16_t> ids{powder, content().petalIndex("mysterious_powder")};
            filterSlotTypes(ids, term);
            CHECK(ids.size() == 1 && ids.front() == powder);
        }
        for (std::uint16_t i = 0; i < content().petalCount(); ++i) {
            const auto& petal = content().petal(i);
            std::vector<std::uint16_t> english{i};
            filterSlotTypes(english, petal.name);
            CHECK_EQ(english.size(), 1u);
            const auto* name = ui::petalNameZh(petal.id);
            if (!*name) continue;
            std::vector<std::uint16_t> ids{i};
            filterSlotTypes(ids, name);
            CHECK_EQ(ids.size(), 1u);
        }
    }
    ui::setLanguage(original);
}

TEST(bulk_name_filter_protects_unmatched_and_blacklisted_types) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto powder = content().petalIndex("void_powder");
    CraftSearchQuery q;
    CHECK(bulkCraftExclusions(q, {}).empty());
    for (const auto* term : {"月尘", "虚空粉末", "void_powder"}) {
        q = parseCraftSearch(term);
        const auto skip = bulkCraftExclusions(q, {});
        CHECK(!std::binary_search(skip.begin(), skip.end(), powder));
        CHECK(std::binary_search(skip.begin(), skip.end(), content().petalIndex("rose")));
        const auto blocked = bulkCraftExclusions(q, {"void_powder"});
        CHECK(std::binary_search(blocked.begin(), blocked.end(), powder));
    }
    q.name = "no_such_petal_xyz";
    CHECK_EQ(bulkCraftExclusions(q, {}).size(), content().petalCount());
    q.name.clear();
    q.rarity = Rarity::Super;
    CHECK_EQ(bulkCraftExclusions(q, {}).size(), content().petalCount());
}

TEST(board11041_inventory_cached_labels_match_motion_after_toggles) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    auto lang = ui::language();
    const bool previous = ui::usePreviousPetalNames();
    std::map<std::uint64_t, std::string> cache;
    for (auto mode : {ui::Language::Zh, ui::Language::En, ui::Language::Zh}) {
        ui::setLanguage(mode);
        for (bool old : {false, true, false, true}) {
            ui::usePreviousPetalNames() = old;
            int stale = 0;
            for (std::uint16_t i=0; i<content().petalCount(); ++i) {
                const auto& p = content().petal(i);
                auto label = std::string(ui::petalNameTr(p.id, p.name.c_str()));
                const auto key = ui::inventoryTileVariant(i, Rarity::Unique, 37);
                const auto& cached = cache.emplace(key, label).first->second;
                if (cached != label) ++stale;
                if (p.id == "magic_mimic" && mode == ui::Language::Zh)
                    CHECK(cached == (old ? "魔法拟态" : "拟形芽"));
            }
            CHECK_EQ(stale, 0);
        }
    }
    ui::setLanguage(lang);
    ui::usePreviousPetalNames() = previous;
}

TEST(board11019_craft_aliases_select_the_intended_petal) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto check = [](const char* name, const char* id) {
        std::vector<std::uint16_t> ids;
        for (std::uint16_t i = 0; i < content().petalCount(); ++i) ids.push_back(i);
        filterSlotTypes(ids, name);
        CHECK_EQ(ids.size(), 1u);
        if (ids.size() == 1) CHECK_EQ(content().petal(ids.front()).id, std::string(id));
    };
    check("魔法树枝", "magic_stick");
    check("撒担蛋", "void_zatan_egg");
    check("聚合", "arctic_fusion");
}

TEST(feedback_2655_hammer_grid_filters_before_search_without_hiding_other_recipes) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    const auto fragment = content().petalIndex("fragment");
    const auto rose = content().petalIndex("rose");
    CHECK(fragment != kInvalidIndex && rose != kInvalidIndex);
    for (const auto tier : {Rarity::Super, Rarity::Ascendant}) {
        Profile profile;
        profile.inventory = {{rose, tier, 30}, {fragment, Rarity::Unique, 10}};
        CHECK(SlotTierGrid::materials(profile, tier, "", fragment).empty());
        profile.inventory.push_back({fragment, tier, 1});
        const auto ids = SlotTierGrid::materials(profile, tier, "", fragment);
        CHECK(ids.size() == 1 && ids.front() == fragment);
        CHECK(SlotTierGrid::materials(profile, tier, "rose", fragment).empty());
        CHECK_EQ(SlotTierGrid::materials(profile, tier, "碎片", fragment).size(), 1u);
        CHECK_EQ(SlotTierGrid::materials(profile, tier, "", std::nullopt).size(), 2u);
    }
}

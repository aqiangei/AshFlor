#include "test.h"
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

#include "test.h"
#include "test_data.h"
#include "client/ui/menus.h"
#include "client/render/world_renderer.h"
#include "client/net_client.h"
#include <SDL.h>

using namespace flix;

TEST(squad_invite_preserves_inventory_and_cursor_movement_guard) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    Window window;
    const bool opened = window.open(1280, 800, "Squad invite", error, false);
    CHECK(opened);
    if (!opened) return;
    NetClient net;
    net.poll(0); // Start the monotonic client clock before rendering the first frame.
    MenuSystem menus;
    SpriteCache sprites;
    WorldRenderer renderer;
    menus.setInGame(true);
    menus.toggle(MenuId::Inventory);
    double now = 1.0;
    auto frame = [&] {
        window.pump();
        now += 0.03;
        menus.render(window.canvas(), window, net, sprites, renderer, now, 0.03);
    };
    for (int i = 0; i < 20; ++i) frame();
    enum class Action { Accept, Decline, Dismiss, Expire };
    for (Action action : {Action::Accept, Action::Decline, Action::Dismiss, Action::Expire}) {
        auto& invite = net.squadInvite();
        invite.waiting = invite.justArrived = true;
        invite.fromGuild = action == Action::Decline;
        frame();
        CHECK(!invite.justArrived);
        CHECK(menus.open() == MenuId::Inventory);
        if (action == Action::Expire) {
            invite.expiresAtMillis = 0.001;
            net.poll(0);
            CHECK(!invite.waiting);
        } else {
            const int x = int(menus.reservedLeft()) +
                (action == Action::Accept ? 60 : action == Action::Decline ? 180 : 330);
            const int y = int(menus.stripBottom()) + (action == Action::Dismiss ? 20 : 88);
            CHECK(menus.capturesMouse({double(x), double(y)}));
            SDL_Event event{};
            event.type = SDL_MOUSEMOTION;
            event.motion.x = x;
            event.motion.y = y;
            SDL_PushEvent(&event);
            for (auto type : {SDL_MOUSEBUTTONDOWN, SDL_MOUSEBUTTONUP}) {
                event = {};
                event.type = type;
                event.button.button = SDL_BUTTON_LEFT;
                event.button.x = x;
                event.button.y = y;
                SDL_PushEvent(&event);
                frame();
                CHECK(menus.open() == MenuId::Inventory);
            }
            if (action == Action::Dismiss) CHECK(invite.dismissed);
            else CHECK(!invite.waiting);
        }
        frame();
        CHECK(menus.open() == MenuId::Inventory);
        net.clearSquadInvite();
    }
}

#include "test.h"
#include "test_data.h"
#include "client/ui/menus.h"
#include "client/render/world_renderer.h"
#include "client/net_client.h"
#include <SDL.h>

using namespace flix;

TEST(dungeon_prompt_skips_pet_mounds_but_keeps_nearby_wild_entrances) {
    std::string error;
    CHECK(loadContent(testsupport::dataDir(), error));
    Window window;
    const bool opened = window.open(1280, 800, "Dungeon entrance", error, false);
    CHECK(opened);
    if (!opened) return;
    NetClient net;
    MenuSystem menus;
    SpriteCache sprites;
    WorldRenderer renderer;
    menus.setInGame(true);
    RemoteEntity mound{};
    mound.kind = net::EntityKind::Mob;
    mound.typeIndex = content().mobIndex("termite_mound");
    mound.radius = 80;
    mound.targetPosition = net.view().self().position;
    auto entryVisible = [&] {
        net.view().seedForTest(mound);
        window.pump();
        auto& canvas = window.canvas();
        menus.render(canvas, window, net, sprites, renderer, 1.0, 0.02);
        return menus.capturesMouse({canvas.width() * 0.5, canvas.height() * 0.65 + 22.0});
    };
    mound.netId = 43;
    mound.spawnFlags = net::SpawnIsPet;
    CHECK(!entryVisible());
    mound.spawnFlags |= net::SpawnForeign;
    CHECK(!entryVisible());
    mound.netId = 44;
    mound.spawnFlags = 0;
    CHECK(entryVisible());
    mound.targetPosition.x += 5000;
    CHECK(!entryVisible());
    mound.targetPosition = net.view().self().position;
    mound.state |= net::StateDead;
    CHECK(!entryVisible());
}

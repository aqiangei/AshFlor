#include "test.h"
#include "client/render/sprites.h"
#include "client/render/world_renderer.h"
#include "client/world_view.h"
#include "render_rig.h"
#include "shared/game/skin_format.h"
using namespace flix;
TEST(corruption_overrides_skins_and_restores_them_when_removed) {
    SkinShape shape;shape.t=SkinShapeType::Circle;shape.r=25;shape.fill="#e011cc";
    CustomSkin skin;skin.id="corruption-test";skin.shapes.push_back(shape);
    const std::vector<CustomSkin> catalog{skin};
    for(const auto flags:{PlayerRenderNone,PlayerRenderPumpkin,PlayerRenderRobot}){
        for(const bool custom:{false,true}){
            WorldRenderer renderer;renderer.setSkinCatalog(&catalog);
            RemoteEntity flower;flower.netId=11;flower.kind=net::EntityKind::Player;
            flower.radius=playerRadiusForLevel(1);flower.level=1;flower.needsSnap=false;
            flower.renderFlags=flags;if(custom)flower.equippedSkinId=skin.id;
            auto render=[&](){Canvas canvas=Canvas::createVirtual(160,160);WorldView view;
                view.setRealm(Realm::Overworld);view.seedForTest(flower);
                renderer.draw(canvas,view,testsupport::frameCamera(160,{}),{},0);
                return canvas.getImageData(0,0,160,160);};
            const auto before=render();flower.faceFlags=FaceHasCorruption|FacePoisoned;
            const auto corrupted=render();const auto centre=(80*160+80)*4;
            CHECK(corrupted.size()>centre+3);
            if(corrupted.size()>centre+3){CHECK_EQ(corrupted[centre],0xD9);CHECK_EQ(corrupted[centre+1],0x13);CHECK_EQ(corrupted[centre+2],0x13);}
            CHECK(testsupport::differingPixels(before,corrupted)>100);
            flower.faceFlags=0;const auto after=render();CHECK_EQ(testsupport::differingPixels(before,after),0);
        }
    }
}

TEST(pharaoh_crown_is_visible_over_every_player_skin) {
    const auto& content = testsupport::shippedContent();
    SpriteCache sprites;
    CHECK(sprites.build(content, testsupport::dataDir()));
    SkinShape shape;shape.t=SkinShapeType::Circle;shape.r=25;shape.fill="#e011cc";
    CustomSkin skin;skin.id="corruption-test";skin.shapes.push_back(shape);
    const std::vector<CustomSkin> catalog{skin};
    for(const auto flags:{PlayerRenderNone,PlayerRenderPumpkin,PlayerRenderRobot}){
        for(const bool custom:{false,true}){
            WorldRenderer renderer;renderer.setSkinCatalog(&catalog);
            renderer.setContent(&content);
            renderer.setSprites(&sprites);
            RemoteEntity flower;flower.netId=11;flower.kind=net::EntityKind::Player;
            flower.radius=playerRadiusForLevel(1);flower.level=1;flower.needsSnap=false;
            flower.renderFlags=flags;if(custom)flower.equippedSkinId=skin.id;
            auto render=[&](){Canvas canvas=Canvas::createVirtual(160,160);WorldView view;
                view.setRealm(Realm::Overworld);view.seedForTest(flower);
                renderer.draw(canvas,view,testsupport::frameCamera(160,{}),{},0);
                return canvas.getImageData(0,0,160,160);};
            const auto before=render();flower.equipFlags=EquipPharaohCrown;
            const auto crowned=render();


            CHECK(testsupport::differingPixels(before,crowned)>100);
            flower.equipFlags=0;const auto after=render();CHECK_EQ(testsupport::differingPixels(before,after),0);
        }
    }
}

TEST(magic_eye_replaces_both_eyes_and_keeps_the_third_eye_independent) {
    const auto& content = testsupport::shippedContent();
    SpriteCache sprites;
    CHECK(sprites.build(content, testsupport::dataDir()));
    CHECK(sprites.petalDrawable(content.petalIndex("magic_eye")));
    WorldRenderer renderer;
    renderer.setContent(&content);
    renderer.setSprites(&sprites);
    const auto render = [&](std::uint16_t flags, PlayerRenderFlag skin = PlayerRenderNone) {
        RemoteEntity flower;
        flower.netId = 1;
        flower.kind = net::EntityKind::Player;
        flower.radius = playerRadiusForLevel(1);
        flower.level = 1;
        flower.equipFlags = flags;
        flower.renderFlags = skin;
        WorldView view;
        view.seedForTest(flower);
        Canvas canvas = Canvas::createVirtual(160, 160);
        renderer.draw(canvas, view, testsupport::frameCamera(160, {}), {}, 0);
        return canvas.getImageData(0, 0, 160, 160);
    };
    const auto changes = [](const auto& a, const auto& b, int x0, int x1, int y0, int y1) {
        int count = 0;
        for (int y = y0; y < y1; ++y) {
            for (int x = x0; x < x1; ++x) {
                const std::size_t i = static_cast<std::size_t>(y * 160 + x) * 4;
                if (a[i] != b[i] || a[i + 1] != b[i + 1] || a[i + 2] != b[i + 2]) ++count;
            }
        }
        return count;
    };
    for (const auto skin : {PlayerRenderNone, PlayerRenderPumpkin, PlayerRenderRobot}) {
        const auto ordinary = render(EquipNone, skin);
        const auto magic = render(EquipMagicEye, skin);
        CHECK(changes(ordinary, magic, 65, 79, 68, 85) > 8);
        CHECK(changes(ordinary, magic, 81, 96, 68, 85) > 8);
    }
    const auto third = render(EquipThirdEye);
    const auto both = render(EquipMagicEye | EquipThirdEye);
    CHECK(changes(third, both, 78, 83, 57, 68) == 0);
    CHECK(changes(render(EquipMagicEye), both, 78, 83, 57, 68) > 0);
}

TEST(a_mecha_wasp_only_draws_the_mechanical_missile_while_loaded) {
    const auto& content = testsupport::shippedContent();
    SpriteCache sprites;
    CHECK(sprites.build(content, testsupport::dataDir()));
    const auto index = content.mobIndex("mecha_wasp");
    if (index == kInvalidIndex) { CHECK(false); return; }
    const auto draw = [&](bool loaded, double angle, double radius) {
        WorldRenderer renderer;
        renderer.setContent(&content);
        renderer.setSprites(&sprites);
        WorldView view;
        view.setRealm(Realm::Overworld);
        RemoteEntity wasp;
        wasp.netId = 211;
        wasp.kind = net::EntityKind::Mob;
        wasp.typeIndex = index;
        wasp.radius = radius;
        wasp.angle = angle;
        wasp.state = loaded ? 0 : net::StateUnloaded;
        wasp.needsSnap = false;
        view.seedForTest(wasp);
        Canvas canvas = Canvas::createVirtual(240, 240);
        renderer.draw(canvas, view, testsupport::frameCamera(240, {}), {}, 0.0);
        return canvas.getImageData(0, 0, 240, 240);
    };
    const auto pixels = [](const auto& image, auto matches) {
        int count = 0;
        for (std::size_t i = 0; i + 3 < image.size(); i += 4)
            count += matches(image[i], image[i + 1], image[i + 2]);
        return count;
    };
    const auto missileRed = [](int r, int g, int b) { return r > 145 && g < 80 && b < 80; };
    for (double radius : {32.0, 48.0}) {
        for (double angle : {0.0, kPi}) {
            const auto loaded = draw(true, angle, radius);
            const auto unloaded = draw(false, angle, radius);
            CHECK(pixels(loaded, missileRed) > 0);
            CHECK_EQ(pixels(unloaded, missileRed), 0);
        }
    }
    const auto missile = content.petalIndex("mecha_missile");
    CHECK(missile != kInvalidIndex);
    if (missile != kInvalidIndex) {
        Canvas canvas = Canvas::createVirtual(96, 96);
        sprites.drawPetal(canvas, missile, Rarity::Common, 48, 48, 70, 0, 0);
        CHECK(pixels(canvas.getImageData(0, 0, 96, 96), missileRed) > 5);
    }
}

TEST(player_name_and_health_bar_paint_above_oversized_custom_skin) {
    CHECK(testsupport::fontsReady());
    SkinShape shape;
    shape.t = SkinShapeType::Circle;
    shape.r = 64;
    shape.fill = "#e011cc";
    CustomSkin skin;
    skin.id = "plate-over-skin";
    skin.shapes.push_back(shape);
    const std::vector<CustomSkin> catalog{skin};

    WorldView view;
    view.setRealm(Realm::Overworld);
    RemoteEntity flower;
    flower.netId = 11;
    flower.kind = net::EntityKind::Player;
    flower.radius = playerRadiusForLevel(1);
    flower.name = "Large skin";
    flower.level = 1;
    flower.needsSnap = false;
    flower.equippedSkinId = skin.id;
    flower.healthFraction = 1;
    flower.healthBar.health = 1;
    view.seedForTest(flower);

    WorldRenderer renderer;
    renderer.setSkinCatalog(&catalog);
    const auto render = [&](bool names, bool bars) {
        renderer.options.names = names;
        renderer.options.healthBars = bars;
        Canvas canvas = Canvas::createVirtual(180, 180);
        renderer.draw(canvas, view, testsupport::frameCamera(180, {}), {}, 0.0);
        return canvas.getImageData(55, 120, 70, 28);
    };
    const auto skinOnly = render(false, false);
    CHECK(testsupport::differingPixels(skinOnly, render(true, false)) > 25);
    CHECK(testsupport::differingPixels(skinOnly, render(false, true)) > 100);
}

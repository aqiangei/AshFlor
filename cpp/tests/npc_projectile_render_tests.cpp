#include "test.h"
#include "test_data.h"
#include "client/render/world_renderer.h"
#include "client/render/sprites.h"
#include "client/world_view.h"
#include "render_rig.h"
using namespace flix;
namespace {
const ContentRegistry& data(){return testsupport::shippedContent();}
const SpriteCache& sprites(){static SpriteCache cache;static bool ready=false;if(!ready){CHECK(cache.build(data(),testsupport::dataDir()));ready=true;}return cache;}
std::vector<std::uint8_t> frame(const RemoteEntity* entity){
    Canvas canvas=Canvas::createVirtual(300,300);WorldView view;view.setRealm(Realm::Overworld);if(entity)view.seedForTest(*entity);
    WorldRenderer renderer;renderer.setContent(&data());renderer.setSprites(&sprites());
    renderer.draw(canvas,view,testsupport::frameCamera(300,{}),{},0);
    return canvas.getImageData(0,0,300,300);
}
RemoteEntity mob(const char* id){RemoteEntity e;e.netId=5;e.kind=net::EntityKind::Mob;e.typeIndex=data().mobIndex(id);e.rarity=Rarity::Common;e.radius=data().mobStats(e.typeIndex,e.rarity).radius;e.needsSnap=false;return e;}
}
TEST(eternal_assembler_art_size_is_independent_of_the_small_collision_body){
    for(const char* id:{"assembler","cyber_assembler"}){
        auto e=mob(id);e.kind=net::EntityKind::Npc;e.rarity=Rarity::Unique;e.radius=60;
        const auto small=frame(&e);e.radius=data().mobStats(e.typeIndex,e.rarity).radius;
        CHECK(e.radius>60);CHECK_EQ(testsupport::differingPixels(small,frame(&e)),0);
        CHECK(testsupport::differingPixels(small,frame(nullptr))>1000);
    }
}
TEST(projectile_shooters_show_loaded_stings_except_hel_wasp){
    for(const char* id:{"hornet","wasp","hel_wasp","mecha_wasp"}){
        auto e=mob(id);const auto loaded=frame(&e);e.state=net::StateUnloaded;
        CHECK_EQ(testsupport::differingPixels(loaded,frame(&e)) > 0, std::string_view(id) != "hel_wasp");
        e.kind=net::EntityKind::Projectile;e.state=0;e.typeIndex=data().mob(e.typeIndex).projectile.ammoPetalIndex;e.radius=15;
        CHECK(testsupport::differingPixels(frame(&e),frame(nullptr))>50);
    }
}

TEST(mechanical_spider_steps_by_distance_and_holds_still_when_idle){
    const auto index=data().mobIndex("mecha_spider");
    auto paint=[&](double distance,double time){Canvas canvas=Canvas::createVirtual(160,160);MobMotion motion;motion.distance=distance;
        sprites().drawMob(canvas,index,Rarity::Common,80,80,120,0,time,false,30,{1,0},&motion);
        return canvas.getImageData(0,0,160,160);};
    const auto idle=paint(0,0),walking=paint(25,0);
    CHECK(testsupport::differingPixels(idle,walking)>100);CHECK_EQ(testsupport::differingPixels(idle,paint(0,100)),0);
    int bodyChanges=0;for(int y=70;y<90;++y)for(int x=70;x<90;++x){const auto at=(y*160+x)*4;
        for(int c=0;c<3;++c)bodyChanges+=idle[at+c]!=walking[at+c];}CHECK_EQ(bodyChanges,0);
}

TEST(dense_combat_webs_show_boundaries_without_whitening_the_interior) {
    constexpr int size = 320;
    const auto render = [](const WorldRenderer::EntityMap& entities) {
        Canvas canvas = Canvas::createVirtual(size, size);
        canvas.clear(Color{30, 40, 50});
        WorldRenderer renderer;
        renderer.draw(canvas, entities, testsupport::frameCamera(size, {}), {}, 0.0);
        return canvas.getImageData(0, 0, size, size);
    };
    const auto red = [](const auto& pixels, int x, int y) {
        return pixels[(y * size + x) * 4];
    };
    RemoteEntity web;
    web.kind = net::EntityKind::Effect;
    web.typeIndex = static_cast<std::uint16_t>(GroundEffectKind::Web);
    web.radius = 70;
    WorldRenderer::EntityMap entities;
    const auto addWeb = [&](int id, Vec2 at) {
        web.netId = id;
        web.position = at;
        entities.emplace(id, web);
    };
    addWeb(1, {});
    const auto sparse = render(entities);
    CHECK(red(sparse, 160, 160) > red(render({}), 160, 160));
    for (int id = 2; id <= 12; ++id) addWeb(id, {800.0, 800.0});
    CHECK_EQ(testsupport::differingPixels(sparse, render(entities)), 0);
    entities.clear();
    for (int id = 1; id <= 12; ++id) addWeb(id, {});
    const auto dense = render(entities);
    CHECK_EQ(red(dense, 160, 160), red(render({}), 160, 160));
    CHECK(red(dense, 229, 160) > red(dense, 160, 160));
}

TEST(dense_combat_shots_keep_nearby_and_large_art_and_mark_small_distant_shots) {
    constexpr int size = 360;
    constexpr Vec2 near{-30.0, 0.0};
    constexpr Vec2 far{120.0, 0.0};
    constexpr Vec2 large{120.0, 62.0};
    const auto render = [](const WorldRenderer::EntityMap& entities) {
        Canvas canvas = Canvas::createVirtual(size, size);
        canvas.clear(Color{30, 40, 50});
        WorldRenderer renderer;
        renderer.setContent(&data());
        renderer.setSprites(&sprites());
        renderer.draw(canvas, entities, testsupport::frameCamera(size, {}), {}, 0.0);
        return canvas.getImageData(0, 0, size, size);
    };
    const auto differencesNear = [](const auto& a, const auto& b, Vec2 at) {
        int differences = 0;
        for (int y = size/2 + at.y - 22; y < size/2 + at.y + 22; ++y) {
            for (int x = size/2 + at.x - 22; x < size/2 + at.x + 22; ++x) {
                const auto i = (y * size + x) * 4;
                for (int c = 0; c < 3; ++c) differences += a[i + c] != b[i + c];
            }
        }
        return differences;
    };
    RemoteEntity shot;
    shot.kind = net::EntityKind::Projectile;
    shot.typeIndex = data().petalIndex("basic");
    shot.rarity = Rarity::Ultra;
    WorldRenderer::EntityMap entities;
    const auto addShot = [&](int id, Vec2 at, double radius) {
        shot.netId = id;
        shot.position = at;
        shot.radius = radius;
        entities.emplace(id, shot);
    };
    addShot(1, near, 3);
    addShot(2, far, 3);
    addShot(3, large, 16);
    const auto sparse = render(entities);
    for (int id = 4; id <= 99; ++id) addShot(id, {-140.0, -100.0}, 3);
    const auto dense = render(entities);
    CHECK_EQ(differencesNear(sparse, dense, near), 0);
    CHECK_EQ(differencesNear(sparse, dense, large), 0);
    CHECK(differencesNear(sparse, dense, far) > 0);
    CHECK(differencesNear(render({}), dense, far) > 0);
}

TEST(projectile_glow_tracks_rarity_for_magic_and_normal_petals) {
    WorldRenderer renderer;
    renderer.setContent(&data());
    renderer.setSprites(&sprites());
    RemoteEntity shot;
    shot.kind = net::EntityKind::Projectile;
    shot.netId = 1;
    shot.radius = 6;
    const auto render = [&](bool glow, Rarity tier) {
        Canvas canvas = Canvas::createVirtual(160, 160);
        canvas.clear(Color{30, 40, 50});
        shot.rarity = tier;
        renderer.options.rarityGlow = glow;
        WorldRenderer::EntityMap entities{{1, shot}};
        renderer.draw(canvas, entities, testsupport::frameCamera(160, {}), {}, 0.0);
        return canvas.getImageData(0, 0, 160, 160);
    };
    for (const char* id : {"magic_marble", "magic_arctic_blueberries", "marble", "arctic_blueberries", "peas"}) {
        shot.typeIndex = data().petalIndex(id);
        CHECK(shot.typeIndex != kInvalidIndex);
        const auto off = render(false, Rarity::Super);
        const auto on = render(true, Rarity::Super);
        CHECK(testsupport::differingPixels(off, on) > 20);
        CHECK(testsupport::differingPixels(on, render(true, Rarity::Apex)) > 20);
        CHECK_EQ(testsupport::differingPixels(off, render(false, Rarity::Super)), 0);
    }
}

// "The skin does not appear on the player" is a claim about pixels, so these
// render a frame and read them back rather than asserting on the plumbing that
// feeds the painter.
//
// One flower at the centre of a small frame, no content and no sprites: the
// ground falls back to its flat biome colour and the only thing painted over
// the middle of the frame is the body.

#include "test.h"

#include "client/camera.h"
#include "client/net_client.h"
#include "client/render/world_renderer.h"
#include "client/world_view.h"
#include "render_rig.h"
#include "server_harness.h"
#include "shared/game/skin_format.h"
#include "shared/game/player_flags.h"

#include <cstdint>
#include <string>
#include <vector>

using namespace flix;

namespace {

constexpr int kFrameSize = 160;
constexpr std::uint32_t kFlowerNetId = 11;
constexpr Vec2 kFlowerAt{0.0, 0.0};

/// A skin that is one flat magenta disc covering the whole body -- a colour no
/// flower, face or ground ever paints, so a pixel of it at the centre of the
/// frame can only have come from the skin.
constexpr std::uint8_t kSkinR = 0xE0;
constexpr std::uint8_t kSkinG = 0x11;
constexpr std::uint8_t kSkinB = 0xCC;

CustomSkin magentaDiscSkin(const std::string& id) {
    SkinShape body;
    body.t = SkinShapeType::Circle;
    body.r = 25;
    body.fill = "#e011cc";

    CustomSkin skin;
    skin.id = id;
    skin.name = "test";
    skin.author = "tester";
    skin.shapes.push_back(body);
    return skin;
}

RemoteEntity flowerWearing(const std::string& skinId) {
    RemoteEntity flower;
    flower.netId = kFlowerNetId;
    flower.kind = net::EntityKind::Player;
    flower.position = kFlowerAt;
    flower.targetPosition = kFlowerAt;
    flower.needsSnap = false;
    flower.radius = playerRadiusForLevel(1);
    flower.level = 1;
    flower.equippedSkinId = skinId;
    return flower;
}

/// True when the middle of the frame is the skin's magenta.
bool skinPaintedTheBody(const std::vector<CustomSkin>* catalog, const std::string& wornId, std::uint8_t face = FaceNone, std::size_t* greenPixels = nullptr) {
    Canvas canvas = Canvas::createVirtual(kFrameSize, kFrameSize);
    WorldView view;
    view.setRealm(Realm::Overworld);
    auto flower=flowerWearing(wornId);flower.faceFlags=face;view.seedForTest(flower);

    WorldRenderer renderer;
    if (catalog != nullptr) renderer.setSkinCatalog(catalog);
    renderer.draw(canvas, view, testsupport::frameCamera(kFrameSize, kFlowerAt), kFlowerAt, 0.0);

    const std::vector<std::uint8_t> pixels = canvas.getImageData(0, 0, kFrameSize, kFrameSize);
    if(greenPixels){*greenPixels=0;for(std::size_t i=0;i+3<pixels.size();i+=4)if(std::abs(int(pixels[i])-0x83)<4&&std::abs(int(pixels[i+1])-0xb0)<4&&std::abs(int(pixels[i+2])-0x5d)<4)++*greenPixels;}
    const std::size_t centre =
        (static_cast<std::size_t>(kFrameSize / 2) * kFrameSize + kFrameSize / 2) * 4;
    if (centre + 2 >= pixels.size()) return false;
    // Exact: the disc is a flat fill and the frame's centre is well inside it,
    // so nothing is blended there.
    return pixels[centre] == kSkinR && pixels[centre + 1] == kSkinG && pixels[centre + 2] == kSkinB;
}

} // namespace

// ---------------------------------------------------------------------------

TEST(an_equipped_custom_skin_is_drawn_on_the_flower) {
    const std::vector<CustomSkin> catalog{magentaDiscSkin("sk_worn")};
    CHECK(skinPaintedTheBody(&catalog, "sk_worn"));
}

TEST(a_flower_wearing_no_skin_keeps_the_default_body) {
    const std::vector<CustomSkin> catalog{magentaDiscSkin("sk_worn")};
    CHECK(!skinPaintedTheBody(&catalog, ""));
}

TEST(a_skin_this_client_has_never_heard_of_falls_back_to_the_default_body) {
    // What a wearer of a skin taken down mid-session looks like: the id is
    // still on the wire, the catalog no longer holds it, and the flower has to
    // draw as a flower rather than as nothing at all.
    const std::vector<CustomSkin> catalog{magentaDiscSkin("sk_other")};
    CHECK(!skinPaintedTheBody(&catalog, "sk_worn"));
    CHECK(!skinPaintedTheBody(nullptr, "sk_worn"));
}

// ---------------------------------------------------------------------------
// End to end: the real server, the real wire, two real clients.
//
// The render tests above prove the painter draws what it is handed; these
// prove something is handed to it. The gap between the two was the whole bug
// -- the studio published and equipped a skin the server stored and nothing
// ever put it on a body.

namespace {

using flix::testsupport::connectClient;
using flix::testsupport::Harness;

/// `other`'s view of `me`'s flower, or null while it has not arrived.
const RemoteEntity* flowerOf(const NetClient& other, std::uint32_t netId) {
    const auto it = other.view().entities().find(netId);
    return it == other.view().entities().end() ? nullptr : &it->second;
}

void seedPublicSkin(const std::string& path, const char* author) {
    Database db;
    std::string error;
    if (!db.load(path, error)) return;
    auto skin = magentaDiscSkin("sk_test");
    skin.author = author;
    skin.published = true;
    db.rawTable("customSkins")[skin.id] = skinToJson(skin);
    db.markDirty();
    db.save();
}

bool joinAs(Harness& h, NetClient& client, const char* name) {
    if (!connectClient(h, client)) return false;
    client.requestRegister(name, "hunter2!");
    if (!h.stepUntil({&client}, [&] { return client.status() == NetClient::Status::LoggedIn; })) {
        return false;
    }
    client.joinGame(1280, 720);
    if (!h.stepUntil({&client}, [&] { return client.status() == NetClient::Status::Playing; })) {
        return false;
    }
    return h.stepUntil({&client}, [&] { return client.view().self().netId != 0; });
}

} // namespace

TEST(a_published_skin_is_worn_on_the_wearers_body_for_everyone) {
    // No bots: this test says "that flower over there is the other player".
    Harness h("skin-equip", [](const std::string& path) { seedPublicSkin(path, "skinner"); },
              flix::testsupport::dataDir(), 0);
    if (!h.ready) { CHECK(false); return; }

    NetClient author;
    NetClient watcher;
    CHECK(joinAs(h, author, "skinner"));
    CHECK(joinAs(h, watcher, "onlooker"));
    const std::uint32_t authorNetId = author.view().self().netId;

    // Both clients learn the same existing public catalog on login.
    CHECK(h.stepUntil({&author, &watcher}, [&] {
        return !author.skinCatalog().empty() && !watcher.skinCatalog().empty();
    }));
    const std::string id = author.skinCatalog().front().id;
    CHECK(!id.empty());

    author.equipSkin(id);
    CHECK(h.stepUntil({&author, &watcher}, [&] {
        const RemoteEntity* seen = flowerOf(watcher, authorNetId);
        return seen != nullptr && seen->equippedSkinId == id;
    }));
    // And on the author's own screen, not only on everyone else's.
    const RemoteEntity* own = flowerOf(author, authorNetId);
    CHECK(own != nullptr && own->equippedSkinId == id);
    CHECK(watcher.findSkin(id) != nullptr);

    // Taking it off travels the same way.
    author.equipSkin("");
    CHECK(h.stepUntil({&author, &watcher}, [&] {
        const RemoteEntity* seen = flowerOf(watcher, authorNetId);
        return seen != nullptr && seen->equippedSkinId.empty();
    }));
}

TEST(a_worn_skin_survives_a_respawn) {
    // The body is rebuilt from the account row when a player dies, so a skin
    // that lives only on the old entity comes back a plain flower.
    Harness h("skin-respawn", [](const std::string& path) { seedPublicSkin(path, "reborn"); },
              flix::testsupport::dataDir(), 0);
    if (!h.ready) { CHECK(false); return; }

    NetClient client;
    CHECK(joinAs(h, client, "reborn"));

    CHECK(h.stepUntil({&client}, [&] { return !client.skinCatalog().empty(); }));
    const std::string id = client.skinCatalog().front().id;
    client.equipSkin(id);
    CHECK(h.stepUntil({&client}, [&] {
        const RemoteEntity* own = flowerOf(client, client.view().self().netId);
        return own != nullptr && own->equippedSkinId == id;
    }));

    // Back to the menu and in again: a fresh body, built from the account.
    client.leaveGame();
    CHECK(h.stepUntil({&client}, [&] { return client.status() != NetClient::Status::Playing; }));
    client.joinGame(1280, 720);
    CHECK(h.stepUntil({&client}, [&] { return client.status() == NetClient::Status::Playing; }));
    CHECK(h.stepUntil({&client}, [&] {
        const RemoteEntity* own = flowerOf(client, client.view().self().netId);
        return own != nullptr && own->equippedSkinId == id;
    }));
}

TEST(public_builtin_skins_replace_custom_skins_and_survive_rejoining) {
    Harness h("builtin-skins", [](const std::string& path) { seedPublicSkin(path, "visitor"); },
              flix::testsupport::dataDir(), 0);
    if (!h.ready) { CHECK(false); return; }

    NetClient player;
    if (!joinAs(h, player, "visitor")) { CHECK(false); return; }
    if (!h.stepUntil({&player}, [&] { return !player.skinCatalog().empty(); })) {
        CHECK(false); return;
    }
    const std::string custom = player.skinCatalog().front().id;
    const auto isWearing = [&](std::uint32_t flags, const std::string& id) {
        return h.stepUntil({&player}, [&] {
            const RemoteEntity* own = flowerOf(player, player.view().self().netId);
            return own && own->renderFlags == flags && own->equippedSkinId == id &&
                player.profile().renderFlags == flags && player.equippedSkinId() == id;
        });
    };

    player.equipSkin(custom);
    CHECK(isWearing(PlayerRenderNone, custom));
    player.requestSkin(PlayerRenderGlitch);
    h.step(20, {&player});
    CHECK(isWearing(PlayerRenderNone, custom));

    player.requestSkin(PlayerRenderPumpkin);
    CHECK(isWearing(PlayerRenderPumpkin, ""));
    player.requestSkin(PlayerRenderRobot);
    CHECK(isWearing(PlayerRenderRobot, ""));

    player.leaveGame();
    CHECK(h.stepUntil({&player}, [&] { return player.status() != NetClient::Status::Playing; }));
    player.joinGame(1280, 720);
    CHECK(h.stepUntil({&player}, [&] { return player.status() == NetClient::Status::Playing; }));
    CHECK(isWearing(PlayerRenderRobot, ""));

    player.equipSkin(custom);
    CHECK(isWearing(PlayerRenderNone, custom));
    player.requestSkin(PlayerRenderNone);
    CHECK(isWearing(PlayerRenderNone, ""));
}

TEST(changing_skin_updates_both_live_split_bodies) {
    Harness h("split-skin", [](const std::string& path) { seedPublicSkin(path, "splitter"); },
              flix::testsupport::dataDir(), 0);
    NetClient player;
    if (!h.ready || !joinAs(h, player, "splitter")) { CHECK(false); return; }

    const auto index = content().petalIndex(kSplitterPetalId);
    if (index == kInvalidIndex || !h.server.grantAdmin(player.sessionToken())) { CHECK(false); return; }
    player.sendChat(std::string("/admin give splitter ") + kSplitterPetalId + " common 1");
    if (!h.stepUntil({&player}, [&] { return player.profile().stackCount(index, Rarity::Common) > 0; })) {
        CHECK(false); return;
    }
    player.setLoadoutSlot(0, index, Rarity::Common);
    World& world = h.server.world();
    const auto bothWear = [&](std::uint32_t flags, const std::string& id) {
        return h.stepUntil({&player}, [&] {
            int owned = 0;
            int wearing = 0;
            Query<PlayerTag, PlayerAccount, PlayerVisuals>{world}.each(
                [&](Entity, PlayerTag&, PlayerAccount& account, PlayerVisuals& visuals) {
                    if (account.username != "splitter") return;
                    ++owned;
                    if (visuals.renderFlags == flags && visuals.equippedSkinId == id) ++wearing;
                });
            return owned == 2 && wearing == 2;
        }, 25);
    };

    if (!bothWear(PlayerRenderNone, "")) { CHECK(false); return; }
    player.equipSkin("sk_test");
    CHECK(bothWear(PlayerRenderNone, "sk_test"));
    player.requestSkin(PlayerRenderPumpkin);
    CHECK(bothWear(PlayerRenderPumpkin, ""));
    player.requestSkin(PlayerRenderNone);
    CHECK(bothWear(PlayerRenderNone, ""));
}

TEST(feedback267_undead_green_overrides_custom_skin_then_skin_returns) {
 const std::vector<CustomSkin> catalog{magentaDiscSkin("feedback267")};std::size_t green=0;
 CHECK(skinPaintedTheBody(&catalog,"feedback267",FaceNone,&green));CHECK_EQ(green,0u);
 CHECK(!skinPaintedTheBody(&catalog,"feedback267",FaceUndead,&green));CHECK(green>200u);
 CHECK(skinPaintedTheBody(&catalog,"feedback267",FaceNone,&green));CHECK_EQ(green,0u);
}

#include "client/squad_portrait.h"
TEST(feedback9323_split_body_cross_map_skin_pixels) {
    const std::vector<CustomSkin> catalog{magentaDiscSkin("sk_worn")};
    SquadState::Member row;
    row.account="sample";row.netId=12;
    SelfState self;self.netId=11;self.splitNetId=12;
    auto pick=[&](bool streamed=false,bool split=true){return squadPortraitId(row,self,"sample",split,streamed);};
    WorldRenderer renderer;renderer.setSkinCatalog(&catalog);
    auto paint=[&](unsigned id,const std::string& skin){
        auto c=Canvas::createVirtual(96,96);
        auto e=flowerWearing(skin);e.netId=id;
        c.translate(48,48);renderer.drawFlowerBody(c,e,0);
        auto pixels=c.getImageData(0,0,96,96);
        int n=0;for(size_t i=0;i<pixels.size();i+=4)
            if(pixels[i]==kSkinR&&pixels[i+1]==kSkinG&&pixels[i+2]==kSkinB)++n;
        return n;
    };
    CHECK_EQ(pick(true),12u);CHECK_EQ(pick(false,false),12u);
    CHECK_EQ(pick(),11u);
    CHECK(paint(pick(),"sk_worn")>100);CHECK_EQ(paint(pick(),""),0);
    self.netId=12;self.splitNetId=11;row.netId=11;
    CHECK_EQ(pick(),12u);CHECK(paint(pick(),"sk_worn")>100);
    self.splitNetId=0;CHECK_EQ(pick(),12u);
    row.account="different";CHECK_EQ(pick(),11u);
    row.bot=true;row.account="sample";CHECK_EQ(pick(),11u);
}

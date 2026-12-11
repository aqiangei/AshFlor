#include "test.h"

#include "client/camera.h"
#include "client/render/world_renderer.h"
#include "client/ui/theme.h"
#include "client/world_view.h"
#include "shared/game/config.h"
#include "shared/net/protocol.h"
#include "render_rig.h"
#include "test_data.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// Who wears the name plate.
//
// A leech is one animal on one health pool, so it gets ONE bar: ten identical
// ones stacked less than a diameter apart is a wall of green over a mob whose
// health is a single number. This is a claim about pixels, so it is tested in
// pixels -- the plate is drawn by the world renderer and nothing else reports
// whether it went down.

using namespace flix;

namespace {

constexpr int kFrameSize = 320;
constexpr Vec2 kMobAt{1000.0, 1000.0};

const ContentRegistry& shipped() { return testsupport::shippedContent(); }

/// The camera every frame here is drawn through: on the mob, at zoom one.
Camera frameCamera() { return testsupport::frameCamera(kFrameSize, kMobAt); }

RemoteEntity mobOfType(const char* id, Rarity rarity = Rarity::Common) {
    RemoteEntity mob;
    mob.netId = 11;
    mob.kind = net::EntityKind::Mob;
    mob.position = kMobAt;
    mob.targetPosition = kMobAt;
    mob.needsSnap = false;
    mob.typeIndex = shipped().mobIndex(id);
    mob.rarity = rarity;
    // Half a bar, so the fill is unmistakably narrower than the plate behind
    // it and a full-health bar cannot be confused with the dark backing.
    mob.healthFraction = 0.5;
    // The common body at every tier: the narrowest a plate for this animal
    // gets, which is the case that has to fit.
    mob.radius = shipped().mobStats(mob.typeIndex, Rarity::Common).radius;
    return mob;
}

/// One frame holding a single mob of `id`, as RGBA.
std::vector<std::uint8_t> frameOf(const char* id, bool pet,
                                  const WorldRenderer::Options* options,
                                  Rarity rarity = Rarity::Common, double zoom = 1.0,
                                  net::EntityKind kind = net::EntityKind::Mob,
                                  Vec2 viewer = kMobAt, int viewportWidth = kFrameSize) {
    // The plate's lines are TEXT, and text needs the font the game ships.
    // Without it the renderer paints no line at all, and a check that a line
    // is absent would pass for the wrong reason.
    CHECK(testsupport::fontsReady());

    Canvas canvas = Canvas::createVirtual(kFrameSize, kFrameSize);
    WorldView view;
    view.setRealm(Realm::Overworld);
    RemoteEntity mob = mobOfType(id, rarity);
    mob.kind = kind;
    if (pet) mob.spawnFlags |= net::SpawnIsPet;
    view.seedForTest(mob);

    WorldRenderer renderer;
    renderer.setContent(&shipped());
    if (options != nullptr) renderer.options = *options;
    Camera camera = frameCamera();
    camera.loadoutZoom = zoom;
    camera.setViewport(viewportWidth, kFrameSize);
    camera.snapTo(kMobAt + Vec2{(viewportWidth - kFrameSize) / (2.0 * zoom), 0.0});
    renderer.draw(canvas, view, camera, viewer, 0.0);

    return canvas.getImageData(0, 0, kFrameSize, kFrameSize);
}

/// Pixels of exactly `color` in one frame holding a single mob of `id`.
int pixelsOf(std::uint32_t color, const char* id, bool pet = false,
             const WorldRenderer::Options* options = nullptr) {
    const std::vector<std::uint8_t> pixels = frameOf(id, pet, options);
    const std::uint8_t r = static_cast<std::uint8_t>((color >> 16) & 0xFF);
    const std::uint8_t g = static_cast<std::uint8_t>((color >> 8) & 0xFF);
    const std::uint8_t b = static_cast<std::uint8_t>(color & 0xFF);
    int found = 0;
    for (std::size_t i = 0; i + 2 < pixels.size(); i += 4) {
        // Exact: the fill is flat and the bar is wide enough that its middle
        // is nowhere near an antialiased edge.
        if (pixels[i] == r && pixels[i + 1] == g && pixels[i + 2] == b) ++found;
    }
    return found;
}

/// Pixels of health-bar green in one frame holding a single mob of `id`.
int healthBarPixels(const char* id) { return pixelsOf(ui::kHealth, id); }

TEST(hide_mob_health_bars_leaves_owned_and_other_summon_bars_visible) {
    WorldRenderer::Options options;
    CHECK(healthBarPixels("ladybug") > 0);
    const int summonBefore = pixelsOf(ui::kHealth, "ladybug", true);
    CHECK(summonBefore > 0);
    options.hideMobHealthBars = true;
    CHECK_EQ(pixelsOf(ui::kHealth, "ladybug", false, &options), 0);
    CHECK_EQ(pixelsOf(ui::kHealth, "ladybug", true, &options), summonBefore);
}

/// Pixels of `color` laid over the black ground at any real coverage. Text at
/// ten units is antialiased right through -- no pixel of a glyph is ever the
/// exact fill -- but over black every one of them is that fill scaled down,
/// so the HUE survives where the value does not.
int inkOf(std::uint32_t color, const char* id, bool pet = false,
          const WorldRenderer::Options* options = nullptr) {
    const std::vector<std::uint8_t> pixels = frameOf(id, pet, options);
    const double want[3] = {static_cast<double>((color >> 16) & 0xFF),
                            static_cast<double>((color >> 8) & 0xFF),
                            static_cast<double>(color & 0xFF)};
    const double peak = std::max(want[0], std::max(want[1], want[2]));
    const int brightest = want[0] == peak ? 0 : (want[1] == peak ? 1 : 2);
    int found = 0;
    for (std::size_t i = 0; i + 2 < pixels.size(); i += 4) {
        const double coverage = pixels[i + static_cast<std::size_t>(brightest)] / peak;
        // Faint edges are mostly the black outline and say little about hue.
        if (coverage < 0.4) continue;
        bool match = true;
        for (std::size_t c = 0; c < 3; ++c) {
            if (std::abs(pixels[i + c] - want[c] * coverage) > 12.0) match = false;
        }
        if (match) ++found;
    }
    return found;
}

/// Whether the row under a summon's bar reads as two words rather than one
/// smear: some run of at least three empty columns between its first and
/// last inked ones. Found by position rather than by colour, because the
/// uncommon tier is a yellow a few steps from "Summon"'s own. Both words are
/// outlined in black on a black ground, so any lit pixel is a glyph's fill,
/// and no letter of either word sits three columns from its neighbour.
bool tierRowSplits(const char* id, Rarity rarity) {
    const std::vector<std::uint8_t> pixels = frameOf(id, /*pet=*/true, nullptr, rarity);
    const auto at = [&](int x, int y) {
        return &pixels[(static_cast<std::size_t>(y) * kFrameSize + static_cast<std::size_t>(x)) * 4];
    };
    // The bar's bottom edge, off the one exact colour on the plate.
    const std::uint8_t health[3] = {static_cast<std::uint8_t>((ui::kHealth >> 16) & 0xFF),
                                    static_cast<std::uint8_t>((ui::kHealth >> 8) & 0xFF),
                                    static_cast<std::uint8_t>(ui::kHealth & 0xFF)};
    int barBottom = -1;
    for (int y = 0; y < kFrameSize; ++y) {
        for (int x = 0; x < kFrameSize; ++x) {
            const std::uint8_t* p = at(x, y);
            if (p[0] == health[0] && p[1] == health[1] && p[2] == health[2]) barBottom = y;
        }
    }
    CHECK(barBottom >= 0);
    if (barBottom < 0) return false;

    // The row right under the last full green one is the green's antialiased
    // lower edge, bright enough to read as ink the length of the fill, so the
    // scan starts one row lower. The track below that is too dark to count.
    std::vector<bool> inked(kFrameSize, false);
    for (int y = barBottom + 2; y < std::min(kFrameSize, barBottom + 21); ++y) {
        for (int x = 0; x < kFrameSize; ++x) {
            const std::uint8_t* p = at(x, y);
            if (std::max(p[0], std::max(p[1], p[2])) > 80) inked[static_cast<std::size_t>(x)] = true;
        }
    }
    int first = -1;
    int last = -1;
    for (int x = 0; x < kFrameSize; ++x) {
        if (!inked[static_cast<std::size_t>(x)]) continue;
        if (first < 0) first = x;
        last = x;
    }
    int run = 0;
    for (int x = first; x >= 0 && x <= last; ++x) {
        run = inked[static_cast<std::size_t>(x)] ? 0 : run + 1;
        if (run >= 3) return true;
    }
    return false;
}

} // namespace

// ---------------------------------------------------------------------------

TEST(equipped_trident_hitbox_stays_vertical_at_every_orbit_angle) {
    constexpr auto centre = kFrameSize / 2;
    for (double angle : {0.0, kPi / 2.0}) {
        RemoteEntity trident;
        trident.kind = net::EntityKind::Petal;
        trident.netId = 42;
        trident.typeIndex = shipped().petalIndex("void_trident");
        trident.rarity = Rarity::Common;
        trident.radius = 100;
        trident.position = trident.targetPosition = kMobAt;
        trident.angle = trident.targetAngle = angle;
        trident.needsSnap = false;
        WorldView view;
        view.seedForTest(trident);
        WorldRenderer renderer;
        renderer.setContent(&shipped());
        const Camera camera = frameCamera();
        for (bool show : {false, true}) {
            renderer.options.hitboxes = show;
            Canvas canvas = Canvas::createVirtual(kFrameSize, kFrameSize);
            renderer.draw(canvas, view, camera, kMobAt, 0.0);
            const auto rgba = canvas.getImageData(0, 0, kFrameSize, kFrameSize);
            const auto hasOutline = [&](int along, int across, bool blue) {
                const int dx = across;
                const int dy = along;
                const auto x = centre + static_cast<int>(std::round(dx * camera.zoom()));
                const auto y = centre + static_cast<int>(std::round(dy * camera.zoom()));
                for (int row = y - 1; row <= y + 1; ++row) {
                    for (int col = x - 1; col <= x + 1; ++col) {
                        const auto* pixel = &rgba[4 * (row * kFrameSize + col)];
                        if (blue ? pixel[0] < 100 && pixel[1] > 190 && pixel[2] > 220
                                 : pixel[0] > 200 && pixel[1] < 50 && pixel[2] < 50) return true;
                    }
                }
                return false;
            };
            CHECK_EQ(hasOutline(60, 10, false), show);
            CHECK_EQ(hasOutline(100, 0, false), show);
            CHECK(!hasOutline(0, 100, true));
            CHECK(!hasOutline(0, 30, false));
        }
    }
}

TEST(only_the_head_of_a_leech_wears_a_health_bar) {
    // The head carries the animal's plate...
    CHECK(healthBarPixels("leech") > 0);
    // ...and each of the nine bodies behind it carries none.
    CHECK_EQ(healthBarPixels("leech_body"), 0);

    // A centipede is the other family -- every bead is its own mob with its
    // own pool, so every bead states its own health.
    CHECK(healthBarPixels("centipede") > 0);
    CHECK(healthBarPixels("centipede_body") > 0);
}

namespace {

/// The plate's track colour, which nothing else in these frames is.
constexpr std::uint32_t kTrack = 0x222222u;

/// One frame holding a single mob of `id` at `health`, with the shipped
/// content on the view too, so the plate's chain-bead rule can see the mob.
std::vector<std::uint8_t> frameAtHealth(const char* id, double health) {
    CHECK(testsupport::fontsReady());
    Canvas canvas = Canvas::createVirtual(kFrameSize, kFrameSize);
    WorldView view;
    view.setRealm(Realm::Overworld);
    view.setContent(&shipped());
    RemoteEntity mob = mobOfType(id);
    mob.healthFraction = health;
    view.seedForTest(mob);
    WorldRenderer renderer;
    renderer.setContent(&shipped());
    renderer.draw(canvas, view, frameCamera(), kMobAt, 0.0);
    return canvas.getImageData(0, 0, kFrameSize, kFrameSize);
}

/// The rows holding at least one pixel of exactly `color`, top first.
std::vector<int> rowsOf(const std::vector<std::uint8_t>& pixels, std::uint32_t color) {
    std::vector<int> rows;
    for (int y = 0; y < kFrameSize; ++y) {
        for (int x = 0; x < kFrameSize; ++x) {
            const std::uint8_t* p =
                &pixels[(static_cast<std::size_t>(y) * kFrameSize + static_cast<std::size_t>(x)) * 4];
            if (p[0] == ((color >> 16) & 0xFF) && p[1] == ((color >> 8) & 0xFF) &&
                p[2] == (color & 0xFF)) {
                rows.push_back(y);
                break;
            }
        }
    }
    return rows;
}

} // namespace

TEST(a_centipede_bead_shows_its_bar_only_while_hurt) {
    // florr labels every mob but a chain's body bead: a head's plate shows at
    // full health, a bead's bar only once it is hurt.
    CHECK(!rowsOf(frameAtHealth("centipede", 1.0), kTrack).empty());
    CHECK(rowsOf(frameAtHealth("centipede_body", 1.0), kTrack).empty());
    CHECK(!rowsOf(frameAtHealth("centipede_body", 0.5), kTrack).empty());
}

TEST(a_mobs_bar_hangs_ten_units_under_its_hitbox) {
    // The track's top edge is ten units under the bottom of the collision
    // circle, so its first fully covered row is the one starting there.
    for (const char* id : {"ladybug", "baby_ant", "centipede"}) {
        const RemoteEntity mob = mobOfType(id);
        const double top = frameCamera().worldToScreen(kMobAt).y + mob.radius + 10.0;
        const std::vector<int> rows = rowsOf(frameAtHealth(id, 0.5), kTrack);
        CHECK(!rows.empty());
        if (rows.empty()) continue;
        // Half a row of slack above: a radius a hair over a whole number
        // leaves the row it starts in 99.9% covered, which reads as exact.
        CHECK(rows.front() > top - 0.5);
        CHECK(rows.front() < top + 1.0);
    }
}

TEST(high_rarity_wild_mob_bars_have_no_extra_text_over_the_fill) {
    for (Rarity rarity : {Rarity::Super, Rarity::Unique, Rarity::Apex}) {
        const auto wild = frameOf("ant_egg", false, nullptr, rarity);
        const auto summon = frameOf("ant_egg", true, nullptr, rarity);
        const auto rows = rowsOf(summon, kTrack);
        CHECK(!rows.empty());
        CHECK(!rowsOf(wild, ui::kHealth).empty());
        if (rows.empty()) continue;

        // The summon caption sits below the track. Only compare the centre of
        // the track itself, where a numeric overlay would change the pixels.
        for (int y = rows.front(); y <= rows.back(); ++y) {
            const auto first = (y * kFrameSize + kFrameSize / 2 - 20) * 4;
            const auto end = first + 40 * 4;
            CHECK(std::equal(wild.begin() + first, wild.begin() + end, summon.begin() + first));
        }
    }
}

TEST(a_high_rarity_plate_eases_in_at_the_viewport_even_after_snapshot_fade) {
    WorldView view;
    view.setRealm(Realm::Overworld);
    const auto mob = mobOfType("ant_egg", Rarity::Unique);
    view.seedForTest(mob);
    WorldRenderer renderer;
    renderer.setContent(&shipped());
    renderer.options.names = false;
    const auto bars = [&](double cameraOffset) {
        Canvas canvas = Canvas::createVirtual(kFrameSize, kFrameSize);
        Camera camera = frameCamera();
        camera.snapTo(kMobAt + Vec2{cameraOffset, 0.0});
        renderer.draw(canvas, view, camera, kMobAt, 15.0);
        return canvas.getImageData(0, 0, kFrameSize, kFrameSize);
    };
    const auto before = bars(-263.0);
    const auto entering = bars(-231.0);
    const auto inside = bars(-190.0);
    CHECK(before != entering);
    CHECK(rowsOf(entering, ui::kHealth).empty());
    CHECK(!rowsOf(inside, ui::kHealth).empty());
}

TEST(a_pets_summon_label_never_runs_into_its_tier) {
    // The shortest bars there are -- florr's 80 units at common, 90 at
    // uncommon -- under the two longest tier names a low egg hatches.
    // "Summon" and "Common" side by side are wider than either bar, so this
    // only holds because florr's row keeps "Summon" left of the middle and
    // starts the tier after it, past the bar's end if it has to.
    for (const char* id : {"spider", "ladybug"}) {
        for (const Rarity rarity : {Rarity::Common, Rarity::Uncommon}) {
            CHECK(tierRowSplits(id, rarity));
        }
    }
}

TEST(a_summoned_pet_says_so_under_its_bar) {
    // A pet is drawn as the very animal it was hatched from, so the plate is
    // the only thing on screen that tells it from the wild one beside it.
    CHECK(inkOf(kPetLabelColor, "ladybug", /*pet=*/true) > 0);
    // The wild ladybug carries no such line.
    CHECK_EQ(inkOf(kPetLabelColor, "ladybug"), 0);
    // And the pet still wears the ordinary bar the label captions.
    CHECK(pixelsOf(ui::kHealth, "ladybug", /*pet=*/true) > 0);

    // It captions the bar AND names the mob, so either half of the plate is
    // enough to keep it; only with both turned off does it go.
    WorldRenderer::Options barsOnly;
    barsOnly.names = false;
    CHECK(inkOf(kPetLabelColor, "ladybug", true, &barsOnly) > 0);
    WorldRenderer::Options namesOnly;
    namesOnly.healthBars = false;
    CHECK(inkOf(kPetLabelColor, "ladybug", true, &namesOnly) > 0);
    WorldRenderer::Options neither;
    neither.names = false;
    neither.healthBars = false;
    CHECK_EQ(inkOf(kPetLabelColor, "ladybug", true, &neither), 0);
}

TEST(a_far_camera_skips_mythic_and_lower_mob_plates_only) {
    WorldRenderer::Options hidden;
    hidden.healthBars = false;
    hidden.names = false;
    const auto plateIsVisible = [&](Rarity rarity, double zoom, bool pet = false,
                                    net::EntityKind kind = net::EntityKind::Mob) {
        return frameOf("ladybug", pet, nullptr, rarity, zoom, kind) !=
               frameOf("ladybug", pet, &hidden, rarity, zoom, kind);
    };
    CHECK(!plateIsVisible(Rarity::Common, 0.59));
    CHECK(!plateIsVisible(Rarity::Mythic, 0.59));
    CHECK(!plateIsVisible(Rarity::Mythic, 0.59, true));
    CHECK(plateIsVisible(Rarity::Mythic, 0.60));
    CHECK(plateIsVisible(Rarity::Ultra, 0.59));
    CHECK(plateIsVisible(Rarity::Common, 0.59, false, net::EntityKind::Npc));
}

TEST(extreme_view_width_hides_the_entire_mob_plate) {
    WorldRenderer::Options hidden;
    hidden.names = hidden.healthBars = false;
    const auto visible = [&](int width, bool pet, net::EntityKind kind) {
        const auto render = [&](const WorldRenderer::Options* options) {
            return frameOf("ladybug", pet, options, Rarity::Ultra, 0.125, kind, kMobAt, width);
        };
        return render(nullptr) != render(&hidden);
    };
    CHECK(visible(1799, false, net::EntityKind::Mob));
    CHECK(!visible(1800, false, net::EntityKind::Mob));
    CHECK(!visible(1801, true, net::EntityKind::Mob));
    CHECK(visible(1800, false, net::EntityKind::Npc));
}

TEST(subpixel_mob_bars_show_health_and_shield_at_antenna_range) {
    const auto render = [](double health, double shield, bool bars) {
        Canvas canvas = Canvas::createVirtual(kFrameSize, kFrameSize);
        WorldView view;
        view.setRealm(Realm::Overworld);
        view.setContent(&shipped());
        RemoteEntity mob = mobOfType("ladybug", Rarity::Ultra);
        mob.healthFraction = health;
        mob.shieldFraction = shield;
        view.seedForTest(mob);
        WorldRenderer renderer;
        renderer.setContent(&shipped());
        renderer.options.names = false;
        renderer.options.healthBars = bars;
        Camera camera = frameCamera();
        camera.loadoutZoom = 0.07;
        renderer.draw(canvas, view, camera, kMobAt, 0);
        return canvas.getImageData(0, 0, kFrameSize, kFrameSize);
    };
    const auto half = render(0.5, 0.0, true);
    CHECK(half != render(0.5, 0.0, false));
    CHECK(half != render(0.85, 0.0, true));
    CHECK(half != render(0.5, 0.5, true));
}

TEST(tiny_distant_mob_labels_keep_the_tier_and_respect_plate_settings) {
    const auto frame = [](const WorldRenderer::Options& options, bool far, bool pet = false) {
        const Vec2 viewer = far ? kMobAt + Vec2{1300, 0} : kMobAt;
        return frameOf("ladybug", pet, &options, Rarity::Ultra, 0.10, net::EntityKind::Mob, viewer);
    };
    WorldRenderer::Options off;
    off.names = false;
    off.healthBars = false;
    auto names = off;
    names.names = true;
    auto health = off;
    health.healthBars = true;
    CHECK(frame(names, true) != frame(off, true));
    CHECK(frame(names, true) != frame(names, false));
    CHECK(frame(health, true) == frame(health, false));
    CHECK(frame(names, true, true) == frame(names, false, true));
}

// ---------------------------------------------------------------------------
// Holes
// ---------------------------------------------------------------------------

TEST(an_ant_standing_on_its_hole_is_drawn_over_it) {
    // A hole goes down before every other mob, whichever of the two the entity
    // map happens to hand over first -- so both netId orders are tried. No
    // sprites: each body is then its tier's flat disc, and the centre pixel
    // says which of the two went down last.
    const auto centreOf = [](const std::vector<RemoteEntity>& mobs) {
        Canvas canvas = Canvas::createVirtual(kFrameSize, kFrameSize);
        WorldView view;
        view.setRealm(Realm::Overworld);
        for (const RemoteEntity& mob : mobs) view.seedForTest(mob);
        WorldRenderer renderer;
        renderer.setContent(&shipped());
        renderer.options.healthBars = false;
        renderer.options.names = false;
        renderer.draw(canvas, view, frameCamera(), kMobAt, 0.0);
        const std::vector<std::uint8_t> pixels = canvas.getImageData(0, 0, kFrameSize, kFrameSize);
        const std::size_t i = (static_cast<std::size_t>(kFrameSize / 2) * kFrameSize + kFrameSize / 2) * 4;
        return (std::uint32_t(pixels[i]) << 16) | (std::uint32_t(pixels[i + 1]) << 8) | pixels[i + 2];
    };

    RemoteEntity hole = mobOfType("ant_hole", Rarity::Common);
    RemoteEntity ant = mobOfType("baby_ant", Rarity::Rare);
    const std::uint32_t holeAlone = centreOf({hole});
    const std::uint32_t antAlone = centreOf({ant});
    CHECK(holeAlone != antAlone);

    for (const bool holeFirst : {true, false}) {
        hole.netId = holeFirst ? 1 : 2;
        ant.netId = holeFirst ? 2 : 1;
        CHECK_EQ(centreOf({hole, ant}), antAlone);
        CHECK_EQ(centreOf({ant, hole}), antAlone);
    }
}

TEST(remote_player_guild_uses_a_second_row_only_when_it_would_overlap_the_level) {
    CHECK(testsupport::fontsReady());
    const auto render = [](const char* guild, bool names = true) {
        WorldView view;
        RemoteEntity player;
        player.netId = 11;
        player.kind = net::EntityKind::Player;
        player.position = player.targetPosition = kMobAt;
        player.radius = kPlayerBaseRadius;
        player.needsSnap = false;
        player.level = 236;
        player.healthFraction = 1.0;
        player.guildName = guild;
        view.seedForTest(player);
        WorldRenderer renderer;
        renderer.options.names = names;
        renderer.options.healthBars = true;
        Canvas canvas = Canvas::createVirtual(kFrameSize, kFrameSize);
        renderer.draw(canvas, view, frameCamera(), kMobAt, 0.0);
        return canvas.getImageData(0, 0, kFrameSize, kFrameSize);
    };
    const auto changedRows = [](const auto& a, const auto& b) {
        int first = kFrameSize;
        int last = -1;
        for (int y = 0; y < kFrameSize; ++y) {
            const auto row = y * kFrameSize * 4;
            if (std::equal(a.begin() + row, a.begin() + row + kFrameSize * 4, b.begin() + row))
                continue;
            first = std::min(first, y);
            last = y;
        }
        return std::pair{first, last};
    };
    const auto levelOnly = render("");
    const auto neither = render("", false);
    const auto [levelTop, levelBottom] = changedRows(levelOnly, neither);
    const auto [shortTop, shortBottom] = changedRows(render("A"), levelOnly);
    const auto [longTop, longBottom] = changedRows(render("12345"), levelOnly);
    const auto [guildOnlyTop, guildOnlyBottom] = changedRows(render("1234567890", false), neither);
    CHECK(levelTop <= levelBottom);
    CHECK(shortTop <= levelBottom && shortBottom >= levelTop);
    CHECK(longTop > levelBottom && longTop <= longBottom);
    CHECK(guildOnlyTop <= levelBottom && guildOnlyBottom >= levelTop);
}

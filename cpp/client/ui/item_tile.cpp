#include "client/ui/egg_preview.h"
#include "client/ui/item_tile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

#include "client/render/art_cache.h"
#include "client/ui/content_i18n.h"
#include "client/ui/draw.h"
#include "client/ui/menu_widgets.h"
#include "client/ui/text.h"
#include "client/ui/text_select.h"
#include "shared/game/components.h"
#include "shared/game/config.h"

namespace flix::ui {

namespace {

/// The plate: a 60x60 rounded rect in the darker shade with a SHARP 50x50 of
/// the rarity colour inside it. Two fills rather than a stroke, so the visible
/// border is a full 5 design units instead of the 2.5 a centred stroke leaves.
constexpr double kPlateSide = 60.0;
constexpr double kPlateRadius = 3.0;
constexpr double kFaceSide = 50.0;

/// The drop's backdrop, after gardn's render_drop -- which sets it 3 units
/// proud of the plate at a quarter black -- here 4 units proud on every side,
/// at 15% black.
constexpr double kShadowSide = 68.0;
constexpr double kShadowRadius = 4.0;
constexpr double kShadowAlpha = 0.15;

constexpr double kNameSize = 12.0;
/// Where the name's middle sits, measured from the RISEN origin the icon is
/// drawn about -- gardn writes it at `translate(0, 20)` on top of the
/// `translate(0, -5)` that lifted the icon, so it lands at +15 in the cell.
/// Reading that 20 as an absolute baseline is what had this game's names five
/// units low, crowding the plate's bottom edge.
constexpr double kNameBaseline = 20.0 - kItemTileIconRise;
/// The plate's border: the 5 units of darker shade left showing around the
/// face, on each side.
constexpr double kPlateBorder = (kPlateSide - kFaceSide) * 0.5;

/// The live counter's pill. It IS the border -- the same colour, centred on
/// the border's own mid-line, so the top edge swells into a capsule around the
/// number instead of carrying a badge on top of it. Half of it therefore falls
/// outside the plate, which is what makes the swell read as a swell.
///
/// The width floats with the number, between a minimum that keeps "0" a pill
/// rather than a dot and a maximum that keeps a four-figure reading inside the
/// plate.
constexpr double kCounterSize = 11.0;
constexpr double kCounterHeight = 15.0;
constexpr double kCounterPadX = 5.0;
constexpr double kCounterMinWidth = 19.0;
constexpr double kCounterMaxWidth = 46.0;
constexpr double kCounterCentreY = -kPlateSide * 0.5 + kPlateBorder * 0.5;
/// The stack count, top-right, tilted as the reference shot draws it. A count
/// lying flat on a square plate reads as part of the artwork; the tilt is what
/// makes it a sticker on the tile instead.
constexpr double kBadgeSize = 16.0;
constexpr double kBadgeTiltRadians = -14.0 * kPi / 180.0;
/// The corner it hangs off, in the design cell. The plate's own corner rather
/// than the face's: the tilt swings the text's right end a couple of units
/// past the anchor, which lands it flush with the plate's edge.
constexpr double kBadgeAnchorX = 26.0;
constexpr double kBadgeAnchorY = -26.0;
/// A centred badge, measured off the reference's oracle labels: its MIDDLE sits
/// here, nine units in from the plate's right edge and seven below its top,
/// whatever the label's length -- and it tilts the other way from a count,
/// running down to the right, as those labels do.
constexpr double kBadgeCentreX = 20.5;
constexpr double kBadgeCentreY = -23.0;
constexpr double kBadgeCentredTiltRadians = 23.0 * kPi / 180.0;

constexpr double kHoverAlpha = 0.15;
constexpr double kDisabledAlpha = 0.6;
constexpr std::uint32_t kDisabledFill = 0x3A3A3Au;
/// The greyed tile: the reference's own two greys, face and rim. The petal on
/// it is drawn in its own colours -- only the plate goes grey.
constexpr std::uint32_t kGreyedFace = 0x777777u;
constexpr std::uint32_t kGreyedRim = 0x606060u;

/// The wedge is swept from a 90-unit radius so its straight edges leave the
/// plate rather than ending inside it; the clip is what makes it a corner.
constexpr double kReloadRadius = 90.0;
constexpr double kReloadAlpha = 0.25;

/// The ring a cluster is spaced on when the petal names no `clump_radius` of
/// its own: gardn's `draw_static_petal` default.
constexpr double kClusterRing = 10.0;

/// How far out a cluster's icons sit for a petal gardn does not have, in that
/// petal's radii: just under one, so neighbours overlap slightly rather than
/// only touching outlines.
constexpr double kClusterRingPerRadius = 0.8;

/// gardn's `radius` past which it shrinks a petal to fit its plate, and the
/// radius it shrinks it to. `draw_loadout_background` does this as
/// `if (data.radius > 20) ctx.scale(20 / data.radius)` -- so it is the PETAL's
/// own radius that decides, and the whole cluster that shrinks, ring included.
constexpr double kGardnShrinkAbove = 20.0;

/// What gardn actually DRAWS for every petal both games have.
///
/// `drawn` is the width of the picture `draw_static_petal_single` puts on the
/// canvas -- outline included -- measured off ~/gardn's own Petal.cc by
/// running it against a Renderer that records a bounding box instead of
/// painting. It is not `radius`: gardn strokes almost every petal with a
/// three-unit line and lets plenty of them run well past their radius, so a
/// leaf is 38 units across on a radius of 10 and a bone 45 on a radius of 12.
/// Sizing an icon by radius drew those at half of gardn's, which is what made
/// this game's bar read as a row of specks.
///
/// `radius` is gardn's PETAL_DATA radius, and it is here only for the shrink
/// rule above -- moon and cutter are the two petals it fires for.
/// `clump` is gardn's `clump_radius`, 0 for "use kClusterRing".
///
/// All three are rarity-invariant in gardn: it calls radius a tactical knob,
/// not a power knob. A petal gardn does not have -- every egg past the ant's,
/// and this game's own additions -- is not in here and falls back to basic's
/// size, or to its own `visual_scale` (see clusterShape). Add a row when gardn
/// grows one, or florr has the petal to measure, never to hand-tune an icon:
/// this is a port, not a taste.
struct GardnIcon {
    const char* id;
    double drawn;   ///< the picture's width in gardn units, outline included
    double radius;  ///< gardn's PETAL_DATA radius, for the shrink rule
    double clump;   ///< gardn's clump_radius; 0 means kClusterRing
    double tilt;    ///< gardn's `icon_angle`, radians, applied to each icon
    /// How much of ITS OWN viewBox this game's artwork actually covers.
    ///
    /// A sprite is fitted to the box it is asked for, so a document whose
    /// viewBox is padded -- bone covers two thirds of its own, dandelion
    /// four fifths because its box is kept symmetric about
    /// the stalk's pivot -- draws that much under the size asked for. The
    /// diameter is divided by this so what lands on the plate is `drawn`.
    /// 1 for the petals whose box already hugs their picture.
    ///
    /// Measured by rasterising each document at 512px in a browser and
    /// taking the alpha bounding box, which is the same fit the sprite cache
    /// applies.
    double box;
};
constexpr GardnIcon kGardnIcon[] = {
    {"dust",              12,    7,  9,       0,     1},
    {"antennae",           33, 12.5,  0,       0,     1},
    {"basic",              23,   10,  0,       0,     1},
    {"bone",             38.5,   12,  0,       1, 0.664},   // art fills 66% of its box
    {"bubble",             27,   12,  0,       0,     1},
    {"cactus",           33.5,   15,  0,       0, 0.824},   // art fills 82% of its box
    {"poison_cactus",           33.5,   15,  0,       0, 0.824},   // art fills 82% of its box
    {"corn",               32,   16,  0,     0.5, 0.965},   // art fills 96% of its box
    {"cutter",             70,   40,  0,       0, 0.875},   // shrinks 20/40; fills 88% of its box
    {"dahlia",             17,    7, 10,       0,     1},
    {"dandelion",          31,   10,  0,       1, 0.795},   // art fills 80% of its box
    {"egg",                28, 12.5,  0,       0, 0.938},   // art fills 94% of its box
    {"faster",             17,    7,  0,       0,     1},
    // rysteria_gardn's kPoisonPeas: peas' radius, clump and drawing, recoloured.
    {"grapes",             17,    7,  8,       0,     1},
    {"heaviest",           35,   12,  0,       0,     1},
    {"honey",              25,   11,  0,       0,     1},
    {"iris",               17,    7,  0,       0,     1},
    {"leaf",            38.25,   10,  0,   -0.40,     1},   // Florr card: stem at lower left, tip at upper right.
    {"light",             17,    7,  0,       0,     1},
    {"lightning",          21,   10,  0,       1,     1},
    {"lotus",            26.5,   12,  0,     0.1,     1},
    {"magnet",           42.5,   12,  0,       0,     1},
    {"missile",            27,   10,  0,       1,     1},
    // The recorder that measured these does not clip, and gardn clips the
    // moon's craters to its disc: 126 was the craters spilling past it. What
    // shows is the disc and the outer half of its 5-unit outline, 105. The
    // painter draws that outline OUTSIDE the radius it is handed, so its art
    // covers 105% of the box.
    {"moon",              105,   50,  0,       0,  1.05},   // shrinks 20/50
    {"observer",           35, 12.5,  0,       0,     1},
    {"peas",               17,    7,  8,       0,     1},
    {"pincer",             23,   10,  0,     0.7,     1},
    {"pollen",             17,    7,  0,       0,     1},
    {"powder",           15.5,   10,  0,       0, 0.727},   // art fills 73% of its box
    {"rice",               25,   13,  0,       0,     1},
    {"rock",             29.5,   12,  0,       0, 0.986},   // art fills 99% of its box
    {"rose",               23,   10,  0,       0,     1},
    {"salt",            25.75,   10,  0,       0,  0.99},   // art fills 99% of its box
    {"sand",               17,    7, 10,       0, 0.852},   // art fills 85% of its box
    {"shell",              31,   10,  0,       0, 0.973},   // art fills 97% of its box
    {"soil",               24,   10,  0,       0, 0.984},   // art fills 98% of its box
    {"sponge",           34.5,   12,  0,       1, 0.983},   // art fills 98% of its box
    {"square",           23.5,   15,  0,  1.7854, 0.969},   // art fills 97% of its box
    {"starfish",           26,    8,  0,       -1, 0.797},   // art fills 80% of its box
    {"stick",              27,   15,  0,       0,     1},
    {"mysterious_stick",   27,   15,  0,       0,     1},
    {"stinger",          15.5,    7,  0,       0,     1},
    {"blood_stinger",    15.5,    7,  0,       0,     1},
    {"magic_blood_stinger", 15.5, 7,  0,       0,     1},
    // gardn's drawing of this one hard-codes `ctx.scale(0.5)` and ignores the
    // radius, so its picture is a 10.75-unit speck -- the one place the
    // measurement does not transfer. Sized from the radius like every other
    // petal instead: 2r plus its 1.5 outline.
    {"third_eye",        26.5,   20,  0,       0,     1},
    {"uranium",            21,   10,  0,       0,     1},
    {"web",                24,   10,  0,       0, 0.957},   // art fills 96% of its box
    {"wing",               33,   10,  0,       1,     1},
    {"yggdrasil",        26.5,   12,  0,   -1.36, 0.932},   // art fills 93% of its box
    {"yin_yang",           23,   10,  0,       0, 0.926},   // art fills 93% of its box
    {"yucca",              31,   10,  0,      -1, 0.969},   // art fills 97% of its box
    {"fang",              31,   10,  0,   -2.20, 0.969},   // The restored source lies horizontally.
    {"coral",              31,   10,  0,      1, 0.969},   // art fills 97% of its box
    {"golden_leaf",            38.25,   10,  0,      -1,     1},
    {"coin",              31,   10,  0,       0.2,     1},
    {"wax",              33,   10,  0,       -0.1,     1},
    {"talisman",              26.5,   10,  0,       1,     0.969},
    {"mimic",           33, 12.5,  0,       0,     1},
    {"ram",              31,   10,  0,      -1, 0.969},
    {"cursor",              33,   10,  0,       0,     1},
    {"computer_chip",              33,   10,  0,       0,     1},
    {"sawblade",              41.5,   10,  0,       0.2,     1},
    {"c++",              31,   10,  0,       0,     1},
    // Not gardn's: florr's own clover (~/florr_images/petal_svg/clover.svg),
    // which draws 26.2 across where florr's basic draws gardn's 23 -- the two
    // games share their units. Radius from our size 1.
    {"clover",           26.2,   10,  0,       0, 0.875},   // art fills 88% of its box
    // Not gardn's: the square's radius and outline (0.15 r) on a pentagon, so
    // the two shapes sit on a plate at one scale.
    {"pentagon",        30.78,   15,  0,       1, 0.954},   // art fills 95% of its box
};

/// What gardn draws basic at, per unit of `size`: the picture a petal on the
/// fallback is fitted to when it authors no `visual_scale` of its own.
constexpr double gardnDrawn(std::string_view id) {
    for (const GardnIcon& row : kGardnIcon) {
        if (id == row.id) return row.drawn;
    }
    return 0.0;
}
constexpr double kFallbackDrawn = gardnDrawn("basic");
static_assert(kFallbackDrawn > 0.0, "kGardnIcon lost its basic row");

/// How one petal is laid out inside a tile, in design units.
struct ClusterShape {
    double diameter = 0;  ///< one icon
    double ring = 0;      ///< how far each icon of a stack sits off centre
    double shrink = 1;    ///< gardn's oversize clamp, applied to both
    /// gardn's `icon_angle`: a fixed tilt each icon is turned by, on top of
    /// whichever way round the ring it sits. Many petals carry one -- a leaf
    /// lies back, a square stands on its corner, yggdrasil is upside down --
    /// and without it they read as the same shapes lying flat.
    double tilt = 0;
    bool keepFanPose = false;
};

// Veil's new art is already centred and upright on a 40-unit square.
// The generator marks this collection explicitly. Layout must not depend
// on a particular stroke width or on other artists using the same viewBox.
bool veilCard(std::uint16_t index) {
    if (index >= content().petalCount()) return false;
    const auto root = std::string_view(content().petal(index).image).substr(0, 160);
    return root.find(R"(data-card="veil")") != std::string_view::npos;
}

double fallbackIconTilt(std::string_view id) {
    if (id == "carrot") return kPi * .25;
    if (id == "compass") return -kPi / 3.0;
    if (id == "laser") return -kPi / 9.0;
    if (id == "pumpkin_seed") return -kPi * .5;
    return 0.0;
}

/// gardn's own numbers where gardn has the petal, and this game's fallback
/// where it does not.
///
/// The id lookup is resolved once into a table indexed by petal index: the
/// content registry is loaded before anything draws and never reloaded, and a
/// panel of sixty tiles would otherwise run sixty string scans a frame.
///
/// `visual_scale` sizes the FALLBACK only. It is this game's way of saying
/// "the reference draws this one much bigger than its radius" -- root is
/// authored at 1.87 for exactly that reason, basil at florr's 42 / 26 -- and
/// for a petal that is in the table above, that statement is already the
/// measurement. Such a scale states the size of the whole box, padding and
/// all, so it is taken as written.
///
/// A fallback petal that authors none is drawn as large as basic: its
/// picture, not its box, is basic's width per unit of `size`. Fitting the box
/// instead drew every padded document smaller than basic by its padding --
/// splitter at 0.77 of it. `sprites` measures that padding; without one the
/// art is taken to fill its box.
ClusterShape clusterShape(const SpriteCache* sprites, std::uint16_t petalIndex, double sizeStat,
                          int count) {
    if (veilCard(petalIndex) && content().petal(petalIndex).id != "magic_blood_stinger") {
        // World-only magic enlargement and legacy sprite angles must not
        // push the new silhouettes onto the rim or the name below them.
        ClusterShape card;
        card.diameter = 34.0;
        card.ring = count > 1 ? kClusterRing : 0.0;
        card.keepFanPose = true;
        return card;
    }
    static const std::vector<const GardnIcon*> byIndex = [] {
        std::vector<const GardnIcon*> out(content().petalCount(), nullptr);
        for (std::uint16_t i = 0; i < content().petalCount(); ++i) {
            const std::string& id = content().petal(i).id;
            for (const GardnIcon& row : kGardnIcon) {
                if (id == row.id) {
                    out[i] = &row;
                    break;
                }
            }
        }
        // Recolours share layout measurements. A different source sprite can
        // override its card rotation independently below.
        for (std::uint16_t i = 0; i < content().petalCount(); ++i) {
            if (out[i] != nullptr) continue;
            const std::uint16_t base = content().magicSourceOf(i);
            if (base != kInvalidIndex && base < out.size()) out[i] = out[base];
        }
        return out;
    }();

    ClusterShape out;
    const GardnIcon* gardn = petalIndex < byIndex.size() ? byIndex[petalIndex] : nullptr;
    // Angles relative to the shipped sprite, measured against the original
    // single-petal card. Some magic sprites are already drawn in card pose.
    struct SpritePose { std::string_view id; double degrees; };
    static constexpr SpritePose spritePoses[] = {
        {"magic_missile", -54}, {"rubber", 27}, {"triangle", -65},
    };
    static const auto byArtwork = [] {
        std::vector<const SpritePose*> poses(content().petalCount(), nullptr);
        for (std::uint16_t i = 0; i < poses.size(); ++i) {
            for (const auto& pose : spritePoses) {
                if (content().petal(i).id == pose.id) poses[i] = &pose;
            }
        }
        return poses;
    }();
    if (gardn != nullptr) {
        out.diameter = gardn->drawn / (gardn->box > 0 ? gardn->box : 1.0);
        out.ring = count > 1 ? (gardn->clump > 0 ? gardn->clump : kClusterRing) : 0.0;
        const auto* pose = byArtwork[petalIndex];
        out.tilt = pose ? pose->degrees * kPi / 180.0 : gardn->tilt;
        const std::string_view artId = gardn->id;
        out.keepFanPose = pose || artId == "stick" || artId == "mysterious_stick" || artId == "rice";
        if (gardn->radius > kGardnShrinkAbove) out.shrink = kGardnShrinkAbove / gardn->radius;
        return out;
    }
    // Zero (or an absent field) means "unscaled" rather than "invisible",
    // exactly as the world renderer's petalArtScale() reads it.
    double scale =
        petalIndex < content().petalCount() ? content().petal(petalIndex).visualScale : 0.0;
    // Magic variants with the standard world-art boost use their base card scale.
    const auto base = content().magicSourceOf(petalIndex);
    if (base != kInvalidIndex) {
        const double configuredBaseScale = content().petal(base).visualScale;
        const double baseCardScale = configuredBaseScale > 0.0 ? configuredBaseScale : 1.0;
        if (std::abs(scale - baseCardScale * 2.5) < 1e-6) scale = configuredBaseScale;
    }
    const double size = sizeStat > 0 ? sizeStat : 1.0;
    const double radius = kPetalIconSize * 0.5 * size;
    if (scale > 0 && scale != 1.0) {
        out.diameter = radius * 2.0 * scale;
    } else {
        const double coverage = sprites != nullptr ? sprites->petalCoverage(petalIndex) : 1.0;
        out.diameter = kFallbackDrawn * size / (coverage > 0 ? coverage : 1.0);
    }
    // Kept to the petal's size rather than gardn's fixed ring, because this
    // game authors petal size per petal: a fixed ring would leave a large
    // petal's cluster fused into a blob and a small one's scattered. And the
    // radius is taken BEFORE visual_scale, which grows each icon and not the
    // ring: a ring grown with it set the oranges -- whose fruit covers barely
    // three fifths of its box -- so far apart they fell off the plate.
    out.ring = count > 1 ? radius * kClusterRingPerRadius : 0.0;
    static const std::vector<double> fallbackTilts = [] {
        std::vector<double> poses(content().petalCount());
        for (std::uint16_t i = 0; i < content().petalCount(); ++i) {
            poses[i] = fallbackIconTilt(content().petal(i).id);
        }
        return poses;
    }();
    if (petalIndex < fallbackTilts.size()) out.tilt = fallbackTilts[petalIndex];
    if (petalIndex < byArtwork.size() && byArtwork[petalIndex]) {
        out.tilt = byArtwork[petalIndex]->degrees * kPi / 180.0;
        out.keepFanPose = true;
    }
    return out;
}

/// gardn's smootherstep on the remaining fraction: the sweep eases in and out
/// instead of ticking round at a constant rate.
double smootherStep(double t) {
    return t * t * t * (t * (6.0 * t - 15.0) + 10.0);
}

// A translucent bevel keeps the rarity colour visible through the magic rim.
// The light comes from above the tile, just like the highlight on its face.
constexpr double kMagicPlateRadius = 6.3;

void paintMagicRim(Canvas& canvas) {
    canvas.beginPath();
    canvas.roundRect(-27.5f, -27.5f, 55, 55, 3.8f);
    canvas.setLineWidth(5.0f);
    setStroke(canvas, 0x33507Au, 0.49);
    canvas.stroke();

    canvas.beginPath();
    canvas.roundRect(-25.3f, -25.3f, 50.6f, 50.6f, 1.6f);
    canvas.setLineWidth(1.2f);
    setStroke(canvas, 0x101B43u, 0.26);
    canvas.stroke();

    // Reflected light on the lip fades into the sides as the curve turns.
    canvas.beginPath();
    canvas.moveTo(-28.5f, 10);
    canvas.lineTo(-28.5f, -23);
    canvas.quadraticCurveTo(-28.5f, -28.5f, -23, -28.5f);
    canvas.lineTo(23, -28.5f);
    canvas.quadraticCurveTo(28.5f, -28.5f, 28.5f, -23);
    canvas.lineTo(28.5f, -7);
    canvas.lineTo(27.5f, -23);
    canvas.quadraticCurveTo(27.5f, -27, 23, -27);
    canvas.quadraticCurveTo(6, -27.9f, -23, -26.6f);
    canvas.quadraticCurveTo(-27, -27, -27, -23);
    canvas.closePath();
    setFill(canvas, 0xC4F9FFu, 0.52);
    canvas.fill();

    canvas.beginPath();
    canvas.moveTo(-28, -18);
    canvas.quadraticCurveTo(-28.6f, -28.6f, -22, -28);
    canvas.lineTo(-10, -28);
    canvas.lineTo(-22, -26.6f);
    canvas.quadraticCurveTo(-27, -26.8f, -28, -18);
    setFill(canvas, 0xE4FCFFu, 0.69);
    canvas.fill();

    canvas.beginPath();
    canvas.moveTo(-28.5f, 14);
    canvas.lineTo(-28.5f, 23);
    canvas.quadraticCurveTo(-28.5f, 28.5f, -23, 28.5f);
    canvas.lineTo(23, 28.5f);
    canvas.quadraticCurveTo(28.5f, 28.5f, 28.5f, 23);
    canvas.lineTo(28.5f, 0);
    canvas.lineTo(27, 23);
    canvas.quadraticCurveTo(27, 27, 23, 27);
    canvas.lineTo(-23, 27);
    canvas.quadraticCurveTo(-27.5f, 27, -27.5f, 23);
    canvas.closePath();
    setFill(canvas, 0x151836u, 0.24);
    canvas.fill();
}

void drawMagicRim(Canvas& canvas, bool greyed) {
    // One transparent overlay for every rarity and slot size. Preserve the
    // caller's alpha during drags and fades.
    static const Canvas rim = [] {
        Canvas layer = Canvas::createVirtual(180, 180);
        if (layer.canDraw()) {
            layer.translate(90, 90);
            layer.scale(3, 3);
            paintMagicRim(layer);
        }
        return layer;
    }();
    if (greyed) {
        canvas.save();
        canvas.setGlobalAlpha(canvas.globalAlpha() * 0.45f);
    }
    if (rim.canDraw()) canvas.drawCanvas(rim, -30, -30, 60, 60);
    else paintMagicRim(canvas);
    if (greyed) canvas.restore();
}

} // namespace

// Project each face and pip through the same rotating cube.
void drawRollingDice(Canvas& canvas, int front, double seconds, double diameter) {
    struct V { double x,y,z; };
    // A short roll followed by a readable hold. Full turns end at the same
    // front face, so the settled art shows the actual counter, not a random pip.
    const double phase = std::fmod(std::max(0.0, seconds), 1.6);
    const double progress = std::min(phase / 1.1, 1.0);
    const double turn = smootherStep(progress);
    const double yaw = -.28 + kTau * 3 * turn;
    const double pitch = .30 + kTau * 2 * turn;
    const double roll = .08 + .16 * std::sin(kTau * turn);
    const double sy = std::sin(yaw), cy = std::cos(yaw);
    const double sp = std::sin(pitch), cp = std::cos(pitch);
    const double sr = std::sin(roll), cr = std::cos(roll);
    const auto rotate=[&](V p){
        V a{p.x,p.y*cp-p.z*sp,p.y*sp+p.z*cp};
        V b{a.x*cy+a.z*sy,a.y,-a.x*sy+a.z*cy};
        return V{b.x*cr-b.y*sr,b.x*sr+b.y*cr,b.z};
    };
    const auto project=[&](V p){p=rotate(p);double k=diameter*.25*4/(4-p.z);return Vec2{p.x*k,p.y*k};};
    struct Face { V a,b,c,d,normal; int value; double depth; };
    int side=1;while(side==front||side==7-front)++side;
    int top=1;while(top==front||top==7-front||top==side||top==7-side)++top;
    std::array<Face,6> faces{{
      {{-1,-1,1},{1,-1,1},{1,1,1},{-1,1,1},{0,0,1},front,0},
      {{1,-1,-1},{-1,-1,-1},{-1,1,-1},{1,1,-1},{0,0,-1},7-front,0},
      {{1,-1,1},{1,-1,-1},{1,1,-1},{1,1,1},{1,0,0},side,0},
      {{-1,-1,-1},{-1,-1,1},{-1,1,1},{-1,1,-1},{-1,0,0},7-side,0},
      {{-1,1,1},{1,1,1},{1,1,-1},{-1,1,-1},{0,1,0},top,0},
      {{-1,-1,-1},{1,-1,-1},{1,-1,1},{-1,-1,1},{0,-1,0},7-top,0}
    }};
    for(auto& f:faces)f.depth=rotate(f.normal).z;
    std::sort(faces.begin(),faces.end(),[](const Face& a,const Face& b){return a.depth<b.depth;});
    for(const auto& f:faces){
        if(f.depth<=0)continue;
        const auto n=rotate(f.normal);const int shade=static_cast<int>(205+std::clamp(n.z*.5-n.y*.2,0.0,1.0)*50);
        setFill(canvas,static_cast<std::uint32_t>((shade<<16)|(shade<<8)|shade));setStroke(canvas,0x7E858Bu);canvas.setLineWidth(std::clamp(diameter * .06, .55, 1.8));canvas.setLineJoin("round");
        const std::array<Vec2,4> corners{{project(f.a),project(f.b),project(f.c),project(f.d)}};
        const auto toward=[](Vec2 a,Vec2 b){return Vec2{a.x+(b.x-a.x)*.14,a.y+(b.y-a.y)*.14};};
        canvas.beginPath();
        auto start=toward(corners[0],corners[3]);canvas.moveTo(start.x,start.y);
        for(int i=0;i<4;++i){const auto c=corners[i];auto after=toward(c,corners[(i+1)%4]);
            canvas.quadraticCurveTo(c.x,c.y,after.x,after.y);
            auto before=toward(corners[(i+1)%4],c);canvas.lineTo(before.x,before.y);}
        canvas.closePath();canvas.fill();canvas.stroke();
        canvas.beginPath();
        constexpr double diagonal = .046;
        constexpr std::array<Vec2, 8> pip{{{.065,0},{diagonal,diagonal},{0,.065},{-diagonal,diagonal},
            {-.065,0},{-diagonal,-diagonal},{0,-.065},{diagonal,-diagonal}}};
        const auto dot = [&](double u, double v) {
            for (std::size_t i = 0; i < pip.size(); ++i) {
                const double du = u + pip[i].x;
                const double dv = v + pip[i].y;
                const Vec2 point = project({f.a.x+(f.b.x-f.a.x)*du+(f.d.x-f.a.x)*dv,
                    f.a.y+(f.b.y-f.a.y)*du+(f.d.y-f.a.y)*dv,
                    f.a.z+(f.b.z-f.a.z)*du+(f.d.z-f.a.z)*dv});
                if (i == 0) canvas.moveTo(point.x, point.y);
                else canvas.lineTo(point.x, point.y);
            }
            canvas.closePath();
        };
        if(f.value%2)dot(.5,.5);if(f.value>=2){dot(.25,.25);dot(.75,.75);}if(f.value>=4){dot(.75,.25);dot(.25,.75);}if(f.value==6){dot(.25,.5);dot(.75,.5);}
        setFill(canvas,0x303942u);canvas.fill();
    }
}

namespace {

/// See setViewerSkills.
const SkillSet* viewerSkills = nullptr;

} // namespace

void setViewerSkills(const SkillSet* skills) { viewerSkills = skills; }

PetalIconMetric petalIconMetric(std::uint16_t petalIndex, double sizeStat,
                                const SpriteCache* sprites) {
    const ClusterShape shape = clusterShape(sprites, petalIndex, sizeStat, 1);
    return PetalIconMetric{shape.diameter * shape.shrink, shape.tilt};
}

/// How much wider than the cluster its baked bitmap is, so artwork that paints
/// outside the box it was fitted into is not cropped by the bake.
constexpr double kClusterBakeMargin = 1.35;

/// The stack size from which an inward-facing cluster closes up the way
/// gardn's pinger does: five stingers turned in on its clump radius of 10.
constexpr int kTightClusterCount = 5;

void drawPetalCluster(Canvas& canvas, const SpriteCache& sprites, std::uint16_t petalIndex,
                      Rarity rarity, double sizeStat, int count, double cx, double cy,
                      double maxDiameter, double timeSeconds, bool facesInward, bool equipmentFan) {
    if (petalIndex == kNoPetal) return;
    const auto& iconId = content().petal(petalIndex).id;
    // Air has no world sprite because it does not orbit. The tile still
    // needs a mark so it can be spotted in inventory and equipment.
    if (iconId == "air") {
        const double diameter = maxDiameter > 0.0 ? std::min(maxDiameter, 30.0) : 30.0;
        canvas.save();
        canvas.translate(cx, cy);
        canvas.scale(diameter / 30.0, diameter / 30.0);
        canvas.setLineCap("round");
        canvas.beginPath();
        canvas.moveTo(-12, -3);
        canvas.lineTo(6, -3);
        canvas.bezierCurveTo(13, -3, 14, -12, 8, -12);
        canvas.moveTo(-7, 4);
        canvas.lineTo(8, 4);
        canvas.bezierCurveTo(15, 4, 14, 12, 9, 12);
        canvas.setLineWidth(5);
        setStroke(canvas, 0x354C61u);
        canvas.stroke();
        canvas.setLineWidth(2.5f);
        setStroke(canvas, 0xDDECEFu);
        canvas.stroke();
        canvas.restore();
        return;
    }
    if (!sprites.petalDrawable(petalIndex)) return;

    // A configured count below one means "not a stack" -- third eye, antennae
    // and the observer all declare zero and are drawn as a single icon.
    const int drawCount = count >= 1 ? count : 1;
    const bool egg = iconId == "egg";
    const bool beetleEgg = iconId == "beetle_egg";
    const bool battery = iconId == "battery";
    const bool canFan = drawCount == 2 || (equipmentFan && drawCount > 1);
    const bool polygon = drawCount >= 3 &&
        (iconId == "stinger" || iconId == "magic_stinger" ||
         iconId == "blood_stinger" || iconId == "magic_blood_stinger" || iconId == "triangle");
    const Vec2 extent = canFan || polygon ? sprites.petalExtent(petalIndex) : Vec2{1.0, 1.0};
    const bool slender = std::max(extent.x, extent.y) >= 1.4 * std::min(extent.x, extent.y);
    const bool fan = drawCount == 2 || (canFan && !polygon && (egg || beetleEgg || battery || slender));
    ClusterShape shape = clusterShape(&sprites, petalIndex, sizeStat, drawCount);
    const double fanTilt = battery ? -kPi / 5.5 :
        (shape.keepFanPose || shape.tilt != 0.0) ? shape.tilt :
        !egg && !beetleEgg && extent.x > extent.y ? -kPi * 0.5 : 0.0;
    const int authoredCount = std::max(1, content().petalStats(petalIndex, rarity).count);
    if (drawCount > authoredCount) {
        // Preserve the authored gap between neighbours as copies are added;
        // the fit below then scales the whole arrangement into the same slot.
        if (authoredCount > 1)
            shape.ring *= std::sin(kPi / authoredCount) / std::sin(kPi / drawCount);
        else
            shape.ring = std::max(shape.ring, shape.diameter * .55);
    }

    // gardn's own clamp is the `shrink` inside the shape; `maxDiameter` is a
    // caller's backstop on top of it, and a petal gardn measures is already
    // inside its plate without one, so the tile passes none.
    double fit = shape.shrink;
    const double clusterDiameter = (shape.ring * 2.0 + shape.diameter) * fit;
    if (maxDiameter > 0 && clusterDiameter > maxDiameter) fit *= maxDiameter / clusterDiameter;


    const double diameter = shape.diameter * fit;
    const double ring = shape.ring * fit;
    const double polygonRadius = (ring + diameter * 0.5) * .94;
    const double fanDiameter = std::min(maxDiameter > 0.0 ? maxDiameter * .68 : diameter,
                                        diameter * 1.35);
    // gardn measures its clump radius to each petal's own ORIGIN -- a
    // stinger's is the middle of its triangle -- while drawPetal centres the
    // viewBox, which for a stinger sits 1.75 units nearer the point. Turned
    // inward, that left every triangle 1.75 units further out than the pinger
    // draws it, and a ring of five read as a loose pinwheel rather than one
    // closed shape. A big enough inward cluster puts the origin on the ring.
    const bool tight = facesInward && drawCount >= kTightClusterCount;
    const Vec2 origin = tight ? sprites.petalOrigin(petalIndex) : Vec2{};

    const auto paintCluster = [&](Canvas& into, double ox, double oy) {
        if (drawCount == 1) {
            const double tilt = battery ? -kPi / 5.5 : shape.tilt;
            sprites.drawPetal(into, petalIndex, rarity, ox, oy, diameter, tilt,
                              timeSeconds);
            return;
        }
        if (polygon) {
            // Each triangle keeps to its own sector of the polygon, shrunk and
            // stepped out from the centre, so neighbours stand apart along
            // even seams and the middle stays open instead of the points
            // piling up there.
            const double halfSector = kPi / drawCount;
            const double apothem = polygonRadius * std::cos(halfSector);
            const double edge = 2.0 * polygonRadius * std::sin(halfSector);
            constexpr double kGrainShare = 0.78;
            constexpr double kGrainCentre = 0.6;
            for (int i = 0; i < drawCount; ++i) {
                const double angle = -kPi * 0.5 + halfSector + kTau * i / drawCount;
                into.save();
                into.translate(ox + std::cos(angle) * apothem * kGrainCentre,
                               oy + std::sin(angle) * apothem * kGrainCentre);
                into.rotate(angle + kPi);
                into.scale(apothem * kGrainShare / (diameter * extent.x),
                           edge * kGrainShare / (diameter * extent.y));
                sprites.drawPetal(into, petalIndex, rarity, 0, 0, diameter, 0, timeSeconds);
                into.restore();
            }
            return;
        }
        if (drawCount == 2 && iconId == "mysterious_powder") {
            // Keep a gap between the opaque silhouettes throughout their motion.
            const double size = maxDiameter > 0.0 ? std::min(diameter * 1.35, maxDiameter * .44)
                                                   : diameter;
            sprites.drawPetal(into, petalIndex, rarity, ox - size * .52, oy,
                              size, -.65, timeSeconds);
            sprites.drawPetal(into, petalIndex, rarity, ox + size * .52, oy,
                              size, .65, timeSeconds + .137);
            return;
        }
        if (fan) {
            // Fan the artwork around a common lower anchor.
            const double anchorY = oy + fanDiameter * .32;
            const double stem = fanDiameter * (egg ? .40 : beetleEgg ? .35 :
                .42 * std::max(extent.x, extent.y));
            const double spread = (egg || battery) ? .65 : .49;
            for (int i = 0; i < drawCount; ++i) {
                const double turn = spread * (2.0 * i / (drawCount - 1) - 1.0);
                const double x = ox + std::sin(turn) * stem;
                const double y = anchorY - std::cos(turn) * stem;
                if (beetleEgg) {
                    into.save();
                    into.translate(x, y);
                    into.rotate(turn);
                    into.scale(1.08, 1.28);
                    sprites.drawPetal(into, petalIndex, rarity, 0, 0, fanDiameter, 0, timeSeconds);
                    into.restore();
                } else {
                    sprites.drawPetal(into, petalIndex, rarity, x, y, fanDiameter, turn + fanTilt, timeSeconds);
                }
            }
            return;
        }
        for (int i = 0; i < drawCount; ++i) {
            const double angle = (static_cast<double>(i) / drawCount) * kTau;
            // Turned to face outward AND tilted by the petal's own icon angle,
            // which is the order gardn applies them in: it rotates to the ring
            // place, steps out along it, then rotates again by `icon_angle`.
            // An inward-facing cluster is turned the other half of the way
            // round, so its icons point at each other.
            const double facing = facesInward ? angle + kPi : angle;
            const double turn = facing + shape.tilt;
            // The origin's offset from the box centre, turned with the icon;
            // stepping back by it lands the origin on the ring place.
            const double backX = (origin.x * std::cos(turn) - origin.y * std::sin(turn)) * diameter;
            const double backY = (origin.x * std::sin(turn) + origin.y * std::cos(turn)) * diameter;
            sprites.drawPetal(into, petalIndex, rarity, ox + std::cos(angle) * ring - backX,
                              oy + std::sin(angle) * ring - backY, diameter, turn, timeSeconds);
        }
    };

    // The cluster on a tile is the same picture every frame -- the petals do
    // not turn and the artwork does not animate -- so it is baked once and
    // blitted. A full loadout bar was over a thousand drawing calls a frame,
    // rebuilt sixty times a second from artwork that had not changed since it
    // was equipped, and it is the single biggest line in the counters.
    //
    // The per-instance rotations live INSIDE the bake, so the blit itself is
    // axis-aligned. drawCachedPicture refuses a rotated ambient transform for
    // itself, which is what keeps a drop -- an item tile laid on the ground at
    // its own tilt -- on the direct path.
    if (!sprites.petalAnimated(petalIndex)) {
        // A margin on the box: a petal's artwork may paint outside the circle
        // it is fitted into, and a bake that cropped it would be a visible
        // change rather than a free one.
        const double bounds = fan ? std::max(ring * 2.0 + diameter, fanDiameter * 1.8)
                                     : ring * 2.0 + diameter;
        const double side = bounds * kClusterBakeMargin;
        // Quantised, because the size is part of the key and one that wobbled
        // in its last decimal would bake a new bitmap every frame.
        const auto q = [](double v) { return static_cast<std::uint64_t>(std::lround(v * 16.0)); };
        std::uint64_t variant = petalIndex;
        // The tier is in the key because a repainted petal (`rarityFills`)
        // is a different picture at the same size.
        variant = variant * 1000003u + static_cast<std::uint64_t>(rarity);
        variant = variant * 1000003u + static_cast<std::uint64_t>(drawCount);
        variant = variant * 1000003u + q(diameter);
        variant = variant * 1000003u + q(ring);
        variant = variant * 1000003u + q(shape.tilt);
        variant = variant * 2u + (facesInward ? 1u : 0u);
        variant = variant * 2u + (fan ? 1u : 0u);
        variant = variant * 2u + (polygon ? 1u : 0u);
        if (fan) variant = variant * 1000003u + q(fanDiameter);
        if (drawCachedPicture(canvas, &sprites, variant, cx - side * 0.5, cy - side * 0.5, side,
                              side, [&](Canvas& bitmap) {
                                  paintCluster(bitmap, side * 0.5, side * 0.5);
                              })) {
            return;
        }
    }

    paintCluster(canvas, cx, cy);
}

void drawItemTile(Canvas& canvas, const SpriteCache& sprites, Rect rect, const ItemTile& tile) {
    TextCaptureScope off(false);
    const double side = std::min(rect.w, rect.h);
    if (side <= 0.0 || tile.alpha <= 0.0) return;
    const double scale = side / kItemTileDesign;

    const bool filled = !tile.empty && tile.petalIndex != kNoPetal;
    const bool greyed = filled && tile.greyed;
    const std::string_view id = filled ? std::string_view(content().petal(tile.petalIndex).id)
                                       : std::string_view{};
    const bool magic = filled && (content().isMagicForm(tile.petalIndex) || id.substr(0, 6) == "magic_");
    const bool arcticFission = id == "arctic_fission" || id == "magic_arctic_fission";
    const std::uint32_t base = tile.empty ? tile.emptyFill
                               : greyed   ? kGreyedFace
                                          : rarityColor(tile.rarity);
    const std::uint32_t border = tile.empty ? tile.emptyBorder
                                 : greyed   ? kGreyedRim
                                            : hsvScale(base, kItemTilePlateShade);

    canvas.save();
    canvas.translate(static_cast<float>(rect.x + rect.w * 0.5),
                     static_cast<float>(rect.y + rect.h * 0.5));
    canvas.scale(static_cast<float>(scale), static_cast<float>(scale));
    if (tile.alpha < 1.0) canvas.setGlobalAlpha(static_cast<float>(tile.alpha));

    if (tile.shadow) {
        setFill(canvas, kInk, kShadowAlpha);
        canvas.beginPath();
        canvas.roundRect(static_cast<float>(-kShadowSide * 0.5),
                         static_cast<float>(-kShadowSide * 0.5), static_cast<float>(kShadowSide),
                         static_cast<float>(kShadowSide), static_cast<float>(kShadowRadius));
        canvas.fill();
    }

    setFill(canvas, border);
    const double plateRadius = magic ? kMagicPlateRadius : tile.rarity == Rarity::Ascendant ? kPlateRadius + 2.5 : kPlateRadius;
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(-kPlateSide * 0.5), static_cast<float>(-kPlateSide * 0.5),
                     static_cast<float>(kPlateSide), static_cast<float>(kPlateSide),
                     static_cast<float>(plateRadius));
    canvas.fill();
    // The face drains downward as the petal loses health, uncovering the plate
    // that is already under it -- so a full tile is the flat rarity square it
    // has always been, and a dead one is the plate's darker shade all through.
    const double standing = filled ? std::clamp(tile.health, 0.0, 1.0) : 1.0;
    if (standing > 0.0) {
        const double faceHeight = kFaceSide * standing;
        setFill(canvas, base);
        canvas.fillRect(static_cast<float>(-kFaceSide * 0.5),
                        static_cast<float>(kFaceSide * 0.5 - faceHeight),
                        static_cast<float>(kFaceSide), static_cast<float>(faceHeight));
        if (filled && !greyed && tile.rarity != Rarity::PermanentHyper) {
            constexpr float left = -kFaceSide * 0.5f;
            constexpr float bottom = kFaceSide * 0.5f;
            const float height = static_cast<float>(faceHeight);
            // Keep both accents in the remaining health face. The dark base
            // anchors the icon and name, even on very pale rarity colours.
            const float shade = std::min(10.0f, height * 0.25f);
            setFill(canvas, kInk, 0.09);
            canvas.fillRect(left, bottom - shade, kFaceSide, shade);
            setFill(canvas, kPaper, 0.21);
            canvas.fillRect(left, bottom - height, kFaceSide, std::min(1.25f, height * 0.25f));
        }

    }

    if (tile.hovered) {
        setFill(canvas, kPaper, kHoverAlpha);
        canvas.fillRect(static_cast<float>(-kFaceSide * 0.5), static_cast<float>(-kFaceSide * 0.5),
                        static_cast<float>(kFaceSide), static_cast<float>(kFaceSide));
    }

    // Everything below is clipped to the face, which is what turns the reload
    // wedge into a corner sweep and keeps a long name inside the plate.
    canvas.save();
    canvas.beginPath();
    canvas.rect(static_cast<float>(-kFaceSide * 0.5), static_cast<float>(-kFaceSide * 0.5),
                static_cast<float>(kFaceSide), static_cast<float>(kFaceSide));
    canvas.clip();

    if (filled && tile.reload < 1.0) {
        const double remaining = smootherStep(1.0 - std::max(0.0, tile.reload));
        setFill(canvas, kInk, kReloadAlpha);
        canvas.beginPath();
        canvas.moveTo(0.0f, 0.0f);
        canvas.arc(0.0f, 0.0f, static_cast<float>(kReloadRadius),
                   static_cast<float>(-kPi * 0.5 - remaining * kPi * 10.0),
                   static_cast<float>(-kPi * 0.5 - remaining * kPi * 8.0), false);
        canvas.closePath();
        canvas.fill();
    }

    if (filled) {
        const PetalStats stats = content().petalStats(tile.petalIndex, tile.rarity);
        const PetalConfig& config = content().petal(tile.petalIndex);
        // An egg tile represents one egg, regardless of how many can hatch from its slot.
        const int baseCount = config.id == "egg" ? 1 : stats.count;
        // These slot modifiers do not form orbiting petals to duplicate.
        const bool slotModifier = config.id == "arctic_fission" ||
                                  config.id == "arctic_fusion" ||
                                  config.id == "arctic_splitter" ||
                                  config.id == "magic_arctic_splitter";
        const int copies = slotModifier ? 1 :
            previewPetalCopies(config, baseCount, viewerSkills, tile.loadoutSlot, tile.rarity);
        canvas.save();
        canvas.translate(0.0f, static_cast<float>(-kItemTileIconRise));
        canvas.rotate(static_cast<float>(tile.iconAngle));
        canvas.scale(static_cast<float>(kItemTileIconScale),
                     static_cast<float>(kItemTileIconScale));
        // A clump the world draws pointing inward is drawn that way here too
        // -- all but the mythic stinger, whose three outward triangles close
        // up into one bigger triangle and are kept that way on purpose. Keyed
        // on the three rather than on the tier: a Duplicator's fourth stinger
        // breaks the triangle, and four outward points read as a star.
        const bool facesInward = config.clumpFacesInward &&
                                 !(config.id == "stinger" && copies == 3);
        // Cap to the face in icon space. gardn-measured petals already fit;
        // florrclonePort PNGs (magic eye, monstera, stick, …) can land a
        // diameter that paints straight into the next cell -- the face clip
        // alone still left neighbours looking stacked in the bag.
        // The petal alone flashes, as it does on the field; the tint is not
        // part of save()/restore(), so it is put back by hand.
        const Color outerTint = canvas.colorTint();
        if (tile.flash.a != 0) canvas.setColorTint(tile.flash);
        else if (outerTint.a == 0 && !greyed && tile.rarity == Rarity::Unique &&
                 (config.id == "bubble" || config.id == "mysterious_powder")) {
            // White artwork disappears against the Eternal face. A cool grey
            // tint keeps the bubble translucent and the powder silhouette intact.
            canvas.setColorTint(Color{18, 24, 27, 115});
        }
        const bool inset = veilCard(tile.petalIndex) || uprightVoidWeapon(config.id) ||
                           config.id.compare(0, 6, "magic_") == 0;
        const double faceRoom = inset
            ? kFaceSide - 2.0 * (kItemTileIconRise + 1.0) : kFaceSide;
        const double iconCap = faceRoom / kItemTileIconScale;
        if(tile.diceFace>=1&&tile.diceFace<=6){
            const int diceCount = std::max(1, copies);
            for(int i=0;i<diceCount;++i){
                canvas.save();
                if (diceCount == 2) {
                    const double turn = i == 0 ? -.65 : .65;
                    canvas.translate(std::sin(turn) * iconCap * .20,
                                     iconCap * .16 - std::cos(turn) * iconCap * .20);
                    canvas.rotate(static_cast<float>(turn));
                } else if(diceCount>1){const double angle=kTau*i/diceCount;
                    canvas.translate(std::cos(angle)*iconCap*.22,std::sin(angle)*iconCap*.22);}
                drawRollingDice(canvas,tile.diceFace,tile.timeSeconds,iconCap*(diceCount>1?.42:.72));
                canvas.restore();
            }
        } else {
            // Card-only adjustment. Preserve multi-petal layouts and the face clip.
            double zoom = 1.0;
            if (copies == 1) {
                if (config.id == "magic_stinger") zoom = 1.55;
                if (config.id == "square" || config.id == "dark_mark") zoom = 1.20;
            }
            canvas.scale(float(zoom), float(zoom));
            drawPetalCluster(canvas, sprites, tile.petalIndex, tile.rarity, stats.size, copies,
                             0.0, 0.0, iconCap / zoom, tile.timeSeconds, facesInward, tile.loadoutSlot >= 0);
        }
        canvas.setColorTint(outerTint);
        canvas.restore();
    }

    if (filled && tile.showName) {
        const auto nameIndex = tile.namePetalIndex == kNoPetal ? tile.petalIndex : tile.namePetalIndex;
        const PetalConfig& named = content().petal(nameIndex);
        const std::string enName = titleCase(named.name);
        const std::string name = named.id == "dna" ? "DNA" : petalNameTr(named.id, enName.c_str());
        if (!name.empty()) {
            TextStyle label;
            label.size = kNameSize;
            // Shrink to the face rather than clipping: a truncated petal name
            // reads as a different petal.
            constexpr double nameWidth = kFaceSide - 5.0; // Include the outline and side breathing room.
            const double measured = measure(name, kNameSize);
            if (measured > nameWidth) {
                label.size = kNameSize * nameWidth / measured;
            }
            label.fill = kPaper;
            label.stroke = kInk;
            label.strokeWidth = label.size * kTextStrokeRatio;
            label.align = Align::Centre;
            label.baseline = Baseline::Middle;
            text(canvas, name, 0.0, kNameBaseline, label);
        }
    }

    canvas.restore();  // unclip

    if (magic) drawMagicRim(canvas, greyed);

    if (arcticFission) {
        // A snowflake distinguishes the Arctic branch even on blue rarities
        // and on the smallest inventory tiles where names are hidden.
        constexpr float x = -18.0f;
        constexpr float y = -18.0f;
        setFill(canvas, 0x113C63u);
        canvas.beginPath();
        canvas.arc(x, y, 6.8f, 0.0f, static_cast<float>(kTau));
        canvas.fill();
        setStroke(canvas, 0xDBF7FFu);
        canvas.setLineWidth(1.3f);
        canvas.beginPath();
        for (int arm = 0; arm < 3; ++arm) {
            const double angle = arm * kPi / 3.0;
            const float dx = static_cast<float>(std::cos(angle) * 4.4);
            const float dy = static_cast<float>(std::sin(angle) * 4.4);
            canvas.moveTo(x - dx, y - dy);
            canvas.lineTo(x + dx, y + dy);
        }
        canvas.stroke();
    }

    // The counter's pill: the border itself, swollen around the number and
    // centred on the border's mid-line. Outside the face clip, so neither the
    // reload wedge nor a drained face eats it, and after the icon, so a
    // cluster wide enough to reach the top edge passes under it.
    //
    // Being the border's own colour, the pill can land on a field of that
    // colour -- a tile drained back to the bare plate -- so the number keeps
    // the outline the petal's name wears for the same reason.
    if (filled && !tile.counter.empty()) {
        TextStyle label;
        label.size = kCounterSize;
        double measured = measure(tile.counter, kCounterSize);
        // A four-figure counter shrinks to the pill rather than widening it
        // past the plate: the pill is a fixture of the border, not a label
        // that grows out of the tile.
        const double widest = kCounterMaxWidth - kCounterPadX * 2;
        if (measured > widest) {
            label.size = std::max(6.0, kCounterSize * widest / measured);
            measured = widest;
        }
        const double pillWidth =
            std::clamp(measured + kCounterPadX * 2, kCounterMinWidth, kCounterMaxWidth);
        setFill(canvas, border);
        canvas.beginPath();
        canvas.roundRect(static_cast<float>(-pillWidth * 0.5),
                         static_cast<float>(kCounterCentreY - kCounterHeight * 0.5),
                         static_cast<float>(pillWidth), static_cast<float>(kCounterHeight),
                         static_cast<float>(kCounterHeight * 0.5));
        canvas.fill();

        label.fill = kPaper;
        label.stroke = kInk;
        label.strokeWidth = label.size * kTextStrokeRatio;
        label.align = Align::Centre;
        label.baseline = Baseline::Middle;
        text(canvas, tile.counter, 0.0, kCounterCentreY, label);
    }

    // The badge sits OUTSIDE the face clip, so it reaches the plate's own
    // corner the way the reference's does. Inside it, the count was held a
    // border's width in from the edge and read as floating over the icon
    // rather than as a label pinned to the tile.
    if (!tile.badge.empty()) {
        TextStyle badge;
        badge.size = kBadgeSize;
        badge.fill = kPaper;
        badge.stroke = kInk;
        badge.strokeWidth = badge.size * kTextStrokeRatio;
        badge.align = tile.badgeCentred ? Align::Centre : Align::Right;
        badge.baseline = tile.badgeCentred ? Baseline::Middle : Baseline::Top;
        badge.roundJoin = true;
        // Rotated about the point it is anchored to: for a count, the corner,
        // so the tilt lifts the text's head to the right and swings its tail
        // down and away; for a centred label, its own middle.
        canvas.save();
        canvas.translate(static_cast<float>(tile.badgeCentred ? kBadgeCentreX : kBadgeAnchorX),
                         static_cast<float>(tile.badgeCentred ? kBadgeCentreY : kBadgeAnchorY));
        canvas.rotate(static_cast<float>(tile.badgeCentred ? kBadgeCentredTiltRadians
                                                           : kBadgeTiltRadians));
        text(canvas, tile.badge, 0.0, 0.0, badge);
        canvas.restore();
    }

    // The selection ring goes OUTSIDE the clip, or the half of it that lands
    // on the plate's border is eaten.
    if (tile.selected) {
        setStroke(canvas, kPaper);
        canvas.setLineWidth(3.0f);
        canvas.beginPath();
        canvas.roundRect(static_cast<float>(-kPlateSide * 0.5 + 1.5),
                         static_cast<float>(-kPlateSide * 0.5 + 1.5),
                         static_cast<float>(kPlateSide - 3.0),
                         static_cast<float>(kPlateSide - 3.0), static_cast<float>(kPlateRadius));
        canvas.stroke();
    }

    if (tile.disabled) {
        setFill(canvas, kDisabledFill, kDisabledAlpha);
        canvas.beginPath();
        canvas.roundRect(static_cast<float>(-kPlateSide * 0.5),
                         static_cast<float>(-kPlateSide * 0.5), static_cast<float>(kPlateSide),
                         static_cast<float>(kPlateSide), static_cast<float>(kPlateRadius));
        canvas.fill();
    }

    canvas.restore();
}

std::string stackCountText(std::uint64_t count) {
    if (count < 10000) return std::to_string(count);
    const std::uint64_t unit = count < 1000000 ? 1000 : count < 1000000000 ? 1000000 : 1000000000;
    const char suffix = unit == 1000 ? 'K' : unit == 1000000 ? 'M' : 'B';
    // Integer tenths rather than a printf of a double, which rounds to
    // nearest and would call 99,999 "100K". A decimal only while the whole
    // part is under three digits: "456.7K" is wider than the "9999" it
    // follows, and the tenth is not news by then.
    const std::uint64_t tenths = count / (unit / 10);
    std::string out;
    if (tenths < 1000) {
        out = std::to_string(tenths / 10);
        if (tenths % 10 != 0) out += "." + std::to_string(tenths % 10);
    } else {
        out = std::to_string(count / unit);
    }
    return out + suffix;
}

} // namespace flix::ui

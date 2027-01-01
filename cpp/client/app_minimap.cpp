#include "shared/game/canopy_spawns.h"
#include "shared/game/canopy_catalog.h"
#include "client/ui/touch_scroll.h"
// The top-right corner: the world map, the maze map, and the arena's
// scoreboard where neither of those applies.
//
// One box, three fillings, because the three realms answer "where am I"
// differently. The overworld and the maze each have a map to fit into the
// box (client/minimap.h does the fitting); the arena has no geography worth
// drawing, so the reference puts the live scoreboard in the same corner
// instead.
//
// Both maps bake their static layer. The overworld's is the map's whole
// collision geometry -- thousands of paths, rescanned every frame if it were
// not cached -- and the maze's is the whole maze; what is left per frame is
// the dots. The bake keys are what to watch when either one changes: the
// realm and grid size for the world map, the day for the maze, and the pixel
// density for both, because a bitmap baked for a 1x display and shown on a
// Retina one is the single blocky rectangle on an otherwise crisp screen.

#include "client/app.h"

#include <string_view>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <utility>

#include "client/minimap.h"
#include "client/ui/draw.h"
#include "client/ui/content_i18n.h"
#include "client/ui/menu_widgets.h"
#include "client/ui/menu_style.h"
#include "shared/game/constants.h"
#include "shared/game/difficulty.h"
#include "shared/game/terrain.h"

namespace flix {

using namespace flix::ui;

namespace {

constexpr double kMinimapSize = 200.0;
constexpr double kMinimapPadding = 10.0;
double hudPanelDensity(const Window& window) {
    return window.uiScale() / (window.devicePixelRatio() * window.renderScale());
}
double hudPanelScale(double density) { return std::max(1.0, 1.0 / density); }
double hudPanelTop(double width) { return width < 960.0 ? 160.0 : kMinimapPadding; }
constexpr double kHudPanelToggleHeight = 32.0;
double hudPanelHeaderHeight(double density) {
    return (kHudPanelToggleHeight + 10.0) * hudPanelScale(density);
}
Rect hudPanelToggle(double width, double density) {
    const double scale = hudPanelScale(density);
    const double buttonWidth = std::min(124.0 * scale, std::max(0.0, width - 2.0 * kMinimapPadding));
    return {width - kMinimapPadding - buttonWidth, hudPanelTop(width),
            buttonWidth, kHudPanelToggleHeight * scale};
}
/// Online list under the map: a bit wider than the map for name/guild/map,
/// and tall so a busy server scrolls instead of crowding the HUD.
constexpr double kRosterWidth = 240.0;
constexpr double kRosterHeight = 320.0;
constexpr double kRosterGap = 26.0;
constexpr double kRosterHeader = 22.0;
constexpr double kRosterRow = 16.0;
constexpr double kRosterWheelStep = 28.0;
/// The spawn bands' tints, one per rarity, drawn at 0.4 alpha while ALT is
/// held. MINIMAP_SPAWN_COLORS (src/graphics/minimap.ts:11-22) is its own table
/// and not the item palette: it ends violet and cyan where kRarityColors ends
/// white and magenta, and a band read against the wrong one names the wrong
/// tier.
constexpr std::array<std::uint32_t, kLadderRarityCount> kMinimapSpawnColors = {
    0x7EEF6Du,  // common
    0xFFE65Du,  // uncommon
    0x4D52E3u,  // rare
    0x861FDEu,  // epic
    0xDE1F1Fu,  // legendary
    0x1FDBDEu,  // mythic
    0xDE1F65u,  // ultra
    0x2BFFA4u,  // super
    0xBF00FFu,  // unique
    0x00FFFFu,  // apex
};

/// Depth-band tints over the maze corridors, common through mythic, in the
/// game's rarity palette at the alpha the browser build uses (maze-render.ts).
constexpr std::array<std::uint32_t, kMazeZoneCount> kMazeZoneTints = {
    0x7EEF6Du, 0xFFE65Du, 0x4D52E3u, 0x861FDEu, 0x1FDBDEu, 0xDE1F65u,
};
constexpr double kMazeZoneTintAlpha = 0.30;

using GroveZone = canopy::Zone;
const GroveZone* groveZoneAt(const MapData& map, const canopy::Region& region, int x, int y) {
    if (x < 0 || x >= map.width() || y < 0 || y >= map.height()) return nullptr;
    int type = map.cellAt(0, x, y).type;
    if (type < 0) type = map.cellAt(1, x, y).type;
    if (type < 0 || type / 16 >= region.size) return nullptr;
    return &region.first[static_cast<std::size_t>(type / 16)];
}

enum class MapLabelPriority { Player, Guild, Self, Squad, Zone, Portal, RiftEntrance };

const char* riftEntranceMinimapLabel(bool open) {
    return open ? trEnZh("Rift Entrance", "裂隙入口")
                : trEnZh("Rift (Closed)", "裂隙入口（关闭）");
}

struct MapDot {
    Vec2 position;
    double radius;
    std::uint32_t fill;
    bool outlined;
};

void paintMapDot(Canvas& canvas, const MapDot& dot) {
    const auto x = static_cast<float>(dot.position.x);
    const auto y = static_cast<float>(dot.position.y);
    const auto radius = static_cast<float>(dot.radius);
    setFill(canvas, dot.fill);
    canvas.fillCircle(x, y, radius);
    if (dot.outlined) {
        setStroke(canvas, kInk);
        canvas.setLineWidth(1.0f);
        canvas.strokeCircle(x, y, radius);
    }
}

struct MapLabel {
    Vec2 baseline;
    std::string name;
    MapLabelPriority priority;
};

void paintMapLabels(Canvas& canvas, const Rect& map, std::vector<MapLabel>& labels) {
    std::stable_sort(labels.begin(), labels.end(), [](const MapLabel& a, const MapLabel& b) {
        return a.priority > b.priority;
    });
    TextStyle style;
    style.fill = kPaper;
    style.stroke = kInk;
    style.align = Align::Centre;
    style.baseline = Baseline::Bottom;
    std::vector<Rect> occupied;
    occupied.reserve(labels.size());
    for (const auto& label : labels) {
        style.size = label.priority == MapLabelPriority::RiftEntrance ? 12.0 : 9.0;
        if (label.priority == MapLabelPriority::Zone)
            style.size = std::clamp(map.w / 44.0, 9.0, 15.0);
        const double labelHeight = style.size + 2.0;
        const double width = textWidth(canvas, label.name, style.size) + 4.0;
        const double half = std::min(width, map.w) * 0.5;
        const double x = std::clamp(label.baseline.x, map.x + half, map.right() - half);
        const double y = std::clamp(label.baseline.y, std::min(map.y + labelHeight, map.bottom() - 1.0),
                                    map.bottom() - 1.0);
        const Rect bounds{x - half, y - labelHeight, half * 2.0, labelHeight + 1.0};
        if (std::any_of(occupied.begin(), occupied.end(),
                        [&](const Rect& previous) { return previous.intersects(bounds); })) continue;
        text(canvas, label.name, x, y, style);
        occupied.push_back(bounds);
    }
}

MapLabelPriority playerLabelPriority(const GuildState& guild, std::string_view tag,
                                     bool squadmate, bool showGuild = true) {
    if (squadmate) return MapLabelPriority::Squad;
    if (showGuild && guild.joined && !tag.empty() && tag == guild.tag) return MapLabelPriority::Guild;
    return MapLabelPriority::Player;
}

constexpr std::uint32_t playerMapDotColor(MapLabelPriority priority) {
    switch (priority) {
    case MapLabelPriority::Squad: return 0xFF69B4u;
    case MapLabelPriority::Guild: return 0x419BFFu;
    case MapLabelPriority::Player: return 0xFFF5CEu;
    default: return kInk;
    }
}

const char* mazeBiomeLabel(MazeBiome biome) {
    switch (biome) {
        case MazeBiome::Garden: return "Garden";
        case MazeBiome::Desert: return "Desert";
        case MazeBiome::Ocean: return "Ocean";
    }
    return "Maze";
}

/// The scoreboard's number: "1.2k", "3M", or the plain count (pvp-arena.ts
/// formatScore).
std::string arenaScoreLabel(double score) {
    char buffer[32];
    if (score >= 1e6) {
        std::snprintf(buffer, sizeof buffer, score >= 1e7 ? "%.0fM" : "%.1fM", score / 1e6);
        return buffer;
    }
    if (score >= 1e3) {
        std::snprintf(buffer, sizeof buffer, score >= 1e4 ? "%.0fk" : "%.1fk", score / 1e3);
        return buffer;
    }
    return std::to_string(static_cast<long long>(std::floor(score)));
}

} // namespace

const Canvas* App::minimapStatic(bool rarityGlow) {
    // ALT is NOT part of the key. The reference keys its bake cache on it
    // (minimap.ts:216) and so rebakes on every press and every release, and
    // this bake is the whole map's collision geometry -- tens of thousands of
    // points -- so doing the same made each ALT flip a visible hitch. Both
    // variants are baked together below and ALT only chooses between them.
    // uiScale is the first key. See minimapDensity_: the bake is a bitmap and
    // has to be rasterised at the density it will be shown at. The realm and
    // the grid's dimensions are the rest of it -- together they say WHICH MAP
    // this is, which is what the bake draws now that it draws all of one: a
    // teleport to another realm and the wire grid landing after the join both
    // change the picture and neither changes anything else in the key.
    const Realm realm = net_.view().realm();
    const Terrain& terrain = net_.terrain();
    const double density = window_.uiScale();
    const int cols = terrain.tileCols(realm);
    const int rows = terrain.tileRows(realm);
    if (minimapStatic_ && minimapStaticGlow_ && minimapStatic_->canDraw() &&
        minimapStaticGlow_->canDraw() && minimapRealm_ == realm && minimapCols_ == cols &&
        minimapRows_ == rows && minimapDensity_ == density) {
        return rarityGlow ? minimapStaticGlow_.get() : minimapStatic_.get();
    }

    const Vec2 extent = terrain.realmExtent(realm);
    const MinimapFit fit = minimapFit(extent, kMinimapSize);
    const auto toBox = [&](Vec2 world) { return fit.toBox(world); };

    const int bakeSide =
        std::max(1, static_cast<int>(std::lround(kMinimapSize * density)));
    const auto newBake = [&]() {
        auto bake = std::make_unique<Canvas>(Canvas::createVirtual(bakeSide, bakeSide));
        // Everything below is written in design units, exactly as it was when
        // the bake was always kMinimapSize pixels square. This one line is
        // what buys it the display's real resolution.
        if (!bake->canDraw()) return std::unique_ptr<Canvas>{};
        bake->scale(static_cast<float>(density), static_cast<float>(density));
        return bake;
    };

    // The annotations of the map the flower is actually standing on. The arena
    // and the maze have none, which is correct: neither is an authored map, so
    // there are no bands and no pads to draw.
    const MapData* annotations = worldMaps_.forRealm(realm);
    const auto canopyStock = annotations ? canopySpawns(annotations->id()) : CanopySpawns{};
    const bool referenceFarm = annotations && annotations->usesReferenceSpawnCurve() &&
        supportsSuperFarm(annotations->biome() == "pyramid" ? annotations->biome() : annotations->id());
    double farmHighest=-1;
    if (annotations && !worldMaps_.isPrestige(realm) && (canopyStock || referenceFarm)) {
        for (const auto& element:annotations->elements())
            if (element.isSpawnBand() && !element.singular && element.forceRarity<0)
                farmHighest=std::max(farmHighest,element.difficulty);
    }
    const auto superFarmBand=[&](const MapElement& element){
        return farmHighest>=0 && element.isSpawnBand() && !element.singular &&
            element.forceRarity<0 && element.difficulty >= (canopyStock ? canopyStock.superFloor : farmHighest-kSuperFarmDifficultyWindow);
    };

    // What lies UNDER the walls: the paper, the letterbox, and -- in the ALT
    // variant -- the spawn bands. Painted once per variant; the walls are
    // then laid over each from the one layer below.
    const auto paintGround = [&](Canvas& map, bool bands) {
        // The map's own rectangle, in the barely-translucent paper the corner has
        // always been drawn on, and the letterbox bars either side of it in solid
        // black. Beyond the map's edge is void and reads as void: paper out there
        // would show an open room the world draws black and the terrain treats as
        // solid. A square map has no bars; a map that is not square has exactly
        // one pair of them.
        const double mapLeft = fit.offsetX;
        const double mapTop = fit.offsetY;
        const double mapWidth = extent.x * fit.scale;
        const double mapHeight = extent.y * fit.scale;
        setFill(map, kPaper, kOverlayPlateAlpha);
        map.fillRect(static_cast<float>(mapLeft), static_cast<float>(mapTop),
                     static_cast<float>(mapWidth), static_cast<float>(mapHeight));
        setFill(map, 0x000000u);
        if (mapLeft > 0.0) {
            const double right = mapLeft + mapWidth;
            map.fillRect(0, 0, static_cast<float>(mapLeft), static_cast<float>(kMinimapSize));
            map.fillRect(static_cast<float>(right), 0,
                         static_cast<float>(std::max(0.0, kMinimapSize - right)),
                         static_cast<float>(kMinimapSize));
        }
        if (mapTop > 0.0) {
            const double bottom = mapTop + mapHeight;
            map.fillRect(0, 0, static_cast<float>(kMinimapSize), static_cast<float>(mapTop));
            map.fillRect(0, static_cast<float>(bottom), static_cast<float>(kMinimapSize),
                         static_cast<float>(std::max(0.0, kMinimapSize - bottom)));
        }

        // Merge adjacent cells in each row only during the normal bake.
        // Keep ALT on neutral paper for accurate spawn band colours.
        if (const auto* region = !bands && annotations ? canopy::region(annotations->templateId()) : nullptr) {
            const double tile = kTileSize * annotations->worldScale() * fit.scale;
            for (int row = 0; row < annotations->height(); ++row) {
                int start = 0;
                const GroveZone* zone = groveZoneAt(*annotations, *region, 0, row);
                for (int col = 1; col <= annotations->width(); ++col) {
                    const GroveZone* next = groveZoneAt(*annotations, *region, col, row);
                    if (zone == next) continue;
                    if (zone) {
                        setFill(map, zone->tint);
                        map.fillRect(static_cast<float>(mapLeft + start * tile),
                                     static_cast<float>(mapTop + row * tile),
                                     static_cast<float>((col - start) * tile + 0.5),
                                     static_cast<float>(tile + 0.5));
                    }
                    start = col;
                    zone = next;
                }
            }
        }

        // Spawn bands, under the walls, only while ALT is held. Their own palette,
        // not kRarityColors: MINIMAP_SPAWN_COLORS (minimap.ts:11-22) gives unique a
        // violet and apex a cyan where the item tiers are white and magenta.
        if (bands && annotations != nullptr) {
            for (const MapElement& element : annotations->elements()) {
                // Difficulty BANDS only. A spawn object with no difficulty is a
                // mob region -- a whole area, or a whole map, saying what lives
                // there -- and painting it as a difficulty-zero band washes the
                // entire minimap in the common colour with the real common bands
                // lost in it. The world renderer's rarity glow makes the same
                // distinction.
                if (!element.isSpawnBand()) continue;
                // A SINGULAR band is not ground either. It is drawn over the whole
                // range its one mob may turn up in, so painting it would tint a
                // district in that mob's tier and hide every real band under it --
                // and it would promise a district's worth of ultras where there is
                // exactly one. See MapElement::singular.
                if (element.singular) continue;
                // The whole map is in the box, so a band is only culled when it
                // lies off the MAP -- which an authored one never does.
                const Vec2 topLeft = toBox({element.bounds.x, element.bounds.y});
                const double w = element.bounds.w * fit.scale;
                const double h = element.bounds.h * fit.scale;
                if (topLeft.x + w <= 0 || topLeft.x >= kMinimapSize || topLeft.y + h <= 0 ||
                    topLeft.y >= kMinimapSize) {
                    continue;
                }
                // The band's DIFFICULTY decides the colour, through the one curve
                // the spawner rolls against: a band reads as the tier a player
                // will actually meet in it, and a band between two tiers takes the
                // one it mostly produces. See shared/game/difficulty.h.
                const Rarity tier = superFarmBand(element) ? Rarity::Super :
                    (annotations->usesReferenceSpawnCurve() ? static_cast<Rarity>(referenceSpawnTier(element.difficulty)) : dominantTierForDifficulty(element.difficulty));
                setFill(map, kMinimapSpawnColors[static_cast<std::size_t>(rarityIndex(tier))], 0.4);
                // The zone's outline, so the minimap shows the band the spawner
                // actually uses rather than the box around it. The bounding box
                // above is still what culls: it is a superset of the outline.
                if (element.polygon.size() >= 3) {
                    map.beginPath();
                    for (std::size_t i = 0; i < element.polygon.size(); ++i) {
                        const Vec2 point = toBox(element.polygon[i]);
                        const float px = static_cast<float>(point.x);
                        const float py = static_cast<float>(point.y);
                        if (i == 0) map.moveTo(px, py);
                        else map.lineTo(px, py);
                    }
                    map.closePath();
                    map.fill();
                    continue;
                }
                map.fillRect(static_cast<float>(topLeft.x), static_cast<float>(topLeft.y),
                             static_cast<float>(w), static_cast<float>(h));
            }
        }
    };

    // The walls: THE COLLISION GEOMETRY ITSELF, ring by ring.
    //
    // Not the coarse grid. A cell is Wall there when ANY shape blocks ANYWHERE
    // in it, so filling its square paints walls that are not there -- a third
    // of the shipped garden's solid cells are only partly solid -- and it
    // paints shut every passage narrower than the cell it runs through. With
    // the whole map in 200 units a cell is under two pixels, so no per-cell
    // shading would save it either. The authored rings are exact, the
    // rasteriser anti-aliases them for free, and a gap appears on the minimap
    // because the geometry genuinely has one.
    //
    // eachMinimapSolid() is what decides WHICH solids and in what order: every
    // ring once, whatever cells it is filed under, bottom layer first. See
    // minimap.h.
    //
    // ONE PATH PER RUN, not a fill per ring. Two rings that share an edge each
    // cover about half of the pixels along it, and half painted over half is
    // three quarters, not solid: filled one at a time, a wall mass comes out
    // hatched with pale seams along every tile boundary -- which is exactly the
    // "there is a tunnel there" the minimap must not invent. A nonzero fill of
    // equally wound contours is precisely their union, and its coverage is
    // computed over the union, so a batched path has seams nowhere and the true
    // edges everywhere. (The rasteriser's own stroker leans on the same
    // identity; see strokeOutline in third_party/cpp_canvas.) So the run is
    // broken only where the COLOUR changes going up the layer stack, which on
    // every map shipped here is once: water, then everything above it. A wall
    // layer and a castle layer above it are one fill and one silhouette.
    //
    // Walls are one black silhouette whatever kind of wall they are -- castle,
    // dirt, a boulder -- because the shape is what a player reads a minimap
    // for. WATER is the exception: it blocks like a wall but it is the one
    // kind of shape the map format still distinguishes, and a river drawn in
    // the same black as a castle turns a recognisable coastline into a blob.
    // The tileset's `water` tag exists for this and for the slow -- it never
    // decides whether a shape blocks, only what kind of blocker it is, and it
    // lives on the shape, never on the coarse cell.
    //
    // It is a few thousand short contours, and it happens ONCE per bake: this
    // whole layer is cached and only the key above rebuilds it. It goes on a
    // transparent layer of its own, with the teleporters over it, so the two
    // variants can share the one rasterisation instead of filling it twice.
    auto wallLayer = newBake();
    if (!wallLayer) return nullptr;
    Canvas& walls = *wallLayer;
    Path2D run;
    bool runWater = false;
    const auto fillRun = [&]() {
        if (run.empty()) return;
        setFill(walls, runWater ? 0x4169E1u : 0x000000u);
        walls.fill(run);
        run.clear();
    };
    const double worldScale = terrain.mapScale(realm);
    eachMinimapSolid(terrain, realm, [&](const MinimapSolid& solid) {
        if (!run.empty() && solid.water != runWater) fillRun();
        runWater = solid.water;
        if (solid.ring == nullptr) {
            // The whole-cell fallback: a blocking cell the map has no shapes
            // for, whose collision IS its square. See eachMinimapSolid().
            const Vec2 corner = toBox(solid.origin * worldScale);
            const float side = static_cast<float>(kTileSize * worldScale * fit.scale);
            run.rect(static_cast<float>(corner.x), static_cast<float>(corner.y), side, side);
            return;
        }
        // No closePath() after the ring. A fill closes every subpath on its
        // own, in the browser and in the software rasteriser alike, so it adds
        // nothing to the picture -- but Chrome's closePath costs time in
        // proportion to the whole path built so far, and ten thousand of them
        // in one run made this bake quadratic: a full second of frozen frame
        // (at 4x CPU throttle) on the first frame of every game, measured
        // 2026-10-03.
        const std::vector<Vec2>& ring = *solid.ring;
        for (std::size_t i = 0; i < ring.size(); ++i) {
            const Vec2 point = toBox((ring[i] + solid.origin) * worldScale);
            if (i == 0) run.moveTo(static_cast<float>(point.x), static_cast<float>(point.y));
            else run.lineTo(static_cast<float>(point.x), static_cast<float>(point.y));
        }
    });
    fillRun();

    static const std::vector<MapElement> kNoElements;
    for (const MapElement& element :
         annotations != nullptr ? annotations->elements() : kNoElements) {
        const bool pad = element.kind == MapElementKind::Teleporter;
        const bool npc = element.kind == MapElementKind::Npc;
        if ((!pad && !npc) || element.padId == "rift") continue;
        // Gates with a loaded destination are drawn by the live marker and label pass.
        if (pad && !element.targetMap.empty()) {
            bool found = false;
            const Realm destination = worldMaps_.realmOfId(element.targetMap, found);
            if (found && worldMaps_.forRealm(destination)) continue;
        }
        // An area's NPC stands somewhere in it that the server picks: there
        // is no one spot to mark, and its middle would be a lie.
        if (npc && element.npcRoams()) continue;
        const Vec2 dot = toBox(element.centre());
        // Strictly inside, as the reference's test is: a zero-sized teleporter
        // sitting on the box's own edge is a dot the browser does not draw,
        // and a tolerance here would paint a clipped one it never shows.
        if (dot.x <= 0 || dot.x >= kMinimapSize || dot.y <= 0 || dot.y >= kMinimapSize) continue;
        // Green, never gold: gold marks a teleporter that hands the player to
        // another server, and this build has no such thing to mark. An NPC is
        // marked in its own mob's colour -- the oracle's flower yellow -- and
        // a size up, because it is somewhere a player goes on purpose.
        std::uint32_t color = 0x00FF00u;
        float radius = 3.0f;
        if (npc) {
            const std::uint16_t mob = content().mobIndex(element.npcId);
            if (mob == kInvalidIndex) continue;
            color = static_cast<std::uint32_t>(content().mob(mob).colorRgba >> 8);
            radius = 4.0f;
        }
        setFill(walls, color);
        walls.fillCircle(static_cast<float>(dot.x), static_cast<float>(dot.y), radius);
        setStroke(walls, kInk);
        walls.setLineWidth(1.0f);
        walls.strokeCircle(static_cast<float>(dot.x), static_cast<float>(dot.y), radius);
    }

    // The two bakes the corner shows: the ground, then the wall layer laid
    // over it pixel for pixel. The blit is in raw pixels (identity transform,
    // the source's own size), so the walls land exactly where they were
    // rasterised rather than being resampled through the design scale.
    const auto compose = [&](bool bands) {
        auto bake = newBake();
        if (!bake) return bake;
        paintGround(*bake, bands);
        bake->save();
        bake->resetTransform();
        bake->drawCanvas(walls, 0, 0);
        bake->restore();
        return bake;
    };
    minimapStatic_ = compose(false);
    minimapStaticGlow_ = compose(true);
    minimapRealm_ = realm;
    minimapCols_ = cols;
    minimapRows_ = rows;
    minimapDensity_ = density;
    return rarityGlow ? minimapStaticGlow_.get() : minimapStatic_.get();
}

bool App::canShowMinimap() const {
    const auto realm = net_.view().realm();
    if (realm == Realm::Arena) return false;
    if (realm == Realm::Maze) return true;
    const auto* map = worldMaps_.forRealm(realm);
    return !map || map->showsMinimap() || (map->biome() == "pyramid" && net_.pyramidMapRevealed);
}

static double mapOffsetAfterZoom(double offset, double pointer, double ratio, double extra) {
    return std::clamp(pointer + (offset - pointer) * ratio, -extra, 0.0);
}

Rect App::minimapBounds(bool expanded) const {
    const double w = window_.width();
    const double h = window_.height();
    if (!expanded) return {w - kMinimapSize - kMinimapPadding, hudPanelTop(w) + hudPanelHeaderHeight(hudPanelDensity(window_)), kMinimapSize, kMinimapSize};
    const double side = std::max(1.0, std::min({w - 32.0, h - 84.0, 620.0}));
    return {(w - side) * 0.5, (h - side) * 0.5, side, side};
}

Rect App::minimapCloseBounds() const {
    const Rect map = minimapBounds(true);
    return {map.right() - 32.0, map.y - 36.0, 32.0, 30.0};
}

void App::updateMinimapControls() {
    auto& settings = menus_.settings();
    const Rect toggle = hudPanelToggle(window_.width(), hudPanelDensity(window_));
    const Vec2 pointer{window_.mouseX(), window_.mouseY()};
    const auto& touchEvents = window_.touchEvents();
    const auto bossButton = [&](Vec2 point) {
        return bossBarToggle_.w > 0 && bossBarToggle_.contains(point);
    };
    const bool pressed = window_.mousePressed(MouseButton::Left) &&
                         (toggle.contains(pointer) || bossButton(pointer));
    bool bossTouched = false;
    const bool enabled = !menus_.anyOpen() && !minimapExpanded_;
    bool touched = false;
    bool captured = !hudPanelTouches_.empty() || hudPanelMouseHeld_;
    hudPanelTouches_.erase(std::remove_if(hudPanelTouches_.begin(), hudPanelTouches_.end(), [&](auto id) {
        return std::none_of(window_.touches().begin(), window_.touches().end(),
                            [&](const auto& point) { return point.id == id; });
    }), hudPanelTouches_.end());
    for (const auto& event : touchEvents) {
        const Vec2 at{event.point.x, event.point.y};
        if (enabled && event.phase == TouchPhase::Began && (toggle.contains(at) || bossButton(at)) &&
            !tutorial_.capturesMouse(at)) {
            bossTouched |= bossButton(at);
            hudPanelTouches_.push_back(event.point.id);
            touched = true;
        }
    }
    hudPanelMouseHeld_ = window_.mouseDown(MouseButton::Left) &&
        (hudPanelMouseHeld_ || (enabled && pressed));
    // Own the entire press, including release and dragging outside the button.
    hudPanelControlUsed_ = captured || !hudPanelTouches_.empty() || hudPanelMouseHeld_ ||
        (enabled && (toggle.contains(pointer) || bossButton(pointer)));
    if (enabled && !tutorial_.capturesMouse(pointer) && (pressed || touched)) {
        if (bossTouched || (pressed && bossButton(pointer))) {
            compactBossBars_ = !compactBossBars_;
            hudPanelControlUsed_ = true;
            return;
        }
        settings.hudPanelsCollapsed = !settings.hudPanelsCollapsed;
        settings.settingsDirty = true;
        onlineRosterBox_ = {};
        hudPanelControlUsed_ = true;
        return;
    }
    if (!canShowMinimap() || menus_.anyOpen()) {
        minimapExpanded_ = false;
        return;
    }
    const auto mouse = Vec2{window_.mouseX(), window_.mouseY()};
    const bool key = !keyboardCaptured() && !window_.ctrlHeld() &&
        (window_.keyPressed(Key::M) || (minimapExpanded_ && window_.keyPressed(Key::Escape)));
    const bool close = minimapExpanded_ && window_.mousePressed(MouseButton::Left) &&
        minimapCloseBounds().contains(mouse) && !tutorial_.capturesMouse(mouse);
    const Rect map = minimapBounds(minimapExpanded_);
    if (minimapExpanded_ && !chatOpen_ && !close && !key) {
        const bool inside = map.contains(mouse) && !tutorial_.capturesMouse(mouse);
        if (inside && window_.wheelDelta() != 0) {
            const double old = mapMagnification_;
            mapMagnification_ = std::clamp(old * std::pow(1.25, window_.wheelDelta()), 1.0, 4.0);
            const double extra = map.w * (mapMagnification_ - 1.0);
            mapOffset_.x = mapOffsetAfterZoom(mapOffset_.x, mouse.x-map.x, mapMagnification_/old, extra);
            mapOffset_.y = mapOffsetAfterZoom(mapOffset_.y, mouse.y-map.y, mapMagnification_/old, extra);
            mapDragging_ = false;
        }
        if (inside && window_.mousePressed(MouseButton::Left) && mapMagnification_ > 1.0) {
            mapDragging_ = true;
            mapDragAnchor_ = mouse - mapOffset_;
        }
        if (!window_.mouseDown(MouseButton::Left)) mapDragging_ = false;
        if (mapDragging_) {
            const double extra = map.w * (mapMagnification_ - 1.0);
            mapOffset_.x = std::clamp(mouse.x - mapDragAnchor_.x, -extra, 0.0);
            mapOffset_.y = std::clamp(mouse.y - mapDragAnchor_.y, -extra, 0.0);
        }
    }
    const auto& touches = window_.touchEvents();
    const bool tap = !chatOpen_ && std::any_of(touches.begin(), touches.end(), [&](const TouchEvent& event) {
        if (event.phase != TouchPhase::Began) return false;
        const Vec2 at{event.point.x, event.point.y};
        return map.contains(at) && !tutorial_.capturesMouse(at) &&
               (minimapExpanded_ || !menus_.capturesMouse(at));
    });
    if (key || tap || close) {
        minimapExpanded_ = !minimapExpanded_;
        mapMagnification_ = 1.0;
        mapOffset_ = {};
        mapDragging_ = false;
        minimapControlUsed_ = true;
    }
}

struct MinimapPlayerPolicy {
    bool inRift = false;
    bool allowsRosterMarkers() const { return !inRift; }
    std::string label(std::string_view received, bool teammate) const {
        if (inRift && !teammate) return ui::trEnZh("Rift Player", "裂隙玩家");
        return received.empty() ? std::string(ui::tr(ui::Msg::Flower)) : std::string(received);
    }
};

static MinimapPlayerPolicy minimapPlayerPolicy(const MapData* map) {
    return {map && map->id().rfind("rift_", 0) == 0};
}

static void paintMinimapTerrain(Canvas& canvas, const Canvas& baked, const Rect& box,
                               bool transparent) {
    canvas.save();
    if (transparent) canvas.setGlobalAlpha(0.55f);
    canvas.drawCanvas(baked, static_cast<float>(box.x), static_cast<float>(box.y),
                      static_cast<float>(box.w), static_cast<float>(box.h));
    canvas.restore();
}

void App::drawMinimap(Canvas& canvas, bool expanded) {
    const Realm realm = net_.view().realm();
    if (realm == Realm::Arena) {
        drawArenaLeaderboard(canvas);
        return;
    }
    if (!canShowMinimap()) return;
    const Rect viewport = minimapBounds(expanded);
    Rect box = viewport;
    if (expanded) {
        box.x += mapOffset_.x;
        box.y += mapOffset_.y;
        box.w *= mapMagnification_;
        box.h *= mapMagnification_;
    }
    const bool transparent = !expanded && menus_.settings().transparentMinimap;
    if (expanded) {
        setFill(canvas, 0x10151Bu, 0.72);
        canvas.fillRect(0, 0, static_cast<float>(window_.width()), static_cast<float>(window_.height()));
        const Rect close = minimapCloseBounds();
        const bool hovered = close.contains({window_.mouseX(), window_.mouseY()});
        drawFlorrClose(canvas, close, hovered, hovered && window_.mouseDown(MouseButton::Left));
        if (hovered) window_.setCursorShape(CursorShape::Hand);
    }
    if (realm == Realm::Maze) {
        drawMazeMinimap(canvas, box, transparent);
        return;
    }
    canvas.save();
    canvas.beginPath();
    canvas.rect(viewport.x, viewport.y, viewport.w, viewport.h);
    canvas.clip();
    const double x = box.x;
    const double y = box.y;
    const double side = box.w;

    // Fit the whole realm in both views, letterboxing non-square maps.
    const MinimapFit fit = minimapFit(net_.terrain().realmExtent(realm), side);
    const Vec2 me = net_.view().selfDrawnPosition();


    if (const Canvas* baked = minimapStatic(altMode_))
        paintMinimapTerrain(canvas, *baked, box, transparent);

    canvas.save();
    canvas.beginPath();
    canvas.rect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(side),
                static_cast<float>(side));
    canvas.clip();
    std::vector<MapLabel> labels;
    const double reach = net_.view().self().pickupReach * fit.scale;
    if (expanded && reach > 0 && reach < side * 2) {
        const Vec2 centre = fit.toBox(me);
        canvas.save();
        setStroke(canvas, 0x99FFDBu);
        canvas.setLineWidth(1.6f);
        canvas.strokeCircle(float(x + centre.x), float(y + centre.y), float(reach));
        canvas.restore();
    }
    std::vector<MapDot> squadDots;
    const auto dot = [&](Vec2 world, double radius, std::uint32_t fill, bool outlined,
                         const std::string& label, MapLabelPriority priority) {
        const Vec2 box = fit.toBox(world);
        const double dx = x + box.x;
        const double dy = y + box.y;
        // Strictly inside, as the reference tests it: a body outside the map's
        // own rectangle -- in the letterbox bar, or off the map altogether --
        // is not on this map and gets no dot.
        if (dx <= x || dx >= x + side || dy <= y || dy >= y + side) return;
        const MapDot marker{{dx, dy}, radius, fill, outlined};
        if (priority == MapLabelPriority::Squad) squadDots.push_back(marker);
        else paintMapDot(canvas, marker);
        if (!label.empty()) labels.push_back({{dx, dy - radius - 2.0}, label, priority});
    };
    const MapData* map = worldMaps_.forRealm(realm);
    const auto* grove = map ? canopy::region(map->templateId()) : nullptr;
    if (grove && expanded) {
        const double tile = kTileSize * map->worldScale();
        for (int i = 0; i < grove->size; ++i) {
            const auto& zone = grove->first[i];
            const Vec2 pos = fit.toBox({(zone.x + 0.5) * tile, (zone.y + 0.5) * tile});
            labels.push_back({{x + pos.x, y + pos.y - 10.0}, trEnZh(zone.en, zone.zh),
                              MapLabelPriority::Zone});
        }
    }
    if (minimapPortalMap_ != map || minimapPortalLanguage_ != ui::language()) {
        minimapPortals_.clear();
        minimapPortalMap_ = map;
        minimapPortalLanguage_ = ui::language();
        if (map) {
            for (const auto& element : map->elements()) {
                // The damage trial starts only at the fixed Apex dummy.
                if (element.kind == MapElementKind::Npc && element.npcId == "target_dummy" &&
                    element.npcRarity == Rarity::Ascendant && !element.npcRoams() && !element.npcEveryRarity) {
                    minimapPortals_.push_back({element.centre(), trEnZh("Apex dummy", "Apex 木桩"),
                                               false, false, true});
                    continue;
                }
                if (element.kind != MapElementKind::Teleporter || element.targetMap.empty()) continue;
                if (element.padId == "rift") {
                    minimapPortals_.push_back({element.centre(), "", true, false});
                    continue;
                }
                bool found = false;
                const Realm target = worldMaps_.realmOfId(element.targetMap, found);
                const MapData* dest = found ? worldMaps_.forRealm(target) : nullptr;
                if (!dest) continue;
                if (grove && element.targetMap == map->templateId() && !element.label.empty()) {
                    const char* station = element.targetSpawn == "ring_5" ? "West" :
                                          element.targetSpawn == "ring_7" ? "East" : "North";
                    const std::string hint = language() == Language::Zh
                        ? "回程 · " + element.label
                        : std::string("Return · Market ") + station;
                    minimapPortals_.push_back({element.centre(), hint, false, false});
                    continue;
                }
                const auto& fallback = dest->displayName().empty() ? dest->id() : dest->displayName();
                const bool arcane = element.targetMap == "veil_void" ||
                                    element.targetMap == "veil_astral" || element.targetMap == "veil_null";
                minimapPortals_.push_back({element.centre(), ui::biomeTr(dest->templateId(), fallback.c_str()),
                                           false, arcane});
            }
        }
    }
    for (const auto& portal : minimapPortals_) {
        if (portal.practice) {
            dot(portal.centre, expanded ? 5.0 : 3.5, 0xFF914Au, true,
                expanded ? portal.name : "", MapLabelPriority::Zone);
        } else if (portal.rift) {
            const bool open = net_.riftOpen();
            dot(portal.centre, open ? 5.0 : 4.0, open ? 0xDAA7FFu : 0xA6A8B0u, true,
                riftEntranceMinimapLabel(open), MapLabelPriority::RiftEntrance);
        } else {
            if (grove && portal.name.find(trEnZh("Return · ", "回程 · ")) == 0) {
                dot(portal.centre, expanded ? 5.0 : 3.0, 0xFFE184u, true,
                    expanded ? portal.name : "", MapLabelPriority::Portal);
                continue;
            }
            dot(portal.centre, portal.arcane ? 4.0 : 3.0, portal.arcane ? 0xBE9CEAu : 0x00FF00u,
                true, portal.name, MapLabelPriority::Portal);
        }
    }

    // AOI stream first (fresh); then OnlineRoster fills in far-away humans the
    // viewport never carries. Bots only exist in AOI -- they are not sessions.
    const SquadState& squad = net_.squad();
    const auto* worldMaps = renderer_.worldMaps();
    const auto playerPolicy = minimapPlayerPolicy(worldMaps ? worldMaps->forRealm(realm) : nullptr);
    for (const auto* member : net_.view().displayLists().players) {
        const RemoteEntity& entity = *member;
        if (entity.isSelf()) continue;
        const bool squadmate = squad.contains(entity.netId);
        const std::string label = playerPolicy.label(entity.name, squadmate);
        const auto priority = playerLabelPriority(net_.guild(), entity.guildName, squadmate, !playerPolicy.inRift);
        dot(entity.position, 4.0, playerMapDotColor(priority), true, label, priority);
    }
    const std::string selfName =
        net_.profile().username.empty() ? std::string(tr(Msg::You)) : net_.profile().username;
    const std::uint8_t myRealm = static_cast<std::uint8_t>(realm);
    for (const auto& row : net_.onlineRoster()) {
        if (!playerPolicy.allowsRosterMarkers()) break;
        Vec2 at;bool projected=false;
        if(!row.mapPosition(myRealm,at,projected))continue;
        if (row.alreadyVisibleOnMap(net_.view())) continue;
        const std::string markerLabel=row.name+(projected?(ui::language()==ui::Language::Zh?"（白蚁丘内）":" (inside mound)"):"");
        const bool squadmate = squad.contains(row.bodyNetId);
        const auto priority = playerLabelPriority(net_.guild(), row.guild, squadmate);
        dot(at, 4.0, playerMapDotColor(priority), true, markerLabel, priority);
    }
    // Keep squadmates above unrelated dots from either position stream.
    for (const auto& marker : squadDots) paintMapDot(canvas, marker);
    // Keep the self marker clear of the minimap edge even at a world boundary.
    constexpr double selfRadius = 7.0;
    const Vec2 projected = fit.toBox(me);
    const Vec2 selfAt{
        x + clamp(projected.x, selfRadius, side - selfRadius),
        y + clamp(projected.y, selfRadius, side - selfRadius),
    };
    labels.push_back({{selfAt.x, selfAt.y - selfRadius - 2.0}, selfName, MapLabelPriority::Self});

    // The camera's own rectangle, inside the clip, with hitboxes on. The
    // reference strokes it from cameraX/cameraY, which are the world-space TOP
    // LEFT of the view (core.ts:418-424), so it is visibleWorld() here and not
    // the camera centre. A whole map in 200 units makes it small, which is
    // exactly what it is: the view is a hundredth of this map.
    if (menus_.settings().render.hitboxes) {
        const Rect view = camera_.visibleWorld();
        const Vec2 corner = fit.toBox({view.x, view.y});
        setStroke(canvas, kInk);
        canvas.setLineWidth(2.0f);
        canvas.beginPath();
        canvas.rect(static_cast<float>(x + corner.x), static_cast<float>(y + corner.y),
                    static_cast<float>(view.w * fit.scale),
                    static_cast<float>(view.h * fit.scale));
        canvas.stroke();
    }
    paintMapLabels(canvas, box, labels);
    // The dark edge and white ring keep the blue centre visible on any map colour.
    setFill(canvas, kInk);
    canvas.fillCircle(static_cast<float>(selfAt.x), static_cast<float>(selfAt.y), selfRadius);
    setFill(canvas, 0xFFFFFFu);
    canvas.fillCircle(static_cast<float>(selfAt.x), static_cast<float>(selfAt.y), 5.5f);
    setFill(canvas, 0x0D57E8u);
    canvas.fillCircle(static_cast<float>(selfAt.x), static_cast<float>(selfAt.y), 3.5f);
    canvas.restore();

    canvas.save();
    setStroke(canvas, 0xFFD700u);
    canvas.setLineWidth(2.0f);
    canvas.setLineJoin("miter");
    canvas.beginPath();
    canvas.rect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(side),
                static_cast<float>(side));
    canvas.stroke();
    canvas.restore();

    canvas.restore();
    // The caption names the MAP, because the map is what the corner shows.
    // It used to name the biome of the section under the flower, which is what
    // the reference captioned a one-ninth-of-the-world minimap with; there are
    // several maps now and each is drawn whole, so its own name is the label
    // that means something.
    //
    // A client whose annotations did not load -- worldMaps_.load() failing is
    // a warning, not a refusal to start -- has no name for the map and gets NO
    // caption. The old fallback was the biome of the ground under the flower,
    // which is biomeOf(sectionAt(p)): the fixed 20000-unit nine-square grid of
    // a world that no longer exists. On a 38400-unit map it renamed the corner
    // as the player walked past x = 20000, which is the section jump this
    // minimap was rewritten to be rid of -- better no label than one that
    // moves.
    const MapData* named = worldMaps_.forRealm(realm);
    if (named != nullptr) {
        TextStyle caption;
        caption.size = 14.0;
        caption.align = Align::Centre;
        caption.baseline = Baseline::Alphabetic;
        const std::string& captionText =
            named->displayName().empty() ? named->id() : named->displayName();
        const auto& id = named->templateId();
        const bool useTranslation = named->biome() == "bio" || named->biome() == "jurassic" ||
                                    id == "wave" || id.rfind("rift_", 0) == 0;
        const char* localized = useTranslation ? ui::biomeTr(id, captionText.c_str()) : captionText.c_str();
        if (grove) {
            const double tile = kTileSize * named->worldScale();
            if (const auto* zone = groveZoneAt(*named, *grove, static_cast<int>(std::floor(me.x / tile)),
                                               static_cast<int>(std::floor(me.y / tile)))) {
                const int surface = net_.terrain().groveSurface(me, realm);
                const char* name = trEnZh(zone->en, zone->zh);
                text(canvas, surface ? trEnZh(name, canopy::label(surface)) : name,
                     viewport.x + viewport.w * 0.5, viewport.bottom() + 18.0, caption);
                return;
            }
        }
        text(canvas, localized, viewport.x + viewport.w * 0.5, viewport.bottom() + 18.0, caption);
    }
}

bool App::scrollOnlineRoster() {
    if (window_.wheelDelta() == 0) return false;
    if (onlineRosterBox_.w <= 0) return false;
    const Vec2 mouse{window_.mouseX(), window_.mouseY()};
    if (!onlineRosterBox_.contains(mouse) || menus_.capturesMouse(mouse)) return false;
    onlineRosterScroll_.offset -= window_.wheelDelta() * kRosterWheelStep;
    return true;
}

namespace {
double rosterLocationWidth(Canvas& canvas, const std::string& location,
                           double textSize, double rowWidth) {
    const double identityMinimum = std::min(48.0, rowWidth * 0.33);
    return std::min(textWidth(canvas, location, textSize) + 2.0, rowWidth - identityMinimum);
}
} // namespace

static int playersOnCurrentMap(const std::vector<NetClient::OnlineRosterEntry>& roster, Realm realm) {
    return static_cast<int>(std::count_if(roster.begin(), roster.end(), [realm](const auto& row) {
        return row.sameShard && row.placed && row.realm == static_cast<std::uint8_t>(realm);
    }));
}

void App::drawOnlineRoster(Canvas& canvas) {
    onlineRosterBox_ = {};
    const auto& settings = menus_.settings();
    const Rect toggle = hudPanelToggle(canvas.width(), hudPanelDensity(window_));
    const bool hovered = toggle.contains({window_.mouseX(), window_.mouseY()});
    const bool zh = ui::language() == ui::Language::Zh;
    std::string caption = settings.hudPanelsCollapsed
        ? (zh ? "展开在线列表" : "Show online list")
        : (zh ? "收起在线列表" : "Hide online list");
    if (const int standing = net_.riftStanding(); standing > 0) {
        const auto count = std::to_string(standing);
        caption = zh ? "裂隙剩余 " + count + " 人" : "Rift · " + count + " left";
        caption += settings.hudPanelsCollapsed ? "  +" : "  −";
    }
    ui::ButtonStyle toggleStyle;
    toggleStyle.textSize = 13.0 * hudPanelScale(hudPanelDensity(window_));
    toggleStyle.shrinkToFit = true;
    ui::button(canvas, toggle, caption, hovered, hovered && window_.mouseDown(MouseButton::Left), toggleStyle);
    if (hovered) window_.setCursorShape(CursorShape::Hand);
    if (settings.hudPanelsCollapsed) return;
    const auto& roster = net_.onlineRoster();
    // Nothing to show until the first push; keeps the corner clean on connect.
    if (roster.empty() && !net_.haveSession()) {
        onlineRosterScroll_ = {};
        return;
    }

    const double x = canvas.width() - kRosterWidth - kMinimapPadding;
    double y = hudPanelTop(canvas.width()) + hudPanelHeaderHeight(hudPanelDensity(window_)) + kMinimapSize + kRosterGap;
    if (net_.view().realm() == Realm::Arena) {
        const auto players = net_.view().displayLists().players.size();
        const double boardHeight = 62.0 + 24.0 * std::min<std::size_t>(10, players);
        y = std::max(y, hudPanelTop(canvas.width()) + 10.0 + hudPanelHeaderHeight(hudPanelDensity(window_)) + boardHeight + kRosterGap);
    }
    // Leave room above the bottom HUD / chat; never eat the whole screen.
    double bottom = canvas.height() - 140.0;
    if (touchControlsVisible()) {
        for (const Rect& control : mobile_.hitBounds())
            if (control.right() > x && control.x < canvas.width() && control.y > y)
                bottom = std::min(bottom, control.y - 10.0);
    }
    const Rect rotation = menus_.rotationDialBounds();
    if (rotation.w > 0 && rotation.right() > x && rotation.x < canvas.width() && rotation.y > y)
        bottom = std::min(bottom, rotation.y - 10.0);
    const double maxH = std::max(48.0, bottom - y);
    const double boxH = std::min(kRosterHeight, maxH);
    onlineRosterBox_ = {x, y, kRosterWidth, boxH};

    canvas.save();
    setFill(canvas, 0x141419u, kOverlayPlateAlpha);
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(kRosterWidth),
                     static_cast<float>(boxH), 6.0f);
    canvas.fill();
    setStroke(canvas, 0xFFD700u);
    canvas.setLineWidth(1.5f);
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(kRosterWidth),
                     static_cast<float>(boxH), 6.0f);
    canvas.stroke();

    TextStyle header;
    header.size = 12.0;
    header.fill = kPaper;
    header.align = Align::Left;
    header.baseline = Baseline::Middle;
    std::string title = std::string(tr(Msg::Online)) + " " + std::to_string(roster.size());
    const auto realm = net_.view().realm();
    const auto* maps = renderer_.worldMaps();
    if (maps && net_.riftStanding() == 0 && realm != Realm::Arena &&
        minimapPlayerPolicy(maps->forRealm(realm)).allowsRosterMarkers()) {
        title += (zh ? "  ·  本图 " : "  ·  On map ") + std::to_string(playersOnCurrentMap(roster, realm));
    }
    text(canvas, title, x + 8.0, y + kRosterHeader * 0.5, header);

    const double listTop = y + kRosterHeader;
    const double listH = std::max(0.0, boxH - kRosterHeader - 4.0);
    const Rect listBox{x + 1.0, listTop, kRosterWidth - 2.0, listH};
    onlineRosterScroll_.viewHeight = listH;
    onlineRosterScroll_.contentHeight = static_cast<double>(roster.size()) * kRosterRow;
    const Vec2 mouse{window_.mouseX(), window_.mouseY()};
    if (!menus_.capturesMouse(mouse) || onlineRosterScroll_.thumbGrab)
        ui::updateListScroll(window_, listBox, onlineRosterScroll_);
    else
        onlineRosterScroll_.offset = clamp(onlineRosterScroll_.offset, 0.0, onlineRosterScroll_.maxOffset());
    const Rect rows = ui::listScrollContent(listBox, onlineRosterScroll_);

    canvas.beginPath();
    canvas.rect(static_cast<float>(rows.x), static_cast<float>(rows.y),
                static_cast<float>(rows.w), static_cast<float>(rows.h));
    canvas.clip();

    TextStyle rowStyle;
    rowStyle.size = 10.0;
    rowStyle.fill = 0xCFC3B0u;
    rowStyle.align = Align::Left;
    rowStyle.baseline = Baseline::Middle;

    // Only paint rows that intersect the clip — cheap with dozens of players.
    const int first = static_cast<int>(onlineRosterScroll_.offset / kRosterRow);
    const int last = static_cast<int>(
        std::ceil((onlineRosterScroll_.offset + listH) / kRosterRow));
    const int n = static_cast<int>(roster.size());
    for (int i = std::max(0, first); i < std::min(n, last); ++i) {
        const auto& entry = roster[static_cast<std::size_t>(i)];
        const double cy =
            listTop + (static_cast<double>(i) + 0.5) * kRosterRow - onlineRosterScroll_.offset;
        std::string line = entry.name + "  Lv" + std::to_string(entry.level);
        if (!entry.guild.empty()) line += "  [" + entry.guild + "]";
        std::string locationLabel;
        if (!entry.location.empty()) {
            const auto& location = entry.location;
            std::string_view name = location;
            std::string_view prefix;
            if (name.substr(0, 13) == "Prestige III ") {
                prefix = "prestige_3_";
                name.remove_prefix(13);
            } else if (name.substr(0, 12) == "Prestige II ") {
                prefix = "prestige_2_";
                name.remove_prefix(12);
            } else if (name.substr(0, 9) == "Prestige ") {
                prefix = "prestige_";
                name.remove_prefix(9);
            }
            const char* biome = (name == "Fern Age" || name == "jurassic") ? "jurassic" :
                name == "Amberwild" ? "jurassic_pangea" :
                name == "Riftbed" ? "jurassic_tectonics" :
                name == "Sporeheart" ? "bio" :
                name == "Veinmaze" ? "bio_micro" :
                name == "Seedvault" ? "bio_lab" :
                name == "Mirrordeep" ? "veil_void" : name == "Starwake" ? "veil_astral" :
                name == "Stillwell" ? "veil_null" : name == "Frostridge" ? "veil_arctic" :
                name == "Icefall" ? "veil_glacier" : name == "Aurora" ? "veil_polar" : nullptr;
            locationLabel = location == "Rift" && zh ? "裂隙" :
                biome ? ui::biomeTr(std::string(prefix) + biome, location.c_str()) : location;
        } else {
            locationLabel = tr(Msg::LobbyParen);
        }
        const double badgeWidth = entry.shard ? 42.0 : 0.0;
        const double rowWidth = rows.w - 14.0 - badgeWidth;
        constexpr double columnGap = 8.0;
        locationLabel = std::to_string(entry.locationCount) + " · " + locationLabel;
        const double locationWidth = rosterLocationWidth(canvas, locationLabel, rowStyle.size, rowWidth);
        const double identityWidth = std::max(0.0, rowWidth - locationWidth - columnGap);
        text(canvas, ellipsize(line, rowStyle.size, identityWidth), rows.x + 7.0, cy, rowStyle);
        TextStyle locationStyle = rowStyle;
        locationStyle.align = Align::Right;
        text(canvas, ellipsize(locationLabel, rowStyle.size, locationWidth),
             rows.right() - 7.0 - badgeWidth, cy, locationStyle);
        if(entry.shard) {
            TextStyle badge=rowStyle;badge.align=Align::Right;
            badge.fill=entry.shard==1?0xA8DBFFu:0xE4BEFFu;
            const bool zh=ui::language()==ui::Language::Zh;
            text(canvas,entry.shard==1?(zh?"一服":"S1"):(zh?"二服":"S2"),rows.right() - 7.0, cy, badge);
        }
    }
    canvas.restore();

    ui::drawListScrollbar(canvas, listBox, onlineRosterScroll_, 0xFFD700u);
}

// ---------------------------------------------------------------------------
// The maze, and the arena's scoreboard
// ---------------------------------------------------------------------------

const Canvas* App::mazeMinimapStatic() {
    const Maze& maze = activeMaze();
    const double density = window_.uiScale();
    if (mazeMinimapStatic_ && mazeMinimapStatic_->canDraw() && mazeMinimapDay_ == maze.day() && mazeMinimapDensity_ == density) {
        return mazeMinimapStatic_.get();
    }
    const int dim = maze.gridDim();
    if (dim <= 0) return nullptr;

    const int bakeSide = std::max(1, static_cast<int>(std::lround(kMinimapSize * density)));
    auto baked = std::make_unique<Canvas>(Canvas::createVirtual(bakeSide, bakeSide));
    if (!baked->canDraw()) return nullptr;
    Canvas& map = *baked;
    map.scale(static_cast<float>(density), static_cast<float>(density));
    const double s = kMinimapSize / dim;   // design units per maze cell

    // Dark backdrop: the walls.
    setFill(map, 0x141419u, kOverlayPlateAlpha);
    map.fillRect(0, 0, static_cast<float>(kMinimapSize), static_cast<float>(kMinimapSize));

    // Walkable shapes in white, corner cells with the same fillet geometry
    // the world view draws -- the complement of the wall shape: a quarter-disc
    // around the corner vertex for a convex floor corner, the carved curved
    // triangle for a concave wall cell.
    setFill(map, 0xFFFFFFu, 0.92);
    for (int gy = 0; gy < dim; ++gy) {
        for (int gx = 0; gx < dim; ++gx) {
            const int v = maze.cellValue(gx, gy);
            if (v == 0) continue;
            const double x0 = gx * s;
            const double y0 = gy * s;
            map.beginPath();
            if (v == 1) {
                map.rect(static_cast<float>(x0), static_cast<float>(y0),
                         static_cast<float>(s + 0.5), static_cast<float>(s + 0.5));
                map.fill();
                continue;
            }
            const int left = (v >> 1) & 1;
            const int top = v & 1;
            const int concave = (v >> 3) & 1;
            const double cx = x0 + left * s;
            const double cy = y0 + top * s;
            const double sx = concave ? x0 + (1 - left) * s : cx;
            const double sy = concave ? y0 + (1 - top) * s : cy;
            const double a0 = mazeFilletStartAngle(v);
            map.moveTo(static_cast<float>(sx), static_cast<float>(sy));
            map.arc(static_cast<float>(cx), static_cast<float>(cy), static_cast<float>(s),
                    static_cast<float>(a0), static_cast<float>(a0 + kPi * 0.5), false);
            map.fill();
        }
    }

    // Depth-zone tint over the corridors; walls carry none.
    for (int gy = 0; gy < dim; ++gy) {
        for (int gx = 0; gx < dim; ++gx) {
            const int v = maze.cellValue(gx, gy);
            if (v == 0 || (v >= 12 && v <= 15)) continue;
            const int zone = maze.zoneOfCell(gx, gy);
            if (zone < 0 || zone >= kMazeZoneCount) continue;
            setFill(map, kMazeZoneTints[static_cast<std::size_t>(zone)], kMazeZoneTintAlpha);
            map.fillRect(static_cast<float>(gx * s), static_cast<float>(gy * s),
                         static_cast<float>(s + 0.5), static_cast<float>(s + 0.5));
        }
    }

    mazeMinimapStatic_ = std::move(baked);
    mazeMinimapDay_ = maze.day();
    mazeMinimapDensity_ = density;
    return mazeMinimapStatic_.get();
}

void App::drawMazeMinimap(Canvas& canvas, const Rect& box, bool transparent) {
    const Maze& maze = activeMaze();
    const double x = box.x;
    const double y = box.y;
    const double side = box.w;
    const double size = maze.worldSize();
    if (!(size > 0.0)) return;
    const double scale = side / size;

    const Rect viewport = minimapBounds(minimapExpanded_);
    canvas.save();
    canvas.beginPath();
    canvas.rect(viewport.x, viewport.y, viewport.w, viewport.h);
    canvas.clip();
    if (const Canvas* baked = mazeMinimapStatic())
        paintMinimapTerrain(canvas, *baked, box, transparent);

    canvas.save();
    canvas.beginPath();
    canvas.rect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(side),
                static_cast<float>(side));
    canvas.clip();
    // AOI + OnlineRoster (same realm), labeled — roster covers far humans.
    std::vector<MapLabel> labels;
    std::vector<MapDot> squadDots;
    const auto dot = [&](Vec2 world, double radius, std::uint32_t fill, bool outlined,
                         const std::string& label, MapLabelPriority priority) {
        const double dx = x + (world.x - kMazeOriginX) * scale;
        const double dy = y + (world.y - kMazeOriginY) * scale;
        const MapDot marker{{dx, dy}, radius, fill, outlined};
        if (priority == MapLabelPriority::Squad) squadDots.push_back(marker);
        else paintMapDot(canvas, marker);
        if (!label.empty()) labels.push_back({{dx, dy - radius - 2.0}, label, priority});
    };
    const SquadState& squad = net_.squad();
    for (const auto* member : net_.view().displayLists().players) {
        const RemoteEntity& entity = *member;
        if (entity.isSelf()) continue;
        const bool squadmate = squad.contains(entity.netId);
        const std::string label =
            entity.name.empty() ? std::string(tr(Msg::Flower)) : entity.name;
        const auto priority = playerLabelPriority(net_.guild(), entity.guildName, squadmate);
        dot(entity.position, 4.0, playerMapDotColor(priority), true, label, priority);
    }
    const std::string selfName =
        net_.profile().username.empty() ? std::string(tr(Msg::You)) : net_.profile().username;
    constexpr std::uint8_t kMazeRealm = static_cast<std::uint8_t>(Realm::Maze);
    for (const auto& row : net_.onlineRoster()) {
        if (!row.sameShard || !row.placed || row.realm != kMazeRealm ||
            row.alreadyVisibleOnMap(net_.view())) continue;
        const Vec2 at{row.x, row.y};
        const bool squadmate = squad.contains(row.bodyNetId);
        const auto priority = playerLabelPriority(net_.guild(), row.guild, squadmate);
        dot(at, 4.0, playerMapDotColor(priority), true, row.name, priority);
    }
    for (const auto& marker : squadDots) paintMapDot(canvas, marker);
    dot(net_.view().selfDrawnPosition(), 3.0, 0x0000FFu, true, selfName, MapLabelPriority::Self);
    paintMapLabels(canvas, box, labels);
    canvas.restore();

    canvas.save();
    setStroke(canvas, 0xFFD700u);
    canvas.setLineWidth(2.0f);
    canvas.setLineJoin("miter");
    canvas.beginPath();
    canvas.rect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(side),
                static_cast<float>(side));
    canvas.stroke();
    canvas.restore();

    canvas.restore();
    TextStyle caption;
    caption.size = 14.0;
    caption.align = Align::Centre;
    caption.baseline = Baseline::Alphabetic;
    text(canvas, std::string("Maze \xE2\x80\x94 ") + mazeBiomeLabel(maze.biome()),
         viewport.x + viewport.w * 0.5, viewport.bottom() + 18.0, caption);
}

void App::drawArenaLeaderboard(Canvas& canvas) {
    // Every flower in the ring, best score first. Only arena players are ever
    // streamed to an arena client, so the entity table IS the roster.
    struct Row {
        std::string name;
        double score = 0;
    };
    std::vector<Row> rows;
    for (const auto* member : net_.view().displayLists().players) {
        const RemoteEntity& entity = *member;
        rows.push_back({entity.name.empty() ? std::string(tr(Msg::Unnamed)) : entity.name,
                        static_cast<double>(entity.arenaScore)});
    }
    if (rows.empty()) return;
    std::stable_sort(rows.begin(), rows.end(),
                     [](const Row& a, const Row& b) { return a.score > b.score; });
    const std::size_t shown = std::min<std::size_t>(rows.size(), 10);
    const double maxScore = std::max(1.0, rows.front().score);

    // gardn's proportions, as the browser build lays them out: a green pill
    // header with the flower count, a dark container, and a dark pill per row
    // with a flower-coloured progress bar behind centred "Name - Score".
    constexpr double kRowW = 200.0;
    constexpr double kRowH = 20.0;
    constexpr double kRowGap = 4.0;
    constexpr double kHeaderH = 36.0;
    constexpr double kHeaderPadX = 14.0;
    constexpr double kPanelPad = 10.0;
    constexpr double kBorder = 5.0;
    constexpr double kRadius = 7.0;

    const double headerW = kRowW + kHeaderPadX * 2.0;
    const double panelW = headerW + kPanelPad * 2.0;
    const double rowsH = shown * kRowH + (shown > 0 ? shown - 1 : 0) * kRowGap;
    const double panelH = kHeaderH + kPanelPad * 2.0 + rowsH + kPanelPad;
    const double x = canvas.width() - panelW - 20.0;
    const double y = hudPanelTop(canvas.width()) + 10.0 + hudPanelHeaderHeight(hudPanelDensity(window_));

    canvas.save();
    canvas.setLineJoin("round");

    setFill(canvas, 0x555555u);
    setStroke(canvas, 0x454545u);
    canvas.setLineWidth(static_cast<float>(kBorder));
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(panelW),
                     static_cast<float>(panelH), static_cast<float>(kRadius));
    canvas.stroke();
    canvas.fill();

    const double headerX = x + (panelW - headerW) * 0.5;
    const double headerY = y + kPanelPad;
    setFill(canvas, 0x55BB55u);
    setStroke(canvas, 0x469646u);
    canvas.setLineWidth(static_cast<float>(kBorder));
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(headerX), static_cast<float>(headerY),
                     static_cast<float>(headerW), static_cast<float>(kHeaderH),
                     static_cast<float>(kRadius));
    canvas.stroke();
    canvas.fill();

    TextStyle header;
    header.size = 18.0;
    header.fill = 0xFFFFFFu;
    header.stroke = 0x222222u;
    header.align = Align::Centre;
    header.baseline = Baseline::Middle;
    text(canvas,
         language() == Language::Zh
             ? (std::to_string(rows.size()) + " 朵花")
             : (rows.size() == 1 ? std::string("1 Flower")
                                 : std::to_string(rows.size()) + " Flowers"),
         headerX + headerW * 0.5, headerY + kHeaderH * 0.5, header);

    const double rowsX = x + (panelW - kRowW) * 0.5;
    const double rowsY = headerY + kHeaderH + kPanelPad;
    const double rowFont = kRowH * 0.75;
    TextStyle rowStyle;
    rowStyle.size = rowFont;
    rowStyle.fill = 0xFFFFFFu;
    rowStyle.stroke = 0x222222u;
    rowStyle.align = Align::Centre;
    rowStyle.baseline = Baseline::Middle;

    canvas.setLineCap("round");
    for (std::size_t i = 0; i < shown; ++i) {
        const Row& row = rows[i];
        const double rowY = rowsY + i * (kRowH + kRowGap);
        const double cy = rowY + kRowH * 0.5;
        const double ratio = clamp(row.score / maxScore, 0.0, 1.0);
        const double inset = kRowH * 0.5;

        // The dark track, as a thick rounded line.
        setStroke(canvas, 0x222222u);
        canvas.setLineWidth(static_cast<float>(kRowH));
        canvas.beginPath();
        canvas.moveTo(static_cast<float>(rowsX + inset), static_cast<float>(cy));
        canvas.lineTo(static_cast<float>(rowsX + kRowW - inset), static_cast<float>(cy));
        canvas.stroke();

        // The flower-coloured fill, a little narrower so the track shows.
        if (ratio > 0.0) {
            setStroke(canvas, 0xFFE763u);
            canvas.setLineWidth(static_cast<float>(kRowH * 0.8));
            const double segment = (kRowW - kRowH) * ratio;
            canvas.beginPath();
            canvas.moveTo(static_cast<float>(rowsX + inset), static_cast<float>(cy));
            canvas.lineTo(static_cast<float>(rowsX + inset + segment), static_cast<float>(cy));
            canvas.stroke();
        }

        text(canvas, row.name + " - " + arenaScoreLabel(row.score), rowsX + kRowW * 0.5, cy,
             rowStyle);
    }
    canvas.restore();
}

} // namespace flix

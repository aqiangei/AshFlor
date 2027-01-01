// The slot card: the one window the forge, the oracle, the trader and the
// titan are drawn in.
//
// It is florr's craft window, measured out of florr's own client rather than
// off screenshots: the screen render (sub_1008d1230, 0x1008d8c5c..0x1008d9c60)
// was run under ~/florr_images/emulator/menus.py and every Skia call it made
// recorded, at the coordinates it laid the window out at. The numbers below
// are those, in window units, which this client draws at one to the design
// unit. What the four cards share and what they do not is in menus.h; the
// window's slide is MenuSystem's (menus.cpp), with every other panel's.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

#include "client/ui/item_tile.h"
#include "client/ui/menu_style.h"
#include "client/ui/menu_theme.h"
#include "client/ui/menus.h"
#include "client/ui/content_i18n.h"
#include "client/ui/menu_widgets.h"
#include "shared/core/text.h"
#include "client/ui/text.h"
#include "shared/game/config.h"

namespace flix {

using namespace flix::ui;

namespace {

// -- the window -------------------------------------------------------------------

/// Laid out inside 610 x 700 at x = 95, its bottom 20 above the view's.
constexpr double kWindowMinWidth = 610.0;
constexpr double kWindowMaxHeight = 700.0;
constexpr double kWindowX = 95.0;
constexpr double kWindowBottom = 20.0;
/// The highest the window may reach on a short view: clear of the player's
/// own plate in the top-left corner.
constexpr double kWindowTopMin = 160.0;
/// The panel: filled in the theme, then a 7-wide round-joined stroke of its
/// shade, which is what rounds its corners.
constexpr double kWindowStroke = 7.0;
/// Everything inside sits 10 in from the panel's edge.
constexpr double kWindowPad = 10.0;

/// The title row: 24-unit text on a 1.4 line, centred over the row less the
/// close button's 10.
constexpr double kTitleSize = 24.0;
constexpr double kLineHeight = 1.4;
constexpr double kTitleRow = kTitleSize * kLineHeight;
/// The close button: 25 square, 39 in from the panel's right, centred on the
/// row: a b4 r4 button -- its rim reaches 2 past the square, rounded 8; the
/// face is 2 inside it, rounded 4 -- and the cross runs 6.25 out from the
/// middle at 3.75 wide. Every corner is a quadratic, not an arc.
constexpr double kCloseSide = 25.0;
constexpr double kCloseFromRight = 39.0;
constexpr double kCloseRimOut = 2.0;
constexpr double kCloseFaceRadius = 4.0;
constexpr double kCloseArm = 6.25;
constexpr double kCloseCrossWidth = 3.75;
constexpr std::uint32_t kCloseRimInk = 0x974545u;
constexpr std::uint32_t kCloseFaceInk = 0xBB5555u;
constexpr std::uint32_t kCloseCrossInk = 0xCCCCCCu;
/// The forge's Switch button, florr's old client's: 80 x 25, 129 in from the
/// panel's right -- 10 short of the close button -- on the title row, a b4 r4
/// button with a 16-unit label.
constexpr double kSwitchFromRight = 129.0;
constexpr double kSwitchWidth = 80.0;
constexpr double kSwitchHeight = 25.0;
constexpr double kSwitchBorder = 4.0;
constexpr double kSwitchRadius = 4.0;
constexpr double kSwitchLabelSize = 16.0;

/// The body: 500 wide, centred, under the title row; 295 deep.
constexpr double kBodyTop = kWindowPad + kTitleRow + kWindowPad;
constexpr double kBodyWidth = 500.0;
constexpr double kBodyHeight = 295.0;
/// In the body: the slot (or the ring's centre), the button and the odds
/// under it, and the two lines -- 16 and 14 units, each on a 1.4 line.
constexpr double kSlotX = 150.0;
constexpr double kSlotY = 125.0;
constexpr double kButtonX = 380.0;
constexpr double kButtonY = 125.0;
constexpr double kChanceY = 150.0;
constexpr double kChanceSize = 14.0;
constexpr double kLineTop = 250.0;
constexpr double kLineSize = 16.0;
constexpr double kLine2Top = 275.4;
constexpr double kLine2Size = 14.0;

/// The button: 35 tall and 13 either side of its label; a rim rounded 10 and
/// a face 5 inside it rounded 5, both with quadratic corners.
constexpr double kButtonHeight = 35.0;
constexpr double kButtonPadX = 13.0;
constexpr double kButtonRim = 5.0;
constexpr double kButtonFaceRadius = 5.0;
constexpr double kButtonLabelSize = 16.0;
constexpr std::uint32_t kButtonIdleFace = 0x777777u;
constexpr std::uint32_t kButtonIdleRim = 0x606060u;

/// The grid: 60-unit cells on a 70-unit pitch, in a list 16 wider than its
/// columns, centred under the body and 10 below it. The first row is 10 down
/// and each cell 5 in; the view stops 10 short of the panel's bottom.
constexpr double kGridCell = 60.0;
constexpr double kGridPitch = 70.0;
constexpr double kListExtra = 16.0;
constexpr double kListTop = kBodyTop + kBodyHeight + kWindowPad;
constexpr double kCellInsetX = 5.0;
constexpr double kCellInsetY = 10.0;
constexpr double kListBottomPad = 10.0;
constexpr double kWheelStep = 100.0;
constexpr double kScrollbarWidth = 14.0;
constexpr double kScrollbarHitWidth = 22.0;
constexpr double kMinThumbHeight = 28.0;

// Enlarge material tiles only in the expanded crafting and absorption views.
// Keep a full row visible when possible, and reserve both scrollbar gutters.
constexpr double expandedTileScale(double height, double inset) {
    return std::clamp(height / (kGridPitch + inset), 1.0, 1.25);
}
constexpr std::size_t expandedColumns(double width, double scale) {
    const double available = (width - 2.0 * kScrollbarHitWidth) / scale - kListExtra;
    return static_cast<std::size_t>(std::max(1.0, available / kGridPitch));
}
static_assert(expandedTileScale(80, 10) == 1.0);
static_assert(expandedTileScale(100, 10) * kGridCell == 75);
static_assert(expandedColumns(0, 1.25) == 1);
static_assert(expandedColumns(939, 1.25) == 10);
static_assert(expandedColumns(938, 1.25) == 9);

/// A path round `r` with corners of `radius` drawn the way florr's widgets
/// draw them: a quadratic through the corner point, not a circular arc.
void quadRoundPath(Canvas& canvas, Rect r, double radius) {
    const auto f = [](double v) { return static_cast<float>(v); };
    const double x0 = r.x, y0 = r.y, x1 = r.right(), y1 = r.bottom();
    canvas.beginPath();
    canvas.moveTo(f(x0 + radius), f(y0));
    canvas.lineTo(f(x1 - radius), f(y0));
    canvas.quadraticCurveTo(f(x1), f(y0), f(x1), f(y0 + radius));
    canvas.lineTo(f(x1), f(y1 - radius));
    canvas.quadraticCurveTo(f(x1), f(y1), f(x1 - radius), f(y1));
    canvas.lineTo(f(x0 + radius), f(y1));
    canvas.quadraticCurveTo(f(x0), f(y1), f(x0), f(y1 - radius));
    canvas.lineTo(f(x0), f(y0 + radius));
    canvas.quadraticCurveTo(f(x0), f(y0), f(x0 + radius), f(y0));
    canvas.closePath();
}

/// The width of the grid's list for `columns` cells.
double listWidth(std::size_t columns) {
    return static_cast<double>(columns) * kGridPitch + kListExtra;
}

constexpr int kUpgradeBaseColumns = rarityIndex(Rarity::Unique) + 1;

std::size_t tierColumns(SlotGridTiers tiers) {
    switch (tiers) {
        case SlotGridTiers::PermanentHyper: return kUpgradeBaseColumns + 1;
        case SlotGridTiers::Absorption: return kUpgradeBaseColumns + 2;
        case SlotGridTiers::Trader: return kLadderRarityCount + 2;
        case SlotGridTiers::ApexOnly: return 1;
        case SlotGridTiers::Hyper: break;
    }
    return kLadderRarityCount;
}

Rarity slotGridRarity(SlotGridTiers tiers, std::size_t column) {
    if (tiers == SlotGridTiers::ApexOnly) return Rarity::Ascendant;
    if ((tiers == SlotGridTiers::PermanentHyper || tiers == SlotGridTiers::Absorption) &&
        column == kUpgradeBaseColumns)
        return Rarity::PermanentHyper;
    if (tiers == SlotGridTiers::Trader && column == kLadderRarityCount)
        return Rarity::PermanentHyper;
    if ((tiers == SlotGridTiers::Trader && column == kLadderRarityCount + 1) ||
        (tiers == SlotGridTiers::Absorption && column == kUpgradeBaseColumns + 1))
        return Rarity::Ascendant;
    return static_cast<Rarity>(column);
}

bool slotGridShows(SlotGridTiers tiers, Rarity rarity) {
    switch (tiers) {
        case SlotGridTiers::PermanentHyper:
            return rarityIndex(rarity) < kUpgradeBaseColumns || rarity == Rarity::PermanentHyper;
        case SlotGridTiers::Absorption:
            return rarityIndex(rarity) < kUpgradeBaseColumns || rarity == Rarity::PermanentHyper ||
                   rarity == Rarity::Ascendant;
        case SlotGridTiers::Trader: return traderTakes(rarity);
        case SlotGridTiers::ApexOnly: return rarity == Rarity::Ascendant;
        case SlotGridTiers::Hyper: break;
    }
    return rarityIndex(rarity) < kLadderRarityCount;
}

/// Particle jitter. Not reproducible and not meant to be, exactly as the world
/// renderer's is: nobody else sees this slot.
double jitter() {
    static std::uint32_t state = 0x9E3779B9u;
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return static_cast<double>(state % 100000u) / 100000.0;
}

} // namespace

std::uint32_t slotCardShade(std::uint32_t theme) {
    // florr squares the channel back after scaling its root by 0.9, and rounds.
    const auto shade = [](std::uint32_t c) {
        return static_cast<std::uint32_t>(std::lround(static_cast<double>(c) * 0.81));
    };
    return (shade((theme >> 16) & 0xFFu) << 16) | (shade((theme >> 8) & 0xFFu) << 8) |
           shade(theme & 0xFFu);
}

PanelSkin slotCardSkin(std::uint32_t theme) {
    const std::uint32_t shade = slotCardShade(theme);
    return PanelSkin{theme, shade, shade};
}

void fillQuadRound(Canvas& canvas, Rect r, double radius, std::uint32_t rgb) {
    setFill(canvas, rgb);
    quadRoundPath(canvas, r, radius);
    canvas.fill();
}

void drawFlorrRim(Canvas& canvas, Rect panel, std::uint32_t rim) {
    // florr draws it as four edge strips and four quarter-disc corners, which
    // is a 7-wide stroke with round joins.
    canvas.save();
    setStroke(canvas, rim);
    canvas.setLineWidth(static_cast<float>(kWindowStroke));
    canvas.setLineJoin("round");
    canvas.strokeRect(static_cast<float>(panel.x), static_cast<float>(panel.y),
                      static_cast<float>(panel.w), static_cast<float>(panel.h));
    canvas.restore();
}

void drawFlorrPanel(Canvas& canvas, Rect panel, std::uint32_t fill, std::uint32_t rim) {
    setFill(canvas, fill);
    canvas.fillRect(static_cast<float>(panel.x), static_cast<float>(panel.y),
                    static_cast<float>(panel.w), static_cast<float>(panel.h));
    drawFlorrRim(canvas, panel, rim);
}

void drawFlorrButton(Canvas& canvas, Rect rect, std::uint32_t face, double border, double radius,
                     bool hovered, bool pressed, std::optional<std::uint32_t> rim) {
    const std::uint32_t edge = rim ? *rim : slotCardShade(face);
    if (hovered || pressed) {
        // Per channel and truncated: c * 0.9, plus 25.5 hovered.
        const double lift = pressed ? 0.0 : 25.5;
        const auto channel = [&](int shift) {
            const double c = static_cast<double>((face >> shift) & 0xFFu) * 0.9 + lift;
            return static_cast<std::uint32_t>(std::min(255.0, c)) << shift;
        };
        face = channel(16) | channel(8) | channel(0);
    }
    const double half = border * 0.5;
    fillQuadRound(canvas, {rect.x - half, rect.y - half, rect.w + border, rect.h + border},
                  radius + border, edge);
    fillQuadRound(canvas, {rect.x + half, rect.y + half, rect.w - border, rect.h - border}, radius,
                  face);
}

void drawFlorrClose(Canvas& canvas, Rect square, bool hovered, bool pressed) {
    drawFlorrButton(canvas, square, kCloseFaceInk, kCloseRimOut * 2.0, kCloseFaceRadius, hovered,
                    pressed, kCloseRimInk);
    const double cx = square.x + square.w * 0.5;
    const double cy = square.y + square.h * 0.5;
    canvas.save();
    setStroke(canvas, kCloseCrossInk);
    canvas.setLineWidth(static_cast<float>(kCloseCrossWidth));
    canvas.setLineCap("butt");
    canvas.beginPath();
    canvas.moveTo(static_cast<float>(cx - kCloseArm), static_cast<float>(cy - kCloseArm));
    canvas.lineTo(static_cast<float>(cx + kCloseArm), static_cast<float>(cy + kCloseArm));
    canvas.moveTo(static_cast<float>(cx + kCloseArm), static_cast<float>(cy - kCloseArm));
    canvas.lineTo(static_cast<float>(cx - kCloseArm), static_cast<float>(cy + kCloseArm));
    canvas.stroke();
    canvas.restore();
}

Rect drawSlotSwitch(Canvas& canvas, const SlotCardLayout& layout, std::uint32_t face, Vec2 mouse,
                    bool held) {
    const double rowMiddle = layout.panel.y + kWindowPad + kTitleRow * 0.5;
    const Rect rect{layout.panel.right() - kSwitchFromRight, rowMiddle - kSwitchHeight * 0.5,
                    kSwitchWidth, kSwitchHeight};
    const double rim = kSwitchBorder * 0.5;
    const Rect hit{rect.x - rim, rect.y - rim, rect.w + kSwitchBorder, rect.h + kSwitchBorder};
    const bool over = hit.contains(mouse);
    drawFlorrButton(canvas, rect, face, kSwitchBorder, kSwitchRadius, over, over && held);
    outlinedText(canvas, language() == Language::Zh ? "切换" : "Switch", rect.x + rect.w * 0.5, rowMiddle,
                 panelLabel(kSwitchLabelSize, Align::Centre, Baseline::Middle), 1.0);
    return hit;
}

double slotCardWidth(SlotGridTiers tiers) { return slotCardColumnsWidth(tierColumns(tiers)); }

double slotCardColumnsWidth(std::size_t columns) {
    // florr's list is 576 wide in its 610: 17 either side. Our ladder has a
    // tier more than florr's, so a grid through unique is a column wider and
    // the window grows by it rather than squeezing the cells.
    return std::max(kWindowMinWidth, listWidth(columns) + 2.0 * (kWindowPad + 7.0));
}

double slotCardHeight(std::size_t rows, double extraControlsHeight) {
    return std::min(kWindowMaxHeight,
                    kListTop + kCellInsetY + static_cast<double>(rows) * kGridPitch +
                        kListBottomPad + extraControlsHeight);
}

Rect slotCardBounds(double width, double height, int, int viewHeight, double minimumHeight) {
    const double bottom = static_cast<double>(viewHeight) - kWindowBottom;
    // On short views the material grid needs room more than the player plate
    // needs clearance. Keep the crafting title below the top icon strip.
    constexpr double kShortViewTop = 56.0;
    const double top = clamp(bottom - minimumHeight, kShortViewTop, kWindowTopMin);
    const double fitted = std::max(0.0, std::min(height, bottom - top));
    return {kWindowX, bottom - fitted, width, fitted};
}

SlotCardLayout drawSlotCard(Canvas& canvas, Rect panel, const PanelSkin& skin, const char* title,
                            const char* button, Vec2 mouse) {
    // The panel: the theme, under a stroke of its shade whose round joins are
    // the window's corners.
    drawFlorrPanel(canvas, panel, skin.fill, skin.border);

    SlotCardLayout layout;
    layout.panel = panel;

    // The title, centred over the row the close button leaves it.
    const double rowMiddle = panel.y + kWindowPad + kTitleRow * 0.5;
    outlinedText(canvas, title, panel.x + (panel.w - kWindowPad) * 0.5, rowMiddle,
                 panelLabel(kTitleSize, Align::Centre, Baseline::Middle), 1.0);

    // The close button.
    const Rect square{panel.right() - kCloseFromRight, rowMiddle - kCloseSide * 0.5, kCloseSide,
                      kCloseSide};
    layout.close = {square.x - kCloseRimOut, square.y - kCloseRimOut,
                    kCloseSide + kCloseRimOut * 2.0, kCloseSide + kCloseRimOut * 2.0};
    drawFlorrClose(canvas, square, layout.close.contains(mouse), false);

    // The body, centred under the row.
    layout.body = {panel.x + (panel.w - kBodyWidth) * 0.5, panel.y + kBodyTop};
    layout.centreX = layout.body.x + kBodyWidth * 0.5;
    layout.slot = {layout.body.x + kSlotX, layout.body.y + kSlotY};
    layout.slotRect = {layout.slot.x - kSlotCardSlot * 0.5, layout.slot.y - kSlotCardSlot * 0.5,
                       kSlotCardSlot, kSlotCardSlot};
    const double buttonWidth = measure(button, kButtonLabelSize) + kButtonPadX * 2.0;
    layout.button = {layout.body.x + kButtonX - buttonWidth * 0.5,
                     layout.body.y + kButtonY - kButtonHeight * 0.5, buttonWidth, kButtonHeight};
    layout.chanceY = layout.body.y + kChanceY;
    layout.lineY = layout.body.y + kLineTop + kLineSize * kLineHeight * 0.5;
    layout.line2Y = layout.body.y + kLine2Top + kLine2Size * kLineHeight * 0.5;

    const double listTop = panel.y + kListTop;
    layout.listView = {panel.x, listTop, panel.w,
                       std::max(0.0, panel.bottom() - kListBottomPad - listTop)};
    layout.listInsetY = kCellInsetY;
    return layout;
}

void drawSlotPlate(Canvas& canvas, const SpriteCache& sprites, Rect rect, const PanelSkin& skin) {
    ItemTile plate;
    plate.empty = true;
    plate.emptyFill = skin.border;
    plate.emptyBorder = skin.border;
    drawItemTile(canvas, sprites, rect, plate);
}

void drawSlotTile(Canvas& canvas, const SpriteCache& sprites, Vec2 centre, double side,
                  double rotation, const ItemTile& tile) {
    canvas.save();
    canvas.translate(static_cast<float>(centre.x), static_cast<float>(centre.y));
    if (rotation != 0.0) canvas.rotate(static_cast<float>(rotation));
    drawItemTile(canvas, sprites, {-side * 0.5, -side * 0.5, side, side}, tile);
    canvas.restore();
}

void drawSlotButton(Canvas& canvas, Rect rect, const char* label,
                    std::optional<std::uint32_t> tint, bool hovered, bool pressed) {
    // `rect` is the rim's box; florr's button is laid out by the rect half a
    // border inside it. Only a usable button answers the cursor.
    const double half = kButtonRim * 0.5;
    drawFlorrButton(canvas, {rect.x + half, rect.y + half, rect.w - kButtonRim, rect.h - kButtonRim},
                    tint ? *tint : kButtonIdleFace, kButtonRim, kButtonFaceRadius,
                    tint && hovered, tint && pressed,
                    tint ? std::nullopt : std::optional<std::uint32_t>(kButtonIdleRim));
    outlinedText(canvas, label, rect.x + rect.w * 0.5, rect.y + rect.h * 0.5,
                 panelLabel(kButtonLabelSize, Align::Centre, Baseline::Middle),
                 kSlotCardLabelStroke);
}

void drawSlotChance(Canvas& canvas, const SlotCardLayout& layout, const std::string& text) {
    outlinedText(canvas, text, layout.button.x + layout.button.w * 0.5, layout.chanceY,
                 panelLabel(kChanceSize, Align::Centre, Baseline::Middle), kSlotCardLabelStroke);
}

void drawSlotLine(Canvas& canvas, const SlotCardLayout& layout, const std::string& text,
                  std::optional<std::uint32_t> ink, bool second) {
    TextStyle style =
        panelLabel(second ? kLine2Size : kLineSize, Align::Centre, Baseline::Middle);
    if (ink) style.fill = *ink;
    outlinedText(canvas, text, layout.centreX, second ? layout.line2Y : layout.lineY, style,
                 kSlotCardLabelStroke);
}

void drawSlotRefusal(Canvas& canvas, const SlotCardLayout& layout, const std::string& text) {
    TextStyle style = panelLabel(12.0, Align::Centre, Baseline::Top);
    style.fill = kSlotCardRefusalInk;
    outlinedText(canvas, text, layout.slot.x, layout.slotRect.bottom() + 10.0, style,
                 kSlotCardLabelStroke);
}

// ---------------------------------------------------------------------------
// The grid
// ---------------------------------------------------------------------------

namespace {

/// The petal types a grid has rows for: held at some tier `held` accepts,
/// in id order -- florr's list is the inventory's petal ids, in order.
template <typename Held>
std::vector<std::uint16_t> heldTypes(const Profile& profile, Held held) {
    std::vector<bool> present(content().petalCount(), false);
    for (const Profile::Stack& stack : profile.inventory) {
        if (stack.count != 0 && stack.petalIndex < present.size() && held(stack.rarity)) {
            present[stack.petalIndex] = true;
        }
    }
    std::vector<std::uint16_t> types;
    for (std::size_t i = 0; i < present.size(); ++i) {
        if (present[i]) types.push_back(static_cast<std::uint16_t>(i));
    }
    return types;
}

/// Set the list extents and handle the mouse wheel over the card body.
void prepareListScroll(MenuContext& ctx, ui::Scroller& scroll, const SlotCardLayout& layout,
                       double contentHeight) {
    const Vec2 mouse = ctx.mouse();
    scroll.contentHeight = contentHeight;
    scroll.viewHeight = layout.listView.h;
    // Anywhere below the body scrolls the grid, not just over the cells.
    if (layout.panel.contains(mouse) && mouse.y >= layout.listView.y) {
        scroll.offset -= static_cast<double>(ctx.wheel()) * kWheelStep;
    }
}

/// The list's clip: as wide as its columns, centred, down to the view's
/// bottom.
Rect listClip(const SlotCardLayout& layout, std::size_t columns) {
    const double width = listWidth(columns);
    return {layout.panel.x + (layout.panel.w - width) * 0.5, layout.listView.y, width,
            layout.listView.h};
}

double contentHeightFor(std::size_t rows, double insetY) {
    return insetY + static_cast<double>(rows) * kGridPitch;
}

} // namespace

std::size_t SlotGrid::rows(const Profile& profile, SlotGridTiers tiers) {
    return heldTypes(profile, [&](Rarity rarity) { return slotGridShows(tiers, rarity); }).size();
}

bool editSlotSearch(MenuContext& ctx, Rect rect, std::string& query, ui::TextFieldState& field,
                    const char* placeholder) {
    trackTextMouse(ctx.window, field, rect, inputFieldRun(rect, query, field), query, ctx.timeSeconds);
    const auto before = query;
    if (field.focused) {
        ctx.wantsText = true;
        TextEditOptions typing;
        typing.maxBytes = 128;
        editText(ctx.window, query, field, ctx.timeSeconds, typing);
        if (ctx.window.keyPressed(Key::Enter) || ctx.window.keyPressed(Key::Escape)) field.blur();
    }
    if (rect.contains(ctx.mouse())) ctx.window.setCursorShape(CursorShape::Text);
    inputField(ctx.canvas, rect, query, placeholder ? placeholder : trEnZh("Search petals", "查找花瓣"),
               field.focused, ctx.timeSeconds, &field);
    return query != before;
}

bool drawPanelExpand(MenuContext& ctx, double titleY, std::uint32_t tint, bool expanded) {
    const Rect button{ctx.bounds.x + 14.0, titleY - 14.0, 100.0, 28.0};
    const bool over = ctx.over(button);
    const bool pressed = over && ctx.pressed();
    const char* label = expanded ? trEnZh("Restore", "还原") : trEnZh("Fullscreen", "全屏");
    drawSlotButton(ctx.canvas, button, label, tint, over, pressed);
    return pressed;
}

CraftSearchQuery parseCraftSearch(const std::string& search) {
    const std::string query = trimmed(lowerCase(search));
    if (query.empty()) return {};
    CraftSearchQuery result{query, std::nullopt};
    std::size_t longest = 0;
    const auto separator = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    for (int i = 0; i < kRarityCount; ++i) {
        const auto rarity = static_cast<Rarity>(i);
        const char* shortName = rarity == Rarity::PermanentHyper ? "永久" : "";
        for (const char* label : {rarityLabel(rarity), rarityNameZh(rarity), shortName}) {
            const std::string alias = lowerCase(label);
            if (alias.size() <= longest || alias.size() > query.size()) continue;
            if (query == alias || (query.compare(0, alias.size(), alias) == 0 &&
                                   separator(query[alias.size()]))) {
                result = {trimmed(query.substr(alias.size())), rarity};
            } else {
                const std::size_t start = query.size() - alias.size();
                if (start == 0 || !separator(query[start - 1]) ||
                    query.compare(start, alias.size(), alias) != 0) continue;
                result = {trimmed(query.substr(0, start)), rarity};
            }
            longest = alias.size();
        }
    }
    return result;
}

void orderCraftTypes(std::vector<std::uint16_t>& types, CraftOrder order) {
    if (order != CraftOrder::EnglishName || types.size() < 2) return;
    std::vector<std::string> names(content().petalCount());
    for (const auto index : types) {
        const auto& petal = content().petal(index);
        names[index] = lowerCase(titleCase(petalNameEn(petal.id, petal.name.c_str())));
    }
    std::stable_sort(types.begin(), types.end(), [&](auto a, auto b) { return names[a] < names[b]; });
}

void filterSlotTypes(std::vector<std::uint16_t>& types, const std::string& search) {
    const auto needle = trimmed(lowerCase(search));
    if (needle.empty()) return;
    types.erase(std::remove_if(types.begin(), types.end(), [&](std::uint16_t i) {
        const auto& petal = content().petal(i);
        return lowerCase(petal.id).find(needle) == std::string::npos &&
               lowerCase(petal.name).find(needle) == std::string::npos &&
               lowerCase(petalNameTr(petal.id, petal.name.c_str())).find(needle) == std::string::npos &&
               std::string_view(previousPetalName(petal.id)).find(needle) == std::string::npos &&
               lowerCase(petalSearchAliases(petal.id)).find(needle) == std::string::npos &&
               lowerCase(petalNameZh(petal.id)).find(needle) == std::string::npos;
    }), types.end());
}

using GridStack = std::pair<std::uint16_t, Rarity>;
using GridCounts = std::vector<std::array<std::uint32_t, kRarityCount>>;

static void sortStacksByQuantity(std::vector<GridStack>& stacks, const GridCounts& counts) {
    std::stable_sort(stacks.begin(), stacks.end(), [&](const auto& a, const auto& b) {
        return counts[a.first][rarityIndex(a.second)] > counts[b.first][rarityIndex(b.second)];
    });
}

std::vector<std::uint16_t> bulkCraftExclusions(const CraftSearchQuery& query,
                                                const std::vector<std::string>& blacklist) {
    std::vector<std::uint16_t> matches, excluded;
    for (std::uint16_t i = 0; i < content().petalCount(); ++i) matches.push_back(i);
    filterSlotTypes(matches, query.name);
    // The wire format excludes whole types only. Never broaden a tier filter.
    for (std::uint16_t i = 0; i < content().petalCount(); ++i) {
        if (query.rarity || !std::binary_search(matches.begin(), matches.end(), i) ||
            std::find(blacklist.begin(), blacklist.end(), content().petal(i).id) != blacklist.end())
            excluded.push_back(i);
    }
    return excluded;
}

std::optional<SlotGrid::Pick> SlotGrid::render(
    MenuContext& ctx, const SlotCardLayout& layout, const PanelSkin& skin, SlotGridTiers tiers,
    const std::function<SlotCell(std::uint16_t petalIndex, Rarity, std::uint32_t owned)>& look,
    bool showScrollbar, Pick* inspected, const std::string& search,
    const CraftSearchQuery* craftSearch, bool fitWidth) {
    Canvas& canvas = ctx.canvas;
    const auto searchRarity = craftSearch ? craftSearch->rarity : std::nullopt;
    const Profile& profile = ctx.craftInventory ? *ctx.craftInventory : ctx.net.profile();
    const Vec2 mouse = ctx.mouse();
    const std::size_t columns = searchRarity ? 1 : tierColumns(tiers);
    auto types = heldTypes(profile, [&](Rarity rarity) {
        return searchRarity ? rarity == *searchRarity : slotGridShows(tiers, rarity);
    });
    filterSlotTypes(types, craftSearch ? craftSearch->name : search);
    if (craftSearch) orderCraftTypes(types, craftSearch->order);
    if (tiers == SlotGridTiers::Trader || tiers == SlotGridTiers::ApexOnly) {
        const auto coin = std::find(types.begin(), types.end(), content().petalIndex(kTraderCoinPetal));
        if (coin != types.end()) std::rotate(types.begin(), coin, coin + 1);
    }
    // Index the bag once. Each visible row previously scanned the entire
    // inventory again for every tier it displayed.
    std::vector<std::array<std::uint32_t, kRarityCount>> counts(content().petalCount());
    for (const auto& stack : profile.inventory) {
        if (stack.petalIndex >= counts.size()) continue;
        auto& count = counts[stack.petalIndex][rarityIndex(stack.rarity)];
        if (count == 0) count = stack.count;
    }

    const auto minimumCraftMaterials = craftSearch ? craftSearch->minimumCraftMaterials : 0u;
    const auto craftable = [&](const SlotCell& cell) {
        return !cell.greyed && cell.count >= minimumCraftMaterials;
    };
    std::vector<GridStack> compact;
    const bool quantityOrder = craftSearch && craftSearch->order == CraftOrder::Quantity;
    const bool compactRows = fitWidth || minimumCraftMaterials > 0 || quantityOrder;
    if (compactRows) {
        for (const auto petal : types) {
            for (std::size_t column = 0; column < columns; ++column) {
                const auto rarity = searchRarity.value_or(slotGridRarity(tiers, column));
                const auto owned = counts[petal][rarityIndex(rarity)];
                if (owned && (!minimumCraftMaterials ||
                              (owned >= minimumCraftMaterials && craftable(look(petal, rarity, owned)))))
                    compact.emplace_back(petal, rarity);
            }
        }
    }
    if (quantityOrder) sortStacksByQuantity(compact, counts);
    std::size_t displayColumns = minimumCraftMaterials ? tierColumns(tiers) : columns;
    const double targetScale = fitWidth ? expandedTileScale(layout.listView.h, layout.listInsetY) : 1.0;
    if (fitWidth) displayColumns = expandedColumns(layout.panel.w, targetScale);
    const auto rows = compactRows ? (compact.size() + displayColumns - 1) / displayColumns : types.size();

    Rect clip = listClip(layout, displayColumns);
    const double scale = fitWidth ? clamp((layout.panel.w - 2.0 * kScrollbarHitWidth) / clip.w, 0.0, targetScale) : 1.0;
    clip.x += (1.0 - scale) * clip.w * 0.5;
    clip.w *= scale;
    const double contentHeight = contentHeightFor(rows, layout.listInsetY) * scale;
    const bool scrollable = showScrollbar && clip.h > 0.0 && contentHeight > clip.h;
    // A narrow viewport may crop the panel's right gutter.
    const bool leftBar = layout.panel.right() > canvas.width();
    const Rect hit{leftBar ? layout.panel.x : layout.panel.right() - kScrollbarHitWidth,
                   clip.y, kScrollbarHitWidth, clip.h};
    Rect touchView = layout.listView;
    if (scrollable) {
        if (leftBar) touchView.x += hit.w;
        touchView.w -= hit.w;
    }
    prepareListScroll(ctx, scroll_, layout, contentHeight);
    scroll_.offset -= touchScroll(ctx.window, touchView, scroll_.maxOffset() > 0 && touchView.h > 0);
    scroll_.offset = clamp(scroll_.offset, 0.0, scroll_.maxOffset());

    // Keep ownership on the release frame too. A thumb dragged over the
    // action button or result slot must never turn into a panel click.
    const bool wasDragging = thumbGrab_.has_value();
    if (!scrollable || (!ctx.pressed() && !ctx.window.mouseDown(MouseButton::Left))) {
        thumbGrab_.reset();
    }
    if (scrollable) {
        const double trackX = searchRarity || fitWidth ? hit.x + (hit.w - kScrollbarWidth) * 0.5
            : leftBar ? clip.x - kScrollbarWidth - 1.0 : clip.right() + 1.0;
        const Rect track{trackX, clip.y, kScrollbarWidth, clip.h};
        const double thumbHeight = std::max(std::min(kMinThumbHeight, track.h * 0.5),
                                            track.h * clip.h / contentHeight);
        const double travel = track.h - thumbHeight;
        const double maxOffset = scroll_.maxOffset();
        const auto thumbY = [&] { return track.y + scroll_.offset / maxOffset * travel; };
        if (ctx.pressed() && hit.contains(mouse)) {
            const double inThumb = mouse.y - thumbY();
            thumbGrab_ = inThumb >= 0.0 && inThumb <= thumbHeight ? inThumb : thumbHeight * 0.5;
        }
        if (thumbGrab_) {
            const double fraction = clamp((mouse.y - track.y - *thumbGrab_) / travel, 0.0, 1.0);
            scroll_.offset = fraction * maxOffset;
        }
        fillQuadRound(canvas, track, std::min(track.w, track.h) * 0.5, skin.border);
        fillQuadRound(canvas, {track.x, thumbY(), track.w, thumbHeight},
                      std::min(track.w, thumbHeight) * 0.5, kPaper);
    }

    ctx.scrollbarOwnsPointer |= wasDragging || thumbGrab_.has_value();

    canvas.save();
    canvas.beginPath();
    canvas.rect(static_cast<float>(clip.x), static_cast<float>(clip.y), static_cast<float>(clip.w),
                static_cast<float>(clip.h));
    canvas.clip();

    if (rows == 0 && craftSearch &&
        (!craftSearch->name.empty() || searchRarity || minimumCraftMaterials > 0)) {
        TextStyle hint;
        hint.size = 14.0;
        hint.align = Align::Centre;
        text(canvas, trEnZh("No matching petals", "没有符合条件的花瓣"),
             layout.centreX, clip.y + 26.0, hint);
    }

    std::optional<Pick> hovered;
    for (std::size_t row = 0; row < rows; ++row) {
        const double y = clip.y - scroll_.offset +
                         (layout.listInsetY + static_cast<double>(row) * kGridPitch) * scale;
        if (y + kGridCell * scale < clip.y || y > clip.bottom()) continue;
        // Each row RIGHT TO LEFT, as florr paints it: the oracle's
        // "owned/price" labels hang past a cell's right edge over the next
        // one, and painting that cell after it would cut the label off.
        for (std::size_t k = 0; k < displayColumns; ++k) {
            const std::size_t column = displayColumns - 1 - k;
            const auto index = row * displayColumns + column;
            if (compactRows && index >= compact.size()) continue;
            const auto petalIndex = compactRows ? compact[index].first : types[row];
            const Rarity rarity = compactRows ? compact[index].second :
                searchRarity.value_or(slotGridRarity(tiers, column));
            const Rect rect{clip.x + (kCellInsetX + static_cast<double>(column) * kGridPitch) * scale,
                            y, kGridCell * scale, kGridCell * scale};
            const SlotCell cell = look(petalIndex, rarity, counts[petalIndex][rarityIndex(rarity)]);
            if (cell.count == 0 || (minimumCraftMaterials > 0 && !craftable(cell))) {
                // A tier the account holds none of: a flat square in the
                // shade. Not hoverable and not clickable.
                drawSlotPlate(canvas, ctx.sprites, rect, skin);
                continue;
            }
            const bool pointsAtCell = !thumbGrab_ && !(scrollable && hit.contains(mouse)) &&
                                      rect.contains(mouse) && clip.contains(mouse);
            if (inspected && pointsAtCell) *inspected = Pick{petalIndex, rarity, rect};
            const bool over = pointsAtCell && !cell.greyed;
            if (over) hovered = Pick{petalIndex, rarity, rect};

            ItemTile tile;
            tile.petalIndex = petalIndex;
            tile.rarity = rarity;
            tile.hovered = over;
            tile.greyed = cell.greyed;
            tile.badge = cell.badge;
            tile.badgeCentred = cell.badgeCentred;
            tile.timeSeconds = ctx.timeSeconds;
            drawItemTile(canvas, ctx.sprites, rect, tile);
        }
    }
    canvas.restore();
    return ctx.scrollbarOwnsPointer ? std::nullopt : hovered;
}

std::size_t SlotTierGrid::rows(const Profile& profile, Rarity tier, std::size_t columns) {
    columns = std::max<std::size_t>(1, columns);
    const std::size_t types = heldTypes(profile, [&](Rarity r) { return r == tier; }).size();
    return (types + columns - 1) / columns;
}

std::vector<std::uint16_t> SlotTierGrid::materials(const Profile& profile, Rarity tier,
                                                   const std::string& search,
                                                   std::optional<std::uint16_t> only) {
    auto types = heldTypes(profile, [&](Rarity r) { return r == tier; });
    if (only) {
        types.erase(std::remove_if(types.begin(), types.end(),
                                   [&](auto id) { return id != *only; }), types.end());
    }
    filterSlotTypes(types, search);
    return types;
}

std::optional<SlotTierGrid::Pick> SlotTierGrid::render(
    MenuContext& ctx, const SlotCardLayout& layout, const PanelSkin& skin, Rarity tier,
    std::size_t columns, double top,
    const std::function<SlotCell(std::uint16_t petalIndex, std::uint32_t owned)>& look,
    const std::string& search, bool searchZenithRecipes, std::optional<std::uint16_t> only) {
    Canvas& canvas = ctx.canvas;
    const Profile& profile = ctx.net.profile();
    const Vec2 mouse = ctx.mouse();
    columns = std::max<std::size_t>(1, columns);

    auto types = materials(profile, tier, search, only);
    const bool catalogue = searchZenithRecipes && !trimmed(search).empty();
    if (catalogue) {
        types.clear();
        for (std::size_t i = 0; i < content().petalCount(); ++i)
            if (petalForgesToZenith(content(), i)) types.push_back(i);
    }
    if (catalogue) filterSlotTypes(types, search);
    const std::size_t rows = (types.size() + columns - 1) / columns;

    SlotCardLayout from = layout;
    from.listView.y = layout.panel.y + top;
    from.listView.h = std::max(0.0, layout.panel.bottom() - kListBottomPad - from.listView.y);
    prepareListScroll(ctx, scroll_, from, contentHeightFor(rows, from.listInsetY));
    ctx.scrollbarOwnsPointer |= updateListScroll(ctx.window, from.listView, scroll_);
    Rect clip = listClip(from, columns);
    const double areaCentre = clip.x + clip.w * 0.5;
    clip.w = std::min(clip.w, listScrollContent(from.listView, scroll_).right() - clip.x);

    canvas.save();
    canvas.beginPath();
    canvas.rect(static_cast<float>(clip.x), static_cast<float>(clip.y), static_cast<float>(clip.w),
                static_cast<float>(clip.h));
    canvas.clip();

    std::optional<Pick> hovered;
    for (std::size_t row = 0; row < rows; ++row) {
        const double y =
            clip.y - scroll_.offset + from.listInsetY + static_cast<double>(row) * kGridPitch;
        if (y + kGridCell < clip.y || y > clip.bottom()) continue;
        const std::size_t first = row * columns;
        const std::size_t count = std::min(columns, types.size() - first);
        // Each row centred where a full row of the list would stand.
        const double rowWidth = static_cast<double>(count) * kGridPitch - (kGridPitch - kGridCell);
        const double startX = areaCentre - rowWidth * 0.5;
        for (std::size_t k = 0; k < count; ++k) {
            const std::uint16_t petalIndex = types[first + k];
            const Rect rect{startX + static_cast<double>(k) * kGridPitch, y, kGridCell, kGridCell};
            const SlotCell cell = look(petalIndex, profile.stackCount(petalIndex, tier));
            if (!catalogue && cell.count == 0) {
                drawSlotPlate(canvas, ctx.sprites, rect, skin);
                continue;
            }
            const bool under = rect.contains(mouse) && clip.contains(mouse);
            if (under) hovered = Pick{petalIndex, cell.greyed};

            ItemTile tile;
            tile.petalIndex = petalIndex;
            tile.rarity = tier;
            tile.hovered = under && !cell.greyed;
            tile.greyed = cell.greyed;
            tile.badge = cell.badge;
            tile.badgeCentred = cell.badgeCentred;
            tile.timeSeconds = ctx.timeSeconds;
            drawItemTile(canvas, ctx.sprites, rect, tile);
        }
    }
    canvas.restore();
    drawListScrollbar(canvas, from.listView, scroll_, skin.accent);
    return ctx.scrollbarOwnsPointer ? std::nullopt : hovered;
}

// ---------------------------------------------------------------------------
// florr's slot motions
// ---------------------------------------------------------------------------
//
// Read out of the trade window's draw (0x100849600) and the particle system
// it runs (0x100793cc0); the craft and oracle bodies use the same pieces.

namespace {

/// A petal growing into a slot, an outcome popping in, and a replaced tile
/// vanishing all ease at this rate; growing is done past kGrowDone.
constexpr double kMotionRate = 0.021400496636323946;
constexpr double kGrowDone = 0.99999;
/// The pulse on a fresh outcome runs down over this many ms: scale
/// 1 + 0.5 sin(pi v) and a turn of 0.1 sin(pi v) radians.
constexpr double kPulseMs = 200.0;
constexpr double kPulseScale = 0.5;
constexpr double kPulseTurn = 0.1;
/// A vanishing tile also runs on a clock: its progress gains dt / 300 a
/// frame on top of the ease, and it is gone past 0.9999.
constexpr double kVanishMs = 300.0;
constexpr double kVanishDone = 0.9999;
/// A grain: velocity U(-500, 500) on each axis, life 500..1000 ms, side
/// 2..5, angle 2..5 rad, spinning a turn a second; gravity 200 down, and drag
/// that keeps 95% of the velocity per 60 fps frame.
constexpr double kGrainSpeed = 500.0;
constexpr double kGrainLifeMs = 500.0;
constexpr double kGrainSize = 2.0;
constexpr double kGrainSizeSpread = 3.0;
constexpr double kGrainGravity = 200.0;
constexpr double kGrainDrag = 0.95;
constexpr std::size_t kMaxSlotGrains = 512;

double eased(double dtMs, double rate) { return 1.0 - std::exp(-rate * dtMs); }

} // namespace

int slotBurstGrains(Rarity rarity) {
    static constexpr std::array<int, 6> kGrains = {3, 4, 5, 7, 12, 25};
    // (florr makes a zero entry one; none of its entries is zero.)
    return kGrains[static_cast<std::size_t>(
        std::min<int>(rarityIndex(rarity), static_cast<int>(kGrains.size()) - 1))];
}

void SlotMotion::clear() {
    stopRoll();
    growKey_ = 0xFFFFFFFFu;
    grow_ = 0.0;
    pop_ = 1.0;
    pulse_ = 0.0;
    grains_.clear();
    vanishing_.clear();
    sceneKey_ = 0xFFFFFFFFu;
}

void SlotMotion::stepRoll(double dtMs, bool rolling, bool showing, double spinTarget,
                          double upRate, double downRate) {
    spin_ += ((rolling ? spinTarget : 0.0) - spin_) * eased(dtMs, rolling ? upRate : downRate);
    phase_ = std::fmod(phase_ + spin_ * dtMs / 1000.0, kTau);
    // The shake and the show share florr's menu rate.
    constexpr double kShowRate = 0.0133886130788526;
    shake_ += ((rolling ? 1.0 : 0.0) - shake_) * eased(dtMs, kShowRate);
    show_ += ((showing ? 1.0 : 0.0) - show_) * eased(dtMs, kShowRate);
}

void SlotMotion::drawGrowing(Canvas& canvas, const SpriteCache& sprites, Vec2 centre,
                             double side, double alpha, std::uint32_t key, double dtMs,
                             ItemTile tile) {
    if (key != growKey_) {
        growKey_ = key;
        grow_ = 0.0;
    }
    grow_ += (1.0 - grow_) * eased(dtMs, kMotionRate);
    const bool growing = grow_ < kGrowDone;
    tile.alpha = alpha * (growing ? clamp(grow_, 0.0, 1.0) : 1.0);
    drawSlotTile(canvas, sprites, centre, side * (growing ? grow_ : 1.0),
                 growing ? grow_ * -kTau : 0.0, tile);
}

void SlotMotion::startPop() {
    pop_ = 1.0;
    pulse_ = 1.0;
}

void SlotMotion::drawPopped(Canvas& canvas, const SpriteCache& sprites, Vec2 centre, double side,
                            double dtMs, ItemTile tile) {
    pop_ += (0.0 - pop_) * eased(dtMs, kMotionRate);
    double scale = 1.0;
    double turn = 0.0;
    if (pop_ > 1e-4) {
        tile.alpha *= clamp(1.0 - pop_, 0.0, 1.0);
        turn += kTau * pop_;
        scale *= 1.0 - pop_;
    }
    const double wave = std::sin(kPi * pulse_);
    scale *= 1.0 + kPulseScale * wave;
    turn += kPulseTurn * wave;
    pulse_ = std::max(0.0, pulse_ - dtMs / kPulseMs);
    if (scale <= 0.0) return;
    drawSlotTile(canvas, sprites, centre, side * scale, turn, tile);
}

void SlotMotion::vanish(Vec2 centre, double side, const ItemTile& tile) {
    Vanishing v;
    v.centre = centre;
    v.side = side;
    v.tile = tile;
    vanishing_.push_back(v);
}

void SlotMotion::burst(Vec2 at, Rarity rarity, int count, const SlotBurstShape& shape,
                       Vec2 carry) {
    burst(at, rarityColor(rarity), count, shape, carry);
}

void SlotMotion::burst(Vec2 at, std::uint32_t color, int count, const SlotBurstShape& shape,
                       Vec2 carry) {
    for (int i = 0; i < count && grains_.size() < kMaxSlotGrains; ++i) {
        Grain g;
        g.position = at;
        g.velocity = Vec2{jitter() * kGrainSpeed * 2.0 - kGrainSpeed,
                          jitter() * (shape.riseTo + kGrainSpeed) - kGrainSpeed} +
                     carry;
        g.lifeMs = kGrainLifeMs + jitter() * kGrainLifeMs;
        g.size = kGrainSize + jitter() * kGrainSizeSpread;
        g.angle = shape.angleBase + jitter() * shape.angleSpread;
        g.color = color;
        grains_.push_back(g);
    }
}

void SlotMotion::drawGrains(Canvas& canvas, double dtMs) {
    // Drawn where they stand, then moved: a fresh grain first shows the frame
    // after it was thrown.
    for (const Grain& g : grains_) {
        canvas.save();
        canvas.setGlobalAlpha(static_cast<float>(clamp(g.alpha, 0.0, 1.0)));
        canvas.translate(static_cast<float>(g.position.x), static_cast<float>(g.position.y));
        canvas.rotate(static_cast<float>(g.angle));
        setFill(canvas, g.color);
        const float half = static_cast<float>(g.size * 0.5);
        canvas.fillRect(-half, -half, half * 2.0f, half * 2.0f);
        canvas.restore();
    }
    const double seconds = dtMs / 1000.0;
    const double keep = std::pow(kGrainDrag, 0.06 * dtMs);
    for (Grain& g : grains_) {
        g.position += g.velocity * seconds;
        g.velocity.x *= keep;
        g.velocity.y = g.velocity.y * keep + kGrainGravity * seconds;
        g.alpha -= dtMs / g.lifeMs;
        g.angle += kTau * seconds;
    }
    grains_.erase(std::remove_if(grains_.begin(), grains_.end(),
                                 [](const Grain& g) { return g.alpha <= 0.0; }),
                  grains_.end());
}

void SlotMotion::drawVanishing(Canvas& canvas, const SpriteCache& sprites, double dtMs) {
    for (Vanishing& v : vanishing_) {
        v.progress += (1.0 - v.progress) * eased(dtMs, kMotionRate);
        ItemTile tile = v.tile;
        tile.alpha *= clamp(1.0 - v.progress, 0.0, 1.0);
        const double side = v.side * (1.0 - v.progress);
        if (side > 0.0) drawSlotTile(canvas, sprites, v.centre, side, kTau * v.progress, tile);
        v.progress += dtMs / kVanishMs;
    }
    vanishing_.erase(std::remove_if(vanishing_.begin(), vanishing_.end(),
                                    [](const Vanishing& v) { return v.progress >= kVanishDone; }),
                     vanishing_.end());
}

void SlotMotion::drawSlotScene(Canvas& canvas, const SpriteCache& sprites,
                               const SlotCardLayout& card, const PanelSkin& skin,
                               double sinceClickMs, double dtMs, const ItemTile* shown,
                               std::uint32_t shownKey, const ItemTile* result,
                               std::uint32_t resultKey, const SlotBurstShape& shape) {
    // Swung out from the centre while the shake is in, and back as the
    // outcome shows; the spin turns the swing about the centre.
    constexpr double kSwingDepth = 50.0;
    constexpr double kSwingRate = 0.01;
    constexpr double kResultSide = 90.0;
    constexpr int kBurstMultiplier = 5;
    const double swing =
        kSwingDepth * shake_ * std::sin(kSwingRate * sinceClickMs) * (1.0 - show_);
    const Vec2 at = card.slot + Vec2::fromAngle(phase_ - kPi * 0.5, swing);

    canvas.save();
    canvas.setGlobalAlpha(static_cast<float>(clamp(1.0 - show_, 0.0, 1.0)));
    drawSlotPlate(canvas, sprites,
                  {at.x - kSlotCardSlot * 0.5, at.y - kSlotCardSlot * 0.5, kSlotCardSlot,
                   kSlotCardSlot},
                  skin);
    canvas.restore();
    drawGrains(canvas, dtMs);

    const std::uint32_t key = result != nullptr ? resultKey
                              : shown != nullptr ? shownKey
                                                 : 0xFFFFFFFFu;
    if (key != sceneKey_) {
        if (sceneKey_ != 0xFFFFFFFFu) vanish(sceneAt_, sceneSide_, sceneTile_);
        if (result != nullptr) {
            startPop();
            burst(card.slot, result->rarity, kBurstMultiplier * slotBurstGrains(result->rarity),
                  shape);
        }
        sceneKey_ = key;
    }
    if (result != nullptr) {
        drawPopped(canvas, sprites, card.slot, kResultSide, dtMs, *result);
        sceneAt_ = card.slot;
        sceneSide_ = kResultSide;
        sceneTile_ = *result;
    } else if (shown != nullptr) {
        drawGrowing(canvas, sprites, at, kSlotCardSlot, 1.0, shownKey, dtMs, *shown);
        sceneAt_ = at;
        sceneSide_ = kSlotCardSlot;
        sceneTile_ = *shown;
    }
}

} // namespace flix

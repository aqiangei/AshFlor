#include "client/ui/mimic_art.h"
#include "client/ui/menus.h"
#include "shared/game/hyper_petal_techniques.h"
#include "client/ui/content_i18n.h"
#include "client/ui/text_select.h"
#include "client/ease.h"

#include "shared/core/process_stats.h"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#else
#include <SDL.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

#include "client/render/art_cache.h"
#include "client/ui/item_tile.h"
#include "client/ui/menu_icons.h"
#include "client/ui/menu_theme.h"
#include "client/ui/qq_logo.h"
#include "client/ui/remote_image.h"
#include "client/ui/text.h"
#include "shared/game/config.h"

namespace flix {

using namespace flix::ui;

#ifdef __EMSCRIPTEN__
EM_JS(int, flix_open_external_link, (const char* url), {
    const link = UTF8ToString(url);
    // Discord already occupies the first slot on narrow screens. Let touch
    // users cancel an accidental tap without leaving the game.
    if (link.startsWith('https://discord.gg/') && navigator.maxTouchPoints > 0 &&
        !window.confirm('打开 Discord？ / Open Discord?')) return 0;
    const opened = window.open(link, '_blank');
    if (!opened) return -1;
    opened.opener = null;
    return 0;
});

/// AshFlor QQ dialog: join link + copyable group id (same UX as ashflor DOM::open_qq_group).
EM_JS(void, flix_open_ashflor_qq, (const char* groupId, const char* inviteUrl, const char* logoData), {
    const id = UTF8ToString(groupId);
    const invite = UTF8ToString(inviteUrl);
    const logo = UTF8ToString(logoData);
    if (!document.getElementById("ashflor-qq-dialog-style")) {
        const style = document.createElement("style");
        style.id = "ashflor-qq-dialog-style";
        style.textContent =
            "#ashflor-qq-dialog{border:2px solid #d7bd79;border-radius:20px;padding:28px 28px 22px;"
            + "background:#fff9e9;color:#384638;font-family:system-ui,sans-serif;"
            + "width:min(340px,calc(100vw - 48px));max-width:calc(100vw - 48px);text-align:center;"
            + "box-shadow:0 18px 80px #0007}"
            + "#ashflor-qq-dialog::backdrop{background:rgba(20,28,22,.45)}"
            + "#ashflor-qq-dialog h2{margin:12px 0 8px;font-size:1.35rem}"
            + "#ashflor-qq-dialog p{margin:0 0 10px}"
            + "#ashflor-qq-dialog .qq-hint{font-size:14px;opacity:.85;line-height:1.4}"
            + "#ashflor-qq-dialog .qq-actions{display:flex;flex-direction:column;gap:10px;margin-top:18px}"
            + "#ashflor-qq-dialog .qq-row{display:flex;gap:10px}"
            + "#ashflor-qq-dialog .qq-btn{"
            + "display:inline-flex;align-items:center;justify-content:center;box-sizing:border-box;"
            + "width:100%;min-height:44px;padding:11px 16px;border-radius:12px;font-size:15px;"
            + "font-weight:600;cursor:pointer;text-decoration:none;border:2px solid transparent;"
            + "-webkit-tap-highlight-color:transparent;user-select:none}"
            + "#ashflor-qq-dialog .qq-btn-primary{background:#48a575;color:#fff;border-color:#3a8a60}"
            + "#ashflor-qq-dialog .qq-btn-primary:hover{background:#3f9668}"
            + "#ashflor-qq-dialog .qq-btn-secondary{background:#f3ead3;color:#384638;border-color:#d7bd79}"
            + "#ashflor-qq-dialog .qq-btn-secondary:hover{background:#ebe0c4}"
            + "#ashflor-qq-dialog [data-status]{min-height:20px;margin:10px 0 0;font-size:14px}";
        document.head.appendChild(style);
    }
    const old = document.getElementById("ashflor-qq-dialog");
    if (old) old.remove();
    const dialog = document.createElement("dialog");
    dialog.id = "ashflor-qq-dialog";
    dialog.innerHTML =
        "<img alt=\"QQ\" width=\"52\" height=\"52\">"
        + "<h2>Ashflor 交流群</h2>"
        + "<p>QQ群：<strong>" + id + "</strong></p>"
        + "<p class=\"qq-hint\">打不开 QQ 时，可以复制群号搜索加入。</p>"
        + "<div class=\"qq-actions\">"
        +   "<a class=\"qq-btn qq-btn-primary\" href=\"" + invite + "\" target=\"_blank\" rel=\"noopener noreferrer\">加入 QQ 群</a>"
        +   "<div class=\"qq-row\">"
        +     "<button type=\"button\" class=\"qq-btn qq-btn-secondary\" data-copy>复制群号</button>"
        +     "<button type=\"button\" class=\"qq-btn qq-btn-secondary\" data-close>关闭</button>"
        +   "</div>"
        + "</div>"
        + "<p data-status role=\"status\"></p>";
    dialog.querySelector("img").src = logo;
    dialog.querySelector("[data-copy]").onclick = async function() {
        const status = dialog.querySelector("[data-status]");
        try { await navigator.clipboard.writeText(id); status.textContent = "群号已复制"; }
        catch (e) { status.textContent = "请手动复制群号：" + id; }
    };
    dialog.querySelector("[data-close]").onclick = function() { dialog.close(); };
    dialog.addEventListener("click", function(event) {
        if (event.target === dialog) dialog.close();
    });
    dialog.onclose = function() { dialog.remove(); };
    for (const name of ["keydown", "keyup", "mousedown", "mouseup", "touchstart", "touchend", "touchmove"])
        dialog.addEventListener(name, function(event) { event.stopPropagation(); });
    document.body.appendChild(dialog);
    dialog.showModal();
});
#endif

bool openExternalLink(const std::string& url) {
#ifdef __EMSCRIPTEN__
    if (flix_open_external_link(url.c_str()) == 0) return true;
    std::fprintf(stderr, "flowrix: browser blocked external link %s\n", url.c_str());
#else
    if (SDL_OpenURL(url.c_str()) == 0) return true;
    std::fprintf(stderr, "flowrix: could not open %s (%s)\n", url.c_str(), SDL_GetError());
#endif
    return false;
}

void openAshflorQqGroup() {
#ifdef __EMSCRIPTEN__
    flix_open_ashflor_qq(kAshflorQqGroupId, kAshflorQqInvite, QQ_LOGO_DATA);
#else
    openExternalLink(kAshflorQqInvite);
#endif
}

#ifdef __EMSCRIPTEN__
EM_JS(void, flix_open_ashflor_feedback, (const char* boardBase, const char* username), {
    const base = UTF8ToString(boardBase);
    if (typeof window.ashflorOpenFeedback === "function") {
        window.ashflorOpenFeedback(base, UTF8ToString(username));
        return;
    }
    const from = encodeURIComponent(location.origin || "");
    const sep = base.indexOf("?") >= 0 ? "&" : "?";
    const opened = window.open(base + sep + "from=" + from + "&name=" + encodeURIComponent(UTF8ToString(username)), "_blank");
    if (opened) opened.opener = null;
});
#endif

void openAshflorFeedbackBoard(const std::string& username) {
#ifdef __EMSCRIPTEN__
    flix_open_ashflor_feedback(kAshflorFeedbackBoard, username.c_str());
#else
    openExternalLink(std::string(kAshflorFeedbackBoard) + "&from=native");
#endif
}

namespace {

struct MenuMeta {
    const char* label;
    Key defaultKey;
};

/// Indexed by MenuId. Only the label and the key live here: which strip a menu
/// hangs off, and in what order, is the strip's business and not the enum's.
const std::array<MenuMeta, kMenuCount> kMenus = {{
    {"", Key::Unknown},                 // MenuId::None
    {"Inventory", Key::Z},
    {"Craft", Key::C},
    {"Talents", Key::X},
    {"Mob Gallery", Key::V},
    // The two storefronts, the leaderboard and the three overlay panels below
    // are reached from the top icon strip only: they are opened between fights
    // with the mouse already on the button, so they spend no letter a panel a
    // player opens mid-fight could use -- L in particular is a loadout-preset
    // bank.
    {"Shop", Key::Unknown},
    {"Skins", Key::Unknown},
    {"Leaderboard", Key::Unknown},
    {"Settings", Key::Escape},
    {"Changelog", Key::Unknown},
    {"Notifications", Key::Unknown},
    {"Guild", Key::Unknown},
    {"Debug", Key::J},
    {"Database", Key::Unknown},
    // `--menu admin` reaches it by this label, as every panel is reached.
    {"Admin", Key::Unknown},
    {"Assets", Key::Unknown},
    {"Account", Key::Unknown},
    {"Wave", Key::Unknown},
    {"Medals", Key::U},
}};

/// Every rebindable action, indexed by ControlAction, in the browser's
/// DEFAULT_CONTROLS order. The four rows with a menu behind them repeat that
/// menu's key from kMenus rather than owning a second copy of it: the panel
/// reads and writes those through ClientSettings::hotkeys.
const std::array<ControlMeta, kControlCount> kControls = {{
    {"Move up",               Key::W,          MenuId::None},
    {"Move down",             Key::S,          MenuId::None},
    {"Move left",             Key::A,          MenuId::None},
    {"Move right",            Key::D,          MenuId::None},
    {"Inventory",             Key::Z,          MenuId::Inventory},
    {"Crafting",              Key::C,          MenuId::Crafting},
    {"Skills",                Key::X,          MenuId::Talents},
    {"Toggle mouse controls", Key::T,          MenuId::None},
    {"Toggle hitboxes",       Key::H,          MenuId::None},
    {"Toggle debug menu",     Key::J,          MenuId::Debug},
    {"Zoom in",               Key::Equals,     MenuId::None},
    {"Zoom out",              Key::Minus,      MenuId::None},
    {"Chat",                  Key::Enter,      MenuId::None},
    {"Extend petals",         Key::Space,      MenuId::None},
    {"Retract petals",        Key::LeftShift,  MenuId::None},
    {"Swap loadout rows",     Key::R,          MenuId::None},
    {"Toggle detail display (backup)", Key::G, MenuId::None},
    {"This Run",               Key::Y,          MenuId::None},
    {"Toggle petal rarity glow", Key::Unknown,   MenuId::None},
    {"Toggle invert attack",  Key::Unknown,     MenuId::None},
    {"Toggle invert defend",  Key::Unknown,     MenuId::None},
    {"Switch split body",     Key::B,           MenuId::None},
}};

/// The two icon groups, which are NOT the same button at two positions.
///
/// The top row is chrome -- settings, changelog, the guild, the way out --
/// packed tight along the edge and read left to right. The left column is the
/// game: the three panels a player opens mid-fight, off a hotkey, without
/// looking. So the column's buttons are a third larger, spaced further apart
/// and captioned with their key; the row's are smaller and crowded. One
/// `kIconButton` used to serve both at 42px, which drew the row and the column
/// as the same control and left neither at the size its job wants.
///
/// Every part of a button is a fraction of its own side: a 3px rim and a 6px
/// corner on the 48 becomes 4 and 8 on the 64, so the two read as one shape at
/// two sizes rather than as two designs.
struct IconStyle {
    double side;
    double gap;
    double inset;   ///< from the edge it hangs off, on both axes
    double border;
    double radius;
    double glyph;   ///< the artwork's fitted box, centred in the face
};

/// The unread badge hung off the notifications button: the browser's 20px
/// circle in a 2px white rim, with its count at 12px.
constexpr double kBadgeRadius = 10.0;
constexpr double kBadgeRim = 2.0;
constexpr double kBadgeTextSize = 12.0;
/// How far the badge hangs PAST the button's corner, which is what the
/// browser's `top: -5px; right: -5px` says.
constexpr double kBadgeOverhang = 5.0;
constexpr std::uint32_t kBadgeRed = 0xFF4444u;

constexpr IconStyle kTopIcon{48.0, 6.0, 9.0, 3.0, 6.0, 32.0};
constexpr IconStyle kColumnIcon{64.0, 11.0, 9.0, 4.0, 8.0, 43.0};

constexpr const IconStyle& iconStyle(bool topRow) { return topRow ? kTopIcon : kColumnIcon; }

/// The hotkey printed in the bottom-right corner of a column button, as the
/// loadout bar prints its slot caps. Only the column wears one. Some top-row
/// panels are bound too, but those are opened between fights with the mouse
/// already on the button; captioning all twelve would turn a quiet strip of
/// icons into a wall of text for keys nobody reaches for mid-game.
constexpr double kIconKeyCapSize = 14.0;
constexpr double kIconKeyCapInset = 4.0;

/// The strip cascades in from the left on its first frame: each button slides
/// its own distance from the edge in 50ms, 40ms apart down the table.
constexpr double kIconSlideSeconds = 0.050;
constexpr double kIconStaggerSeconds = 0.040;
/// The changelog button rocks +/-12 degrees on an 800ms sine while unread.
constexpr double kShakePeriodSeconds = 0.8;
constexpr double kShakeRadians = 12.0 * kPi / 180.0;

/// The chip that gives a steered flower back (drawReleaseChip): a little
/// shorter than the gap between the top row and the flower's own plate, so it
/// fits between the two without touching either.
constexpr double kReleaseChipHeight = 26.0;
constexpr double kReleaseChipTextSize = 13.0;
/// Either side of its label.
constexpr double kReleaseChipPadding = 12.0;

int menuIndex(MenuId id) { return static_cast<int>(id); }

/// Whether a menu's hotkey can be changed, which is exactly whether the
/// settings panel lists a row for it: `bindControl` is the only writer of
/// `hotkeys`, and it only ever reaches a menu named by a ControlAction.
///
/// Only those are persisted. A key nobody can rebind is a constant that lives
/// in kMenus, and writing it to the settings file as well would let an old
/// file pin a default this build has since moved -- which is how a player who
/// once ran the build where Settings opened on O would never get Escape.
bool menuKeyIsRebindable(int menu) {
    for (int i = 0; i < kControlCount; ++i) {
        if (menuIndex(kControls[static_cast<std::size_t>(i)].menu) == menu) return true;
    }
    return false;
}

// --- the loadout bar --------------------------------------------------------

/// One of the bar's two shapes, in design px at scale 1. Every metric is
/// scaled by `inGameScale` in game and drawn at 1 on the title screen, except
/// `bottomPad`, which is the phone-keyboard gap and never scales.
struct LoadoutMetrics {
    double primarySize;
    double secondarySize;
    double primaryGap;
    double secondaryGap;
    /// Vertical padding above the primary row and around the secondary one --
    /// gardn's HContainer margins. Their sum is the gap between the rows.
    double primaryMargin;
    double secondaryMargin;
    double bottomPad;
    double inGameScale;
    /// Key caps under the secondary row rather than above the primary one.
    /// They follow the secondary row's columns either way; the two rows are
    /// separately centred, so the tenth of one is never above the tenth of
    /// the other.
    bool capsBelow;
    /// The trash slot on the end of the second row, the [T] that empties the
    /// armed slot, and the legacy selection state. The reference game has
    /// none of the three -- its second row is reached with the number keys
    /// alone, and a petal is thrown away by dragging it off the bar -- so they
    /// belong to the classic shape only.
    bool secondaryPicker;
};

/// The bar the reference game draws, measured off it at this client's design
/// width: 70px primary slots 10 apart over 51px secondary slots 6 apart, both
/// rows full size in game, the number captions under the second row. This is
/// the default.
constexpr LoadoutMetrics kModernLoadout{70.0, 51.0, 10.0, 6.0, 5.0, 5.0, 19.0, 1.0, true, false};

/// What this client shipped before, and what ClientSettings::classicLoadoutBar
/// puts back: the browser port's two HContainers -- 70px primary slots 20
/// apart over 50px secondary slots 15 apart, shrunk to three quarters in game,
/// captions above the primary row.
constexpr LoadoutMetrics kClassicLoadout{70.0, 50.0, 20.0, 15.0, 5.0, 10.0, 34.0, 0.75, false, true};

constexpr const LoadoutMetrics& loadoutMetrics(bool classic) {
    return classic ? kClassicLoadout : kModernLoadout;
}

/// The title screen hands the bar a fixed box below centre rather than the
/// whole window, so it sits under the spawn picker's two rows (tabs, then
/// doors) instead of on the bottom edge. In game it owns the viewport, at
/// whatever scale its metrics ask for.
constexpr double kTitleLoadoutWidth = 900.0;
constexpr double kTitleLoadoutHeight = 210.0;
constexpr double kTitleLoadoutDrop = 50.0;

/// How far a key cap sits from the row it names: above its top edge with the
/// classic metrics, below its bottom edge with the modern ones.
constexpr double kLoadoutCapAbove = 15.0;
constexpr double kLoadoutCapBelow = 13.0;
/// How far a key cap's ink, outline and all, can reach from the point it is
/// drawn at -- which the in-game bar's layer has to take in.
constexpr double kLoadoutCapReachX = 24.0;
constexpr double kLoadoutCapReachY = 14.0;

/// The captions for the primary row. Bracketed, as gardn draws them, and
/// ending on [0] because the tenth slot is the zero key.
constexpr const char* kLoadoutKeyCaps[kLoadoutBarPrimary] = {"[1]", "[2]", "[3]", "[4]", "[5]",
                                                             "[6]", "[7]", "[8]", "[9]", "[0]",
                                                             "[,]", "[.]", "[\\]"};

constexpr std::uint32_t kLoadoutSlotFill = 0xEEEEEEu;
constexpr std::uint32_t kLoadoutTrashFill = 0xCF8888u;

/// What a petal on the cursor is drawn at where there is no bar to measure a
/// slot against -- the title screen before a loadout has arrived. Everywhere
/// else it takes the bar's own slot size, because it IS a loadout tile: one
/// dragged off the bar is that slot's tile, and one dragged out of the
/// inventory is drawn as the tile it is about to become.
constexpr double kDragGhostSize = 50.0;

/// How much a loadout tile swells, in design units, when it is on the cursor
/// and when it is armed. gardn's `parent_slot->width + 10` and `+ 20`.
constexpr double kLoadoutTileLift = 10.0;
constexpr double kLoadoutTileArmed = 20.0;

/// How long a locally shown loadout edit is trusted before the profile takes
/// over again. Long enough for a round trip on a bad connection, short enough
/// that an edit the server refuses does not stay on screen. See
/// MenuSystem::expectedLoadout_.
constexpr double kLoadoutEchoGrace = 1.0;

/// How far, in design units, a petal lifted off the bar may move before its
/// release off every slot stops being a click and becomes a drop that takes
/// it off. Wider than the 6-10 unit gaps between slots, which a finger lifting
/// from a tap drifts across; far short of any drag meant to unequip.
constexpr double kLoadoutClickSlop = 16.0;
/// Hold a preset tile this long to save the current loadout there (ashflor /
/// florr mobile: tap = load, long-press = save). Desktop keyboard save via
/// Shift+K/L+number was removed: it collided with mid-bubble loadout swaps.
constexpr double kPresetSaveHoldSeconds = 0.42;

struct LoadoutLayout {
    std::array<Rect, kLoadoutBarSlots> slots{};
    Rect trash{};
};

/// How much the metrics have to give back for the wider of the two rows to
/// fit the box the bar is centred in. 1 at every ordinary window shape -- the
/// modern primary row is 790 design units across and the design space is
/// 1920 -- and below 1 only where the viewport is narrower than the bar
/// itself, which is a window far taller than it is wide. Without it the row
/// simply runs off both edges.
double loadoutFitScale(const LoadoutMetrics& metrics, double boxWidth, double scale,
                       int primaryCols, int secondaryCols) {
    const double primaryRowW =
        (primaryCols * metrics.primarySize + (primaryCols - 1) * metrics.primaryGap) * scale;
    const double secondaryRowW =
        (secondaryCols * metrics.secondarySize + (secondaryCols - 1) * metrics.secondaryGap +
         (metrics.secondaryPicker ? metrics.secondaryGap + metrics.secondarySize : 0.0)) *
        scale;
    const double widest = std::max(primaryRowW, secondaryRowW);
    if (!(widest > 0) || !(boxWidth > 0) || widest <= boxWidth) return 1.0;
    return boxWidth / widest;
}

LoadoutLayout layoutLoadout(Rect box, const LoadoutMetrics& metrics, double scale,
                            int primaryCols, int secondaryCols) {
    const double primarySize = metrics.primarySize * scale;
    const double secondarySize = metrics.secondarySize * scale;
    const double primaryGap = metrics.primaryGap * scale;
    const double secondaryGap = metrics.secondaryGap * scale;
    const double primaryMargin = metrics.primaryMargin * scale;
    const double secondaryMargin = metrics.secondaryMargin * scale;
    const double primaryRowW = primaryCols * primarySize + (primaryCols - 1) * primaryGap;
    // The secondary row's width counts the trash where there is one, which is
    // part of why the two rows do not share a start x; the other part is that
    // its slots are smaller. Both rows are centred in the box either way.
    const double secondaryRowW = secondaryCols * secondarySize + (secondaryCols - 1) * secondaryGap +
                                 (metrics.secondaryPicker ? secondaryGap + secondarySize : 0.0);
    const double primaryStartX = box.x + (box.w - primaryRowW) * 0.5;
    const double secondaryStartX = box.x + (box.w - secondaryRowW) * 0.5;

    const double bottomPad = metrics.bottomPad + secondaryMargin;
    const double secondaryY = box.y + box.h - bottomPad - secondarySize;
    const double primaryY = secondaryY - secondaryMargin - primaryMargin - primarySize;

    LoadoutLayout out;
    for (int i = 0; i < primaryCols; ++i) {
        out.slots[static_cast<std::size_t>(i)] = {primaryStartX + i * (primarySize + primaryGap),
                                                  primaryY, primarySize, primarySize};
    }
    for (int i = 0; i < secondaryCols; ++i) {
        out.slots[static_cast<std::size_t>(kLoadoutBarPrimary + i)] = {
            secondaryStartX + i * (secondarySize + secondaryGap), secondaryY, secondarySize,
            secondarySize};
    }
    out.trash = {secondaryStartX + secondaryCols * (secondarySize + secondaryGap), secondaryY,
                 secondarySize, secondarySize};
    return out;
}

} // namespace

double inGameLoadoutBarHeight(bool classic, double viewWidth, int slots) {
    // The primary row's top, measured from the bottom edge: everything
    // layoutLoadout stacks between the two, at the in-game scale -- and at
    // whatever that scale had to give back to fit a narrow viewport, so this
    // stays the height of the bar actually drawn.
    const LoadoutMetrics& metrics = loadoutMetrics(classic);
    const double scale =
        metrics.inGameScale * loadoutFitScale(metrics, viewWidth, metrics.inGameScale, slots, slots);
    return metrics.bottomPad + (metrics.secondaryMargin + metrics.secondarySize +
                                metrics.secondaryMargin + metrics.primaryMargin +
                                metrics.primarySize) * scale;
}

double inGameLoadoutBarLeft(bool classic, double viewWidth, int slots) {
    const LoadoutMetrics& metrics = loadoutMetrics(classic);
    const double scale = metrics.inGameScale *
        loadoutFitScale(metrics, viewWidth, metrics.inGameScale, slots, slots);
    const auto bar = layoutLoadout({0, 0, viewWidth, 0}, metrics, scale, slots, slots);
    return std::min(bar.slots.front().x, bar.slots[kLoadoutBarPrimary].x);
}

double titleHintsOffsetY(bool classic) {
    const LoadoutMetrics& metrics = loadoutMetrics(classic);
    // The lowest slot edge the title box holds, then whatever hangs under it.
    // The hints start just inside the box's own lower edge when nothing does,
    // which is where the reference puts them.
    const double rowBottom =
        kTitleLoadoutDrop + kTitleLoadoutHeight - metrics.bottomPad - metrics.secondaryMargin;
    return rowBottom + (metrics.capsBelow ? kLoadoutCapBelow + 10.0 : 9.0);
}

double titleLoadoutTopY(bool classic) {
    const LoadoutMetrics& metrics = loadoutMetrics(classic);
    // Stacked up from the box's bottom exactly as layoutLoadout stacks it, at
    // the title's full scale: the box is wider than either row, so nothing is
    // ever shrunk to fit here.
    const double primaryTop = kTitleLoadoutDrop + kTitleLoadoutHeight - metrics.bottomPad -
                              metrics.secondaryMargin * 2.0 - metrics.secondarySize -
                              metrics.primaryMargin - metrics.primarySize;
    return metrics.capsBelow ? primaryTop : primaryTop - kLoadoutCapAbove - kLoadoutCapReachY;
}

namespace {

/// One slot's chrome: a darker rounded plate with a SHARP inner fill, never a
/// stroke. Both insets are proportions of the slot so the secondary row reads
/// as the same object at a smaller size.
void drawLoadoutSlot(Canvas& canvas, Rect r, std::uint32_t fill, bool highlighted) {
    const double lineW = r.w / 12.0;
    const double radius = r.w / 20.0;
    setFill(canvas, shade(fill, 0.80));
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.w),
                     static_cast<float>(r.h), static_cast<float>(radius));
    canvas.fill();

    const auto inner = [&] {
        canvas.fillRect(static_cast<float>(r.x + lineW), static_cast<float>(r.y + lineW),
                        static_cast<float>(r.w - lineW * 2), static_cast<float>(r.h - lineW * 2));
    };
    setFill(canvas, fill);
    inner();
    if (!highlighted) return;
    setFill(canvas, kPaper, 0.12);
    inner();
}

/// The bracketed key caption above a primary slot, and the [T] beside the
/// trash. Slightly translucent, which is what keeps it from competing with the
/// petal names inside the slots.
void drawKeyLabel(Canvas& canvas, const std::string& label, double x, double y, Align align) {
    TextStyle style;
    style.size = 16.0;
    style.fill = kPaper;
    style.stroke = kInk;
    style.align = align;
    style.baseline = Baseline::Middle;
    canvas.setGlobalAlpha(0.85f);
    text(canvas, label, x, y, style);
    canvas.setGlobalAlpha(1.0f);
}

/// The row K or L puts up in place of the second one while held: one grey tile
/// per saved loadout of that bank.
constexpr std::uint32_t kPresetSlotFill = 0x767676u;
constexpr std::uint32_t kPresetNameFill = 0x9C9C9Cu;

/// One preset's tile: the slot chrome in grey, the preset's name ("K1") set
/// large and faint across it, and over that the first petal the preset
/// equips. The petal goes on bare, without a rarity plate -- the tile stands
/// for a whole loadout, not for that one petal. A preset never saved is the
/// name alone.
void drawPresetSlot(Canvas& canvas, const SpriteCache& sprites, Rect r, const std::string& name,
                    const std::vector<Profile::Slot>& preset, bool highlighted,
                    double timeSeconds) {
    TextCaptureScope off(false);
    drawLoadoutSlot(canvas, r, kPresetSlotFill, highlighted);
    TextStyle style;
    style.size = std::round(r.h * 0.42);
    style.fill = kPresetNameFill;
    style.align = Align::Centre;
    style.baseline = Baseline::Middle;
    text(canvas, name, r.x + r.w * 0.5, r.y + r.h * 0.5, style);

    const auto face = std::find_if(preset.begin(), preset.end(),
                                   [](const Profile::Slot& slot) { return !slot.empty(); });
    if (face == preset.end() || face->petalIndex >= content().petalCount()) return;
    // One icon at the common size, whatever the rarity: a mythic basic's
    // five-petal clump would bury the name it is sitting on. Its colours are
    // still its own tier's, for a petal repainted by rarity.
    const PetalStats stats = content().petalStats(face->petalIndex, Rarity::Common);
    const double scale = std::min(r.w, r.h) / kItemTileDesign * kItemTileIconScale;
    canvas.save();
    canvas.translate(static_cast<float>(r.x + r.w * 0.5), static_cast<float>(r.y + r.h * 0.5));
    canvas.scale(static_cast<float>(scale), static_cast<float>(scale));
    drawPetalCluster(canvas, sprites, face->petalIndex, face->rarity, stats.size, 1, 0.0, 0.0,
                     0.0, timeSeconds);
    canvas.restore();
}

/// A whole-pixel box on a canvas's backing store.
struct LayerBox {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

/// Readies `layer` to take everything `frame` would have painted inside
/// `extent` (in `frame`'s current user units), so that endLayer can lay it
/// down as ONE see-through picture. The layer draws in the very units the
/// frame does: its transform is the frame's less a WHOLE-pixel offset, so
/// every edge, glyph and cached sprite lands on the subpixel it would have
/// landed on the frame, and the blit back is a one-to-one copy. False when the
/// box is off the frame altogether.
bool beginLayer(Canvas& frame, std::unique_ptr<Canvas>& layer, Rect extent, LayerBox& box) {
    const std::array<float, 6> m = frame.currentTransform();
    const std::array<Vec2, 4> corners = {Vec2{extent.x, extent.y}, Vec2{extent.right(), extent.y},
                                         Vec2{extent.x, extent.bottom()},
                                         Vec2{extent.right(), extent.bottom()}};
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const double dx = m[0] * corners[i].x + m[2] * corners[i].y + m[4];
        const double dy = m[1] * corners[i].x + m[3] * corners[i].y + m[5];
        x0 = i == 0 ? dx : std::min(x0, dx);
        x1 = i == 0 ? dx : std::max(x1, dx);
        y0 = i == 0 ? dy : std::min(y0, dy);
        y1 = i == 0 ? dy : std::max(y1, dy);
    }
    const int left = std::max(0, static_cast<int>(std::floor(x0)));
    const int top = std::max(0, static_cast<int>(std::floor(y0)));
    const int right = std::min(frame.pixelWidth(), static_cast<int>(std::ceil(x1)));
    const int bottom = std::min(frame.pixelHeight(), static_cast<int>(std::ceil(y1)));
    if (right <= left || bottom <= top) return false;
    box = {left, top, right - left, bottom - top};

    // The surface only ever grows, in steps of 64 as the glitch buffer does,
    // so a box that widens by a pixel -- a tile rocking, a window being
    // dragged wider -- does not reallocate it on every frame of the change.
    if (!layer || !layer->canDraw() || layer->pixelWidth() < box.w || layer->pixelHeight() < box.h) {
        const int w = (std::max(box.w, layer ? layer->pixelWidth() : 0) + 63) / 64 * 64;
        const int h = (std::max(box.h, layer ? layer->pixelHeight() : 0) + 63) / 64 * 64;
        layer = std::make_unique<Canvas>(Canvas::createVirtual(w, h));
        if (!layer->canDraw()) return false;
    }
    layer->clearRect(0, 0, static_cast<float>(box.w), static_cast<float>(box.h));
    layer->save();
    layer->setTransform(m[0], m[1], m[2], m[3], m[4] - static_cast<float>(left),
                        m[5] - static_cast<float>(top));
    return true;
}

/// Lays what beginLayer readied onto the frame at `alpha`, pixel for pixel.
void endLayer(Canvas& frame, Canvas& layer, const LayerBox& box, double alpha) {
    layer.restore();
    const auto w = static_cast<float>(box.w);
    const auto h = static_cast<float>(box.h);
    frame.save();
    frame.resetTransform();
    frame.setGlobalAlpha(static_cast<float>(alpha));
    frame.drawCanvas(layer, 0, 0, w, h, static_cast<float>(box.x), static_cast<float>(box.y), w,
                     h);
    frame.restore();
}

/// Advances the secondary selection to the next non-empty slot in `step`'s
/// direction, or -1 when the whole row is empty. Takes the loadout the bar is
/// SHOWING, which for a few frames after an edit is not the profile's.
int cycleSecondary(const std::vector<Profile::Slot>& loadout, int current, int step, int slots) {
    int cur = current < 0 ? -1 : current;
    for (int i = 0; i < slots; ++i) {
        cur = (cur + step + slots) % slots;
        const auto at = static_cast<std::size_t>(kLoadoutBarPrimary + cur);
        if (at < loadout.size() && !loadout[at].empty()) return cur;
    }
    return -1;
}

} // namespace

const char* menuLabelEn(MenuId id) {
    const int i = menuIndex(id);
    return (i >= 0 && i < kMenuCount) ? kMenus[static_cast<std::size_t>(i)].label : "";
}

const char* menuLabel(MenuId id) {
    // Translated for any UI that still calls menuLabel(); English stays in menuLabelEn.
    if (const char* titled = ui::menuTitle(id); titled != nullptr && titled[0] != '\0') {
        return titled;
    }
    return menuLabelEn(id);
}

const char* keyName(Key key) {
    switch (key) {
        case Key::A: return "A"; case Key::B: return "B"; case Key::C: return "C";
        case Key::D: return "D"; case Key::E: return "E"; case Key::F: return "F";
        case Key::G: return "G"; case Key::H: return "H"; case Key::I: return "I";
        case Key::J: return "J"; case Key::K: return "K"; case Key::L: return "L";
        case Key::M: return "M"; case Key::N: return "N"; case Key::O: return "O";
        case Key::P: return "P"; case Key::Q: return "Q"; case Key::R: return "R";
        case Key::S: return "S"; case Key::T: return "T"; case Key::U: return "U";
        case Key::V: return "V"; case Key::W: return "W"; case Key::X: return "X";
        case Key::Y: return "Y"; case Key::Z: return "Z";
        case Key::Num0: return "0"; case Key::Num1: return "1"; case Key::Num2: return "2";
        case Key::Num3: return "3"; case Key::Num4: return "4"; case Key::Num5: return "5";
        case Key::Num6: return "6"; case Key::Num7: return "7"; case Key::Num8: return "8";
        case Key::Num9: return "9";
        case Key::Space: return "Space"; case Key::Enter: return "Enter";
        case Key::Tab: return "Tab"; case Key::Escape: return "Esc";
        case Key::Minus: return "-"; case Key::Equals: return "=";
        case Key::Comma: return ","; case Key::Period: return ".";
        case Key::Slash: return "/"; case Key::Backslash: return "\\";
        case Key::Semicolon: return ";"; case Key::Apostrophe: return "'";
        case Key::Left: return "Left"; case Key::Right: return "Right";
        case Key::Up: return "Up"; case Key::Down: return "Down";
        case Key::F1: return "F1"; case Key::F2: return "F2"; case Key::F3: return "F3";
        case Key::F4: return "F4"; case Key::F5: return "F5"; case Key::F6: return "F6";
        default: return "Unbound";
    }
}

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------

namespace {

/// The other half of a modifier pair, or Key::Unknown for everything else.
Key pairedKey(Key key) {
    switch (key) {
        case Key::LeftShift: return Key::RightShift;
        case Key::RightShift: return Key::LeftShift;
        case Key::LeftCtrl: return Key::RightCtrl;
        case Key::RightCtrl: return Key::LeftCtrl;
        case Key::LeftAlt: return Key::RightAlt;
        case Key::RightAlt: return Key::LeftAlt;
        default: return Key::Unknown;
    }
}

} // namespace

bool boundKeyDown(const Window& window, Key key) {
    if (key == Key::Unknown) return false;
    const Key other = pairedKey(key);
    return window.keyDown(key) || (other != Key::Unknown && window.keyDown(other));
}

bool boundKeyPressed(const Window& window, Key key) {
    if (key == Key::Unknown) return false;
    const Key other = pairedKey(key);
    return window.keyPressed(key) || (other != Key::Unknown && window.keyPressed(other));
}

const ControlMeta& controlMeta(ControlAction action) {
    static constexpr ControlMeta kUnbound{"", Key::Unknown, MenuId::None};
    const int i = static_cast<int>(action);
    if (i < 0 || i >= kControlCount) return kUnbound;
    return kControls[static_cast<std::size_t>(i)];
}

static void applyMimicLoadoutArtwork(ItemTile& tile, const Profile& profile, int slot) {
    const auto art = mimicArt(profile, slot, tile.petalIndex, true);
    if (art == tile.petalIndex) return;
    tile.namePetalIndex = tile.petalIndex;
    tile.petalIndex = art;
}

static void applyLoadoutArtworkPreference(ItemTile& artwork, std::uint16_t original, bool showLinked) {
    if (!showLinked && original != kNoPetal && artwork.namePetalIndex == original) {
        artwork.petalIndex = original;
        artwork.namePetalIndex = kNoPetal;
    }
}

ClientSettings::ClientSettings() {
    for (int i = 0; i < kMenuCount; ++i) {
        hotkeys[static_cast<std::size_t>(i)] = kMenus[static_cast<std::size_t>(i)].defaultKey;
    }
    for (int i = 0; i < kControlCount; ++i) {
        controls[static_cast<std::size_t>(i)] = kControls[static_cast<std::size_t>(i)].defaultKey;
    }
}

Key ClientSettings::controlKey(ControlAction action) const {
    const ControlMeta& meta = controlMeta(action);
    if (meta.menu != MenuId::None) return hotkeys[static_cast<std::size_t>(meta.menu)];
    const int i = static_cast<int>(action);
    if (i < 0 || i >= kControlCount) return Key::Unknown;
    return controls[static_cast<std::size_t>(i)];
}

Key ClientSettings::menuShortcut(MenuId menu) const {
    const Key k = hotkeys[static_cast<std::size_t>(menu)];
    if (menu == MenuId::Medals) {
        // Existing custom controls take priority over the new default shortcut.
        for (int i = 0; i < kControlCount; ++i)
            if (controlKey(static_cast<ControlAction>(i)) == k) return Key::Unknown;
    }
    return k;
}

void ClientSettings::bindControl(ControlAction action, Key key) {
    const int i = static_cast<int>(action);
    if (i < 0 || i >= kControlCount) return;
    const ControlMeta& meta = controlMeta(action);
    if (meta.menu == MenuId::None) {
        // K was the default in old clients. Reserve it for other actions.
        if (action == ControlAction::ToggleMouseControls && key == Key::K) key = Key::T;
        controls[static_cast<std::size_t>(i)] = key;
        return;
    }
    for (int other = 1; other < kMenuCount; ++other) {
        if (static_cast<MenuId>(other) == MenuId::Medals) continue;
        if (hotkeys[static_cast<std::size_t>(other)] == key) {
            hotkeys[static_cast<std::size_t>(other)] = Key::Unknown;
        }
    }
    hotkeys[static_cast<std::size_t>(meta.menu)] = key;
}

bool ClientSettings::load(const std::string& path) {
    std::ifstream file(path);
    if (!file) return false;
    std::string key;
    std::string value;
    // A settings file is a comfort, not a contract: an unreadable line is
    // skipped and the default kept, rather than the whole file being rejected.
    // Whether the six-tab chat mask was in the file, which outranks the older
    // five-tab line wherever in the file the two are.
    bool sawChatTabs = false;
    craftBlacklist.clear();
    absorbBlacklist.clear();
    absorbWhitelist.clear();
    absorbWhitelistEnabled = false;
    while (file >> key >> value) {
        const int number = std::atoi(value.c_str());
        if (key == "craftExclude") craftBlacklist.push_back(value);
        else if (key == "absorbExclude") absorbBlacklist.push_back(value);
        else if (key == "absorbAllow") absorbWhitelist.push_back(value);
        else if (key == "absorbWhitelist") absorbWhitelistEnabled = number != 0;
        else if (key == "names") render.names = number != 0;
        else if (key == "healthBars") render.healthBars = number != 0;
        else if (key == "hideMobHealthBars") render.hideMobHealthBars = number != 0;
        else if (key == "damageNumbers") render.damageNumbers = number != 0;
        else if (key == "showNotificationBadge") showNotificationBadge = number != 0;
        else if (key == "damageNumberUnit" && number >= 0 && number <= 2)
            render.damageNumberUnit = static_cast<WorldRenderer::DamageNumberUnit>(number);
        else if (key == "hitboxes") render.hitboxes = number != 0;
        else if (key == "hideOtherPetals") render.hideOtherPetals = number != 0;
        else if (key == "hideOtherProjectiles") render.hideOtherProjectiles = number != 0;
        else if (key == "hideOwnProjectiles") render.hideOwnProjectiles = number != 0;
        else if (key == "hideOwnPetals") render.hideOwnPetals = number != 0;
        else if (key == "mobDeathAnimation") render.mobDeathAnimation = number != 0;
        else if (key == "smoothImages") render.smoothImages = number != 0;
        else if (key == "hideGamblerPetals") render.hideGamblerPetals = number != 0;
        else if (key == "hideOtherPets") render.hideOtherPets = number != 0;
        else if (key == "hideOwnPets") render.hideOwnPets = number != 0;
        else if (key == "hideOutsideSquad") hideOutsideSquad = number != 0;
        else if (key == "hideLightning") render.hideLightning = number != 0;
        else if (key == "disableUltraPetalParticles") render.disableUltraPetalParticles = number != 0;
        else if (key == "simplifyCombatEffects") render.simplifyCombatEffects = number != 0;
        else if (key == "screenShake") render.screenShake = number != 0;
        else if (key == "chat") showChat = number != 0;
        else if (key == "desktopChatPercent" && number >= 70 && number <= 140)
            desktopChatScale = number / 100.0;
        else if (key == "hudPanelsCollapsed") hudPanelsCollapsed = number != 0;
        else if (key == "transparentMinimap") transparentMinimap = number != 0;
        else if (key == "chatTabs") {
            chatChannels = static_cast<std::uint8_t>(number & kChatChannelsAll);
            sawChatTabs = true;
        }
        // `chatChannels` is what that line was called before `chatTabs`, in
        // two formats under the one name. Every build up to da5936d7 had five
        // tabs and wrote five bits. da5936d7 to d47055a7 -- one day's builds,
        // 2026-10-08, shipped in dist/ -- had the Admin tab as well and wrote
        // six, Admin in bit 5, read back with `& 0x3F` and no migration. The
        // value cannot say which wrote it below 32, so it is read as the
        // five-bit kind: the five choices kept, and the Admin tab shown, as
        // every tab is until it is unticked. A set bit 5 can only be a six-bit
        // file's, and the OR leaves it as it was.
        //
        // What that costs: a player who hid the Admin tab in those one-day
        // builds gets it back, once -- the next save writes `chatTabs` with
        // it on, and an untick from then on sticks. It is the safe way round.
        // A clear bit 5 is far more often a five-tab file than a choice: the
        // six-bit loader read every upgrader's five-tab file as Admin hidden
        // and saved it back that way, so reading it as hidden would keep
        // announcements out of the transcript of everybody who came up from
        // the five-tab client without ever choosing that, to spare a few a
        // second click. Showing a tab hides nothing; the banner ignores the
        // setting either way (App::drawAdminAnnouncement). Only ever written
        // under the new name, so this runs once per file.
        else if (key == "chatChannels") {
            if (!sawChatTabs) {
                chatChannels = static_cast<std::uint8_t>((number & kChatChannelsBeforeAdmin) |
                                                         kChatAdminChannel);
            }
        }
        else if (key == "stats") showStats = number != 0;
        else if (key == "detailedStats") showDetailedStats = number != 0;
        else if (key == "exactValues") showExactValues = number != 0;
        else if (key == "linkedLoadoutArt") showLinkedLoadoutArt = number != 0;
        else if (key == "hideMobAnnouncements") hideMobAnnouncements = number != 0;
        else if (key == "hideCraftAnnouncements") hideCraftAnnouncements = number != 0;
        else if (key == "petalRarityGlow") render.rarityGlow = number != 0;
        else if (key == "debugButton") showDebugButton = number != 0;
        else if (key == "adminsOnBoard") showAdminsOnLeaderboard = number != 0;
        else if (key == "changelogSeen") changelogSeen = number;
        else if (key == "zoom") zoom = clamp(std::atof(value.c_str()), kMinZoom, kMaxZoom);
        else if (key == "interp") interpolation = clamp(std::atof(value.c_str()), 0.05, 0.5);
        else if (key == "renderScale") renderScale = clamp(std::atof(value.c_str()), 0.25, 1.0);
        else if (key == "uiScale") {
            char* end = nullptr;
            const double scale = std::strtod(value.c_str(), &end);
            if (end != value.c_str() && *end == '\0' && std::isfinite(scale))
                uiScale = clamp(scale, kMinUiScale, kMaxUiScale);
        }
        else if (key == "desynchronized") desynchronizedCanvas = number != 0;
        else if (key == "spawn") spawnChoice = (value == "-" ? std::string() : value);
        // `biome` is what this line was called before spawn points replaced the
        // biome picker. Still read, so an existing settings file keeps whatever
        // the player had chosen; only ever written under the new name.
        else if (key == "biome") spawnChoice = (value == "-" ? std::string() : value);
        else if (key == "prestige") prestige = number != 0;
        else if (key == "movementPercent" && number >= 1 && number <= 100) movementPercent = number;
        else if (key == "mouseControls") useMouseControls = number != 0;
        else if (key == "movementHelper") movementHelper = number != 0;
        else if (key == "invertAttack") invertAttack = number != 0;
        else if (key == "invertDefend") invertDefend = number != 0;
        else if (key == "previousMobAnnouncements") ui::previousMobAnnouncements() = number != 0;
        else if (key == "previousNames") ui::usePreviousPetalNames() = number != 0;
        else if (key == "classicLoadout") classicLoadoutBar = number != 0;
        else if (key == "rotationStep") rotationStep = net::rotationCode(net::rotationPercent(static_cast<int>(number)));
        // The key being on disk at all is the choice: an absent one leaves the
        // device to answer, which is what touchControlsWanted does with it.
        else if (key == "requestMobile") { requestMobile = number != 0; requestMobileChosen = true; }
        else if (key == "tutorialDone") tutorialCompleted = number != 0;
        else if (key == "tutorialStep") tutorialStep = number;
        else if (key == "language") {
            language = (value == "en") ? ui::Language::En : ui::Language::Zh;
        }
        else if (key == "notifRead") readNotifications.push_back(value);
        else if (key.rfind("key.", 0) == 0) {
            const int slot = std::atoi(key.c_str() + 4);
            if (slot > 0 && slot < kMenuCount && menuKeyIsRebindable(slot) && number > 0 &&
                number < static_cast<int>(Key::Count)) {
                hotkeys[static_cast<std::size_t>(slot)] = static_cast<Key>(number);
            }
        }
        // Unknown is a real value here, unlike a menu hotkey: a row can be
        // left bound to nothing, and a zero must not fall back to the default.
        else if (key.rfind("ctl.", 0) == 0) {
            const int slot = std::atoi(key.c_str() + 4);
            if (slot >= 0 && slot < kControlCount && number >= 0 &&
                number < static_cast<int>(Key::Count)) {
                const auto action = static_cast<ControlAction>(slot);
                if (controlMeta(action).menu == MenuId::None) {
                    bindControl(action, static_cast<Key>(number));
                }
            }
        }
    }
    return true;
}

bool ClientSettings::save(const std::string& path) const {
    std::ofstream file(path, std::ios::trunc);
    if (!file) return false;
    file << "names " << (render.names ? 1 : 0) << '\n'
         << "healthBars " << (render.healthBars ? 1 : 0) << '\n'
         << "hideMobHealthBars " << (render.hideMobHealthBars ? 1 : 0) << '\n'
         << "damageNumberUnit " << static_cast<int>(render.damageNumberUnit) << '\n'
         << "damageNumbers " << (render.damageNumbers ? 1 : 0) << '\n'
         << "showNotificationBadge " << (showNotificationBadge ? 1 : 0) << '\n'
         << "hitboxes " << (render.hitboxes ? 1 : 0) << '\n'
         << "hideOtherPetals " << (render.hideOtherPetals ? 1 : 0) << '\n'
         << "hideOtherProjectiles " << (render.hideOtherProjectiles ? 1 : 0) << '\n'
         << "hideOwnProjectiles " << (render.hideOwnProjectiles ? 1 : 0) << '\n'
         << "hideOwnPetals " << (render.hideOwnPetals ? 1 : 0) << '\n'
         << "mobDeathAnimation " << (render.mobDeathAnimation ? 1 : 0) << '\n'
         << "smoothImages " << (render.smoothImages ? 1 : 0) << '\n'
         << "hideGamblerPetals " << (render.hideGamblerPetals ? 1 : 0) << '\n'
         << "hideOtherPets " << (render.hideOtherPets ? 1 : 0) << '\n'
         << "hideOwnPets " << (render.hideOwnPets ? 1 : 0) << '\n'
         << "hideOutsideSquad " << (hideOutsideSquad ? 1 : 0) << '\n'
         << "hideLightning " << (render.hideLightning ? 1 : 0) << '\n'
         << "disableUltraPetalParticles " << (render.disableUltraPetalParticles ? 1 : 0) << '\n'
         << "simplifyCombatEffects " << (render.simplifyCombatEffects ? 1 : 0) << '\n'
         << "screenShake " << (render.screenShake ? 1 : 0) << '\n'
         << "chat " << (showChat ? 1 : 0) << '\n'
         << "hudPanelsCollapsed " << (hudPanelsCollapsed ? 1 : 0) << '\n'
         << "transparentMinimap " << (transparentMinimap ? 1 : 0) << '\n'
         << "desktopChatPercent " << static_cast<int>(desktopChatScale * 100 + 0.5) << '\n'
         << "chatTabs " << static_cast<int>(chatChannels) << '\n'
         << "stats " << (showStats ? 1 : 0) << '\n'
         << "detailedStats " << (showDetailedStats ? 1 : 0) << '\n'
         << "exactValues " << (showExactValues ? 1 : 0) << '\n'
         << "linkedLoadoutArt " << (showLinkedLoadoutArt ? 1 : 0) << '\n'
         << "hideMobAnnouncements " << (hideMobAnnouncements ? 1 : 0) << '\n'
         << "hideCraftAnnouncements " << (hideCraftAnnouncements ? 1 : 0) << '\n'
         << "petalRarityGlow " << (render.rarityGlow ? 1 : 0) << '\n'
         << "debugButton " << (showDebugButton ? 1 : 0) << '\n'
         << "adminsOnBoard " << (showAdminsOnLeaderboard ? 1 : 0) << '\n'
         << "changelogSeen " << changelogSeen << '\n'
         << "zoom " << zoom << '\n'
         << "interp " << interpolation << '\n'
         << "renderScale " << renderScale << '\n'
         << "uiScale " << uiScale << '\n'
         << "desynchronized " << (desynchronizedCanvas ? 1 : 0) << '\n'
         // A dash rather than an empty field: the reader splits on whitespace,
         // and an empty value would swallow the next key as its own.
         << "spawn " << (spawnChoice.empty() ? std::string("-") : spawnChoice) << '\n'
         << "prestige " << (prestige ? 1 : 0) << '\n'
         << "movementPercent " << movementPercent << '\n'
         << "mouseControls " << (useMouseControls ? 1 : 0) << '\n'
         << "movementHelper " << (movementHelper ? 1 : 0) << '\n'
         << "invertAttack " << (invertAttack ? 1 : 0) << '\n'
         << "invertDefend " << (invertDefend ? 1 : 0) << '\n'
         << "previousMobAnnouncements " << (ui::previousMobAnnouncements() ? 1 : 0) << '\n'
         << "previousNames " << (ui::usePreviousPetalNames() ? 1 : 0) << '\n'
         << "classicLoadout " << (classicLoadoutBar ? 1 : 0) << '\n'
         << "rotationStep " << rotationStep << '\n'
         << "tutorialDone " << (tutorialCompleted ? 1 : 0) << '\n'
         << "tutorialStep " << tutorialStep << '\n'
         << "language " << (language == ui::Language::En ? "en" : "zh") << '\n';
    // Written only once the player has actually chosen. Writing the resolved
    // value instead would pin whatever the device answered on the first run,
    // and a phone that opened the game on a desktop-shaped browser would be
    // stuck without touch controls it never turned down.
    if (requestMobileChosen) file << "requestMobile " << (requestMobile ? 1 : 0) << '\n';
    // Capped at the server's own retention: it keeps the last thousand
    // notifications, so a read mark older than that can never be asked about
    // again and would only grow this file forever. The tail is the newest.
    for (const auto& id : craftBlacklist) file << "craftExclude " << id << '\n';
    for (const auto& id : absorbBlacklist) file << "absorbExclude " << id << '\n';
    if (absorbWhitelistEnabled) file << "absorbWhitelist 1\n";
    for (const auto& id : absorbWhitelist) file << "absorbAllow " << id << '\n';
    constexpr std::size_t kReadMarkCap = 1000;
    const std::size_t firstMark =
        readNotifications.size() > kReadMarkCap ? readNotifications.size() - kReadMarkCap : 0;
    for (std::size_t i = firstMark; i < readNotifications.size(); ++i) {
        file << "notifRead " << readNotifications[i] << '\n';
    }
    for (int i = 1; i < kMenuCount; ++i) {
        if (!menuKeyIsRebindable(i)) continue;
        file << "key." << i << ' ' << static_cast<int>(hotkeys[static_cast<std::size_t>(i)])
             << '\n';
    }
    // The menu-backed rows are already above as key.<menu>; writing their
    // unused slots too would leave two spellings of one binding on disk.
    for (int i = 0; i < kControlCount; ++i) {
        if (kControls[static_cast<std::size_t>(i)].menu != MenuId::None) continue;
        file << "ctl." << i << ' ' << static_cast<int>(controls[static_cast<std::size_t>(i)])
             << '\n';
    }
    return static_cast<bool>(file);
}

// ---------------------------------------------------------------------------
// MenuSystem
// ---------------------------------------------------------------------------

void MenuSystem::toggle(MenuId id) {
    // Opening a second menu closes the first. They share an anchor, so two at
    // once would be one menu with another hidden behind it.
    if (traderPanelActive_) traderPanelClosed_ = true;
    const bool opening = open_ != id;
    open_ = opening ? id : MenuId::None;
    drag_.clear();
    // Most panels clear old filters on open. Crafting retains its place and
    // its ring state so checking another menu cannot hide the current result.
    if (!opening) return;
    // From below the viewport every time, even when the card it replaces was
    // already seated: the browser shell it mirrors starts each open from
    // `translateY(100vh)`.
    panelSlide_ = 0.0;
    switch (id) {
        case MenuId::Inventory:   inventory_.reset(); break;
        // Every face of the craft menu: which one shows is decided per
        // frame by where the flower is standing, so any of them may be the
        // one this open ends up drawing.
        case MenuId::Crafting:
            helPlinkoOpen_ = false;
            crafting_.reopen();
            absorb_.reopen();
            oracle_.reset();
            trader_.reset();
            titan_.reset();
            assembler_.reset();
            break;
        case MenuId::Talents:     talents_.reset(); break;
        case MenuId::Gallery:     gallery_.reset(); break;
        case MenuId::Shop:        shop_.reset(); break;
        case MenuId::Skins:       skins_.reset(); break;
        case MenuId::Leaderboard: leaderboard_.reset(); break;
        case MenuId::Settings:    settings_panel_.reset(); break;
        case MenuId::Changelog:   changelog_.reset(); break;
        case MenuId::Notifications: notifications_.reset(); break;
        case MenuId::Guild:       guild_.reset(); break;
        case MenuId::Debug:       debug_.reset(); break;
        case MenuId::AdminDb:     adminDb_.reset(); break;
        case MenuId::AdminDashboard: adminDashboard_.reset(); break;
        case MenuId::Assets:      assets_.reset(); break;
        case MenuId::Medals:      medals_.reset(); break;
        case MenuId::Wave:        wave_.reset(); break;
        case MenuId::Account:     account_.reset(); break;
        default: break;
    }
}

void MenuSystem::close() {
    if (traderPanelActive_) traderPanelClosed_ = true;
    open_ = MenuId::None;
    drag_.clear();
}

void MenuSystem::noteMobileLoadoutGestures(bool swapRowsTap, bool presetsHeld, bool presetTap) {
    // Tap the dedicated preset button to cycle closed → L → K → closed.
    // R long-press still opens L, and a short R tap closes either bank.
    if (presetsHeld && mobilePresetBank_ < 0) mobilePresetBank_ = 1;
    if (presetTap) {
        mobilePresetBank_ = mobilePresetBank_ < 0 ? 1 : mobilePresetBank_ - 1;
        mobilePresetConfirm_ = -1;
    }
    if (swapRowsTap) {
        if (mobilePresetBank_ >= 0) mobilePresetBank_ = -1;
        else pendingRowSwap_ = true;
        mobilePresetConfirm_ = -1;
    }
    if (mobilePresetBank_ >= 0) presetBankShown_ = mobilePresetBank_;
}

namespace {
// The movement toggle takes precedence over presets when T has no other binding.
bool mouseToggleOwnsT(const ClientSettings& settings) {
    if (settings.controlKey(ControlAction::ToggleMouseControls) != Key::T) return false;
    for (int i = 1; i < kMenuCount; ++i)
        if (settings.hotkeys[static_cast<std::size_t>(i)] == Key::T) return false;
    for (int i = 0; i < kControlCount; ++i)
        if (i != static_cast<int>(ControlAction::ToggleMouseControls) &&
            settings.controlKey(static_cast<ControlAction>(i)) == Key::T) return false;
    return true;
}
} // namespace

bool MenuSystem::handleKeys(Window& window, NetClient& net) {
    // A settings row waiting for a key must swallow every key: binding the
    // inventory to G should not also open the bestiary on the way past.
    if (settings_panel_.capturingKey()) return true;
    // Swallow while a panel field owns the caret. Returning false used to
    // rely on every caller also checking wantsText(); one miss left X/Z
    // free to open talents/inventory over an absorb password prompt.
    if (wantsText_) return true;
    // A shortcut is not a hotkey. Every menu binding is a bare letter, so
    // without this Ctrl/Cmd+C opens the forge on its way to copying a
    // selection, and Cmd+A opens the bestiary. Not the modifier ROW being
    // rebound -- capturingKey above has already claimed the keyboard for that.
    if (window.ctrlHeld()) return false;
    if(inGame_ && dungeonEntryRect_.w>0 && window.keyPressed(Key::F)){pendingDungeonEntry_=true;return true;}

    // Escape gets no special case: it is the settings panel's hotkey and is
    // read from kMenus with the rest of them below, so it toggles that panel
    // exactly as Z toggles the inventory. Nothing else in the client claims
    // it while a game is running -- it no longer closes an arbitrary panel,
    // and it no longer leaves to the title screen.

    // K and L are held to name a saved loadout, so in game their press is
    // held back and a release with no number in between stands in for it --
    // see presetTapArmed_. `pressed`/`boundPressed` are keyPressed and
    // boundKeyPressed with that substitution made; every action below asks
    // them, so whichever action the tap reaches is the one the press would
    // have reached.
    static constexpr Key kPresetBankKeys[kLoadoutPresetBanks] = {Key::K, Key::L};
    Key tapped = Key::Unknown;
    for (int bank = 0; bank < kLoadoutPresetBanks; ++bank) {
        const Key key = kPresetBankKeys[bank];
        bool& armed = presetTapArmed_[static_cast<std::size_t>(bank)];
        if (!inGame_) { armed = false; continue; }
        if (window.keyPressed(key)) armed = true;
        if (window.keyDown(key) && presetBankShown_ < 0) presetBankShown_ = bank;
        if (window.keyReleased(key)) {
            if (armed) tapped = key;
            armed = false;
        }
    }
    const auto isBankKey = [&](Key key) {
        return inGame_ && (key == kPresetBankKeys[0] || key == kPresetBankKeys[1]);
    };
    const auto pressed = [&](Key key) {
        if (key == Key::Unknown) return false;
        return isBankKey(key) ? key == tapped : window.keyPressed(key);
    };
    const auto boundPressed = [&](Key key) {
        if (key == Key::Unknown) return false;
        return isBankKey(key) ? key == tapped : boundKeyPressed(window, key);
    };

    // Zoom, and further down the hitbox and mouse-control switches: the three
    // settings a key changes mid-game. All three are the game screen's alone,
    // exactly as the browser binds them inside Game's own keydown -- there is
    // no world to zoom on the title screen. Zoom is tested before the menu
    // keys and the two switches after them, which is the order the browser
    // tests them in: that order decides which action a key bound to two of
    // them reaches, and this client has to decide it the same way.
    if (inGame_) {
        if (boundPressed(settings_.controlKey(ControlAction::ZoomOut))) {
            settings_.zoom = clamp(settings_.zoom - kZoomKeyStep, kMinZoom, kMaxZoom);
            return true;
        }
        if (boundPressed(settings_.controlKey(ControlAction::ZoomIn))) {
            settings_.zoom = clamp(settings_.zoom + kZoomKeyStep, kMinZoom, kMaxZoom);
            return true;
        }
    }

    // The loadout keys are recorded rather than acted on: only drawLoadoutBar
    // has the network client and the account's loadout to act with.
    //
    // Number keys swap the visible loadout in both the lobby and the game.
    // Rotation and movement settings only apply in game.
    if (inGame_) {
        if (window.keyPressed(Key::Delete) && !unequipKeyHeld_) {
            unequipKeyHeld_ = true;
            if (loadoutHovered_ >= 0 && loadoutHovered_ < kLoadoutBarSlots) {
                pendingUnequipSlot_ = loadoutHovered_;
                return true;
            }
        }
        if (window.keyPressed(Key::Q)) { settings_.rotationStep = net::nextRotationPreset(settings_.rotationStep, -1); return true; }
        if (window.keyPressed(Key::E)) { settings_.rotationStep = net::nextRotationPreset(settings_.rotationStep, 1); return true; }
        // T changes movement mode; Delete remains the explicit unequip key.
        // Never let this gesture delete an armed secondary slot.
        if (mouseToggleOwnsT(settings_) && window.keyPressed(Key::T)) {
            settings_.useMouseControls = !settings_.useMouseControls;
            settings_.settingsDirty = true;
            return true;
        }
    }
    if (inGame_ || net.haveSession()) {
        for (int i = 0; i < kLoadoutBarPrimary; ++i) {
            if (!window.keyPressed(kLoadoutKeys[i])) continue;
            // With K or L held the number names a saved loadout, not a slot:
            // K+1 loads K1. Shift+K/L+number used to save, but that chord also
            // fires while a bubble is swapping loadouts and overwrites the
            // preset you meant to load -- save is long-press on the tile, or
            // preset autosave, instead (#3928 / #3873).
            for (int bank = 0; bank < kLoadoutPresetBanks; ++bank) {
                if (i >= kLoadoutPresetsPerBank || !window.keyDown(kPresetBankKeys[bank])) continue;
                pendingPreset_ = bank * kLoadoutPresetsPerBank + i;
                pendingPresetSave_ = false;
                pendingPresetConfirm_ = false;
                presetTapArmed_[static_cast<std::size_t>(bank)] = false;
                return true;
            }
            pendingSwapSlot_ = i;
            return true;
        }
        // Defer to existing custom bindings, including profiles saved before this action.
        const Key splitKey = settings_.controlKey(ControlAction::SwitchSplitBody);
        if (inGame_ && net.status() == NetClient::Status::Playing && open_ == MenuId::None &&
            splitKey != Key::Unknown && window.keyPressed(splitKey)) {
            bool taken = false;
            for (int i = 0; i < kControlCount; ++i) {
                const auto action = static_cast<ControlAction>(i);
                if (action != ControlAction::SwitchSplitBody && settings_.controlKey(action) == splitKey)
                    taken = true;
            }
            for (int i = 1; i < kMenuCount; ++i)
                if (settings_.menuShortcut(static_cast<MenuId>(i)) == splitKey) taken = true;
            if (!taken) {
                const auto& bar = expectedLoadout_.empty() ? net.profile().loadout : expectedLoadout_;
                const int slots = std::min(net.profile().loadoutSlotCount(), static_cast<int>(bar.size()));
                for (int i = 0; i < slots; ++i) {
                    if (bar[i].empty() || content().petal(bar[i].petalIndex).id != kSplitterPetalId) continue;
                    useLoadoutSlot(net, i);
                    return true;
                }
            }
        }
        if (inGame_ && boundPressed(settings_.controlKey(ControlAction::SwapLoadoutRows))) {
            pendingRowSwap_ = true;
            return true;
        }
    }

    for (int i = 1; i < kMenuCount; ++i) {
        const Key key = settings_.menuShortcut(static_cast<MenuId>(i));
        if (!pressed(key)) continue;
        // The bug button is the only way into the debug panel in the browser,
        // and its key is gated on the same switch.
        if (static_cast<MenuId>(i) == MenuId::Debug && !settings_.showDebugButton) continue;
        toggle(static_cast<MenuId>(i));
        return true;
    }

    if (inGame_) {
        if (boundPressed(settings_.controlKey(ControlAction::ToggleMouseControls))) {
            settings_.useMouseControls = !settings_.useMouseControls;
            settings_.settingsDirty = true;
            return true;
        }
        if (boundPressed(settings_.controlKey(ControlAction::ToggleHitboxes))) {
            settings_.render.hitboxes = !settings_.render.hitboxes;
            return true;
        }
        if (boundPressed(settings_.controlKey(ControlAction::TogglePetalRarityGlow))) {
            settings_.render.rarityGlow = !settings_.render.rarityGlow;
            settings_.settingsDirty = true;
            return true;
        }
        if (boundPressed(settings_.controlKey(ControlAction::ToggleInvertAttack))) {
            settings_.invertAttack = !settings_.invertAttack;
            settings_.settingsDirty = true;
            return true;
        }
        if (boundPressed(settings_.controlKey(ControlAction::ToggleInvertDefend))) {
            settings_.invertDefend = !settings_.invertDefend;
            settings_.settingsDirty = true;
            return true;
        }
        if (net.status() == NetClient::Status::Playing && !net.dead() &&
            boundPressed(settings_.controlKey(ControlAction::ThisRun))) {
            if (open_ != MenuId::Inventory) toggle(MenuId::Inventory);
            inventory_.openRunLoot(drag_);
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Panel geometry
// ---------------------------------------------------------------------------
//
// The browser build gives every panel its own box; there is no shared anchor.
// The tall lists are `position: fixed; top: 33.33vh; left: 100px; height:
// 66.67vh` DOM shells whose width is the only thing that differs between them,
// and the overlays are canvas panels pinned at a literal (20, 72) under the
// top icon row at a fixed size. Both live here rather than in the panels so
// the anchors can be read against each other.

namespace {

/// A tall list beside the bottom icon column, as wide as its content needs.
///
/// Nothing here is clamped to the window. Every one of these panels is a
/// `position: fixed; top: 33.33vh; left: 100px; height: 66.67vh` shell with a
/// literal width, and a viewport too narrow for one simply lets it overflow --
/// it does not narrow the card and re-centre it, which would move a panel a
/// player has learnt the position of.
Rect listPanel(double width, int, int viewHeight) {
    const double top = static_cast<double>(viewHeight) * kMenuListTopFraction;
    const double height =
        static_cast<double>(viewHeight) * kMenuListHeightFraction - kMenuListBottomPad;
    return {kMenuInsetX, top, width, std::max(0.0, height)};
}

/// An overlay pinned under the top icon row, at a literal size. Also unclamped:
/// these are canvas panels drawn from fixed PANEL_X/PANEL_Y/PANEL_WIDTH
/// constants, and clamping the rect would leave the mouse-capture box smaller
/// than the card the panel paints for itself.
Rect cornerPanel(double width, double height, double top, int, int) {
    return {kMenuCornerX, top, width, height};
}

Rect expandedPanelBounds(int w, int h, double top) {
    constexpr double inset = 10.0;
    return {inset, top, std::max(0.0, w - 2.0 * inset), std::max(0.0, h - top - inset)};
}

} // namespace

Rect InventoryPanel::bounds(int w, int h) { return listPanel(preferredWidth(), w, h); }
// TalentsPanel::bounds is florr's seat for its window, with the window (see
// menu_talents.cpp).

/// The bestiary left the list family: it is a corner overlay, hung under the
/// top icon row beside the other read-only cards, because it is one of them --
/// nothing is dragged into or out of it, so it does not need to stand clear of
/// the loadout the way the inventory, the forge and the tree do.
Rect GalleryPanel::bounds(int w, int h) {
    Rect panel = cornerPanel(preferredWidth(), preferredHeight(), kMenuCornerY, w, h);
    panel.w = clamp(w - panel.x * 2.0, 0.0, panel.w);
    panel.h = clamp(h - panel.y - panel.x, 0.0, panel.h);
    return panel;
}

Rect ShopPanel::bounds(int, int) {
    // florr's seat for it: (10, 65), whatever the view's size.
    return {10.0, 65.0, preferredWidth(), preferredHeight()};
}
Rect SkinsPanel::bounds(int w, int h) {
    return cornerPanel(preferredWidth(), SkinsPanel::preferredHeight(), kMenuCornerY, w, h);
}
Rect WavePanel::bounds(int w, int h) {
    return cornerPanel(390.0, 282.0, kMenuCornerY, w, h);
}
Rect LeaderboardPanel::bounds(int w, int h) {
    return cornerPanel(preferredWidth(), 500.0, kMenuCornerY, w, h);
}
// Settings and debug sit two pixels higher than the other overlays, which is
// what the browser does; not worth "correcting" into disagreement with it.
Rect SettingsPanel::bounds(int w, int h) {
    Rect panel = cornerPanel(preferredWidth(), 500.0, kMenuCornerY - 2.0, w, h);
    // Keep the scale control reachable after enlarging the UI in portrait.
    panel.w = clamp(w - panel.x * 2.0, 0.0, panel.w);
    panel.h = clamp(h - panel.y - panel.x, 0.0, panel.h);
    return panel;
}
Rect DebugPanel::bounds(int w, int h) {
    // Taller than the other corner panels by the tab row it grew, so the
    // graphs keep the room they had.
    return cornerPanel(preferredWidth(), 646.0, kMenuCornerY - 2.0, w, h);
}
Rect ChangelogPanel::bounds(int w, int h) {
    Rect panel = cornerPanel(preferredWidth(), 500.0, kMenuCornerY, w, h);
    panel.w = clamp(w - panel.x * 2.0, 0.0, panel.w);
    panel.h = clamp(h - panel.y - panel.x, 0.0, panel.h);
    return panel;
}
Rect NotificationsPanel::bounds(int w, int h) {
    return cornerPanel(preferredWidth(), 500.0, kMenuCornerY, w, h);
}
Rect AdminDbPanel::bounds(int w, int h) {
    return cornerPanel(preferredWidth(), preferredHeight(), kMenuCornerY, w, h);
}
Rect AdminDashboardPanel::bounds(int w, int h) {
    return cornerPanel(preferredWidth(), preferredHeight(), kMenuCornerY, w, h);
}
Rect AssetsPanel::bounds(int w, int h) {
    return cornerPanel(preferredWidth(), preferredHeight(), kMenuCornerY, w, h);
}
Rect AccountPanel::bounds(int w, int h) {
    return cornerPanel(preferredWidth(), preferredHeight(), kMenuCornerY, w, h);
}

Rect MenuSystem::panelBounds(MenuId id, int viewWidth, int viewHeight) const {
    switch (id) {
        case MenuId::Inventory:
            return inventory_.expanded() ? expandedPanelBounds(viewWidth, viewHeight, stripBottom())
                                         : InventoryPanel::bounds(viewWidth, viewHeight);
        case MenuId::Talents:       return TalentsPanel::bounds(viewWidth, viewHeight);
        case MenuId::Gallery:       return GalleryPanel::bounds(viewWidth, viewHeight);
        case MenuId::Shop:          return ShopPanel::bounds(viewWidth, viewHeight);
        case MenuId::Skins:         return SkinsPanel::bounds(viewWidth, viewHeight);
        case MenuId::Leaderboard:   return LeaderboardPanel::bounds(viewWidth, viewHeight);
        case MenuId::Settings:      return SettingsPanel::bounds(viewWidth, viewHeight);
        case MenuId::Changelog:     return ChangelogPanel::bounds(viewWidth, viewHeight);
        case MenuId::Notifications: return NotificationsPanel::bounds(viewWidth, viewHeight);
        case MenuId::Guild:         return GuildPanel::bounds(viewWidth, viewHeight);
        case MenuId::Debug:         return DebugPanel::bounds(viewWidth, viewHeight);
        case MenuId::AdminDb:       return AdminDbPanel::bounds(viewWidth, viewHeight);
        case MenuId::AdminDashboard: return AdminDashboardPanel::bounds(viewWidth, viewHeight);
        case MenuId::Assets:        return AssetsPanel::bounds(viewWidth, viewHeight);
        case MenuId::Medals: {
            const double w = std::min(474.0, viewWidth - 14.0);
            return {viewWidth >= w + kMenuInsetX ? kMenuInsetX : kMenuCornerX,
                    kMenuCornerY, w, std::min(520.0, viewHeight - kMenuCornerY - 8.0)};
        }
        case MenuId::Wave:          return WavePanel::bounds(viewWidth, viewHeight);
        case MenuId::Account:       return AccountPanel::bounds(viewWidth, viewHeight);
        default:                    return listPanel(380.0, viewWidth, viewHeight);
    }
}

Rect MenuSystem::craftPanelBounds(int w, int h) const {
    const double minimumHeight = nearbyNpc_ == NpcService::None && !absorbMode_
        ? CraftingPanel::minimumHeight() : 0.0;
    const int height = craftChatTop_ >= 0.0 ? std::min(h, static_cast<int>(craftChatTop_)) : h;
    if (craftingExpanded()) {
        Rect panel = expandedPanelBounds(w, height, stripBottom());
        panel.x += craftChatSide_;
        panel.w = std::max(0.0, panel.w - craftChatSide_);
        return panel;
    }
    return slotCardBounds(craftSize_.x, craftSize_.y, w, height, minimumHeight);
}

const SvgDocument* MenuSystem::icon(int index) {
    if (index < 0 || index >= ui::kMenuIconCount) return nullptr;
    // Compiled on first use rather than in a constructor: the fonts and the
    // sprite cache are already loaded by then, and a client that never opens a
    // menu never pays for the artwork.
    if (icons_.empty()) icons_.resize(static_cast<std::size_t>(ui::kMenuIconCount));
    std::shared_ptr<SvgDocument>& slot = icons_[static_cast<std::size_t>(index)];
    if (!slot) {
        slot = std::make_shared<SvgDocument>(
            SvgDocument::fromString(ui::kMenuIcons[static_cast<std::size_t>(index)].svg));
    }
    return slot->empty() ? nullptr : slot.get();
}

const std::array<MenuSystem::StripSlot, kStripSlotCount>& MenuSystem::strip() {
    using A = StripAction;
    static const std::array<StripSlot, kStripSlotCount> kSlots = {{
        {MenuId::None,          A::Github,   "github",        true,  0x24292Fu, 0x161B22u},
        {MenuId::None,          A::Qq,       "qq",            true,  0x12B7F5u, 0x0E92C4u},
        {MenuId::Settings,      A::OpenMenu, "settings",      true,  0xB3B3B3u, 0x8F8F8Fu},
        {MenuId::Changelog,     A::OpenMenu, "changelog",     true,  0x00DB3Eu, 0x00AF32u},
        {MenuId::Notifications, A::OpenMenu, "notifications", true,  0x4A90E2u, 0x3B73B5u},
        {MenuId::Leaderboard,   A::OpenMenu, "leaderboard",   true,  0xE8A023u, 0xBA801Cu},
        {MenuId::Wave,          A::OpenMenu, "wave",          true,  0x4D80C4u, 0x3A629Au},
        {MenuId::Guild,         A::OpenMenu, "guild",         true,  0x27DADEu, 0x1FB3B0u},
        {MenuId::Skins,         A::OpenMenu, "skins",         true,  0xC45CFFu, 0x9A3FD0u},
        {MenuId::Gallery,       A::OpenMenu, "mob_gallery",   true,  0xD6C206u, 0xAB9B05u},
        {MenuId::Shop,          A::OpenMenu, "stars",         true,  0x7EF16Bu, 0x64C156u},
        // The talents button's purple, which is also the card's (kAccountSkin).
        {MenuId::Account,       A::OpenMenu, "account",       true,  kAccountSkin.fill,
         kAccountSkin.border},
        {MenuId::None,          A::Discord,  "discord",       true,  0x5865F2u, 0x4752C4u},
        {MenuId::None,          A::Feedback, "feedback",      true,  0x4ECB71u, 0x3EA35Au},
        {MenuId::Debug,         A::OpenMenu, "debug",         true,  0x666666u, 0x4D4D4Du},
        // The panel's own card colours, so the button says which card it opens.
        {MenuId::AdminDashboard, A::OpenMenu, "admin",        true,  kAdminDashboardSkin.fill,
         kAdminDashboardSkin.border},
        {MenuId::None,          A::Exit,     "exit_button",   true,  0xFF0000u, 0xCC0000u},
        {MenuId::Medals,        A::OpenMenu, "medals",        false, 0x1BA690u, 0x137867u},
        {MenuId::Inventory,     A::OpenMenu, "inventory",     false, 0x00B3FFu, 0x008FCCu},
        {MenuId::Talents,       A::OpenMenu, "skills",        false, 0x9D4EDDu, 0x7E3EB1u},
        {MenuId::Crafting,      A::OpenMenu, "craft",         false, 0xFF9D00u, 0xCC7E00u},
    }};
    return kSlots;
}

void MenuSystem::activateStripSlot(int index) {
    const StripSlot& slot = strip()[static_cast<std::size_t>(index)];
    switch (slot.action) {
        case StripAction::Exit: exitRequested_ = true; return;
        case StripAction::Feedback: openAshflorFeedbackBoard(feedbackUsername_); return;
        case StripAction::Discord: openExternalLink(kDiscordInvite); return;
        case StripAction::Qq: openAshflorQqGroup(); return;
        case StripAction::Github: openExternalLink("https://github.com/aqiangei/florrclone"); return;
        case StripAction::OpenMenu: break;
    }
    // Opening the panel is what marks the changelog read, which is what stops
    // the button shaking -- the same gesture, not a separate acknowledgement.
    if (slot.menu == MenuId::Changelog) settings_.changelogSeen = changelogReleaseCount();
    toggle(slot.menu);
}

void MenuSystem::drawIconStrip(Canvas& canvas, Window& window, double timeSeconds,
                               int remainingTalentPoints) {
    stripRects_.fill(Rect{});

    const Vec2 mouse{window.mouseX(), window.mouseY()};
    const bool pressed = window.mousePressed(MouseButton::Left);
    const bool released = window.mouseReleased(MouseButton::Left);

    // Hidden slots collapse out of the layout rather than leaving a gap, so
    // the exit button lands where the row ends and not at a reserved position.
    std::array<bool, kStripSlotCount> visible{};
    for (int i = 0; i < kStripSlotCount; ++i) {
        const StripSlot& slot = strip()[static_cast<std::size_t>(i)];
        if (slot.action == StripAction::Exit) visible[static_cast<std::size_t>(i)] = inGame_;
        // Feedback stays reachable during a run, using the same signed-in board.
        else if (slot.action == StripAction::Discord ||
                 slot.action == StripAction::Qq || slot.action == StripAction::Github)
            visible[static_cast<std::size_t>(i)] = !inGame_;
        else if (slot.menu == MenuId::Wave)
            visible[static_cast<std::size_t>(i)] = inGame_;
        else if (slot.menu == MenuId::Debug)
            visible[static_cast<std::size_t>(i)] = settings_.showDebugButton;
        // Only an account the server calls an admin is offered the console's
        // panel at all, as only it is offered the console's autocomplete rows.
        else if (slot.menu == MenuId::AdminDashboard)
            visible[static_cast<std::size_t>(i)] = adminSlotShown_;
        else if (slot.menu == MenuId::Account)
            visible[static_cast<std::size_t>(i)] = accountSlotShown_;
        else visible[static_cast<std::size_t>(i)] = true;
    }

    // Lay both groups out first: the slide-in offset is a per-button distance
    // from the left edge, so it needs the final x before anything is drawn.
    double x = kTopIcon.inset;
    int columnCount = 0;
    double topY = kTopIcon.inset;
    const bool wrapStrip = canvas.height() >= 540 && canvas.height() > canvas.width();
    const auto placeTopIcon = [&](std::size_t at) {
        if (wrapStrip && x > kTopIcon.inset && x + kTopIcon.side + kTopIcon.inset > canvas.width()) {
            x = kTopIcon.inset;
            topY += kTopIcon.side + kTopIcon.gap;
        }
        stripRects_[at] = {x, topY, kTopIcon.side, kTopIcon.side};
        x += kTopIcon.side + kTopIcon.gap;
    };
    // Reserve space at the start of an overflowing row for leaving a run.
    // On narrow title screens the two links also need reachable positions.
    const bool compact = canvas.width() < 850;
    int topCount = 0;
    for (std::size_t at = 0; at < strip().size(); ++at) {
        if (visible[at] && strip()[at].topRow) ++topCount;
    }
    const double topRight = kTopIcon.inset + topCount * kTopIcon.side +
                            std::max(0, topCount - 1) * kTopIcon.gap;
    const bool pinExit = inGame_ && topRight + kTopIcon.inset > canvas.width();
    if (compact || pinExit) {
        for (std::size_t at = 0; at < strip().size(); ++at) {
            const auto action = strip()[at].action;
            const bool quickLink = compact && (action == StripAction::Discord || action == StripAction::Feedback);
            const bool pinAccount = compact && topRight + kTopIcon.inset > canvas.width() &&
                                    strip()[at].menu == MenuId::Account;
            if (visible[at] && (pinAccount || quickLink || (pinExit && action == StripAction::Exit))) {
                placeTopIcon(at);
            }
        }
    }
    for (int i = 0; i < kStripSlotCount; ++i) {
        const auto at = static_cast<std::size_t>(i);
        if (!visible[at] || stripRects_[at].w > 0.0) continue;
        if (!strip()[at].topRow) { ++columnCount; continue; }
        placeTopIcon(at);
    }
    double y = canvas.height() - kColumnIcon.inset - columnCount * kColumnIcon.side -
               std::max(0, columnCount - 1) * kColumnIcon.gap;
    for (int i = 0; i < kStripSlotCount; ++i) {
        const auto at = static_cast<std::size_t>(i);
        if (!visible[at] || strip()[at].topRow) continue;
        stripRects_[at] = {kColumnIcon.inset, y, kColumnIcon.side, kColumnIcon.side};
        y += kColumnIcon.side + kColumnIcon.gap;
    }

    // First frame: stagger every visible button so the strip cascades in.
    // After that only a false->true edge starts a slide, which is what makes
    // the exit and debug buttons sweep in when they appear.
    if (!stripSeeded_) {
        stripSeeded_ = true;
        slideStart_.fill(-1.0);
        double stagger = 0;
        for (int i = 0; i < kStripSlotCount; ++i) {
            if (!visible[static_cast<std::size_t>(i)]) continue;
            slideStart_[static_cast<std::size_t>(i)] = timeSeconds + stagger;
            stagger += kIconStaggerSeconds;
        }
    } else {
        for (int i = 0; i < kStripSlotCount; ++i) {
            const auto at = static_cast<std::size_t>(i);
            if (visible[at] && !stripVisible_[at]) slideStart_[at] = timeSeconds;
            else if (!visible[at]) slideStart_[at] = -1.0;
        }
    }
    stripVisible_ = visible;

    for (int i = 0; i < kStripSlotCount; ++i) {
        const auto at = static_cast<std::size_t>(i);
        if (!visible[at]) continue;
        const StripSlot& slot = strip()[at];
        const IconStyle& style = iconStyle(slot.topRow);
        const Rect r = stripRects_[at];
        // Against the UN-translated rect: neither the slide nor the shake may
        // move a button out from under the cursor that is already on it.
        const bool hovered = insideInclusive(r, mouse);
        if (pressed && hovered) pressedSlot_ = i;

        canvas.save();
        if (slideStart_[at] >= 0) {
            const double elapsed = timeSeconds - slideStart_[at];
            const double travel = -(r.x + style.side);
            if (elapsed < 0) {
                canvas.translate(static_cast<float>(travel), 0.0f);
            } else if (elapsed < kIconSlideSeconds) {
                const double progress = elapsed / kIconSlideSeconds;
                const double eased = 1.0 - std::pow(1.0 - progress, 3.0);
                canvas.translate(static_cast<float>(travel * (1.0 - eased)), 0.0f);
            } else {
                slideStart_[at] = -1.0;
            }
        }
        if (slot.menu == MenuId::Changelog && changelogUnread()) {
            const double phase = std::fmod(timeSeconds, kShakePeriodSeconds) / kShakePeriodSeconds;
            const double cx = r.x + r.w * 0.5;
            const double cy = r.y + r.h * 0.5;
            canvas.translate(static_cast<float>(cx), static_cast<float>(cy));
            canvas.rotate(static_cast<float>(std::sin(phase * kTau) * kShakeRadians));
            canvas.translate(static_cast<float>(-cx), static_cast<float>(-cy));
        }

        // At an oracle the craft key opens the oracle, so its button wears the
        // oracle's slate -- at a trader, the trader's yellow, and at the titan,
        // its forge's charcoal: the button says which panel it will open
        // before the player presses it.
        std::uint32_t face = slot.fill;
        std::uint32_t rim = slot.border;
        if (slot.menu == MenuId::Crafting && nearbyNpc_ == NpcService::Oracle) {
            face = kOracleSkin.fill;
            rim = kOracleSkin.border;
        } else if (slot.menu == MenuId::Crafting && nearbyNpc_ == NpcService::Trader) {
            face = kTraderSkin.fill;
            rim = kTraderSkin.border;
        } else if (slot.menu == MenuId::Crafting && nearbyNpc_ == NpcService::Titan) {
            face = kTitanSkin.fill;
            rim = kTitanSkin.border;
        } else if (slot.menu == MenuId::Crafting && nearbyNpc_ == NpcService::Assembler) {
            face = kAssemblerSkin.fill;
            rim = kAssemblerSkin.border;
        }

        const SvgDocument* glyph = (slot.action == StripAction::Qq || slot.menu == MenuId::Medals) ? nullptr : icon(ui::menuIconIndex(slot.icon));
        const auto paintButton = [&](Canvas& target, Rect button) {
            // Two filled rects rather than a stroke: the face keeps the frame's own
            // rounding one step tighter, where a centred stroke would blow the
            // outer radius out by half its width. A BUTTON, so its face is rounded
            // -- the square inner body is the panels' shape, not the controls'.
            setFill(target, rim);
            target.beginPath();
            target.roundRect(static_cast<float>(button.x), static_cast<float>(button.y),
                             static_cast<float>(button.w), static_cast<float>(button.h),
                             static_cast<float>(style.radius));
            target.fill();
            setFill(target, face);
            target.beginPath();
            target.roundRect(static_cast<float>(button.x + style.border),
                             static_cast<float>(button.y + style.border),
                             static_cast<float>(button.w - style.border * 2),
                             static_cast<float>(button.h - style.border * 2),
                             static_cast<float>(std::max(0.0, style.radius - style.border * 0.5)));
            target.fill();

            // Press wins over hover, and it follows the button the press began on
            // even once the cursor has left it.
            if (hovered || pressedSlot_ == i) {
                setFill(target, pressedSlot_ == i ? kInk : kPaper, 0.15);
                target.beginPath();
                target.roundRect(static_cast<float>(button.x), static_cast<float>(button.y),
                                 static_cast<float>(button.w), static_cast<float>(button.h),
                                 static_cast<float>(style.radius));
                target.fill();
            }

            // After the tint, so the glyph is never washed out by it.
            // QQ uses the official penguin logo (same asset as ashflor), not the
            // white SVG glyph the other strip buttons share.
            if (slot.action == StripAction::Qq) {
                drawRemoteImage(target, QQ_LOGO_DATA, button.x + (button.w - style.glyph) * 0.5,
                                button.y + (button.h - style.glyph) * 0.5, style.glyph, style.glyph);

            } else if (slot.menu == MenuId::Medals) {
                const double cx = button.x + button.w * .5, cy = button.y + button.h * .5;
                target.save();
                target.translate(cx, cy);
                for (int sign : {-1, 1}) {
                    target.save();
                    target.rotate(sign * .38);
                    fillQuadRound(target, {-5,-21,10,22}, 1.5, 0xFFF0CBu);
                    fillQuadRound(target, {-3,-21,6,22}, 1, 0xF35D49u);
                    target.restore();
                }
                fillQuadRound(target, {-14,-6,28,28}, 14, 0x975621u);
                fillQuadRound(target, {-14,-8,28,28}, 14, 0xFFE48Au);
                fillQuadRound(target, {-11,-5,22,22}, 11, 0xF9AC31u);
                target.beginPath();
                for (int j=0;j<10;++j) {
                    const double a = (j-2.5)*0.6283185307, radius = (j%2 ? 4.4 : 9.5);
                    if (j) target.lineTo(radius*std::cos(a), 6+radius*std::sin(a));
                    else target.moveTo(0,-3.5);
                }
                setFill(target, 0xFFF7D1u);
                target.fill();
                target.restore();
            } else if (glyph) {
                glyph->renderFitted(target, static_cast<float>(button.x + (button.w - style.glyph) * 0.5),
                                    static_cast<float>(button.y + (button.h - style.glyph) * 0.5),
                                    static_cast<float>(style.glyph), static_cast<float>(timeSeconds));
            }
        };
        // Keep the hotkey, notification badge and feedback caption live. Only
        // the resting button's opaque face and static glyph share a bitmap.
        bool painted = false;
#ifdef __EMSCRIPTEN__
        if (glyph && !glyph->animated() && !hovered && pressedSlot_ != i &&
            slideStart_[at] < 0 && canvas.globalAlpha() == 1.0f) {
            const std::uint64_t colors = (static_cast<std::uint64_t>(face) << 32) | rim;
            painted = drawCachedPicture(canvas, &slot, colors, r.x, r.y, r.w, r.h,
                [&](Canvas& bitmap) { paintButton(bitmap, {0, 0, r.w, r.h}); });
        }
#endif
        if (!painted) paintButton(canvas, r);

        // Feedback only: ashflor-style caption under the button (11px on a
        // 46px face → same ratio on this strip's side).
        if (slot.action == StripAction::Feedback) {
            TextStyle tip;
            tip.size = style.side * (11.0 / 46.0);
            tip.fill = kPaper;
            tip.stroke = kInk;
            tip.strokeWidth = 2.0;
            tip.roundJoin = true;
            tip.align = Align::Centre;
            tip.baseline = Baseline::Top;
            text(canvas, trEnZh("Feedback", "给作者留言"),
                 r.x + r.w * 0.5, r.bottom() + style.side * (4.0 / 46.0), tip);
        }

        // The hotkey, over the glyph in the corner it is least in the way of.
        // Read live off the settings rather than off kMenus' default, so a key
        // rebound in the settings panel relabels the button it belongs to.
        if (!slot.topRow && slot.menu != MenuId::None) {
            const Key bound = settings_.menuShortcut(slot.menu);
            if (bound != Key::Unknown) {
                TextStyle cap;
                cap.size = kIconKeyCapSize;
                cap.fill = kPaper;
                cap.stroke = kInk;
                cap.roundJoin = true;
                cap.align = Align::Right;
                cap.baseline = Baseline::Bottom;
                text(canvas, std::string("[") + keyName(bound) + "]",
                     r.right() - kIconKeyCapInset, r.bottom() - kIconKeyCapInset, cap);
            }
        }

        // The unread badge, over everything else the button wears. Its edges
        // hang `kBadgeOverhang` past the button's top-right corner, which puts
        // its centre inside the button by the rest of its diameter -- and the
        // strip's own inset from the screen edge is wider than the overhang,
        // so nothing of it falls off the top.
        const bool talentBadge = slot.menu == MenuId::Talents;
        const int badgeCount = talentBadge ? remainingTalentPoints :
            slot.menu == MenuId::Notifications ? (settings_.showNotificationBadge ? notificationsUnread_ : 0) :
            ((slot.menu == MenuId::Guild && guildInvitePending_) ||
             (slot.menu == MenuId::Shop && shopBonusClaimable_) ? 1 : 0);
        if (badgeCount > 0) {
            const Vec2 at{r.right() + kBadgeOverhang - kBadgeRadius,
                          r.y - kBadgeOverhang + kBadgeRadius};
            setFill(canvas, kPaper);
            canvas.beginPath();
            canvas.arc(static_cast<float>(at.x), static_cast<float>(at.y),
                       static_cast<float>(kBadgeRadius + kBadgeRim), 0.0f,
                       static_cast<float>(kTau), false);
            canvas.fill();
            setFill(canvas, kBadgeRed);
            canvas.beginPath();
            canvas.arc(static_cast<float>(at.x), static_cast<float>(at.y),
                       static_cast<float>(kBadgeRadius), 0.0f, static_cast<float>(kTau), false);
            canvas.fill();

            // "99+" past the hundred, as the browser caps it -- three digits
            // would not fit the circle and a four-digit count is not a number
            // anybody reads anyway.
            TextStyle count;
            count.size = kBadgeTextSize;
            count.fill = kPaper;
            count.strokeWidth = 0;
            count.align = Align::Centre;
            const std::string badgeLabel = !talentBadge && badgeCount > 99 ? "99+" : std::to_string(badgeCount);
            if (talentBadge) {
                const double width = measure(badgeLabel, count.size);
                if (width > 0.0) count.size *= std::min(1.0, (2 * kBadgeRadius - 3.0) / width);
            }
            text(canvas, badgeLabel, at.x, at.y, count);
        }
        canvas.restore();

        // A release only counts when the press landed on the same button; a
        // drag that started on empty canvas must not activate what it ends on.
        if (released && hovered && pressedSlot_ == i) activateStripSlot(i);
    }
    if (released) pressedSlot_ = -1;
}

namespace {

/// How far through its reload the flower's slot `index` is: 0 the moment it
/// broke, 1 once it is back. The wedge is drawn from this, so a slot that is
/// not reloading has to read as 1 rather than as 0.
///
/// The server streams what is LEFT of a reload and not how long the whole one
/// was, because the total is already here: both sides size a reload from the
/// same petal config, Reload talent and golden leaf.
double slotReloadProgress(const NetClient& net, int index) {
    if (index < 0 || index >= kLoadoutActiveSlots) return 1.0;
    const double remaining = net.view().self().slotReloadRemainingMillis[
        static_cast<std::size_t>(index)];
    if (remaining <= 0.0) return 1.0;
    const Profile& profile = net.profile();
    // Resolved: a mimic's reload is the petal to its left's, not its own.
    const EquippedPetal equipped = profile.equipped(content(), index);
    if (equipped.empty()) return 1.0;
    const PetalStats stats = equippedPetalStats(content(), equipped);
    const double cut =
        barReloadCut(content(), [&](int i) { return profile.equipped(content(), i); }, &profile.skills);
    const double total = ordinaryPetalReloadMillis(stats.reloadMillis,
                                                   profile.skills.reloadScale() * (1.0 - cut));
    // A remaining that outruns the total is a slot whose petal has just been
    // swapped for a slower one: clamped, it sweeps from the start rather than
    // showing an inverted wedge for a frame.
    return std::clamp(1.0 - remaining / total, 0.0, 1.0);
}

/// Whether the flower's slot `index` holds a petal that does nothing because a
/// better copy of it is on the bar (petalOnlyBestCopyCounts). Nothing of it is
/// out to break, so once its equip reload has run out the server reports
/// nothing about it, and it would read as loaded.
bool slotOutranked(const NetClient& net, int index) {
    if (index < 0 || index >= kLoadoutActiveSlots) return false;
    const Profile& profile = net.profile();
    const auto equippedAt = [&](int i) { return profile.equipped(content(), i); };
    const EquippedPetal equipped = equippedAt(index);
    return !equipped.empty() && petalOnlyBestCopyCounts(content().petal(equipped.configIndex)) &&
           bestCopySlot(equipped.configIndex, equippedAt) != index;
}

/// How much of the flower's slot `index` is still standing, for the tile fill.
/// A slot the server has said nothing about -- a storage row, or the frames
/// before the first snapshot -- reads as untouched.
double slotHealthFraction(const NetClient& net, int index) {
    if (index < 0 || index >= kLoadoutActiveSlots) return 1.0;
    return net.view().self().slotHealthFraction[static_cast<std::size_t>(index)];
}

/// The number printed inside slot `index`'s top border, "" for the slots that
/// have none -- which is every storage slot, every slot on the title screen,
/// and on the field every petal but the few that keep a figure of their own.
///
/// A petal that HAS a number always prints it, zero included. The figure is a
/// gauge: a sponge reading 0 is holding nothing right now, which is a thing
/// worth saying, and a number that came and went with the damage read as a
/// bar that only worked sometimes.
std::string slotCounterLabel(const NetClient& net, int index, std::uint16_t petalIndex, bool showBoneBonus) {
    if (index < 0 || index >= kLoadoutActiveSlots) return {};
    const double counter = net.view().self().slotCounter[static_cast<std::size_t>(index)];
    if (counter < 0) return {};
    if (petalIndex != kNoPetal && content().petal(petalIndex).id == "magic_bone")
        return showBoneBonus ? "+" + std::to_string(static_cast<int>(counter)) + "%" : "";
    return counter >= 100000.0 ? formatCompact(counter) : std::to_string(static_cast<int>(counter));
}

}  // namespace

namespace {

/// gardn's loadout tiles: three quarters of `Ui::lerp_amount = 1 - pow(1 -
/// 0.2, dt * 60)`, so 0.15 of the way per 60 fps frame, as a fixed time
/// constant.
const double kLoadoutTileEaseSeconds = easeTimeConstant(0.15);

/// The loadout bar rising into place and sinking away: a fifth of the way
/// per 60 fps frame, the browser's ratio.
const double kLoadoutSlideEaseSeconds = easeTimeConstant(0.2);

/// Dwell before a loadout-slot petal card appears -- same 200 ms as inventory.
TooltipDelay loadoutTooltipDelay;

bool sameSlot(const Profile::Slot& a, const Profile::Slot& b) {
    return a.petalIndex == b.petalIndex && a.rarity == b.rarity;
}

bool sameLoadout(const std::vector<Profile::Slot>& a, const std::vector<Profile::Slot>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!sameSlot(a[i], b[i])) return false;
    }
    return true;
}

}  // namespace

void MenuSystem::drawLoadoutBar(Canvas& canvas, Window& window, NetClient& net,
                                const SpriteCache& sprites, const WorldRenderer& renderer,
                                double timeSeconds) {
    if (const int step = net.takePresetRotationStep(); step > 0) {
        settings_.rotationStep = step;
        settings_.settingsDirty = true;
    }
    if (!window.keyDown(Key::Delete)) unequipKeyHeld_ = false;
    const Profile& profile = net.profile();
    // Whether K or L (or mobile R long-press) is down this frame; see
    // presetBankShown_. Kept on loadoutPresetBank_ for the input pass.
    // Temporary arena and Rift inventories cannot use account presets.
    // Drop taps queued before crossing the portal and keep the reserve visible.
    if (net.status() == NetClient::Status::Playing &&
        (net.inRiftMap() || net.view().realm() == Realm::Arena)) {
        presetBankShown_ = mobilePresetBank_ = mobilePresetConfirm_ = pendingPreset_ = -1;
        pendingPresetSave_ = pendingPresetConfirm_ = false;
        presetTapArmed_.fill(false);
    }
    const int presetBank = inGame_ ? presetBankShown_ : mobilePresetBank_;
    const bool secondaryHidden = presetBank >= 0;
    const int visibleSlots = profile.loadoutSlotCount();
    const int secondaryCols = secondaryHidden ? kLoadoutPresetsPerBank : visibleSlots;
    presetBankShown_ = -1;
    loadoutPresetBank_ = presetBank;
    // A local edit is shown at once and dropped the moment the server agrees
    // with it -- or the deadline passes, which is how a refused one corrects
    // itself. See expectedLoadout_.
    if (!expectedLoadout_.empty() &&
        (timeSeconds > expectedLoadoutUntil_ || sameLoadout(expectedLoadout_, profile.loadout))) {
        expectedLoadout_.clear();
    }
    const std::vector<Profile::Slot>& shown =
        expectedLoadout_.empty() ? profile.loadout : expectedLoadout_;
    const int owned = static_cast<int>(shown.size());

    // Rises into place over its first frames and sinks back the same way, at
    // the browser's per-frame ratio stated as a time constant. The target is whether there is a loadout to show at all,
    // which is the browser's own show()/hide() rule.
    //
    // And not while this client is steering another player's flower: the
    // tiles are this account's own loadout, the reload wedges and tile health
    // come off the snapshot's self block -- which now describes THAT flower --
    // and a click would use a petal on a body that is parked off-screen. The
    // bar sinks away for the length of the control, and the sink clears every
    // key and drag it was holding.
    const double target = owned > 0 && !net.controllingFlower() ? 1.0 : 0.0;
    easeToward(loadoutSlide_, target, kLoadoutSlideEaseSeconds);
    if (std::fabs(loadoutSlide_ - target) < 0.005) loadoutSlide_ = target;
    if (loadoutSlide_ <= 0.005) {
        rotationDial_ = {};
        mobilePresetConfirm_ = -1;
        mobilePresetConfirmRect_ = {};
        // Nothing painted means nothing to hit: a bar that has sunk off-screen
        // must not go on answering for clicks where it used to be, and it has
        // no selection or queued keystroke to carry into the next screen.
        loadoutHovered_ = -1;
        loadoutPressSlot_ = -1;
        loadoutPressSaved_ = false;
        loadoutTooltipDelay.reset();
        loadoutGrabbable_.fill(false);
        loadoutPresetBank_ = -1;
        mobilePresetBank_ = -1;
        selectedSecondary_ = -1;
        pendingCycle_ = 0;
        pendingSwapSlot_ = -1;
        pendingSecondaryDelete_ = false;
        pendingUnequipSlot_ = -1;
        pendingRowSwap_ = false;
        pendingPreset_ = -1;
        // And no boxes to ease from. gardn's on_render_skip does the same:
        // a bar that comes back on the next screen puts its tiles straight
        // into their slots instead of flying them in from the last one's.
        loadoutTiles_.fill(LoadoutTileAnim{});
        loadoutRects_.fill(Rect{});
        loadoutSlotSide_ = 0;
        expectedLoadout_.clear();
        return;
    }

    // The title screen gives the bar a fixed box below centre and draws it at
    // full size; in game it owns the viewport at whatever scale its metrics
    // ask for -- three quarters for the classic shape, full size for the
    // modern one.
    const LoadoutMetrics& metrics = loadoutMetrics(settings_.classicLoadoutBar);
    const double titleWidth = std::min(kTitleLoadoutWidth, static_cast<double>(canvas.width()));
    const Rect box = inGame_
        ? Rect{0.0, 0.0, static_cast<double>(canvas.width()),
               static_cast<double>(canvas.height())}
        : Rect{(canvas.width() - titleWidth) * 0.5,
               canvas.height() * 0.5 + kTitleLoadoutDrop, titleWidth,
               kTitleLoadoutHeight};
    const double natural = inGame_ ? metrics.inGameScale : 1.0;
    const double scale = natural * loadoutFitScale(metrics, box.w, natural, visibleSlots, secondaryCols);
    const LoadoutLayout layout = layoutLoadout(box, metrics, scale, visibleSlots, secondaryCols);
    if (drag_.source == DragState::Source::LoadoutSlot && drag_.slot % kLoadoutBarPrimary >= visibleSlots)
        drag_.clear();
    if (loadoutPressSlot_ >= 0 && layout.slots[static_cast<std::size_t>(loadoutPressSlot_)].w == 0)
        loadoutPressSlot_ = -1;
    if (selectedSecondary_ >= visibleSlots) selectedSecondary_ = -1;

    // T and the number keys were recorded by handleKeys, which has no
    // network client. Changing away from the classic bar clears its legacy
    // picker state; Q/E is handled separately as rotation speed control.
    if (!metrics.secondaryPicker) {
        selectedSecondary_ = -1;
        pendingCycle_ = 0;
        pendingSecondaryDelete_ = false;
    }
    if (selectedSecondary_ >= 0 && timeSeconds - lastSelectTime_ > 5.0) selectedSecondary_ = -1;
    if (pendingCycle_ != 0) {
        // A backward legacy cycle with no selection starts at the first slot.
        const int step = (pendingCycle_ < 0 && selectedSecondary_ < 0) ? 1 : pendingCycle_;
        selectedSecondary_ = cycleSecondary(shown, selectedSecondary_, step, visibleSlots);
        lastSelectTime_ = timeSeconds;
        pendingCycle_ = 0;
    }
    if (pendingSecondaryDelete_) {
        pendingSecondaryDelete_ = false;
        if (selectedSecondary_ >= 0) {
            const int slot = kLoadoutBarPrimary + selectedSecondary_;
            if (slot < owned) clearLoadoutSlot(net, timeSeconds, slot);
            selectedSecondary_ = cycleSecondary(shown, selectedSecondary_, 1, visibleSlots);
            lastSelectTime_ = timeSeconds;
        }
    }
    if (pendingSwapSlot_ >= 0) {
        const int primary = pendingSwapSlot_;
        pendingSwapSlot_ = -1;
        // With a secondary armed the number key swaps into THAT slot and
        // advances the selection; otherwise it swaps with the slot below.
        const int secondary =
            kLoadoutBarPrimary + (selectedSecondary_ >= 0 ? selectedSecondary_ : primary);
        if (primary < visibleSlots && primary < owned && secondary < owned) {
            swapLoadoutSlots(net, timeSeconds, primary, secondary);
        }
        if (selectedSecondary_ >= 0) {
            selectedSecondary_ = cycleSecondary(shown, selectedSecondary_, 1, visibleSlots);
            lastSelectTime_ = timeSeconds;
        }
    }
    if (pendingRowSwap_) {
        pendingRowSwap_ = false;
        swapLoadoutRows(net, timeSeconds);
    }
    if (pendingPreset_ >= 0) {
        const int preset = pendingPreset_;
        pendingPreset_ = -1;
        if (pendingPresetConfirm_) {
            mobilePresetConfirm_ = preset;
            mobilePresetConfirmSave_ = pendingPresetSave_;
            pendingPresetConfirm_ = false;
        } else if (pendingPresetSave_) {
            net.saveLoadoutPreset(preset, settings_.rotationStep);
        } else {
            // Nothing to show ahead of the server this time: the presets live
            // on the account, and which rarity each petal comes back at is
            // the server's call. Any edit still being shown early is dropped
            // with it, so the bar goes straight to the answer rather than
            // holding a stale guess until its grace runs out.
            expectedLoadout_.clear();
            net.loadLoadoutPreset(preset, settings_.rotationStep);
        }
        // Load or save finishes the mobile R pick -- close the sticky L bank
        // the way ashflor clears mobile_l_preset_pick after a slot tap.
        if (mobilePresetConfirm_ < 0) mobilePresetBank_ = -1;
    }

    // The bar's box is not fixed. It moves wholesale between the two screens
    // -- below centre on the title screen, on the bottom edge in game, and at
    // a different scale with it -- and again whenever the window is resized or
    // the bar's shape is switched. A tile only ever EASES toward its slot, so
    // a move like that left the bar arriving on its own while the petals
    // trailed across the screen after it. Carry every box by the move its OWN
    // slot made instead: the petals ride with the bar, and an animation still
    // in flight -- a swap sliding, a tile floating home -- carries on from
    // where it had got to rather than starting again.
    //
    // A tile on the cursor is left alone: it is anchored to the mouse, not to
    // any slot, and moving it with the bar would tear it out of the hand
    // holding it.
    const int heldSlot = drag_.source == DragState::Source::LoadoutSlot ? drag_.slot : -1;
    for (int i = 0; i < kLoadoutBarSlots; ++i) {
        const auto at = static_cast<std::size_t>(i);
        LoadoutTileAnim& tile = loadoutTiles_[at];
        const Rect was = loadoutRects_[at];
        const Rect now = layout.slots[at];
        // `was.w` is zero on the bar's first frame up -- there is no previous
        // layout to have moved from, and the tile pass below seats the tile in
        // its slot anyway.
        if (!tile.live || i == heldSlot || !(was.w > 0) || !(now.w > 0)) continue;
        if (was.x == now.x && was.y == now.y && was.w == now.w) continue;
        const double ratio = now.w / was.w;
        tile.cx = now.x + now.w * 0.5 + (tile.cx - (was.x + was.w * 0.5)) * ratio;
        tile.cy = now.y + now.h * 0.5 + (tile.cy - (was.y + was.h * 0.5)) * ratio;
        tile.w *= ratio;
        tile.h *= ratio;
    }

    loadoutRects_ = layout.slots;
    loadoutSlotSide_ = metrics.primarySize * scale;
    loadoutScale_ = scale;

    const Vec2 mouse{window.mouseX(), window.mouseY()};
    int hovered = -1;
    for (int i = 0; i < kLoadoutBarSlots; ++i) {
        const Rect& slot = layout.slots[static_cast<std::size_t>(i)];
        if (slot.w > 0 && insideInclusive(slot, mouse)) hovered = i;
    }
    // While a preset row is up the second row's petals are hidden under the
    // saved-loadout tiles. Those tiles stay hittable so a finger (or click)
    // can load one; they are just not petal drag sources (see grabbable).
    if (metrics.secondaryPicker && hovered < 0 && insideInclusive(layout.trash, mouse)) {
        hovered = kLoadoutTrashSlot;
    }
    if (panelRect_.w > 0 && panelRect_.contains(mouse) &&
        (window.pointerIsTouch() || !drag_.inventoryDragMoved(mouse))) hovered = -1;
    loadoutHovered_ = hovered;
    // The bar owns the click for every owned slot -- empty ones included -- so
    // a tap on an empty primary/secondary still column-swaps instead of firing
    // an attack through the hole. Filled slots are also the drag sources.
    for (int i = 0; i < kLoadoutBarSlots; ++i) {
        const auto at = static_cast<std::size_t>(i);
        loadoutGrabbable_[at] =
            i < owned && i % kLoadoutBarPrimary < visibleSlots &&
            !(secondaryHidden && i >= kLoadoutBarPrimary);
    }

    canvas.save();
    canvas.translate(0.0f, static_cast<float>((1.0 - loadoutSlide_) * 120.0));

    // --- the tiles ---------------------------------------------------------
    //
    // gardn's UiLoadoutPetal, ported. Each tile keeps its own box and eases
    // toward wherever its slot is, which is what makes a swap slide, a
    // picked-up petal grow and follow the cursor, and a petal let go over
    // nothing float back home.

    // Which slot the cursor would drop on. gardn ignores the tile's OWN slot
    // here, so hovering where you picked a petal up keeps it on the cursor
    // rather than snapping it back under your hand.
    const int dropTarget = (hovered >= 0 && hovered <= kLoadoutTrashSlot) ? hovered : -1;
    const double wobble = std::sin(timeSeconds * 1000.0 / 150.0) * 0.1;

    // A swap trades two slots' contents, so each tile takes over the box the
    // other one had and eases back from there. Read from a snapshot: both
    // sides of a swap change in the same frame, and each has to see where the
    // other WAS, not where it has just been put.
    const std::array<LoadoutTileAnim, kLoadoutBarSlots> before = loadoutTiles_;
    for (int i = 0; i < kLoadoutBarSlots; ++i) {
        const auto at = static_cast<std::size_t>(i);
        LoadoutTileAnim& tile = loadoutTiles_[at];
        // The preset picker has fewer cells than a fully unlocked reserve row.
        // A temporarily absent cell has no position to animate from on return.
        if (i % kLoadoutBarPrimary >= visibleSlots || layout.slots[at].w <= 0) {
            tile = {};
            continue;
        }
        const Profile::Slot slot = i < owned ? shown[at] : Profile::Slot{};
        const bool sameAsBefore = before[at].live && before[at].petalIndex == slot.petalIndex &&
                                  before[at].rarity == slot.rarity;
        if (!sameAsBefore) {
            // The slot this petal came from, if it came from one: the partner
            // of a two-way swap, which is the only way a petal moves along
            // the bar. Anything else appears where it belongs.
            int from = -1;
            for (int j = 0; j < kLoadoutBarSlots && from < 0; ++j) {
                if (j == i || !before[static_cast<std::size_t>(j)].live) continue;
                const auto other = static_cast<std::size_t>(j);
                const bool holdsOurs = before[other].petalIndex == slot.petalIndex &&
                                       before[other].rarity == slot.rarity;
                const bool tookOurs = j < owned &&
                    (before[at].live
                        ? shown[other].petalIndex == before[at].petalIndex &&
                              shown[other].rarity == before[at].rarity
                        : shown[other].empty());
                if (holdsOurs && tookOurs) from = j;
            }
            const Rect home = layout.slots[at];
            if (from >= 0) {
                const LoadoutTileAnim& source = before[static_cast<std::size_t>(from)];
                tile.cx = source.cx;
                tile.cy = source.cy;
                tile.w = source.w;
                tile.h = source.h;
            } else {
                tile.cx = home.x + home.w * 0.5;
                tile.cy = home.y + home.h * 0.5;
                tile.w = home.w;
                tile.h = home.h;
            }
            tile.petalIndex = slot.petalIndex;
            tile.rarity = slot.rarity;
        }
        tile.live = i < owned && !slot.empty();
    }

    // Where each tile is heading this frame, and how it is drawn when it gets
    // there. An armed secondary slot and a petal on the cursor both swell and
    // rock, which is gardn's whole vocabulary for "this one is in your hand".
    struct TileDraw {
        int slot;
        bool rock;
    };
    std::array<TileDraw, kLoadoutBarSlots> order{};
    std::size_t queued = 0;
    int onTop = -1;
    for (int i = 0; i < kLoadoutBarSlots; ++i) {
        const auto at = static_cast<std::size_t>(i);
        LoadoutTileAnim& tile = loadoutTiles_[at];
        if (!tile.live) continue;
        const Rect home = layout.slots[at];
        const bool held = i == heldSlot;
        const bool armed = i >= kLoadoutBarPrimary &&
                           i - kLoadoutBarPrimary == selectedSecondary_;
        double targetX = home.x + home.w * 0.5;
        double targetY = home.y + home.h * 0.5;
        double targetW = home.w;
        double targetH = home.h;
        bool rock = false;
        if (held && dropTarget >= 0 && dropTarget != i) {
            // Over a slot it could land in: the tile sits IN that slot, at
            // that slot's size, so the drop is previewed rather than guessed.
            const auto over = dropTarget == kLoadoutTrashSlot
                                  ? layout.trash
                                  : layout.slots[static_cast<std::size_t>(dropTarget)];
            targetX = over.x + over.w * 0.5;
            targetY = over.y + over.h * 0.5;
            targetW = over.w;
            targetH = over.h;
        } else if (held) {
            targetX = window.mouseX();
            targetY = window.mouseY();
            targetW = home.w + kLoadoutTileLift * scale;
            targetH = home.h + kLoadoutTileLift * scale;
            rock = true;
        } else if (armed) {
            targetW = home.w + kLoadoutTileArmed * scale;
            targetH = home.h + kLoadoutTileArmed * scale;
            rock = true;
        }
        easeToward(tile.cx, targetX, kLoadoutTileEaseSeconds);
        easeToward(tile.cy, targetY, kLoadoutTileEaseSeconds);
        easeToward(tile.w, targetW, kLoadoutTileEaseSeconds);
        easeToward(tile.h, targetH, kLoadoutTileEaseSeconds);
        if (held) {
            onTop = i;
        } else {
            order[queued++] = {i, rock};
        }
    }
    // The one in hand goes down last, over every slot it might be crossing.
    const TileDraw inHand{onTop, dropTarget < 0 || dropTarget == onTop};

    // Where each primary slot's caption is centred. The captions name the
    // primary slots only; each number exchanges its matching reserve slot.
    // They sit along whichever row the metrics put them on.
    const auto captionAt = [&](int i) {
        const Rect under =
            layout.slots[static_cast<std::size_t>(metrics.capsBelow ? kLoadoutBarPrimary + i : i)];
        return Vec2{under.x + under.w * 0.5,
                    metrics.capsBelow ? under.bottom() + kLoadoutCapBelow
                                      : under.y - kLoadoutCapAbove};
    };
    const Vec2 trashCaption{layout.trash.right() + 16.0, layout.trash.y + layout.trash.h * 0.5};
    // The row-swap key, captioned beside the row it swaps up. In game only,
    // like the key itself, and not at all when it has been unbound.
    const Key rowSwapKey = settings_.controlKey(ControlAction::SwapLoadoutRows);
    const bool showRowSwap = inGame_ && rowSwapKey != Key::Unknown;
    const std::string rowSwapCaption = std::string("[") + keyName(rowSwapKey) + "]";
    const Rect firstSecondary = layout.slots[kLoadoutBarPrimary];
    const Vec2 rowSwapAt{firstSecondary.x - 12.0 * scale,
                         firstSecondary.y + firstSecondary.h * 0.5};

    // In game the bar goes onto the frame as ONE see-through layer, at the
    // minimap's alpha. A global alpha on each call cannot do that: the bar is
    // stacked four deep -- a slot's plate and fill, a tile's plate and face,
    // then the petal -- and every level at 0.9 over the one below leaves a
    // face 99% opaque with only its rims showing the world. So the bar is
    // painted whole into a scratch surface, and that goes down once.
    //
    // The petal in hand stays out of it and is painted opaque over the top: it
    // is on the cursor rather than on the bar, and it can be anywhere on the
    // screen, all of which the layer would then have to cover.
    Canvas* layer = nullptr;
    LayerBox layerBox;
    if (inGame_) {
        Rect extent{};
        const auto take = [&extent](Rect r) {
            if (!(extent.w > 0)) {
                extent = r;
                return;
            }
            const double right = std::max(extent.right(), r.right());
            const double bottom = std::max(extent.bottom(), r.bottom());
            extent.x = std::min(extent.x, r.x);
            extent.y = std::min(extent.y, r.y);
            extent.w = right - extent.x;
            extent.h = bottom - extent.y;
        };
        for (const Rect& slot : layout.slots) if (slot.w > 0) take(slot);
        for (int i = 0; i < visibleSlots; ++i) {
            const Vec2 at = captionAt(i);
            take({at.x - kLoadoutCapReachX, at.y - kLoadoutCapReachY, kLoadoutCapReachX * 2,
                  kLoadoutCapReachY * 2});
        }
        if (metrics.secondaryPicker) {
            take(layout.trash);
            take({trashCaption.x, trashCaption.y - kLoadoutCapReachY, kLoadoutCapReachX * 2,
                  kLoadoutCapReachY * 2});
        }
        if (showRowSwap) {
            take({rowSwapAt.x - kLoadoutCapReachX * 2, rowSwapAt.y - kLoadoutCapReachY,
                  kLoadoutCapReachX * 2, kLoadoutCapReachY * 2});
        }
        // A tile reaches past its own box when it rocks, and its counter pill
        // stands proud of its top edge: 0.65 of its side from the centre
        // covers both with room to spare.
        for (std::size_t drawn = 0; drawn < queued; ++drawn) {
            const LoadoutTileAnim& anim = loadoutTiles_[static_cast<std::size_t>(order[drawn].slot)];
            const double reach = std::max(anim.w, anim.h) * 0.65;
            take({anim.cx - reach, anim.cy - reach, reach * 2, reach * 2});
        }
        // And a unit all round for the antialiased edges.
        extent = {extent.x - 1.0, extent.y - 1.0, extent.w + 2.0, extent.h + 2.0};
        if (beginLayer(canvas, loadoutLayer_, extent, layerBox)) layer = loadoutLayer_.get();
    }
    Canvas& bar = layer != nullptr ? *layer : canvas;

    // The modern bar has no trash: a petal is thrown away by dragging it off
    // the bar, which is what a drop anywhere but a slot already does.
    if (metrics.secondaryPicker) {
        drawLoadoutSlot(bar, layout.trash, kLoadoutTrashFill, hovered == kLoadoutTrashSlot);
        drawKeyLabel(bar, "[T]", trashCaption.x, trashCaption.y, Align::Left);
        if (drag_.active()) {
            TextStyle del;
            del.size = std::round(layout.trash.h / 4.0);
            del.fill = kPaper;
            del.stroke = kInk;
            del.align = Align::Centre;
            del.baseline = Baseline::Middle;
            text(bar, "Delete", layout.trash.x + layout.trash.w * 0.5,
                 layout.trash.y + layout.trash.h * 0.5, del);
        }
    }

    if (showRowSwap) drawKeyLabel(bar, rowSwapCaption, rowSwapAt.x, rowSwapAt.y, Align::Right);

    for (int i = 0; i < kLoadoutBarSlots; ++i) {
        const Rect slot = layout.slots[static_cast<std::size_t>(i)];
        if (slot.w <= 0) continue;
        if (secondaryHidden && i >= kLoadoutBarPrimary) {
            // The preset the number under this tile loads with the held key.
            // The one the flower is wearing right now is lit, as a slot under
            // the cursor is.
            const int preset = presetBank * kLoadoutPresetsPerBank + (i - kLoadoutBarPrimary);
            const std::vector<Profile::Slot>& saved =
                profile.presets[static_cast<std::size_t>(preset)];
            drawPresetSlot(bar, sprites, slot, loadoutPresetName(preset), saved,
                           sameLoadout(saved, shown), timeSeconds);
        } else {
            const bool selected = i >= kLoadoutBarPrimary &&
                                  i - kLoadoutBarPrimary == selectedSecondary_;
            drawLoadoutSlot(bar, slot, kLoadoutSlotFill, hovered == i || selected);
        }
        if (i < kLoadoutBarPrimary) {
            const Vec2 at = captionAt(i);
            drawKeyLabel(bar, kLoadoutKeyCaps[i], at.x, at.y, Align::Centre);
        }
    }

    const auto readShownSlot = [&](int slot) -> EquippedPetal {
        if (slot < 0 || slot >= owned || slot >= visibleSlots) return {};
        const auto& item = shown[static_cast<std::size_t>(slot)];
        return {item.petalIndex, item.rarity, item.rarity};
    };
    const auto combinations = arcticCombinations(content(), inGame_ ? visibleSlots : 0, [&](int slot) {
        return resolveEquippedPetal(content(), slot, readShownSlot, visibleSlots);
    });
    const auto& selfState = net.view().self();
    const bool confirmedNoManaPool = inGame_ && !net.dead() && selfState.netId != 0 &&
        selfState.maxHealth > 0.0 && selfState.health > 0.0 && selfState.maxMana == 0.0;
    const auto drawTile = [&](Canvas& target, const TileDraw& entry) {
        const auto at = static_cast<std::size_t>(entry.slot);
        const LoadoutTileAnim& anim = loadoutTiles_[at];
        ItemTile tile;
        tile.petalIndex = anim.petalIndex;
        applyMimicLoadoutArtwork(tile, net.profile(), entry.slot);
        tile.rarity = anim.rarity;
        tile.loadoutSlot = entry.slot < kLoadoutActiveSlots ? entry.slot : -1;
        tile.timeSeconds = timeSeconds;
        if (inGame_ && entry.slot < kLoadoutActiveSlots && tile.petalIndex != kNoPetal &&
            content().petal(tile.petalIndex).id == "dice") {
            const auto face=net.view().self().slotCounter[static_cast<std::size_t>(entry.slot)];
            if(face>=1&&face<=6)tile.diceFace=static_cast<int>(face);
            const auto self = net.view().entities().find(net.view().self().netId);
            if (self != net.view().entities().end() &&
                (self->second.state & net::StateAttacking) != 0)
                tile.iconAngle = std::sin(timeSeconds * 28.0) * 0.24;
        }
        // An outranked petal wears the wedge whole, as a petal that has just
        // broken does, for as long as the better one is on the bar -- not a
        // sweep, because it is not on its way back.
        const bool fusedInput = inGame_ && entry.slot < visibleSlots && combinations[at].copies == 0;
        if (inGame_ && !fusedInput) {
            tile.reload = slotOutranked(net, entry.slot) ? 0.0 : slotReloadProgress(net, entry.slot);
            tile.health = slotHealthFraction(net, entry.slot);
            tile.counter = slotCounterLabel(net, entry.slot, tile.petalIndex, expectedLoadout_.empty());
            if (entry.slot < kLoadoutActiveSlots) {
                const double left = net.view().self().slotReloadRemainingMillis[at];
                if (left > 0) tile.counter = std::to_string(static_cast<int>(std::ceil(left / 1000.0))) + "s";
            }
        }
        if (fusedInput) tile.reload = 0.0;
        // A magic petal forms only by paying mana, and a bar with no mana
        // source has no pool to pay from, so it would never appear at all.
        if (confirmedNoManaPool && !fusedInput && entry.slot < kLoadoutActiveSlots && tile.petalIndex != kNoPetal &&
            content().petalStats(tile.petalIndex, tile.rarity).requiredMana > 0.0) {
            tile.reload = 0.0;
            tile.counter = ui::language() == ui::Language::Zh ? "缺法力" : "No mana";
        }
        // The petal in the slot being struck, on the field. Only in game: on
        // the title screen nothing is out there to be hit.
        if (inGame_) tile.flash = renderer.slotHitTint(entry.slot);
        ItemTile artwork = tile;
        if (entry.slot + 1 < visibleSlots && tile.petalIndex != kNoPetal &&
            tile.namePetalIndex == kNoPetal) {
            const auto& registry = content();
            const auto& id = registry.petal(tile.petalIndex).id;
            const auto modifier = readShownSlot(entry.slot);
            if (modifier.configIndex == tile.petalIndex &&
                (id == "fission" || id == "arctic_fission" || id == "arctic_fusion" ||
                 id == "magic_arctic_fission")) {
                const auto linked = resolveEquippedPetal(registry, entry.slot + 1, readShownSlot, visibleSlots);
                bool showTarget = false;
                if (!linked.empty() && id == "fission") {
                    showTarget = fissionCanAffect(registry, modifier, linked,
                                                  equippedPetalStats(registry, linked));
                } else if (id == "magic_arctic_fission") {
                    showTarget = (!inGame_ || tile.health > 0.0) &&
                                 showMagicFissionTarget(registry, modifier, linked);
                } else if (arcticCombinationCanAffect(registry, modifier, linked)) {
                    showTarget = id == "arctic_fission" ||
                        (id == "arctic_fusion" && entry.slot + 2 < visibleSlots &&
                         arcticFusionMatches(linked, resolveEquippedPetal(
                             registry, entry.slot + 2, readShownSlot, visibleSlots)));
                }
                if (showTarget) {
                    artwork.namePetalIndex = tile.petalIndex;
                    artwork.petalIndex = linked.configIndex;
                }
            }
        }
        applyLoadoutArtworkPreference(artwork, anim.petalIndex, settings_.showLinkedLoadoutArt);
        const Rect box{anim.cx - anim.w * 0.5, anim.cy - anim.h * 0.5, anim.w, anim.h};
        if (entry.rock) {
            target.save();
            target.translate(static_cast<float>(anim.cx), static_cast<float>(anim.cy));
            target.rotate(static_cast<float>(wobble));
            drawItemTile(target, sprites, {-anim.w * 0.5, -anim.h * 0.5, anim.w, anim.h}, artwork);
            target.restore();
            return;
        }
        drawItemTile(target, sprites, box, artwork);
        if (!settings_.showExactValues || !inGame_ || fusedInput || tile.loadoutSlot < 0 || tile.petalIndex == kNoPetal ||
            slotOutranked(net, entry.slot)) return;
        const auto& stats = content().petalStats(tile.petalIndex, tile.rarity);
        if (!stats.breakable || (stats.requiredMana > 0.0 && net.view().self().maxMana <= 0.0)) return;

        const double fraction = std::clamp(tile.health, 0.0, 1.0);
        const int percent = fraction == 1.0 ? 100
            : fraction == 0.0 ? 0 : std::clamp(static_cast<int>(std::lround(fraction * 100)), 1, 99);
        TextStyle label;
        label.size = box.h * 0.18;
        label.fill = kPaper;
        label.stroke = kInk;
        label.strokeWidth = label.size * 0.16;
        label.align = Align::Centre;
        text(target, std::to_string(percent) + "%", anim.cx, box.y + box.h * 0.23, label);
    };
    for (std::size_t drawn = 0; drawn < queued; ++drawn) {
        if (secondaryHidden && order[drawn].slot >= kLoadoutBarPrimary) continue;
        drawTile(bar, order[drawn]);
    }

    if (layer != nullptr) endLayer(canvas, *layer, layerBox, kOverlayPlateAlpha);
    if (onTop >= 0) drawTile(canvas, inHand);
    canvas.restore();

    rotationDial_ = {};
    if (inGame_ && !net.dead() && loadoutSlide_ > .99) {
        const bool touch = touchLayout_;
        // Keep each touch target at least 44 CSS pixels high even when the
        // fixed design canvas is scaled down on a phone.
        const double dialScale = touch ? std::max(1.0, window.devicePixelRatio() *
            window.renderScale() / std::max(.01, window.uiScale())) : 1.0;
        const double dialWidth = 104 * dialScale, dialHeight = 44 * dialScale;
        const Rect lastSecondary = layout.slots[kLoadoutBarPrimary + secondaryCols - 1];
        const double secondaryRight = metrics.secondaryPicker && !secondaryHidden
            ? layout.trash.right() : lastSecondary.right();
        const double rowRight = touch
            ? std::max(secondaryRight, layout.slots[visibleSlots - 1].right()) : secondaryRight;
        constexpr double gap = 8.0;
        const double bottomY = std::max(gap, window.height() - dialHeight - gap);
        Rect dial{rowRight + gap, std::clamp(firstSecondary.y, gap, bottomY), dialWidth, dialHeight};
        const bool hitsTouchControl = touch && std::any_of(touchHitBounds_.begin(), touchHitBounds_.end(),
            [&](Rect control) { return control.w > 0 && dial.intersects(control); });
        if (dial.right() > window.width() - gap || hitsTouchControl) {
            // Keep the touch dial out of the centre of the play area when
            // the equipment row fills the width. Still clear the controls
            // under its new position so their touch targets stay separate.
            dial.x = touch ? gap : std::max(gap, (window.width() - dialWidth) * 0.5);
            double clearAbove = layout.slots.front().y;
            if (touch) {
                for (Rect control : touchHitBounds_) {
                    if (control.w > 0 && control.x < dial.right() + gap && control.right() > dial.x - gap)
                        clearAbove = std::min(clearAbove, control.y);
                }
            }
            dial.y = std::clamp(clearAbove - dialHeight - gap, gap, bottomY);
        }
        rotationDial_ = dial;
        // The phone HUD can use a smaller face without shrinking either tap
        // target or letting the reserved area overlap the movement controls.
        const double faceRatio = touch ? 0.80 : 1.0;
        const double faceScale = dialScale * faceRatio;
        canvas.save();
        canvas.translate(static_cast<float>(dial.x + dial.w * (1.0 - faceRatio) * .5),
                         static_cast<float>(dial.y + dial.h * (1.0 - faceRatio) * .5));
        canvas.scale(static_cast<float>(faceScale), static_cast<float>(faceScale));
        drawLoadoutSlot(canvas, {0,0,104,44}, 0x355C4Fu,
            rotationDial_.contains(mouse) && !panelRect_.contains(mouse));
        const double cx=52, cy=21;
        ui::setStroke(canvas,0xD3E6ABu);canvas.setLineWidth(2);
        canvas.beginPath();canvas.arc(cx,cy,12,-kPi*.8,kPi*.8);canvas.stroke();
        for(int n=0;n<4;++n){
            const double a=-kPi*.8+n*kPi*1.6/3;
            ui::setFill(canvas,n*25<net::rotationPercent(settings_.rotationStep)?0xF8E687u:0x678776u);
            canvas.beginPath();canvas.arc(cx+std::cos(a)*12,cy+std::sin(a)*12,2.5,0,kTau);canvas.fill();
        }
        TextStyle dialText;dialText.size=11;dialText.fill=0xFFFFFFu;dialText.align=Align::Centre;dialText.baseline=Baseline::Middle;
        text(canvas,std::to_string(net::rotationPercent(settings_.rotationStep)),cx,cy,dialText);
        dialText.size=14;text(canvas,"−",18,cy,dialText);text(canvas,"+",86,cy,dialText);
        if(!touch){dialText.size=9;text(canvas,"Q",18,35,dialText);text(canvas,"E",86,35,dialText);}
        canvas.restore();
    }

    if (inGame_ && !touchLayout_) {
        const Key toggleKey = mouseToggleOwnsT(settings_) ? Key::T :
            settings_.controlKey(ControlAction::ToggleMouseControls);
        const std::string mode = settings_.useMouseControls
            ? trEnZh("Move: mouse (keys override)", "移动：鼠标跟随（按键优先）")
            : trEnZh("Move: keyboard", "移动：键盘");
        const std::string hint = toggleKey == Key::Unknown ? mode :
            mode + " · " + keyName(toggleKey) + trEnZh(" to switch", " 切换");
        TextStyle movementLabel;
        movementLabel.size = 11.0;
        movementLabel.align = Align::Centre;
        movementLabel.baseline = Baseline::Bottom;
        const double captionsAbove = metrics.capsBelow ? 0.0 :
            kLoadoutCapAbove + kLoadoutCapReachY;
        const double hintBottom = loadoutRects_[0].y - captionsAbove - 5.0;
        if (hintBottom >= 14.0)
            outlinedText(canvas, hint, canvas.width() * 0.5, hintBottom, movementLabel, 1.0);
    }

    mobilePresetConfirmRect_ = {};
    if (!touchLayout_ || open_ != MenuId::None || mobilePresetBank_ < 0) mobilePresetConfirm_ = -1;
    if (mobilePresetConfirm_ >= 0) {
        const double width = std::min(310.0, canvas.width() - 16.0);
        const double top = std::max(8.0, loadoutRects_[0].y - 101.0);
        const Rect box{(canvas.width() - width) * 0.5, top, width, 90.0};
        const Rect cancel{box.x + 12.0, top + 40.0, (width - 34.0) * 0.5, 37.0};
        const Rect accept{cancel.right() + 10.0, cancel.y, cancel.w, cancel.h};
        mobilePresetConfirmRect_ = box;
        panelCard(canvas, box, kInventorySkin);
        TextStyle title;
        title.size = 20.0;
        title.align = Align::Centre;
        title.baseline = Baseline::Middle;
        const char* action = mobilePresetConfirmSave_ ? trEnZh("Save to ", "保存到 ")
                                                    : trEnZh("Load ", "切换到 ");
        text(canvas, action + loadoutPresetName(mobilePresetConfirm_), canvas.width() * 0.5,
             top + 22.0, title);
        drawSlotButton(canvas, cancel, trEnZh("Cancel", "取消"), kInventorySkin.fill, cancel.contains(mouse));
        drawSlotButton(canvas, accept, trEnZh("Confirm", "确认"), kInventorySkin.accent, accept.contains(mouse));
        if (window.mousePressed(MouseButton::Left)) {
            if (accept.contains(mouse)) {
                pendingPreset_ = mobilePresetConfirm_;
                pendingPresetSave_ = mobilePresetConfirmSave_;
                pendingPresetConfirm_ = false;
                mobilePresetConfirm_ = -1;
            } else if (cancel.contains(mouse)) {
                mobilePresetConfirm_ = -1;
            }
        }
    }

    // Petal card: same lines / dwell / ALT exacts as the inventory. Painted
    // after the bar's slide restore so the box is not translucent-plated with
    // the hotbar, and suppressed while a drag or press is in flight.
    const bool pointerDown =
        window.mouseDown(MouseButton::Left) || window.mousePressed(MouseButton::Left) ||
        drag_.active();
    const bool tipSlot =
        hovered >= 0 && hovered < owned && hovered < kLoadoutBarSlots &&
        !(secondaryHidden && hovered >= kLoadoutBarPrimary) && !shown[static_cast<std::size_t>(hovered)].empty();
    const bool touchTip = loadoutTouchInspect_.touch(window,timeSeconds,[&](Vec2 point){
        if(panelRect_.w>0 && panelRect_.contains(point))return -1;
        for(int i=0;i<std::min(owned,kLoadoutBarSlots);++i)
            if(i%kLoadoutBarPrimary<visibleSlots && !(secondaryHidden&&i>=kLoadoutBarPrimary) &&
               !shown[static_cast<std::size_t>(i)].empty() &&
               insideInclusive(loadoutRects_[static_cast<std::size_t>(i)],point))return i;
        return -1;
    });
    const int tipIndex=touchTip?loadoutTouchInspect_.target:hovered;
    const bool hoverTip = loadoutTooltipDelay.update(
        tipSlot && !window.pointerIsTouch() ? hovered : -1, timeSeconds, pointerDown);
    const bool showTip = tipIndex >= 0 && tipIndex < owned &&
        tipIndex % kLoadoutBarPrimary < visibleSlots && (touchTip || hoverTip);
    if (showTip) {
        const Profile::Slot& slot = shown[static_cast<std::size_t>(tipIndex)];
        // Resolve against the displayed bar, including pending drag changes.
        // A mimic's own config has zero damage; its card must describe the
        // copied petal at the mimic's tier and the source's reload tier.
        const auto slotAt = [&](int i) {
            if (i < 0 || i >= static_cast<int>(shown.size())) return EquippedPetal{};
            const auto& at = shown[static_cast<std::size_t>(i)];
            return EquippedPetal{at.petalIndex, at.rarity, at.rarity};
        };
        // Use the same displayed slots for the card and the whole-bar reload,
        // including edits that have not received the server profile yet.
        const double reloadScale = profile.skills.reloadScale() *
            (1.0 - barReloadCut(content(), [&](int i) {
                if (i >= visibleSlots) return EquippedPetal{};
                return resolveEquippedPetal(content(), i, slotAt, visibleSlots);
            }, &profile.skills));
        const auto equipped = resolveEquippedPetal(content(), tipIndex, slotAt, visibleSlots);
        double triangleBonus = 0.0;
        if (tipIndex < profile.loadoutSlotCount() &&
            content().petal(equipped.configIndex).id == "triangle") {
            TriangleCounts counts{};
            for (int i = 0; i < profile.loadoutSlotCount(); ++i) {
                const auto worn = resolveEquippedPetal(content(), i, slotAt, visibleSlots);
                if (!worn.empty() && content().petal(worn.configIndex).id == "triangle")
                    ++counts[petalTier(worn.rarity)];
            }
            const auto& config = content().petal(equipped.configIndex);
            const auto stats = equippedPetalStats(content(), equipped);
            triangleBonus = triangleBonusDamage(petalContactDamage(config, stats, equipped.rarity),
                                                equipped.rarity, counts);
        }
        const double slotCounter = inGame_ && expectedLoadout_.empty() && tipIndex < visibleSlots
            ? net.view().self().slotCounter[static_cast<std::size_t>(tipIndex)] : -1;
        const auto* combination = tipIndex < visibleSlots
            ? &combinations[static_cast<std::size_t>(tipIndex)] : nullptr;
        const double manaScale = barManaCostScale(content(), [&](int i) {
            return resolveEquippedPetal(content(), i, slotAt, visibleSlots);
        }, visibleSlots, &profile.skills);
        auto lines = equippedPetalTooltipLines(slot.petalIndex, equipped, profile.skills,
                                               reloadScale, tipIndex, triangleBonus, slotCounter, combination,
                                               manaScale);
        appendDnaLuckTooltip(lines, equipped.configIndex, net);
        if (expectedLoadout_.empty() && slot.petalIndex == content().petalIndex("timed_mjolnir")) {
            showTimedHammerExpiry(lines, profile, tipIndex);
        }
        if (inGame_)
            lines.push_back({touchTip ? trEnZh("Drag off the bar to unequip", "拖出装备栏卸下")
                                      : trEnZh("Delete to unequip", "按 Delete 卸下"), 12.0});
        const bool alt = altMode_;
        const Vec2 size = measureTooltip(lines, 0.0, 0.0, alt);
        // Equip slots occupy the bottom rows, so put the card above both
        // rows and keep it within the viewport even at large UI scales.
        constexpr double gap = 8.0;
        const Rect anchor = loadoutRects_[static_cast<std::size_t>(tipIndex)];
        const double barTop = loadoutRects_[0].y + (1.0 - loadoutSlide_) * 120.0;
        if (barTop <= 2 * gap || canvas.width() <= 2 * gap) return;
        const double scale = std::min({1.0, (canvas.width() - 2 * gap) / size.x,
                                          (barTop - 2 * gap) / size.y});
        const double width = size.x * scale;
        const double x = clamp(anchor.x + (anchor.w - width) * 0.5,
                               gap, canvas.width() - gap - width);
        const double y = barTop - gap - size.y * scale;
        loadoutTooltipRect_ = {x, y, width, size.y * scale};
        canvas.save();
        canvas.translate(static_cast<float>(x), static_cast<float>(y));
        canvas.scale(static_cast<float>(scale), static_cast<float>(scale));
        paintTooltip(canvas, 0.0, 0.0, lines, 0.0, 0.0, alt);
        canvas.restore();
    }
}

/// Sends a loadout edit AND shows it, which is the only way the bar reads as
/// direct. See expectedLoadout_ for why the two are not the same thing.
void MenuSystem::expectLoadout(const NetClient& net, double timeSeconds) {
    if (expectedLoadout_.empty()) expectedLoadout_ = net.profile().loadout;
    expectedLoadoutUntil_ = timeSeconds + kLoadoutEchoGrace;
}

void MenuSystem::swapLoadoutSlots(NetClient& net, double timeSeconds, int a, int b) {
    const int owned = static_cast<int>(net.profile().loadout.size());
    if (a < 0 || b < 0 || a >= owned || b >= owned || a == b) return;
    const int visibleSlots = net.profile().loadoutSlotCount();
    if (a % kLoadoutBarPrimary >= visibleSlots || b % kLoadoutBarPrimary >= visibleSlots) return;
    expectLoadout(net, timeSeconds);
    std::swap(expectedLoadout_[static_cast<std::size_t>(a)],
              expectedLoadout_[static_cast<std::size_t>(b)]);
    net.swapLoadoutSlots(a, b);
}

void MenuSystem::swapLoadoutRows(NetClient& net, double timeSeconds) {
    const int owned = static_cast<int>(net.profile().loadout.size());
    if (owned < kLoadoutBarSlots) return;
    expectLoadout(net, timeSeconds);
    for (int i = 0; i < net.profile().loadoutSlotCount(); ++i) {
        if (expectedLoadout_[static_cast<std::size_t>(kLoadoutBarPrimary + i)].empty()) continue;
        std::swap(expectedLoadout_[static_cast<std::size_t>(i)],
                  expectedLoadout_[static_cast<std::size_t>(kLoadoutBarPrimary + i)]);
    }
    net.swapLoadoutRows();
}

void MenuSystem::setLoadoutSlot(NetClient& net, double timeSeconds, int slot,
                                std::uint16_t petalIndex, Rarity rarity) {
    const int owned = static_cast<int>(net.profile().loadout.size());
    if (slot < 0 || slot >= owned) return;
    expectLoadout(net, timeSeconds);
    expectedLoadout_[static_cast<std::size_t>(slot)].petalIndex = petalIndex;
    expectedLoadout_[static_cast<std::size_t>(slot)].rarity = rarity;
    net.setLoadoutSlot(slot, petalIndex, rarity);
}

void MenuSystem::clearLoadoutSlot(NetClient& net, double timeSeconds, int slot) {
    setLoadoutSlot(net, timeSeconds, slot, kNoPetal, Rarity::Common);
}

void MenuSystem::useLoadoutSlot(NetClient& net, int slot) {
    // Only in game. On the title screen the bar is a dressing room: the
    // flower the petal would act on does not exist yet.
    if (!inGame_ || slot < 0 || slot >= kLoadoutActiveSlots) return;
    const std::vector<Profile::Slot>& shown =
        expectedLoadout_.empty() ? net.profile().loadout : expectedLoadout_;
    const auto at = static_cast<std::size_t>(slot);
    if (at >= shown.size() || shown[at].empty()) return;
    if (!petalIsClickToUse(content().petal(shown[at].petalIndex))) return;
    // Splitter's control cooldown belongs to the session. The displayed
    // reload can be from combat instead, so let the server decide.
    net.usePetal(slot);
}

void MenuSystem::clickLoadoutSlot(NetClient& net, double timeSeconds, int slot) {
    const std::vector<Profile::Slot>& shown =
        expectedLoadout_.empty() ? net.profile().loadout : expectedLoadout_;
    const int owned = static_cast<int>(shown.size());
    if (slot < 0 || slot >= owned) return;

    // Primary: click-to-use petals (splitter, …) still fire on click.
    if (slot < kLoadoutBarPrimary) {
        const auto at = static_cast<std::size_t>(slot);
        if (!shown[at].empty() && petalIsClickToUse(content().petal(shown[at].petalIndex))) {
            useLoadoutSlot(net, slot);
            return;
        }
    }

    // Primary ↔ secondary in the same column (either row), empty included —
    // an empty primary still pulls the secondary up, and vice versa.
    const int primary = slot < kLoadoutBarPrimary ? slot : slot - kLoadoutBarPrimary;
    const int secondary = kLoadoutBarPrimary + primary;
    if (primary >= owned || secondary >= owned) return;
    if (shown[static_cast<std::size_t>(primary)].empty() &&
        shown[static_cast<std::size_t>(secondary)].empty()) {
        return;
    }
    swapLoadoutSlots(net, timeSeconds, primary, secondary);
}

void MenuSystem::updateLoadoutInput(Window& window, NetClient& net, double timeSeconds) {
    const int unequipSlot = pendingUnequipSlot_;
    pendingUnequipSlot_ = -1;
    if (rotationDial_.w > 0 && !drag_.active()) {
        const auto adjustRotation = [&](Vec2 point) {
            if (!rotationDial_.contains(point) || panelRect_.contains(point)) return false;
            const int step = point.x < rotationDial_.x + rotationDial_.w * 0.5 ? -1 : 1;
            settings_.rotationStep = net::nextRotationPreset(settings_.rotationStep, step);
            return true;
        };
        for (const auto& event : window.touchEvents()) {
            if (event.phase == TouchPhase::Began && adjustRotation({event.point.x, event.point.y}))
                return;
        }
        // A touch already adjusted the dial directly, even while another
        // contact owns the mirrored mouse pointer.
        if (!window.pointerIsTouch() && window.mousePressed(MouseButton::Left) &&
            adjustRotation({window.mouseX(), window.mouseY()})) return;
    }
    const Vec2 mouse{window.mouseX(), window.mouseY()};
    if (panelRect_.w > 0 && panelRect_.contains(mouse) &&
        (window.pointerIsTouch() || !drag_.inventoryDragMoved(mouse))) {
        // The popup and the bar read the same input edges. A release on the
        // popup cancels a bar gesture instead of swapping or unequipping.
        if (window.mouseReleased(MouseButton::Left)) {
            drag_.clear();
            loadoutPressSlot_ = -1;
            loadoutPressSaved_ = false;
        }
        return;
    }

    // The bar's own view of the loadout, not the profile's: a petal picked up
    // one frame after a swap was sent must be the one the player can SEE in
    // that slot. See expectedLoadout_.
    const std::vector<Profile::Slot>& shown =
        expectedLoadout_.empty() ? net.profile().loadout : expectedLoadout_;
    const int owned = static_cast<int>(shown.size());
    const int hovered = loadoutHovered_;
    const bool mouseDown = window.mouseDown(MouseButton::Left);

    const bool shiftClick = window.mousePressed(MouseButton::Left) &&
        (window.keyDown(Key::LeftShift) || window.keyDown(Key::RightShift));
    const bool deletePressed = unequipSlot >= 0 && unequipSlot == hovered && !mouseDown;
    if ((shiftClick || deletePressed) && hovered >= 0 && hovered < owned &&
        !drag_.active() && !window.pointerIsTouch() &&
        (loadoutPresetBank_ < 0 || hovered < kLoadoutBarPrimary) &&
        !shown[static_cast<std::size_t>(hovered)].empty()) {
        clearLoadoutSlot(net, timeSeconds, hovered);
        return;
    }

    // Picking a petal up off the bar. Nothing is sent yet: a drag that ends
    // back where it started must not have unequipped anything on the way.
    // An empty slot still records the press so a tap can column-swap.
    //
    // A press on the preset row (K/L held, or mobile R long-press) is a pick
    // of a saved loadout, not of the petal underneath -- record it and skip
    // the drag. Hold that tile long enough and it saves instead of loading.
    if (window.mousePressed(MouseButton::Left) && hovered >= 0 && hovered < kLoadoutBarSlots &&
        !drag_.active()) {
        const auto at = static_cast<std::size_t>(hovered);
        if (loadoutPresetBank_ >= 0 && hovered >= kLoadoutBarPrimary) {
            loadoutGrabAt_ = {window.mouseX(), window.mouseY()};
            loadoutPressSlot_ = hovered;
            loadoutPressAt_ = timeSeconds;
            loadoutPressSaved_ = false;
        } else if (hovered < owned) {
            loadoutGrabAt_ = {window.mouseX(), window.mouseY()};
            loadoutPressSaved_ = false;
            if (!shown[at].empty()) {
                drag_.source = DragState::Source::LoadoutSlot;
                drag_.petalIndex = shown[at].petalIndex;
                drag_.rarity = shown[at].rarity;
                drag_.slot = hovered;
                loadoutPressSlot_ = -1;
            } else {
                loadoutPressSlot_ = hovered;
            }
        }
    }

    // Long-press save on a preset tile: fire once while still held on it.
    // Needs the bank still up (finger on R / K / L) and the pointer still on
    // the same secondary slot that started the press.
    if (loadoutPressSlot_ >= 0 && !loadoutPressSaved_ && mouseDown &&
        loadoutPresetBank_ >= 0 && loadoutPressSlot_ >= kLoadoutBarPrimary &&
        loadoutPressSlot_ < kLoadoutBarSlots && hovered == loadoutPressSlot_ &&
        timeSeconds - loadoutPressAt_ >= kPresetSaveHoldSeconds) {
        pendingPreset_ = loadoutPresetBank_ * kLoadoutPresetsPerBank +
                         (loadoutPressSlot_ - kLoadoutBarPrimary);
        pendingPresetSave_ = true;
        pendingPresetConfirm_ = mobilePresetBank_ >= 0 && window.pointerIsTouch();
        loadoutPressSaved_ = true;
    }

    const bool movedFromSlot = (mouse - loadoutGrabAt_).length() > kLoadoutClickSlop;
    if (window.mouseReleased(MouseButton::Left) && loadoutTouchInspect_.consumedRelease &&
        !(drag_.source == DragState::Source::LoadoutSlot && movedFromSlot)) {
        drag_.clear();
        loadoutPressSlot_ = -1;
        loadoutPressSaved_ = false;
        return;
    }
    if (!window.mouseReleased(MouseButton::Left)) {
        if (!mouseDown) {
            drag_.clear();
            loadoutPressSlot_ = -1;
            loadoutPressSaved_ = false;
        }
        return;
    }

    // Tap on an empty slot: no drag was started, but the column still swaps.
    // Tap on a preset tile: load that saved loadout -- unless a long-press
    // already saved into it.
    if (!drag_.active()) {
        if (loadoutPressSaved_) {
            loadoutPressSlot_ = -1;
            loadoutPressSaved_ = false;
            return;
        }
        if (loadoutPressSlot_ >= 0 &&
            (Vec2{window.mouseX(), window.mouseY()} - loadoutGrabAt_).length() <=
                kLoadoutClickSlop) {
            if (loadoutPresetBank_ >= 0 && loadoutPressSlot_ >= kLoadoutBarPrimary &&
                loadoutPressSlot_ < kLoadoutBarSlots) {
                pendingPreset_ = loadoutPresetBank_ * kLoadoutPresetsPerBank +
                                 (loadoutPressSlot_ - kLoadoutBarPrimary);
                pendingPresetSave_ = false;
                pendingPresetConfirm_ = false;
            } else if (loadoutPressSlot_ < owned) {
                clickLoadoutSlot(net, timeSeconds, loadoutPressSlot_);
            }
        }
        loadoutPressSlot_ = -1;
        loadoutPressSaved_ = false;
        return;
    }
    loadoutPressSlot_ = -1;
    loadoutPressSaved_ = false;

    // A release that has barely moved is the click it was aimed as, wherever
    // it lands. The gaps between slots are a few pixels on a phone and a
    // finger lifts a little way from where it landed: a tap that drifted into
    // a gap used to take the petal off the bar, and one that drifted onto the
    // next slot swapped the two.
    if (drag_.source == DragState::Source::LoadoutSlot && drag_.slot < owned && !movedFromSlot) {
        clickLoadoutSlot(net, timeSeconds, drag_.slot);
        drag_.clear();
        return;
    }

    if (hovered >= 0 && hovered < kLoadoutBarSlots) {
        if (hovered < owned) {
            if (drag_.source == DragState::Source::Inventory) {
                setLoadoutSlot(net, timeSeconds, hovered, drag_.petalIndex, drag_.rarity);
            } else if (drag_.slot != hovered) {
                swapLoadoutSlots(net, timeSeconds, drag_.slot, hovered);
            } else {
                // Picked up and put straight back down: a CLICK, not a drag.
                clickLoadoutSlot(net, timeSeconds, hovered);
            }
        }
        drag_.clear();
        return;
    }

    // Anywhere else that is not a slot sends the petal back to the inventory
    // -- including the trash. A drop over an open panel was handled above. gardn
    // has no such rule: it throws a petal away on its Delete slot and floats
    // everything else home. This game keeps the rule because its bar has no
    // Delete slot to offer instead.
    if (drag_.source == DragState::Source::LoadoutSlot && drag_.slot < owned) {
        clearLoadoutSlot(net, timeSeconds, drag_.slot);
    }
    drag_.clear();
}

void MenuSystem::drawDragged(Canvas& canvas, Window& window, const SpriteCache& sprites,
                             const Profile& profile, double timeSeconds, const NetClient& net) {
    // A petal dragged off the BAR is not drawn here: its own tile lifts off
    // the bar and rides the cursor, which is gardn's drag and the reason a
    // drop reads as putting something down rather than as a click that
    // happened to work. This is the same tile, for a petal the INVENTORY
    // lent instead -- there is no slot for it to have lifted out of, so the
    // bar cannot animate it and this does.
    if (!drag_.active() || drag_.petalIndex == kNoPetal ||
        drag_.source == DragState::Source::LoadoutSlot) {
        dragTile_.live = false;
        return;
    }

    // The size a petal on the cursor is drawn at, which is a bar slot plus
    // gardn's lift -- or, with no bar up to measure, the lifted size alone.
    const double scale = loadoutScale_ > 0 ? loadoutScale_ : 1.0;
    const double side =
        (loadoutSlotSide_ > 0 ? loadoutSlotSide_ : kDragGhostSize) + kLoadoutTileLift * scale;

    // Over a slot it could land in, the tile sits IN that slot at that slot's
    // size, exactly as one lifted off the bar does.
    const int over = loadoutHovered_;
    const bool snapped = over >= 0 && over < kLoadoutBarSlots &&
                         loadoutRects_[static_cast<std::size_t>(over)].w > 0;
    const Rect slot = snapped ? loadoutRects_[static_cast<std::size_t>(over)] : Rect{};
    const double targetX = snapped ? slot.x + slot.w * 0.5 : window.mouseX();
    const double targetY = snapped ? slot.y + slot.h * 0.5 : window.mouseY();
    const double targetW = snapped ? slot.w : side;
    const double targetH = snapped ? slot.h : side;

    if (!dragTile_.live) {
        // Picked up this frame: it starts under the cursor rather than easing
        // in from wherever the last drag ended.
        dragTile_ = {window.mouseX(), window.mouseY(), targetW, targetH, drag_.petalIndex,
                     drag_.rarity, true};
    }
    easeToward(dragTile_.cx, targetX, kLoadoutTileEaseSeconds);
    easeToward(dragTile_.cy, targetY, kLoadoutTileEaseSeconds);
    easeToward(dragTile_.w, targetW, kLoadoutTileEaseSeconds);
    easeToward(dragTile_.h, targetH, kLoadoutTileEaseSeconds);

    ItemTile tile;
    tile.petalIndex = drag_.petalIndex;
    tile.rarity = drag_.rarity;
    tile.timeSeconds = timeSeconds;
    canvas.save();
    canvas.translate(static_cast<float>(dragTile_.cx), static_cast<float>(dragTile_.cy));
    if (!snapped) {
        canvas.rotate(static_cast<float>(std::sin(timeSeconds * 1000.0 / 150.0) * 0.1));
    }
    drawItemTile(canvas, sprites,
                 {-dragTile_.w * 0.5, -dragTile_.h * 0.5, dragTile_.w, dragTile_.h}, tile);
    canvas.restore();

    const Vec2 pointer{window.mouseX(), window.mouseY()};
    if (!window.pointerIsTouch() || window.touchScrolling() ||
        !drag_.inventoryDragMoved(pointer)) return;

    const double reloadScale = profile.skills.reloadScale() *
        (1.0 - barReloadCut(content(), [&](int i) { return profile.equipped(content(), i); },
                            &profile.skills));
    auto lines = petalTooltipLines(tile.petalIndex, tile.rarity, profile.skills, reloadScale);
    appendDnaLuckTooltip(lines, tile.petalIndex, net);
    const Rect anchor{pointer.x - side * 0.5, pointer.y - side * 0.5, side, side};
    const auto size = measureTooltip(lines);
    const auto at = tooltipAnchor(anchor, size, canvas.width(), canvas.height());
    paintTooltip(canvas, at.x, at.y, lines);
}

// ---------------------------------------------------------------------------
// DebugPanel
// ---------------------------------------------------------------------------
//
// Lives here rather than in a file of its own: it is the one panel with no
// game content behind it, and it exists mainly so the strip's bug button has
// somewhere to go.

double DebugPanel::preferredWidth() { return 420.0; }

void DebugPanel::reset() {
    // Only the aggregation window is cleared. The series are the panel's whole
    // point -- reopening it to an empty graph would throw away the two minutes
    // of history it was collecting in the background for exactly this moment.
    sampleAge_ = 0;
    sampleTotal_ = 0;
    sampleCount_ = 0;
}

namespace {

void pushSample(std::vector<double>& series, double value, int limit) {
    series.push_back(value);
    if (static_cast<int>(series.size()) > limit) series.erase(series.begin());
}

double lastOr(const std::vector<double>& series, double fallback) {
    return series.empty() ? fallback : series.back();
}

constexpr double kBytesPerMB = 1024.0 * 1024.0;

} // namespace

void DebugPanel::recordFrame(double dtSeconds, NetClient& net) {
    // Averaged over a whole second before it is kept: a per-frame trace is all
    // scheduler noise and says nothing about where the time went.
    sampleTotal_ += dtSeconds * 1000.0;
    ++sampleCount_;
    sampleAge_ += dtSeconds;
    if (sampleAge_ >= 1.0) {
        if (sampleCount_ > 0) {
            pushSample(clientFrameMillis_, sampleTotal_ / sampleCount_, kHistory);
        }
        // The browser reads performance.memory.usedJSHeapSize here, which is a
        // Chrome-only figure and empty everywhere else. There is no JS heap in
        // this build; the resident set is the number that means the same thing
        // about the same process, so the graph is live here rather than blank.
        const double resident = static_cast<double>(residentBytes());
        if (resident > 0) pushSample(clientMemoryMB_, resident / kBytesPerMB, kHistory);
        sampleAge_ = 0;
        sampleTotal_ = 0;
        sampleCount_ = 0;
    }

    // One graph sample per packet, not per frame: the server sends these once
    // a second, and resampling the last one between packets would draw a
    // plateau that says the server was steady when nothing was measured.
    NetClient::ServerDebugStats stats;
    if (net.takeServerDebugStats(stats)) {
        haveServerStats_ = true;
        pushSample(serverHeapMB_, stats.heapBytes / kBytesPerMB, kHistory);
        pushSample(serverResidentMB_, stats.residentBytes / kBytesPerMB, kHistory);
        pushSample(serverTickAvgMillis_, stats.tickAvgMillis, kHistory);
        pushSample(serverTickMaxMillis_, stats.tickMaxMillis, kHistory);
    }
}

void DebugPanel::drawGraph(Canvas& canvas, Rect plot, const std::string& label,
                           const std::string& value, const std::vector<Series>& lines,
                           const char* unit) {
    constexpr double kLabelHeight = 18.0;
    const double labelY = plot.y - kLabelHeight * 0.5;

    TextStyle caption;
    caption.size = 13.0;
    caption.baseline = Baseline::Middle;
    text(canvas, label, plot.x, labelY, caption);

    TextStyle reading;
    reading.size = 12.0;
    reading.align = Align::Right;
    reading.baseline = Baseline::Middle;
    // The last series' colour, so a two-line graph's headline number says
    // which line it belongs to without a legend.
    reading.fill = lines.empty() ? kPaper : lines.back().colour;
    text(canvas, value, plot.right(), labelY, reading);

    setFill(canvas, kInk, 0.3);
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(plot.x), static_cast<float>(plot.y),
                     static_cast<float>(plot.w), static_cast<float>(plot.h), 3.0f);
    canvas.fill();

    double peak = 0;
    for (const Series& line : lines) {
        for (const double sample : *line.values) peak = std::max(peak, sample);
    }
    if (peak <= 0) {
        TextStyle empty;
        empty.size = 11.0;
        empty.strokeWidth = 0;
        empty.fill = 0x888888u;
        empty.align = Align::Centre;
        empty.baseline = Baseline::Middle;
        text(canvas, "no data yet", plot.x + plot.w * 0.5, plot.y + plot.h * 0.5, empty);
        return;
    }
    // Padded, so the tallest sample does not kiss the top edge and read as
    // clipped.
    const double scaleMax = peak * 1.15;

    const double midY = plot.y + plot.h * 0.5;
    setStroke(canvas, kPaper, 0.15);
    canvas.setLineWidth(1.0f);
    canvas.beginPath();
    canvas.moveTo(static_cast<float>(plot.x + 2.0), static_cast<float>(midY));
    canvas.lineTo(static_cast<float>(plot.right() - 2.0), static_cast<float>(midY));
    canvas.stroke();

    TextStyle axis;
    axis.size = 9.0;
    axis.strokeWidth = 0;
    axis.fill = kPaper;
    axis.baseline = Baseline::Middle;
    canvas.save();
    canvas.setGlobalAlpha(0.5f);
    text(canvas, fixedDecimals(scaleMax * 0.5, 1) + " " + unit, plot.x + 4.0, midY - 5.0, axis);
    canvas.restore();

    canvas.save();
    canvas.beginPath();
    canvas.rect(static_cast<float>(plot.x), static_cast<float>(plot.y),
                static_cast<float>(plot.w), static_cast<float>(plot.h));
    canvas.clip();
    const double step = plot.w / static_cast<double>(kHistory - 1);
    for (const Series& line : lines) {
        const std::vector<double>& values = *line.values;
        if (values.size() < 2) continue;
        setStroke(canvas, line.colour);
        canvas.setLineWidth(1.5f);
        canvas.beginPath();
        for (std::size_t i = 0; i < values.size(); ++i) {
            // Anchored to the RIGHT edge: the newest sample is always against
            // the wall and the history scrolls off the left, so a glance at
            // the same place always shows now.
            const double px =
                plot.right() - static_cast<double>(values.size() - 1 - i) * step;
            const double py = plot.bottom() - 2.0 - (values[i] / scaleMax) * (plot.h - 4.0);
            if (i == 0) canvas.moveTo(static_cast<float>(px), static_cast<float>(py));
            else canvas.lineTo(static_cast<float>(px), static_cast<float>(py));
        }
        canvas.stroke();
    }
    canvas.restore();
}

bool DebugPanel::render(MenuContext& ctx) {
    Canvas& canvas = ctx.canvas;
    const Rect panel = ctx.bounds;
    const Vec2 mouse = ctx.mouse();
    constexpr double kPad = 15.0;
    constexpr double kHeader = 30.0;

    panelCard(canvas, panel, kDebugSkin);

    TextStyle heading;
    heading.size = 20.0;
    text(canvas, "Debug", panel.x + kPad, panel.y + kPad + kHeader * 0.5, heading);

    const Rect closeRect = closeButtonRect(panel);
    panelClose(canvas, closeRect, closeRect.contains(mouse));

    // Two tabs, the same shape the skin studio's are: a button row where the
    // active one is filled and the others are not.
    constexpr double kTabW = 96.0;
    constexpr double kTabH = 26.0;
    const Rect tabRow{panel.x + kPad, panel.y + kHeader + kPad - 4.0, panel.w - kPad * 2, kTabH};
    static const char* const kTabLabels[] = {"Graphs", "Profiling"};
    for (int i = 0; i < 2; ++i) {
        const Rect r{tabRow.x + i * (kTabW + 5.0), tabRow.y, kTabW, kTabH};
        const bool active = static_cast<int>(tab_) == i;
        ButtonStyle style;
        style.fill = active ? 0x5A9FDBu : 0x4D4D4Du;
        style.textSize = 13.0;
        button(canvas, r, kTabLabels[i], !active && r.contains(mouse), false, style);
        if (ctx.clicked(r)) tab_ = static_cast<Tab>(i);
    }
    // Not a third tab: the asset browser needs a card several times this one's
    // width, so the button hands over to it, and its own back button returns.
    {
        const Rect r{tabRow.x + 2 * (kTabW + 5.0), tabRow.y, kTabW, kTabH};
        ButtonStyle style;
        style.fill = 0x3E8E7Eu;
        style.textSize = 13.0;
        button(canvas, r, "Assets", r.contains(mouse), false, style);
        if (ctx.clicked(r)) ctx.openMenu = MenuId::Assets;
    }

    const Rect body{panel.x, tabRow.bottom(), panel.w, panel.bottom() - tabRow.bottom()};
    if (tab_ == Tab::Profiling) {
        drawProfilingTab(ctx, body);
        return !ctx.clicked(closeRect);
    }
    return drawGraphsTab(ctx, body) && !ctx.clicked(closeRect);
}

bool DebugPanel::drawGraphsTab(MenuContext& ctx, Rect body) {
    Canvas& canvas = ctx.canvas;
    constexpr double kPad = 15.0;

    constexpr double kGraphHeight = 74.0;
    constexpr double kLabelHeight = 18.0;
    constexpr double kGap = 12.0;
    const double left = body.x + kPad;
    const double width = body.w - kPad * 2;
    // Below the tab row, which the body already starts under.
    double cy = body.y + 4.0;
    const auto block = [&](const std::string& label, const std::string& value,
                           const std::vector<Series>& lines, const char* unit) {
        drawGraph(canvas, Rect{left, cy + kLabelHeight, width, kGraphHeight}, label, value, lines,
                  unit);
        cy += kLabelHeight + kGraphHeight + kGap;
    };

    const double frameMillis = lastOr(clientFrameMillis_, 0.0);
    block("Client Frame Time",
          clientFrameMillis_.empty()
              ? "collecting\xE2\x80\xA6"
              : fixedDecimals(frameMillis, 1) + " ms (" +
                    std::to_string(static_cast<long>(std::lround(1000.0 /
                                                                 std::max(frameMillis, 0.01)))) +
                    " FPS)",
          {{&clientFrameMillis_, 0x5A9FDBu}}, "ms");

    block("Client Memory (resident)",
          clientMemoryMB_.empty() ? "unavailable on this platform"
                                  : fixedDecimals(lastOr(clientMemoryMB_, 0.0), 1) + " MB",
          {{&clientMemoryMB_, 0x7FDB7Fu}}, "MB");

    // The two server graphs say what is missing rather than drawing zeroes:
    // until a DebugStats packet arrives there is no server to report on, which
    // on the title screen is the truth.
    const std::string noServer = "no data \xE2\x80\x94 join a game";
    block("Server Tick Time",
          haveServerStats_
              ? "avg " + fixedDecimals(lastOr(serverTickAvgMillis_, 0.0), 1) + " / max " +
                    fixedDecimals(lastOr(serverTickMaxMillis_, 0.0), 1) + " ms"
              : noServer,
          {{&serverTickMaxMillis_, 0xE07070u}, {&serverTickAvgMillis_, 0xFFDD66u}}, "ms");

    block("Server Memory",
          haveServerStats_
              ? "heap " + fixedDecimals(lastOr(serverHeapMB_, 0.0), 1) + " / rss " +
                    fixedDecimals(lastOr(serverResidentMB_, 0.0), 1) + " MB"
              : noServer,
          {{&serverResidentMB_, 0xC9A0E8u}, {&serverHeapMB_, 0xE8A023u}}, "MB");

    return true;
}

void DebugPanel::drawProfilingTab(MenuContext& ctx, Rect body) {
    Canvas& canvas = ctx.canvas;
    constexpr double kPad = 15.0;
    const double left = body.x + kPad;
    const double width = body.w - kPad * 2;
    double cy = body.y + 12.0;

    TextStyle label;
    label.size = 12.0;

    const ProfilingStats* p = ctx.profiling;
    if (p == nullptr || !p->available) {
        label.fill = 0xBBBBBBu;
        text(canvas, "not gathered on this build", left, cy + 10.0, label);
        return;
    }

    const auto row = [&](const std::string& what, const std::string& value, std::uint32_t tint) {
        label.fill = tint;
        label.align = Align::Left;
        text(canvas, what, left, cy, label);
        label.align = Align::Right;
        text(canvas, value, left + width, cy, label);
        label.align = Align::Left;
        cy += 17.0;
    };
    const auto ops = [](int n) { return std::to_string(n) + " ops"; };

    // The headline: what the frame cost, and how much of it was the browser
    // consuming the drawing rather than the client producing it.
    row("Frame", fixedDecimals(p->frameMillis, 2) + " ms", 0x00FF00u);
    row("Drawing calls", std::to_string(p->opsPerFrame) + " in " + std::to_string(p->batches) +
                             " batch" + (p->batches == 1 ? "" : "es"),
        0x60A5FAu);
    row("  browser",
        fixedDecimals(p->browserAvgMillis, 2) + " / " + fixedDecimals(p->browserPeakMillis, 1) +
            " ms",
        0x60A5FAu);
    row("  baked bitmaps",
        std::to_string(p->bakedEntries) + " / " + std::to_string(p->bakedBytes >> 20) + " MB",
        0x60A5FAu);
    {
        std::size_t chunks = 0;
        std::size_t chunkBytes = 0;
        ctx.renderer.terrainCacheStats(chunks, chunkBytes);
        row("  map chunks",
            std::to_string(chunks) + " / " + std::to_string(chunkBytes >> 20) + " MB", 0x60A5FAu);
    }
    row("  text atlas",
        std::to_string(p->textRuns) + " runs, " + std::to_string(p->textBaked) + " baked",
        0x60A5FAu);
    cy += 6.0;

    row("World", ops(p->world), 0xFACC15u);
    const WorldRenderer::SectionOps& w = ctx.renderer.sectionOps();
    row("  terrain", ops(w.terrain), 0xBBBBBBu);
    row("  mobs", ops(w.mobs), 0xBBBBBBu);
    row("  mob labels", ops(w.labels), 0xBBBBBBu);
    row("  petals", ops(w.petals), 0xBBBBBBu);
    row("  drops", ops(w.items), 0xBBBBBBu);
    row("  flowers", ops(w.flowers), 0xBBBBBBu);
    row("  effects", ops(w.effects), 0xBBBBBBu);
    cy += 4.0;
    row("HUD", ops(p->hud), 0xFACC15u);
    row("Menus", ops(p->panels), 0xFACC15u);
    row("  loadout bar", ops(p->menuBar), 0xBBBBBBu);
    row("  icon strip", ops(p->menuStrip), 0xBBBBBBu);
    row("  open panel", ops(p->menuPanel), 0xBBBBBBu);
    // The fourth phase the app splits a frame into: whatever paints after the
    // panels -- the page selection's highlight and the scene wipe.
    row("Other", ops(p->other), 0xFACC15u);
    cy += 10.0;

    // --- by kind of call ----------------------------------------------------
    // Sorted, because the point of the split is to find the one kind that is
    // running away with the frame, and that is never the one you expected.
    label.fill = 0xFACC15u;
    text(canvas, "By call type", left, cy, label);
    const Rect sortRect{left + width - 92.0, cy - 11.0, 92.0, 18.0};
    ButtonStyle sortStyle;
    sortStyle.fill = 0x4D4D4Du;
    sortStyle.textSize = 11.0;
    button(canvas, sortRect, sortByName_ ? "sort: name" : "sort: count",
           sortRect.contains(ctx.mouse()), false, sortStyle);
    if (ctx.clicked(sortRect)) sortByName_ = !sortByName_;
    cy += 18.0;

    struct Kind {
        const char* name;
        int count;
    };
    std::vector<Kind> kinds;
    int busiest = 1;
    for (int code = 0; code < kCanvasOpCodes; ++code) {
        if (p->byType[static_cast<std::size_t>(code)] <= 0) continue;
        const char* name = canvasOpName(code);
        if (name == nullptr) continue;
        kinds.push_back({name, p->byType[static_cast<std::size_t>(code)]});
        busiest = std::max(busiest, kinds.back().count);
    }
    std::sort(kinds.begin(), kinds.end(), [this](const Kind& a, const Kind& b) {
        if (sortByName_) return std::strcmp(a.name, b.name) < 0;
        if (a.count != b.count) return a.count > b.count;
        return std::strcmp(a.name, b.name) < 0;
    });

    label.size = 11.0;
    std::size_t shown = 0;
    for (const Kind& kind : kinds) {
        if (cy > body.bottom() - 26.0) break;
        ++shown;
        // A bar behind the row, scaled to the busiest kind, so the shape of
        // the distribution reads without anyone doing arithmetic.
        const double share = static_cast<double>(kind.count) / busiest;
        setFill(canvas, 0x60A5FAu, 0.22);
        canvas.beginPath();
        canvas.roundRect(static_cast<float>(left), static_cast<float>(cy - 9.0),
                         static_cast<float>(std::max(2.0, width * share)), 13.0f, 3.0f);
        canvas.fill();
        label.fill = 0xFFFFFFu;
        label.align = Align::Left;
        text(canvas, kind.name, left + 5.0, cy, label);
        label.align = Align::Right;
        text(canvas, std::to_string(kind.count), left + width - 5.0, cy, label);
        label.align = Align::Left;
        cy += 15.0;
    }
    if (shown < kinds.size()) {
        label.fill = 0x999999u;
        text(canvas, "+" + std::to_string(kinds.size() - shown) + " more", left + 5.0, cy, label);
    }
}

namespace {

/// The inventory is the reference's DOM shell that rises from
/// `translateY(100vh)` over 300ms.
bool slidesUp(MenuId id) {
    return id == MenuId::Inventory;
}

/// Every card hung under the top icon row slides in from the left the way
/// florr's shop does -- the shop itself, the corner overlays, and the two
/// reached from them (the database editor and the asset browser). The cards
/// at the bottom-left keep their own entrances.
bool slidesFromLeft(MenuId id) {
    switch (id) {
        case MenuId::None:
        case MenuId::Inventory:
        case MenuId::Crafting:
        case MenuId::Talents: return false;
        default: return true;
    }
}

/// The size of the craft key's window as the flower's ground has it this
/// frame: the forge's (or its Absorb side's), or the oracle's, the trader's or
/// the titan's.
Vec2 craftWindowSize(NpcService npc, bool absorb, const Profile& profile) {
    switch (npc) {
        case NpcService::Oracle: return OraclePanel::size(profile);
        case NpcService::Trader: return TradePanel::size(profile);
        case NpcService::Titan:  return TitanPanel::size(profile);
        case NpcService::Assembler: return AssemblerPanel::size();
        case NpcService::None:   break;
    }
    return absorb ? AbsorbPanel::size(profile) : CraftingPanel::size(profile);
}

constexpr double kPanelSlideSeconds = 0.30;

} // namespace

MenuSystem::PanelLayer MenuSystem::panelLayer(MenuId id, bool inGame) {
    // On the title screen the two screens' odd pair still applies: settings and
    // the debug panel are painted inside renderCanvasUI, before
    // drawTitleLoadout and the strip, while every other card comes after both.
    //
    // In game every card is Over, which is a deliberate departure from the
    // reference. There graphics.render() paints the cards, then the strip, and
    // Game paints the loadout bar afterwards -- so the hotbar cut across the
    // bottom of an open inventory or crafting card. The bar belongs behind the
    // menus, so the cards are painted last on this screen whatever they are.
    if (inGame) return PanelLayer::Over;
    const bool oddPair = id == MenuId::Settings || id == MenuId::Debug;
    return oddPair ? PanelLayer::Under : PanelLayer::Over;
}

void MenuSystem::renderOpenPanel(Canvas& canvas, Window& window, NetClient& net,
                                 const SpriteCache& sprites, const WorldRenderer& renderer,
                                 double timeSeconds, double dt) {
    scrollbarOwnsPointer_ = false;
    if (!helPlinkoOpen_ || open_ != MenuId::Crafting) helPlinko_.stop();
    if (drawn_ == MenuId::None) return;
    MenuContext ctx{canvas,    window,      net, sprites,    renderer, settings_,
                    drag_,     timeSeconds, dt,  panelRect_, false};
    if (inGame_ && open_ == MenuId::Inventory && ctx.pressed() && !drag_.active()) {
        const Vec2 point = ctx.mouse();
        const bool onTouchControl = touchLayout_ &&
            std::any_of(touchHitBounds_.begin(), touchHitBounds_.end(), [point](const Rect& bounds) {
                return bounds.w > 0 && bounds.contains(point);
            });
        if (!onTouchControl && !capturesMouse(point)) close();
    }
    ctx.adminGrantOffered = adminGrantOffered_;
    ctx.profiling = profiling_;
    ctx.altMode = altMode_;
    ctx.shardSelection = &shardSelection_;
    if (!net.inRiftMap() && (drawn_ == MenuId::Inventory ||
        (drawn_ == MenuId::Crafting && nearbyNpc_ == NpcService::None && !absorbMode_))) {
        ctx.craftInventory = &crafting_.visibleInventory(net.profile());
    }
    // As the strip last laid it out, which on the title screen is the frame
    // before -- settings is painted under the strip there -- and the gear
    // never moves between two frames.
    for (std::size_t i = 0; i < stripRects_.size(); ++i) {
        if (strip()[i].menu == MenuId::Settings) ctx.settingsButton = stripRects_[i];
    }
    bool keepOpen = true;
    // The setting is the single source of truth for the debug panel: unchecking
    // "Enable Debug Menu" while it is open closes it on the next frame rather
    // than leaving a panel up with no way back to it, which is what the
    // reference's own render() does first thing. The asset browser is reached
    // through the debug panel and goes with it.
    if ((drawn_ == MenuId::Debug || drawn_ == MenuId::Assets) && !settings_.showDebugButton) {
        close();
        return;
    }
    // The same for the database editor and the account's admin standing: a
    // flag taken away while the card is up takes the card with it, rather
    // than leaving a panel whose every request the server now ignores.
    if ((drawn_ == MenuId::AdminDb || drawn_ == MenuId::AdminDashboard) && !net.isSkinAdmin()) {
        close();
        return;
    }
    // Everything a panel paints is selectable text unless the widget painting
    // it says otherwise -- the buttons, chips, tiles, fields and tooltips all
    // turn this back off around their own labels.
    ui::TextCaptureScope capture(true);
    switch (drawn_) {
        case MenuId::Inventory:   keepOpen = inventory_.render(ctx); break;
        case MenuId::Crafting:
            // Standing at an oracle, the craft key opens the oracle, at a
            // trader the trader, and at the titan its universal forge. It is
            // the same menu -- one key, one card, one anchor -- showing what
            // the ground under the flower offers.
            if (helPlinkoOpen_) {
                keepOpen = helPlinko_.render(ctx, open_ == MenuId::Crafting);
                if (helPlinko_.takeCraftTab()) helPlinkoOpen_ = false;
                break;
            }
            keepOpen = nearbyNpc_ == NpcService::Oracle   ? oracle_.render(ctx)
                       : nearbyNpc_ == NpcService::Trader ? trader_.render(ctx)
                       : nearbyNpc_ == NpcService::Titan  ? titan_.render(ctx)
                       : nearbyNpc_ == NpcService::Assembler
                           ? assembler_.render(ctx, nearbyMob_, nearbyTier_, nearbyRecipe_,
                                               nearbyNextRecipe_, nearbyRecipeRemaining_)
                       : absorbMode_ ? absorb_.render(ctx)
                                     : crafting_.render(ctx);
            if (crafting_.takePlinkoTab()) helPlinkoOpen_ = true;
            // The forge's Switch turns the window over between Craft and
            // Absorb; whichever side is showing can ask.
            if (crafting_.takeSwitch() || absorb_.takeSwitch()) absorbMode_ = !absorbMode_;
            break;
        case MenuId::Talents:     keepOpen = talents_.render(ctx); break;
        case MenuId::Gallery:     keepOpen = gallery_.render(ctx); break;
        case MenuId::Shop:        keepOpen = shop_.render(ctx); break;
        case MenuId::Skins:       keepOpen = skins_.render(ctx); break;
        case MenuId::Leaderboard: keepOpen = leaderboard_.render(ctx); break;
        case MenuId::Settings:
            // The settings panel sees releases before the bar. Closing here
            // would clear the active drag before the destination sees it.
            keepOpen = settings_panel_.render(ctx) ||
                       (drag_.source == DragState::Source::LoadoutSlot && !panelRect_.contains(ctx.mouse()));
            break;
        case MenuId::Changelog:   keepOpen = changelog_.render(ctx); break;
        case MenuId::Notifications: keepOpen = notifications_.render(ctx); break;
        case MenuId::Guild:       keepOpen = guild_.render(ctx); break;
        case MenuId::Debug:       keepOpen = debug_.render(ctx); break;
        case MenuId::AdminDb:     keepOpen = adminDb_.render(ctx); break;
        case MenuId::AdminDashboard: keepOpen = adminDashboard_.render(ctx); break;
        case MenuId::Assets:      keepOpen = assets_.render(ctx); break;
        case MenuId::Medals:      keepOpen = medals_.render(ctx); break;
        case MenuId::Wave:        keepOpen = wave_.render(ctx); break;
        case MenuId::Account:     keepOpen = account_.render(ctx); break;
        default: break;
    }
    // Latched before the closing-card check below: the Log Out button closes
    // its own panel on the same click, so the request would never survive to
    // be read if it were picked up after that early return.
    scrollbarOwnsPointer_ = ctx.scrollbarOwnsPointer;
    if (ctx.logoutRequested) logoutRequested_ = true;
    if (ctx.adminGrantRequested) adminGrantRequested_ = true;

    // A card on its way out still paints, but it has no say any more: it is
    // already closed, and a search field it happened to hold would go on
    // eating the chat box's keystrokes all the way down.
    if (open_ == MenuId::None) return;
    wantsText_ = ctx.wantsText;
    // A hand-over replaces this card with the one it named, the way a click on
    // that card's own strip button would.
    if (ctx.openMenu != MenuId::None && ctx.openMenu != open_) {
        toggle(ctx.openMenu);
        if (ctx.openMenu == MenuId::Gallery && ctx.galleryDropPetal)
            gallery_.selectDropSource(*ctx.galleryDropPetal);
        wantsText_ = false;
        return;
    }
    if (!keepOpen) close();
}

int MenuSystem::canvasOpsMark() {
#ifdef __EMSCRIPTEN__
    return canvasOpsEmitted();
#else
    return 0;
#endif
}

MenuSystem::OpCounts MenuSystem::takeOpCounts() {
    const OpCounts taken{opsStrip_, opsBar_, opsPanel_};
    opsStrip_ = opsBar_ = opsPanel_ = 0;
    return taken;
}

void MenuSystem::render(Canvas& canvas, Window& window, NetClient& net, const SpriteCache& sprites,
                        const WorldRenderer& renderer, double timeSeconds, double dt,
                        const OverlayFn& overStripUnderBar) {
    loadoutTooltipRect_ = {};
    crafting_.update(net, timeSeconds);
    absorb_.updateSession(net);
    const bool atTrader = open_ == MenuId::Crafting && !helPlinkoOpen_ &&
                          nearbyNpc_ == NpcService::Trader && inGame_;
    if (traderPanelClosed_ || (traderPanelActive_ && !atTrader)) {
        if (net.traderAccess() != NetClient::TraderAccess::Locked) net.setTraderAccess({});
        trader_.reset();
    }
    traderPanelClosed_ = false;
    traderPanelActive_ = atTrader;
    const bool enterDungeon=pendingDungeonEntry_;pendingDungeonEntry_=false;
    wantsText_ = false;
    dungeonEntryRect_ = Rect{};
    panelRect_ = Rect{};
    scrollbarOwnsPointer_ = false;
    // Taken back every frame and claimed again by whatever still holds the
    // keyboard this frame: a closed editor must not keep Ctrl+S from the
    // browser. See Window::setClaimedShortcuts.
    window.setClaimedShortcuts({});
    // Read once a frame, here, because this is the one entry point with the
    // account to ask: the strip draws the admin button off it.
    adminSlotShown_ = net.haveSession() && net.isSkinAdmin();
    accountSlotShown_ = net.haveSession();
    feedbackUsername_ = net.haveSession() ? net.profile().username : "";
#ifdef __EMSCRIPTEN__
    EM_ASM({Module.feedbackUsername=UTF8ToString($0);},feedbackUsername_.c_str());
#endif

    guildInvitePending_ = net.guildInvite().waiting;
    shopBonusClaimable_ = net.dropBonusUpdatedAt > 0 && net.dropBonusNextClaim <= net.dropBonusUpdatedAt;
    // Arrival is passive. Keep the active editor and any unfinished input.
    net.squadInvite().justArrived = false;
    // `/admin db` is answered with an Open, which raises the editor the same
    // way: once per answer, over whatever was open.
    if (net.adminDb().openRequested) {
        net.adminDb().openRequested = false;
        if (open_ != MenuId::AdminDb) toggle(MenuId::AdminDb);
    }

    // The badge needs a feed to count, and the panel only fetches one when it
    // is opened -- which would leave the button unbadged until the moment it
    // stopped being useful. The browser fetches on construction instead, so
    // the first frame that holds an account does the same here. Cleared with
    // the account, so a reconnect asks again on the socket it came back on.
    notifications_.updateReadAll(net, settings_);
    const int countedUnread = notificationsUnread(net, settings_);
    if (!net.haveSession()) {
        notificationsUnread_ = 0;
        notificationsPrimed_ = false;
        nextNotificationBadgePage_ = 0;
    } else if (!net.notificationsHaveMore() || countedUnread >= 100) {
        notificationsUnread_ = countedUnread;
    }
    if (net.haveSession() && !notificationsPrimed_) {
        notificationsPrimed_ = true;
        nextNotificationBadgePage_ = timeSeconds + 0.35;
        net.requestNotifications(kNotificationPage, 0);
    } else if (net.haveSession() && countedUnread < 100 && net.notificationsHaveMore() &&
               !net.notificationsPending() && !net.notifications().empty() &&
               timeSeconds >= nextNotificationBadgePage_) {
        // Fetch enough to distinguish an exact count below the badge's 99+ cap.
        nextNotificationBadgePage_ = timeSeconds + 0.35;
        net.requestNotifications(kNotificationPage, net.notifications().back().timestampMillis);
    }

    // What is painted is `drawn_`, which outlives `open_` for as long as the
    // card takes to slide back down.
    //
    // The craft key's window rises on florr's own ease: its open progress
    // closes on its target by 1 - e^(-rate * dt) a frame, and the window
    // follows it linearly from 50 below the view's bottom to its seat.
    const double craftTarget = open_ == MenuId::Crafting ? 1.0 : 0.0;
    craftOpen_ += (craftTarget - craftOpen_) * (1.0 - std::exp(-kSlotCardOpenRate * dt * 1000.0));
    // The shop slides in from the left on the same ease, and is not drawn at
    // all once it is back below 1e-5 -- florr's own cut-off. Every other card
    // under the top row rides the same slide.
    const double sideTarget = slidesFromLeft(open_) ? 1.0 : 0.0;
    sideOpen_ += (sideTarget - sideOpen_) * (1.0 - std::exp(-kSlotCardOpenRate * dt * 1000.0));
    // The talent tree rises like the craft window and fades in with it.
    const double talentsTarget = open_ == MenuId::Talents ? 1.0 : 0.0;
    talentsOpen_ +=
        (talentsTarget - talentsOpen_) * (1.0 - std::exp(-kSlotCardOpenRate * dt * 1000.0));
    if (open_ != MenuId::None) {
        if (open_ == MenuId::Crafting && drawn_ != MenuId::Crafting) craftOpen_ = 0.0;
        if (slidesFromLeft(open_) && drawn_ != open_) sideOpen_ = 0.0;
        if (open_ == MenuId::Talents && drawn_ != MenuId::Talents) talentsOpen_ = 0.0;
        drawn_ = open_;
        panelSlide_ = slidesUp(open_) ? std::min(1.0, panelSlide_ + dt / kPanelSlideSeconds) : 1.0;
    } else if (drawn_ == MenuId::Crafting) {
        // Gone once it is out of sight below the view's edge.
        if (craftOpen_ <= 0.001) drawn_ = MenuId::None;
    } else if (slidesFromLeft(drawn_)) {
        if (sideOpen_ < 1e-5) drawn_ = MenuId::None;
    } else if (drawn_ == MenuId::Talents) {
        if (talentsOpen_ < 1e-5) drawn_ = MenuId::None;
    } else if (drawn_ != MenuId::None) {
        panelSlide_ = slidesUp(drawn_) ? std::max(0.0, panelSlide_ - dt / kPanelSlideSeconds) : 0.0;
        if (panelSlide_ <= 0.0) drawn_ = MenuId::None;
    }

    if (drawn_ == MenuId::Crafting) {
        // Its size is the account's: the grid's columns set the width and its
        // rows the height, and the card is the one being drawn.
        const Profile& bag = nearbyNpc_ == NpcService::None && !absorbMode_ && !net.inRiftMap()
            ? crafting_.visibleInventory(net.profile()) : net.profile();
        craftSize_ = craftWindowSize(nearbyNpc_, absorbMode_, bag);
        if (helPlinkoOpen_) {
            panelRect_ = HelPlinkoPanel::bounds(window);
        } else {
            panelRect_ = craftPanelBounds(canvas.width(), canvas.height());
        }
        const double below = static_cast<double>(canvas.height()) + kSlotCardClosedDrop;
        panelRect_.y += (1.0 - clamp(craftOpen_, 0.0, 1.0)) * (below - panelRect_.y);
    } else if (slidesFromLeft(drawn_)) {
        // x = lerp(-50 - w, seat, open): florr's slide, in from the left.
        panelRect_ = panelBounds(drawn_, canvas.width(), canvas.height());
        if (drawn_ == MenuId::Settings && !net.profile().loadout.empty() && !net.controllingFlower()) {
            const bool classic = settings_.classicLoadoutBar;
            const double barTop = inGame_
                ? canvas.height() - inGameLoadoutBarHeight(classic, canvas.width(), net.profile().loadoutSlotCount())
                : canvas.height() * 0.5 + titleLoadoutTopY(classic);
            // Leave enough room for the scale slider on very short screens.
            const double available = barTop - panelRect_.y - 10.0;
            if (available >= 220.0) panelRect_.h = std::min(panelRect_.h, available);
        }
        const double away = -kSlotCardClosedDrop - panelRect_.w;
        panelRect_.x = away + (panelRect_.x - away) * clamp(sideOpen_, 0.0, 1.0);
        if (drawn_ == MenuId::Shop) shop_.setSlide(sideOpen_, open_ != MenuId::Shop);
    } else if (drawn_ == MenuId::Talents) {
        // y = lerp(H + 50, seat, open), florr's; the open progress is also
        // the window's opacity.
        panelRect_ = panelBounds(drawn_, canvas.width(), canvas.height());
        const double below = static_cast<double>(canvas.height()) + kSlotCardClosedDrop;
        panelRect_.y += (1.0 - clamp(talentsOpen_, 0.0, 1.0)) * (below - panelRect_.y);
        talents_.setOpen(talentsOpen_, open_ != MenuId::Talents);
    } else if (drawn_ != MenuId::None) {
        panelRect_ = panelBounds(drawn_, canvas.width(), canvas.height());
        if (drawn_ == MenuId::Inventory && inventory_.expanded() &&
            !net.profile().loadout.empty() && !net.controllingFlower()) {
            // Keep the loadout outside the bag so a drop still reaches it.
            const bool classic = settings_.classicLoadoutBar;
            const double barTop = inGame_
                ? canvas.height() - inGameLoadoutBarHeight(classic, canvas.width(),
                                                          net.profile().loadoutSlotCount())
                : canvas.height() * 0.5 + titleLoadoutTopY(classic);
            panelRect_.h = std::min(panelRect_.h, std::max(0.0, barTop - panelRect_.y - 10.0));
        }
        // `transform: translateY(100vh)` -> `translateY(0)` over 300ms
        // `ease-out`, which is cubic-bezier(0, 0, 0.58, 1). 1-(1-t)^1.7 tracks
        // that curve to within a percent the whole way along, where the cubic
        // the strip's slide-in uses would be a fifth too far ahead at the
        // halfway point.
        const double eased = 1.0 - std::pow(1.0 - panelSlide_, 1.7);
        panelRect_.y += (1.0 - eased) * canvas.height();
    }
    const PanelLayer layer = panelLayer(drawn_, inGame_);

    if (layer == PanelLayer::Under) {
        drawInviteToasts(canvas, window, net);
        const int beforePanel = canvasOpsMark();
        renderOpenPanel(canvas, window, net, sprites, renderer, timeSeconds, dt);
        opsPanel_ += canvasOpsMark() - beforePanel;
    }
    // The bar and the strip trade places between the screens. The title screen
    // runs drawTitleLoadout and then canvasButtons.draw; in game the strip is
    // the last thing graphics.render() paints and the bar is the first thing
    // Game paints after it, which keeps the hotbar over the death card -- the
    // one thing that ever falls in between the two. The open card is no longer
    // in that sandwich: in game it is always painted after the bar, so the
    // hotbar sits behind the menus instead of cutting across them.
    // Counted separately: "the menu layer" covers three unrelated things, and
    // one number for all three cannot say which of them to make quieter.
    const auto strip = [&] {
        const int before = canvasOpsMark();
        drawIconStrip(canvas, window, timeSeconds, net.profile().talentPoints());
        opsStrip_ += canvasOpsMark() - before;
    };
    const auto bar = [&] {
        const int before = canvasOpsMark();
        drawLoadoutBar(canvas, window, net, sprites, renderer, timeSeconds);
        opsBar_ += canvasOpsMark() - before;
    };
    if (inGame_) {
        strip();
        if (overStripUnderBar) overStripUnderBar();
        bar();
    } else {
        bar();
        strip();
    }
    // Under the open card, which is painted next and keeps any click it is
    // standing on: the chip hangs where the corner cards do.
    if(inGame_ && open_==MenuId::None && !net.dead()) {
        bool near=false;
        const auto mine = net.view().entities().find(net.view().self().netId);
        const double flowerRadius = mine == net.view().entities().end() ? kPlayerBaseRadius : mine->second.radius;
        for(const auto& pair:net.view().entities()) {const auto& entity=pair.second;
            if(entity.kind!=net::EntityKind::Mob || entity.typeIndex>=content().mobCount())continue;
            // A summoned mound shares its wild model but has no DungeonEntrance.
            if ((entity.spawnFlags & net::SpawnIsPet) != 0 || entity.dead()) continue;
            if (!content().mob(entity.typeIndex).dungeon.present) continue;
            if(distance(entity.targetPosition,net.view().self().position)<=dungeonEntryReach(content().mob(entity.typeIndex), entity.radius, flowerRadius))near=true;
        }
        if(near){const Rect entry{canvas.width()*.5-120.0,canvas.height()*.65,240,44};
            dungeonEntryRect_=entry;
            button(canvas,entry,"进入白蚁丘 [F]",entry.contains({window.mouseX(),window.mouseY()}),window.mouseDown(MouseButton::Left));
            if(enterDungeon||(window.mouseReleased(MouseButton::Left)&&entry.contains({window.mouseX(),window.mouseY()})))net.requestDungeonEntry();
        }
    }
    drawReleaseChip(canvas, window, net);
    if (layer == PanelLayer::Over) drawInviteToasts(canvas, window, net);
    if (layer == PanelLayer::Over) {
        renderOpenPanel(canvas, window, net, sprites, renderer, timeSeconds, dt);
    }

    // Input last, and after the panel has had the same click whichever layer it
    // was painted on: a press the card is standing on stays the card's, and a
    // drop into the card must reach the card before the bar decides it landed
    // on nothing.
    updateLoadoutInput(window, net, timeSeconds);
    drawDragged(canvas, window, sprites, net.profile(), timeSeconds, net);
}

void MenuSystem::drawInviteToasts(Canvas& canvas, Window& window, NetClient& net) {
    squadInviteToastRect_ = {};
    const auto& invite = net.squadInvite();
    const double nowMillis = renderClockMillis();
    if (!invite.waiting || invite.dismissed || invite.expired(nowMillis)) return;
    const int seconds = invite.remainingSeconds(nowMillis);

    char detail[128];
    std::snprintf(detail, sizeof detail, tr(Msg::SquadInviteDetail), invite.fromUsername.c_str());
    const char* title = tr(invite.fromGuild ? Msg::SquadInviteGuild : Msg::SquadInvite);

    // Roomier than the first pass: title / detail / actions need clear bands
    // rather than three lines stacked in an 78px strip.
    constexpr double kPadX = 16.0;
    constexpr double kPadY = 14.0;
    constexpr double kW = 360.0;
    constexpr double kH = 118.0;
    constexpr double kBtnH = 34.0;
    constexpr double kBtnW = 108.0;
    constexpr double kBtnGap = 12.0;
    constexpr double kClose = 28.0;
    constexpr double kRadius = 10.0;
    const Vec2 mouse{window.mouseX(), window.mouseY()};
    const bool released = window.mouseReleased(MouseButton::Left);
    const double y = stripBottom() + (releaseRect_.h > 0 ? releaseRect_.h + 8.0 : 0.0);
    const double x = std::max(kTopIcon.inset, reservedLeft());

    Rect box{x, y, kW, kH};
    if (drawn_ == MenuId::Inventory && box.bottom() > panelRect_.y &&
        box.y < panelRect_.bottom() && box.right() > panelRect_.x && box.x < panelRect_.right()) {
        // Keep the bag in control on small screens. The pending invite
        // becomes visible again when the bag is collapsed or closed.
        box.x = panelRect_.right() + 8.0;
        if (box.right() > canvas.width()) return;
    }
    squadInviteToastRect_ = box;
    const bool underPanel = panelRect_.w > 0 && panelRect_.contains(mouse);
    const bool over = box.contains(mouse) && !underPanel;

    canvas.save();
    setFill(canvas, 0x141419u, kOverlayPlateAlpha);
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(box.x), static_cast<float>(box.y),
                     static_cast<float>(box.w), static_cast<float>(box.h),
                     static_cast<float>(kRadius));
    canvas.fill();
    setStroke(canvas, 0x4FC3F7u);
    canvas.setLineWidth(2.5f);
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(box.x), static_cast<float>(box.y),
                     static_cast<float>(box.w), static_cast<float>(box.h),
                     static_cast<float>(kRadius));
    canvas.stroke();
    canvas.restore();

    const Rect closeBtn{box.right() - kClose - kPadX, box.y + kPadY, kClose, kClose};
    const bool closeHover = over && closeBtn.contains(mouse);
    canvas.save();
    setFill(canvas, closeHover ? 0xE85D5Du : 0x3A3A42u);
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(closeBtn.x), static_cast<float>(closeBtn.y),
                     static_cast<float>(closeBtn.w), static_cast<float>(closeBtn.h), 6.0f);
    canvas.fill();
    canvas.restore();
    TextStyle xMark;
    xMark.size = 16.0;
    xMark.fill = kPaper;
    xMark.align = Align::Centre;
    xMark.baseline = Baseline::Middle;
    text(canvas, "×", closeBtn.x + closeBtn.w * 0.5, closeBtn.y + closeBtn.h * 0.5, xMark);

    const double textLeft = box.x + kPadX;
    const double textRight = closeBtn.x - 10.0;
    TextStyle head;
    head.size = 16.0;
    head.fill = kPaper;
    head.align = Align::Left;
    head.baseline = Baseline::Alphabetic;
    const double titleY = box.y + kPadY + 18.0;
    const double titleWidth = textRight - textLeft - (seconds > 0 ? 58.0 : 0.0);
    text(canvas, ellipsize(title, head.size, titleWidth), textLeft, titleY, head);
    if (seconds > 0) {
        TextStyle timer = head;
        timer.align = Align::Right;
        timer.fill = seconds <= 5 ? 0xFFCA70u : 0x95DDFFu;
        text(canvas, std::to_string(seconds) + trEnZh("s", "秒"), textRight, titleY, timer);
    }
    TextStyle body = head;
    body.size = 13.0;
    body.fill = 0xCFC3B0u;
    text(canvas, ellipsize(detail, body.size, textRight - textLeft), textLeft,
         box.y + kPadY + 42.0, body);

    const Rect accept{box.x + kPadX, box.bottom() - kBtnH - kPadY, kBtnW, kBtnH};
    const Rect decline{accept.right() + kBtnGap, accept.y, kBtnW, kBtnH};
    const bool acceptHover = over && accept.contains(mouse);
    const bool declineHover = over && decline.contains(mouse);
    ButtonStyle acceptStyle;
    acceptStyle.fill = 0x6CBF5Eu;
    acceptStyle.textSize = 14.0;
    acceptStyle.outlineWidth = 3.0;
    acceptStyle.radius = 6.0;
    ButtonStyle declineStyle = acceptStyle;
    declineStyle.fill = 0xE85D5Du;
    button(canvas, accept, tipAccept(), acceptHover, false, acceptStyle);
    button(canvas, decline, tipDecline(), declineHover, false, declineStyle);

    if (released && !underPanel) {
        if (closeBtn.contains(mouse)) {
            net.squadInvite().dismissed = true;
        } else if (accept.contains(mouse)) {
            net.sendChat("/squad-accept");
            net.clearSquadInvite();
        } else if (decline.contains(mouse)) {
            net.sendChat("/squad-decline");
            net.clearSquadInvite();
        }
    }
}

void MenuSystem::drawReleaseChip(Canvas& canvas, Window& window, NetClient& net) {
    releaseRect_ = Rect{};
    const AdminDashboardState::Control& control = net.adminDashboard().control;
    if (!control.active) return;

    // Under the top row, and in from the left by the bottom column's width,
    // so the chip sits between the strip and the flower's own plate rather
    // than over either.
    const std::string label = "Release @" + control.username;
    ChipStyle style;
    style.fill = kAdminDashboardSkin.fill;
    style.border = kAdminDashboardSkin.border;
    style.textSize = kReleaseChipTextSize;
    const double width = measure(label, kReleaseChipTextSize) + kReleaseChipPadding * 2.0;
    const Rect chipRect{reservedLeft(), stripBottom(), width, kReleaseChipHeight};

    const Vec2 mouse{window.mouseX(), window.mouseY()};
    // The open card wins wherever it overlaps: it is painted after this, so a
    // click on the part of the chip it covers is a click on the card.
    const bool reachable = chipRect.contains(mouse) && !panelRect_.contains(mouse);
    chip(canvas, chipRect, label, reachable, style);
    releaseRect_ = chipRect;
    if (reachable && window.mouseReleased(MouseButton::Left)) net.adminRelease();
}

void MenuSystem::renderStripOnly(Canvas& canvas, Window& window, double timeSeconds) {
    feedbackUsername_.clear();
    guildInvitePending_ = false;
    shopBonusClaimable_ = false;
    // The login screen has the strip and nothing else. Whatever the last
    // screen left in the panel and bar state is cleared rather than carried
    // over, or a card nobody is painting would still be swallowing clicks.
    const bool enterDungeon=pendingDungeonEntry_;pendingDungeonEntry_=false;
    wantsText_ = false;
    dungeonEntryRect_ = Rect{};
    panelRect_ = Rect{};
    scrollbarOwnsPointer_ = false;
    window.setClaimedShortcuts({});
    loadoutHovered_ = -1;
    loadoutGrabbable_.fill(false);
    // No account, so no admin or account button and nothing being steered.
    adminSlotShown_ = false;
    accountSlotShown_ = false;
    releaseRect_ = Rect{};
    squadInviteToastRect_ = {};
    drawIconStrip(canvas, window, timeSeconds, 0);
}

double MenuSystem::reservedLeft() const {
    double right = 0;
    for (int i = 0; i < kStripSlotCount; ++i) {
        const auto at = static_cast<std::size_t>(i);
        if (!strip()[at].topRow && stripRects_[at].w > 0) {
            right = std::max(right, stripRects_[at].right());
        }
    }
    return right > 0 ? right + kColumnIcon.gap : 0.0;
}

double MenuSystem::stripBottom() const {
    double bottom = kTopIcon.inset + kTopIcon.side;
    for (std::size_t i = 0; i < stripRects_.size(); ++i)
        if (strip()[i].topRow && stripRects_[i].w > 0)
            bottom = std::max(bottom, stripRects_[i].y + stripRects_[i].h);
    return bottom + kTopIcon.gap;
}

double MenuSystem::stripRight() const {
    double right=0;
    for(std::size_t i=0;i<stripRects_.size();++i)
        if(strip()[i].topRow&&stripRects_[i].w>0) right=std::max(right,stripRects_[i].right());
    return right;
}

Rect MenuSystem::feedbackButton() const {
    for (std::size_t i = 0; i < stripRects_.size(); ++i) {
        if (strip()[i].action == StripAction::Feedback) return stripRects_[i];
    }
    return {};
}

bool MenuSystem::capturesMouse(Vec2 mouse) const {
    if (scrollbarOwnsPointer_) return true;
    if(rotationDial_.w>0 && rotationDial_.contains(mouse))return true;
    if(dungeonEntryRect_.w>0 && dungeonEntryRect_.contains(mouse))return true;
    if (panelRect_.w > 0 && panelRect_.contains(mouse)) return true;
    if (mobilePresetConfirmRect_.w > 0 && mobilePresetConfirmRect_.contains(mouse)) return true;
    if (releaseRect_.w > 0 && releaseRect_.contains(mouse)) return true;
    if (squadInviteToastRect_.w > 0 && squadInviteToastRect_.contains(mouse)) return true;
    // The bar takes the click for owned slots (drag / column-swap) and, while
    // a preset bank is up, for the secondary tiles that load a saved loadout.
    // The trash, gaps and caption strip still fall through and fire an attack.
    for (int i = 0; i < kLoadoutBarSlots; ++i) {
        const auto at = static_cast<std::size_t>(i);
        if (loadoutRects_[at].w <= 0 || !insideInclusive(loadoutRects_[at], mouse)) continue;
        if (loadoutGrabbable_[at]) return true;
        if (loadoutPresetBank_ >= 0 && i >= kLoadoutBarPrimary) return true;
    }
    for (const Rect& button : stripRects_) {
        if (insideInclusive(button, mouse)) return true;
    }
    return false;
}

double loadoutCameraZoom(const Profile& profile, const ContentRegistry& registry) {
    double gogglesScale = 0.0;
    // Per petal, the shared rule: the server bounds the viewport this client
    // may report by the very same figure, so the two cannot disagree about
    // how much world is on screen.
    double zoom = 1.0 / (1.0 + profile.skills.antennaeFovBonus());
    const std::size_t worn =
        std::min(profile.loadout.size(), static_cast<std::size_t>(profile.loadoutSlotCount()));
    for (std::size_t i = 0; i < worn; ++i) {
        // Resolved, as the server resolves it when it bounds the viewport.
        const EquippedPetal slot = profile.equipped(registry, static_cast<int>(i));
        if (slot.empty()) continue;
        if (registry.petal(slot.configIndex).id == "paranormal_goggles") {
            const auto* technique = hyperTechniqueInfo("paranormal_goggles", slot.rarity,
                                                       !samePetalTier(slot.reloadRarity, slot.rarity));
            const double scale = hyperAmount(technique, HyperTechnique::GhostSight, 1.25);
            gogglesScale = gogglesScale > 0.0 ? std::min(gogglesScale, scale) : scale;
        }
        zoom = std::min(zoom, equippedCameraZoom(registry, slot));
    }
    return zoom * (gogglesScale > 0.0 ? gogglesScale : 1.0);
}

} // namespace flix

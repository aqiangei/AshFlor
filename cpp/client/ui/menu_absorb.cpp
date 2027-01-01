#include <unordered_map>
// The forge's other side: Absorb.
//
// florr's old web client (~/florr_images/client_old.wasm, archived from before
// florr took absorbing out) keeps Absorb on the far side of the craft window,
// behind a Switch button. This is that window. Its body draw -- vtable slot 3
// of the absorb controller, f_bqb in a wasm-decompile listing -- was run
// offline against a recording canvas, so the geometry below is what it drew,
// and the motions are read out of the same function. Numbers are window units
// at one to the design unit; x is measured from the window's centre line,
// since florr's window is 610 wide and ours is as wide as its grid.
//
//   - the slot: a 75 square in the theme's shade, 60.5 left of the centre
//     line. A single stack stands in it at full size. With two or more the
//     square shrinks away as a disc of radius 70 grows in its place, and the
//     stacks stand on a ring of radius 40 about it, the first at three
//     o'clock, each drawn at 1 - 0.3 x the disc's growth -- 0.7 of the slot.
//   - a stack landing grows in from nothing, fading in and turning a full turn
//     backwards (the craft ring's grow); taken back, it vanishes where it
//     stands, turning (the craft ring's vanish). While an absorb waits on the
//     server the ring holds still and every tile shudders -- round a circle of
//     up to 5 three times a second, swelling 10% five times -- and the
//     server's yes bursts each stack into 30 grains of its colour.
//   - the Absorb button: 80 x 28, florr's b4 r4, red (#BB5555) while there is
//     something to absorb and grey (#AAAAAA) while there is not.
//   - the XP bar: a 30-wide round-capped #333333 track 310 long, the fill
//     #F5FF65 at 25.5 and what the staged petals would add #8C913C at 22.5
//     under it; "Level N - x/y XP" across it, "+N XP" at its right end and
//     "Next level: ..." over that end. A level gained fills the bar, flashes
//     it -- swelling to 38.25 as it fades -- throws 50 sparks along it, and
//     starts the next level from empty.
//   - two lines, and under them the craft window's grid: a row a petal and a
//     column a tier. A click stages one, shift the whole stack, and a cell
//     held down repeats; a click on a staged stack takes all of it back.
//
// Every ease is florr's x += (target - x) (1 - k^(dt * 0.06)), dt in ms: the
// fraction of the way a 60 fps frame keeps being k.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include "client/ui/absorb_batch.h"
#include "client/ui/content_i18n.h"

#include "client/ui/draw.h"
#include "client/ui/item_tile.h"
#include "client/ui/menu_style.h"
#include "client/ui/menu_theme.h"
#include "client/ui/menu_widgets.h"
#include "client/ui/menus.h"
#include "client/ui/text.h"
#include "client/ui/text_input.h"
#include "shared/game/absorb.h"
#include "shared/game/config.h"
#include "shared/game/constants.h"

namespace flix {

using namespace flix::ui;

namespace {

/// The slot: its centre, 60.5 left of the window's centre line, and its side.
constexpr double kSlotX = -60.5;
constexpr double kSlotY = 110.6;
constexpr double kSlotSide = 75.0;
/// What two or more stacks stand on, and how far out.
constexpr double kDiscRadius = 70.0;
constexpr double kRingRadius = 40.0;
/// How much smaller a stack is drawn on the ring than in the slot.
constexpr double kRingShrink = 0.3;
/// florr lays a 75 tile out from -37, not -37.5: every tile sits half a unit
/// down and right of where it stands, scaled with it.
constexpr double kTileNudge = 0.5;

/// The button: its left edge from the centre line, its top, its size.
constexpr double kButtonX = 17.5;
constexpr double kButtonY = 97.2;
constexpr double kButtonWidth = 80.0;
constexpr double kButtonHeight = 28.0;
constexpr double kButtonBorder = 4.0;
constexpr double kButtonRadius = 4.0;
constexpr double kButtonLabelSize = 16.0;
constexpr std::uint32_t kButtonFace = 0xBB5555u;
constexpr std::uint32_t kButtonIdleFace = 0xAAAAAAu;

/// The bar: its centre line, half its length, and its three strokes. A fill
/// shorter than a thirtieth of the bar is drawn proportionally thinner, so a
/// sliver never shows as a round dot wider than itself.
constexpr double kBarY = 183.6;
constexpr double kBarHalf = 155.0;
constexpr double kBarTrackWidth = 30.0;
constexpr double kBarFillWidth = 25.5;
constexpr double kBarPreviewWidth = 22.5;
constexpr double kBarFlashSwell = 12.75;
constexpr double kBarRamp = 30.0;
constexpr std::uint32_t kBarTrack = 0x333333u;
constexpr std::uint32_t kBarFill = 0xF5FF65u;
constexpr std::uint32_t kBarPreview = 0x8C913Cu;
constexpr double kLevelSize = 12.0;
constexpr double kNextSize = 10.5;
constexpr double kLineHeight = 1.4;
/// A level-up's sparks: one every 6.2 along the bar from its left cap.
constexpr int kSparks = 50;
constexpr double kSparkStep = 6.2;

/// The two lines, 16 units each, by their middles.
constexpr double kLineSize = 16.0;
constexpr double kLine1Y = 224.8;
constexpr double kLine2Y = 247.2;

/// The grid: where its view starts, how far down that its first row stands,
/// and the window's height with no rows at all.
constexpr double kListTop = 268.4;
constexpr double kSearchHeight = 30.0;
constexpr double kListInsetY = 5.0;
constexpr double kListBottomPad = 10.0;
constexpr double kEmptyHeight = 278.4;
constexpr double kRowPitch = 70.0;
constexpr double kMaxHeight = 700.0;

/// An absorbed stack's grains, thrown as the craft ring's are: x within
/// +-500, y from -500 to 200, at any angle.
constexpr int kAbsorbGrains = 30;
constexpr SlotBurstShape kGrainShape{200.0, 0.0, kTau};

/// The shudder while an absorb is out: a circle of up to 5 units, three times
/// round a second under a sin envelope, and a 10% swell five times a second.
constexpr double kShudderRadius = 5.0;
constexpr double kShudderTurns = 3.0;
constexpr double kShudderSwells = 5.0;
constexpr double kShudderDepth = 0.1;

/// A held cell: the first repeat after a second, then one every 300 ms, each
/// step x1.3 + 1 the last, up to a million.
constexpr double kHoldDelayMs = 1000.0;
constexpr double kHoldRepeatMs = 300.0;
constexpr double kHoldGrowth = 1.3;
constexpr std::uint32_t kHoldMaxStep = 1000000;

/// How long the slot waits on an answer before it lets go, and how long a
/// refusal stays up.
constexpr double kWaitTimeoutMs = 8000.0;
constexpr double kRefusalMs = 3000.0;

/// florr's ease: the fraction of the way to its target a value moves in
/// `dtMs`, when it keeps `keep` of the distance every 60 fps frame.
double settle(double keep, double dtMs) {
    return clamp(1.0 - std::pow(keep, dtMs * 0.06), 0.0, 1.0);
}

/// florr's short number (f_dla in a wasm-decompile listing of the old client):
/// whole below a thousand, then
/// k, m and b, with one decimal until the figure reaches 100 of its unit --
/// "1.0k", "51.5k", "514k", "50m".
std::string florrShort(double value) {
    char buffer[32];
    if (value < 1e3) std::snprintf(buffer, sizeof buffer, "%.0f", value);
    else if (value < 1e5) std::snprintf(buffer, sizeof buffer, "%.1fk", value / 1e3);
    else if (value < 1e6) std::snprintf(buffer, sizeof buffer, "%.0fk", value / 1e3);
    else if (value < 1e7) std::snprintf(buffer, sizeof buffer, "%.1fm", value / 1e6);
    else if (value < 1e9) std::snprintf(buffer, sizeof buffer, "%.0fm", value / 1e6);
    else if (value < 1e10) std::snprintf(buffer, sizeof buffer, "%.1fb", value / 1e9);
    else std::snprintf(buffer, sizeof buffer, "%.0fb", value / 1e9);
    return buffer;
}

/// "Level N - x/y XP", florr's, in whole numbers -- or short ones once the
/// whole ones would run past the bar, which florr's level curve never had to
/// worry about and ours does.
std::string levelLine(int level, double into, double need, double width) {
    const auto line = [&](const std::string& a, const std::string& b) {
        return "Level " + std::to_string(level) + " - " + a + "/" + b + " XP";
    };
    std::string out = line(withSeparators(into), withSeparators(need));
    if (measure(out, kLevelSize) > width) out = line(florrShort(into), florrShort(need));
    return out;
}

/// A round-capped stroke along the bar's centre line.
void barStroke(Canvas& canvas, double x0, double x1, double y, double width, std::uint32_t rgb,
               double alpha) {
    if (width <= 0.0 || alpha <= 0.0) return;
    canvas.save();
    canvas.setGlobalAlpha(static_cast<float>(clamp(alpha, 0.0, 1.0)));
    setStroke(canvas, rgb);
    canvas.setLineWidth(static_cast<float>(width));
    canvas.setLineCap("round");
    canvas.beginPath();
    canvas.moveTo(static_cast<float>(x0), static_cast<float>(y));
    canvas.lineTo(static_cast<float>(x1), static_cast<float>(y));
    canvas.stroke();
    canvas.restore();
}

Vec2 turned(Vec2 v, double radians) {
    const double c = std::cos(radians);
    const double s = std::sin(radians);
    return {v.x * c - v.y * s, v.x * s + v.y * c};
}

} // namespace

Vec2 AbsorbPanel::size(const Profile& profile) {
    // Keep the two permanent tiers selectable alongside ordinary drops.
    const std::size_t rows = SlotGrid::rows(profile, SlotGridTiers::Absorption);
    return {slotCardWidth(SlotGridTiers::Absorption),
            std::min(kMaxHeight, kEmptyHeight + kSearchHeight + kRowPitch * static_cast<double>(rows))};
}

void AbsorbPanel::reopen() {
    barKnown_ = false; // Resume at the current XP without replaying hidden frames.
    searchField_.blur();
    grid_.reset();
    heldPetal_ = kNoPetal;
    refusal_.clear();
    switchPressed_ = false;
    confirming_ = false;
    password_.clear();
    passwordField_.blur();
    // `waiting_` stays: a request still out will be answered, and the button
    // stays down until it is.
}

void AbsorbPanel::updateSession(const NetClient& net) {
    const std::string account = net.haveSession() ? net.profile().username : std::string{};
    if (account_ == account) return;
    *this = AbsorbPanel{};
    account_ = account;
}

void AbsorbPanel::stage(const Profile& profile, std::uint16_t petalIndex, Rarity rarity,
                        std::uint32_t count) {
    if (!knownPetal(petalIndex) || !absorbable(content().petal(petalIndex), rarity)) return;
    const std::uint32_t owned = profile.stackCount(petalIndex, rarity);
    const auto it = std::find_if(staged_.begin(), staged_.end(), [&](const Staged& s) {
        return s.petalIndex == petalIndex && s.rarity == rarity;
    });
    const std::uint32_t have = it != staged_.end() ? it->count : 0;
    if (owned <= have) return;
    const std::uint32_t add = std::min(count, owned - have);
    if (it != staged_.end()) it->count += add;
    else staged_.push_back({petalIndex, rarity, add});
    confirming_ = false;
    password_.clear();
    passwordField_.blur();
}

void AbsorbPanel::stepBar(const std::string& account, double totalXp, double dtMs, Vec2 barLeft) {
    const LevelProgress now = levelFromTotalXp(totalXp);
    const double fraction =
        now.xpForNext > 0.0 ? clamp(now.xpIntoLevel / now.xpForNext, 0.0, 1.0) : 0.0;
    // Only animate one level gained while this panel is visible.
    if (!barKnown_ || account != barAccount_ || now.level < barLevel_ || now.level > barLevel_ + 1) {
        barKnown_ = true;
        barAccount_ = account;
        barLevel_ = now.level;
        barFill_ = fraction;
        barFlash_ = false;
        previewShown_ = false;
        return;
    }
    const double step = settle(0.8, dtMs);
    if (barFlash_) {
        // A level just filled flashes away, and the next starts from empty.
        barFill_ -= barFill_ * step;
        if (barFill_ < 0.001) barFlash_ = false;
    } else if (now.level > barLevel_) {
        // Animate the last step of a single level gain.
        barFill_ += (1.0 - barFill_) * step;
        if (barFill_ > 0.999) {
            barFlash_ = true;
            ++barLevel_;
            previewShown_ = false;
            for (int i = 0; i < kSparks; ++i) {
                sparks_.burst(barLeft + Vec2{kSparkStep * i, 0.0}, kBarFill, 1, kGrainShape);
            }
        }
    } else {
        barLevel_ = now.level;
        barFill_ += (fraction - barFill_) * step;
    }
}

static std::unordered_set<std::uint16_t> resolveAbsorbWhitelist(const ClientSettings& settings) {
    std::unordered_set<std::uint16_t> allowed;
    if (!settings.absorbWhitelistEnabled) return allowed;
    for (const auto& id : settings.absorbWhitelist) {
        const auto index = content().petalIndex(id);
        if (index != kInvalidIndex) allowed.insert(index);
    }
    return allowed;
}

static void toggleAbsorbWhitelistPetal(ClientSettings& settings, std::uint16_t index) {
    const auto& id = content().petal(index).id;
    auto& whitelist = settings.absorbWhitelist;
    const auto first = std::remove(whitelist.begin(), whitelist.end(), id);
    if (first == whitelist.end())
        settings.absorbWhitelist.push_back(id);
    else
        whitelist.erase(first, whitelist.end());
    settings.settingsDirty = true;
}

bool AbsorbPanel::render(MenuContext& ctx) {
    Canvas& canvas = ctx.canvas;
    const Profile& profile = ctx.net.profile();
    const Vec2 mouse = ctx.mouse();
    const double nowMs = ctx.timeSeconds * 1000.0;
    const double dtMs = ctx.dt * 1000.0;
    const bool mouseDown = ctx.window.mouseDown(MouseButton::Left);

    // The server's answer. Read here rather than at the click, so it lands
    // even when the window was shut while it was out. A yes bursts every
    // stack where it stands; a no hands them back and says why.
    bool absorbed = false;
    AbsorbOutcome& outcome = ctx.net.absorbOutcome();
    if (outcome.pending) {
        outcome.pending = false;
        if (waiting_) {
            waiting_ = false;
            if (outcome.success) {
                absorbed = true;
            } else {
                refusal_ = outcome.reason;
                refusalUntil_ = nowMs + kRefusalMs;
            }
        }
    }
    if (waiting_ && nowMs - waitStarted_ > kWaitTimeoutMs) waiting_ = false;
    if (absorbed) {
        for (const RingTile& tile : ring_) {
            if (tile.side <= 0.0) continue;
            fx_.burst(tile.centre, tile.tile.rarity, kAbsorbGrains, kGrainShape);
        }
        ring_.clear();
        staged_.clear();
        bulkSelected_ = false;
    }

    // What is staged cannot outlive the petals behind it: a pickup, a craft or
    // the loadout change the stack. Never while an absorb is out, though --
    // those petals are the server's, and a profile landing a frame before the
    // answer would empty the ring under its own burst.
    if (!waiting_ && !bulkSelected_) {
        if (staged_.size() > 16) {
            std::unordered_map<std::uint32_t, std::uint32_t> owned;
            owned.reserve(profile.inventory.size());
            for (const auto& stack : profile.inventory)
                owned.emplace(absorbStackKey(stack.petalIndex, stack.rarity), stack.count);
            for (Staged& s : staged_)
                s.count = std::min(s.count, owned[absorbStackKey(s.petalIndex, s.rarity)]);
        } else {
            for (Staged& s : staged_)
                s.count = std::min(s.count, profile.stackCount(s.petalIndex, s.rarity));
        }
        staged_.erase(std::remove_if(staged_.begin(), staged_.end(),
                                     [](const Staged& s) { return s.count == 0; }),
                      staged_.end());
    }

    const SlotCardLayout card =
        drawSlotCard(canvas, ctx.bounds, kAbsorbSkin,
                     "Absorb", "Absorb", mouse);
    const Rect panel = card.panel;
    if (drawPanelExpand(ctx, card.close.y + card.close.h * 0.5, kAbsorbSkin.fill, expanded_)) {
        expanded_ = !expanded_;
        searchField_.blur();
        grid_.reset();
        heldPetal_ = kNoPetal;
        return true;
    }
    const Rect switchRect = drawSlotSwitch(canvas, card, kCraftingSkin.fill, mouse, mouseDown);
    const double centreX = panel.x + panel.w * 0.5;
    const Vec2 slot{centreX + kSlotX, panel.y + kSlotY};

    // --- the ring --------------------------------------------------------------
    // A stack taken back leaves the way the craft ring's do; one staged since
    // last frame lands at the slot's centre and makes its way out to its place.
    // Snapshot before drawing. Keep tile order and animation state across frames.
    struct Selection { std::uint32_t count; bool shown; };
    std::unordered_map<std::uint32_t, Selection> selected;
    selected.reserve(staged_.size());
    for (const auto& s : staged_)
        selected.emplace(absorbStackKey(s.petalIndex, s.rarity), Selection{s.count, false});
    const auto staged = [&](std::uint16_t index, Rarity tier) {
        const auto it = selected.find(absorbStackKey(index, tier));
        return it == selected.end() ? 0u : it->second.count;
    };
    ring_.erase(std::remove_if(ring_.begin(), ring_.end(), [&](const RingTile& tile) {
        auto it = selected.find(tile.key);
        if (it != selected.end()) {
            it->second.shown = true;
            return false;
        }
        if (tile.side > 0.0) fx_.vanish(tile.centre, tile.side, tile.tile);
        return true;
    }), ring_.end());
    for (const Staged& s : staged_) {
        if (bulkSelected_) break;
        const auto key = absorbStackKey(s.petalIndex, s.rarity);
        if (std::exchange(selected.at(key).shown, true)) continue;
        RingTile tile;
        tile.key = key;
        tile.tile.petalIndex = s.petalIndex;
        tile.tile.rarity = s.rarity;
        ring_.push_back(tile);
    }

    disc_ += ((!bulkSelected_ && staged_.size() > 1 ? 1.0 : 0.0) - disc_) * settle(0.8, dtMs);
    if (waiting_) shudder_ = std::fmod(shudder_ + dtMs / 1000.0, 1.0);
    else if (staged_.empty()) shudder_ = 0.0;
    else shudder_ -= shudder_ * settle(0.7, dtMs);

    // The slot's square, giving way to the disc as the ring forms.
    if (disc_ < 0.9999) {
        const double side = kSlotSide * (disc_ > 0.0001 ? 1.0 - disc_ : 1.0);
        drawSlotPlate(canvas, ctx.sprites, {slot.x - side * 0.5, slot.y - side * 0.5, side, side},
                      kAbsorbSkin);
    }
    if (disc_ > 0.0001) {
        setFill(canvas, kAbsorbSkin.border);
        canvas.beginPath();
        canvas.arc(static_cast<float>(slot.x), static_cast<float>(slot.y),
                   static_cast<float>(kDiscRadius * disc_), 0.0f, static_cast<float>(kTau));
        canvas.fill();
    }
    fx_.drawGrains(canvas, dtMs);
    fx_.drawVanishing(canvas, ctx.sprites, dtMs);

    constexpr std::size_t pageSize = 10;
    const auto pages = (ring_.size() + pageSize - 1) / pageSize;
    if (previewPage_ >= pages) previewPage_ = 0;
    const auto first = previewPage_ * pageSize;
    const auto count = std::min(pageSize, ring_.size() - first);
    const bool paged = pages > 1;
    for (std::size_t i = 0; i < ring_.size(); ++i)
        if (i < first || i >= first + count) ring_[i].side = 0.0;
    const double place = settle(0.8, dtMs);
    const double grow = settle(0.7, dtMs);
    const double shrink = 1.0 - kRingShrink * disc_;
    const double swell = 1.0 + kShudderDepth * std::sin(shudder_ * kShudderSwells * kTau);
    const Vec2 shudder = Vec2::fromAngle(shudder_ * kShudderTurns * kTau,
                                         kShudderRadius * std::sin(kPi * shudder_));
    std::optional<std::uint32_t> overTile;
    for (std::size_t i = 0; i < count; ++i) {
        RingTile& t = ring_[first + i];
        // On the ring once there are two; held where it is while an absorb is
        // out, so nothing slides about under the shudder.
        Vec2 target{0.0, 0.0};
        if (count > 1 || paged) {
            target = waiting_ ? t.at
                              : Vec2::fromAngle(kTau * static_cast<double>(i) /
                                                    static_cast<double>(count),
                                                paged ? 52.0 : kRingRadius);
        }
        if (paged) t.at = target;
        else t.at += (target - t.at) * place;
        t.grow += (1.0 - t.grow) * grow;

        const bool growing = t.grow < 0.99999;
        const double turn = growing ? -kTau * t.grow : 0.0;
        const double scale = (paged ? 0.34 : shrink) * t.grow;
        const Vec2 offset = shudder + Vec2{kTileNudge, kTileNudge} * swell;
        t.centre = slot + t.at + turned(offset, turn) * scale;
        t.side = kSlotSide * scale * swell;

        const std::uint32_t inSlot = staged(t.tile.petalIndex, t.tile.rarity);
        t.tile.badge = inSlot > 1 ? "x" + stackCountText(inSlot) : std::string();
        t.tile.timeSeconds = ctx.timeSeconds;
        const Rect at{t.centre.x - t.side * 0.5, t.centre.y - t.side * 0.5, t.side, t.side};
        t.tile.hovered = !waiting_ && at.contains(mouse);
        if (t.tile.hovered) overTile = t.key;
        ItemTile drawn = t.tile;
        drawn.alpha = clamp(t.grow, 0.0, 1.0);
        if (t.side > 0.0) drawSlotTile(canvas, ctx.sprites, t.centre, t.side, turn, drawn);
    }

    const Rect prev{slot.x - 32, slot.y - 12, 28, 24};
    const Rect next{slot.x + 4, slot.y - 12, 28, 24};
    if (paged && !waiting_) {
        drawSlotButton(canvas, prev, "<", 0x5A9FDBu, prev.contains(mouse), false);
        drawSlotButton(canvas, next, ">", 0x5A9FDBu, next.contains(mouse), false);
    }

    // --- the button --------------------------------------------------------------
    const bool needPassword = profile.hasPassword;
    const bool passwordSetupNeeded = !needPassword &&
        std::any_of(staged_.begin(), staged_.end(), [](const Staged& stack) {
            return absorbRequiresPassword(stack.rarity);
        });
    if (!confirming_ || staged_.empty() || passwordSetupNeeded) {
        confirming_ = false;
        if (!password_.empty()) {
            password_.clear();
            passwordField_.blur();
        }
    }
    const Rect passwordBox{centreX + kButtonX - 40.0, panel.y + kButtonY - 36.0,
                           kButtonWidth + 80.0, 28.0};
    if (confirming_ && needPassword && !waiting_) {
        if (passwordField_.focused) {
            ctx.wantsText = true;
            ui::TextEditOptions typing;
            typing.maxBytes = 72;
            typing.copyable = false;
            editText(ctx.window, password_, passwordField_, ctx.timeSeconds, typing);
        }
        inputField(canvas, passwordBox, password_,
                   trEnZh("Account password", "账户密码"),
                   passwordField_.focused, ctx.timeSeconds, &passwordField_, true);
    }
    const Rect button{centreX + kButtonX, panel.y + kButtonY, kButtonWidth, kButtonHeight};
    const double rim = kButtonBorder * 0.5;
    const Rect buttonHit{button.x - rim, button.y - rim, button.w + kButtonBorder,
                         button.h + kButtonBorder};
    const bool usable = !staged_.empty() && !waiting_ && !passwordSetupNeeded;
    const bool overButton = usable && buttonHit.contains(mouse);
    drawFlorrButton(canvas, button, usable ? kButtonFace : kButtonIdleFace, kButtonBorder,
                    kButtonRadius, overButton, overButton && mouseDown);
    outlinedText(canvas,
                 confirming_ ? trEnZh("Confirm destroy", "确认销毁") : trEnZh("Absorb", "吸收"),
                 button.x + button.w * 0.5, button.y + button.h * 0.5,
                 panelLabel(kButtonLabelSize, Align::Centre, Baseline::Middle), 1.0);

    const bool hasSelection = !staged_.empty();
    const Rect batch{button.right() + 12.0, button.y, hasSelection ? 145.0 : 70.0, button.h};
    const Rect eternalBatch{button.right() + 87.0, button.y, 70.0, button.h};
    const Rect batchHit{batch.x - rim, batch.y - rim, batch.w + kButtonBorder,
                        batch.h + kButtonBorder};
    const bool canBatch = !waiting_;
    const auto whitelist = resolveAbsorbWhitelist(ctx.settings);
    auto& blacklist = ctx.settings.absorbBlacklist;
    std::unordered_set<std::uint16_t> exclusions;
    for (const auto& id : blacklist) {
        const auto index = content().petalIndex(id);
        if (index != kInvalidIndex) exclusions.insert(index);
    }
    const Rect whitelistButton{panel.x + 20.0, button.y, 112.0, button.h};
    const bool overWhitelist = !waiting_ && staged_.empty() && whitelistButton.contains(mouse);
    const Rect exclusionsButton{whitelistButton.x, whitelistButton.y - button.h - 7.0,
                                whitelistButton.w, whitelistButton.h};
    const bool overExclusions = !waiting_ && staged_.empty() && exclusionsButton.contains(mouse);
    const auto* allowed = ctx.settings.absorbWhitelistEnabled ? &whitelist : nullptr;
    const bool hitsEternalBatch = !hasSelection && eternalBatch.contains(mouse);
    const bool overBatch = canBatch && batchHit.contains(mouse);
    const bool overEternalBatch = canBatch && hitsEternalBatch;
    const Rect tierPicker{batch.x, batch.bottom() + 7.0, 70.0, batch.h};
    const Rect tierBatch{eternalBatch.x, tierPicker.y, 70.0, batch.h};
    const bool overTierPicker = canBatch && !hasSelection && tierPicker.contains(mouse);
    const bool overTierBatch = canBatch && !hasSelection && tierBatch.contains(mouse);
    const Rect throughTier{whitelistButton.x, tierPicker.y, whitelistButton.w, batch.h};
    const bool overThroughTier = canBatch && !hasSelection && throughTier.contains(mouse);
    const auto drawBatch = [&](Rect bounds, bool hovered, const char* label) {
        drawFlorrButton(canvas, bounds, canBatch ? 0x53888Bu : kButtonIdleFace, kButtonBorder,
                        kButtonRadius, hovered, hovered && mouseDown);
        outlinedText(canvas, label, bounds.x + bounds.w * 0.5, bounds.y + bounds.h * 0.5,
                     panelLabel(12.0, Align::Centre, Baseline::Middle), 1.0);
    };
    drawFlorrButton(canvas, whitelistButton,
                    editingExclusions_ ? 0xAC5148u : ctx.settings.absorbWhitelistEnabled ? 0x397566u : 0x53778Bu, kButtonBorder, kButtonRadius,
                    overWhitelist, overWhitelist && mouseDown);
    const std::string whitelistLabel = editingExclusions_ ? trEnZh("Clear list", "清空黑名单")
        : ctx.settings.absorbWhitelistEnabled
        ? std::string(trEnZh("List: ", "白名单：")) + std::to_string(whitelist.size())
        : trEnZh("Whitelist", "白名单");
    outlinedText(canvas, whitelistLabel, whitelistButton.x + whitelistButton.w * 0.5,
                 whitelistButton.y + whitelistButton.h * 0.5,
                 panelLabel(12.0, Align::Centre, Baseline::Middle), 1.0);
    drawFlorrButton(canvas, exclusionsButton,
                    editingExclusions_ ? 0xA36849u : 0x53778Bu, kButtonBorder, kButtonRadius,
                    overExclusions, overExclusions && mouseDown);
    const std::string exclusionLabel = std::string(trEnZh("Bulk exclusions: ", "批选黑名单：")) +
                                       std::to_string(exclusions.size());
    outlinedText(canvas, exclusionLabel, exclusionsButton.x + exclusionsButton.w * 0.5,
                 exclusionsButton.y + exclusionsButton.h * 0.5,
                 panelLabel(12.0, Align::Centre, Baseline::Middle), 1.0);
    drawBatch(batch, overBatch, hasSelection ? trEnZh("Clear selection", "清空选择")
                                            : trEnZh("C–Rare", "普通～稀有"));
    if (!hasSelection) {
        drawBatch(eternalBatch, overEternalBatch, trEnZh("C–Eternal", "普通～永恒"));
        drawBatch(tierPicker, overTierPicker, rarityTr(bulkTier_));
        drawBatch(tierBatch, overTierBatch, trEnZh("Only this tier", "仅选此档"));
        const auto throughLabel = std::string(trEnZh("C–", "普通～")) + rarityTr(bulkTier_);
        drawBatch(throughTier, overThroughTier, throughLabel.c_str());
    }

    // --- the bar -------------------------------------------------------------------
    // The level the flower is playing at -- the body's, live, in the world, or
    // the account's on the title screen -- and never a flower this client is
    // only steering for somebody else.
    const SelfState& self = ctx.net.view().self();
    const bool live = self.maxHealth > 0.0 && !ctx.net.controllingFlower();
    const double barLeft = centreX - kBarHalf;
    const double barRight = centreX + kBarHalf;
    const double barY = panel.y + kBarY;
    // The maze keeps a level of its own: a different track, not a level-up.
    const bool mazeTrack = live && ctx.net.view().realm() == Realm::Maze;
    const double currentXp = live ? self.totalXp : profile.totalXp;
    stepBar(profile.username + (mazeTrack ? "#maze" : ""), currentXp, dtMs, {barLeft, barY});
    const double need = std::max(1.0, xpForNextLevel(barLevel_));

    // What the staged petals would grant, priced exactly as the server will
    // price it, and eased in from the fill and back out to it.
    double units = 0.0;
    for (const Staged& s : staged_) units += static_cast<double>(s.count) * absorbUnits(s.rarity);
    const double plannedXp = absorbXpTotal(units, profile.skills);
    if (!staged_.empty()) {
        const double target = plannedXp / need + barFill_;
        if (previewShown_) {
            preview_ += (target - preview_) * settle(0.8, dtMs);
        } else {
            previewShown_ = true;
            preview_ = barFill_;
        }
    } else if (previewShown_) {
        if (preview_ < barFill_ + 0.001) previewShown_ = false;
        else preview_ -= preview_ * settle(0.8, dtMs);
    }

    const double length = barRight - barLeft;
    barStroke(canvas, barLeft, barRight, barY, kBarTrackWidth, kBarTrack, 1.0);
    if (previewShown_) {
        const double reach = clamp(preview_, 0.0, 1.0);
        const double ramp = clamp(reach * kBarRamp, 0.0, 1.0);
        barStroke(canvas, barLeft, barLeft + reach * length, barY, ramp * kBarPreviewWidth,
                  kBarPreview, ramp);
    }
    if (barFlash_) {
        // The level just filled: the whole bar, swelling as it fades.
        barStroke(canvas, barLeft, barRight, barY,
                  kBarFillWidth + kBarFlashSwell * (1.0 - barFill_), kBarFill, barFill_);
    } else {
        const double reach = clamp(barFill_, 0.0, 1.0);
        barStroke(canvas, barLeft, barLeft + reach * length, barY,
                  clamp(reach * kBarRamp, 0.0, 1.0) * kBarFillWidth, kBarFill, 1.0);
    }

    // Keep the level-up preview aligned with availableTalentPoints.
    const double labelsY = barY - kBarTrackWidth * 0.5 - 1.0 - kNextSize * kLineHeight * 0.5;
    std::string levelPreview = trEnZh("Next level: +2 TP", "下一级：+2 TP");
    if (plannedXp > 0.0) {
        const int projected = levelFromTotalXp(currentXp + plannedXp).level;
        levelPreview = std::string(trEnZh("After absorb Lv. ", "吸收后等级 ")) + std::to_string(projected);
    }
    outlinedText(canvas, levelPreview, barRight, labelsY,
                 panelLabel(kNextSize, Align::Right, Baseline::Middle), 1.0);
    if (plannedXp >= 0.5) {
        outlinedText(canvas, std::string(trEnZh("Preview +", "预计 +")) + florrShort(plannedXp) + " XP",
                     barLeft, labelsY, panelLabel(kNextSize, Align::Left, Baseline::Middle), 1.0);
    }
    outlinedText(canvas, levelLine(barLevel_, barFill_ * need, need, length), centreX, barY,
                 panelLabel(kLevelSize, Align::Centre, Baseline::Middle), 1.0);
    sparks_.drawGrains(canvas, dtMs);

    // --- the lines ---------------------------------------------------------------
    std::string xpBreakdown = trEnZh("Absorb spare petals for XP; check the preview first",
                                        "吸收多余花瓣获得经验，请先查看经验预览");
    if (ctx.settings.absorbWhitelistEnabled && staged_.empty())
        xpBreakdown = trEnZh("Tap petal types, then select a rarity range", "点选花瓣种类加入白名单，再点品质范围批选");
    if (editingExclusions_ && staged_.empty())
        xpBreakdown = trEnZh("Tap petal types to exclude from bulk selection",
                             "点选要从批选中排除的花瓣种类");
    if (bulkSelected_) {
        std::uint64_t count = 0;
        for (const Staged& s : staged_) count += s.count;
        xpBreakdown = std::string(trEnZh("Batch: ", "已批选：")) + stackCountText(count) +
                      trEnZh(" petals, +", " 个花瓣，+") + florrShort(plannedXp) + " XP";
        if (absorbXpScale(profile.skills) > 1.0)
        {
            const auto display = [](double xp) { return xp < 1000000.0 ? formatWhole(xp) : florrShort(xp); };
            xpBreakdown = stackCountText(count) + trEnZh(" petals: ", " 个：") +
                          display(units) + trEnZh(" + talent ", " + 天赋 ") +
                          display(plannedXp - units) + " XP";
        }
    } else if (!staged_.empty() && absorbXpScale(profile.skills) > 1.0) {
        xpBreakdown = std::string(trEnZh("Base ", "基础 ")) + florrShort(units) +
                      trEnZh(" + talent ", " + 天赋 ") + florrShort(plannedXp - units) + " XP";
    }
    if (paged)
        xpBreakdown = std::to_string(previewPage_ + 1) + "/" + std::to_string(pages) +
            trEnZh(" · All stacks: ", " · 全选合计：") + std::to_string(staged_.size()) +
            trEnZh(" · +", " 叠 · +") + florrShort(plannedXp) + " XP";
    outlinedText(canvas, xpBreakdown, centreX, panel.y + kLine1Y,
                 panelLabel(kLineSize, Align::Centre, Baseline::Middle), 1.0);
    // A refusal says why where the warning stands, for as long as it is news.
    const bool refused = !refusal_.empty() && nowMs < refusalUntil_;
    TextStyle second = panelLabel(kLineSize, Align::Centre, Baseline::Middle);
    if (refused || passwordSetupNeeded) second.fill = kSlotCardRefusalInk;
    const char* warn = confirming_
        ? (needPassword
               ? trEnZh("Confirm again. Enter account password, then Confirm destroy.",
                        "再次确认：输入账户密码后点「确认销毁」。")
               : trEnZh("Confirm again to permanently destroy the staged petals.",
                        "再次确认将永久销毁已放入的花瓣。"))
        : trEnZh("WARNING: Selected petals will be permanently destroyed",
                 "注意：所选花瓣会永久销毁，请保留需要使用的装备");
    if (passwordSetupNeeded) {
        warn = trEnZh("Set an account password to absorb Permanent Hyper or Apex.",
                      "请先在账户菜单设置密码，再吸收永久超凡或 Apex 花瓣。");
    }
    outlinedText(canvas, refused && !passwordSetupNeeded ? refusal_ : warn,
                 centreX, panel.y + kLine2Y, second, 1.0);

    // --- the grid ----------------------------------------------------------------
    SlotCardLayout list = card;
    const Rect searchRect{panel.x + 16.0, panel.y + kListTop, panel.w - 32.0, 26.0};
    if (editSlotSearch(ctx, searchRect, search_, searchField_)) {
        grid_.reset();
        heldPetal_ = kNoPetal;
    }
    const CraftSearchQuery filter{search_, std::nullopt, 0};
    const double listTop = panel.y + kListTop + kSearchHeight;
    list.listView = {panel.x, listTop, panel.w,
                     std::max(0.0, panel.bottom() - kListBottomPad - listTop)};
    list.listInsetY = kListInsetY;
    SlotGrid::Pick inspected;
    const std::optional<SlotGrid::Pick> hovered = grid_.render(
        ctx, list, kAbsorbSkin, SlotGridTiers::Absorption,
        [&](std::uint16_t petalIndex, Rarity rarity, std::uint32_t owned) {
            SlotCell cell;
            // What is staged has left the stack as far as the player can see.
            const std::uint32_t inSlot = staged(petalIndex, rarity);
            cell.count = owned > inSlot ? owned - inSlot : 0;
            cell.greyed =
                !knownPetal(petalIndex) || !absorbable(content().petal(petalIndex), rarity);
            if (editingExclusions_ && exclusions.count(petalIndex) && cell.count > 0)
                cell.badge = "× " + stackCountText(cell.count);
            else if (ctx.settings.absorbWhitelistEnabled && whitelist.count(petalIndex) && cell.count > 0)
                cell.badge = "✓ " + stackCountText(cell.count);
            else if (cell.count > 1) cell.badge = "x" + stackCountText(cell.count);
            return cell;
        }, true, &inspected, {}, &filter, expanded_);
    if (inspected.petalIndex != kNoPetal && !ctx.scrollbarOwnsPointer &&
        bulkAbsorbProtectedStacks(profile).count(absorbStackKey(inspected.petalIndex, inspected.rarity)) != 0) {
        TooltipLine message{trEnZh("Bulk absorb keeps this tier because a loadout or saved preset uses it.",
                                   "当前配装或预设含此品质，批量吸收会保留整叠。"), 12.0};
        message.maxWidth = 230.0;
        const std::vector<TooltipLine> lines{message};
        if (ctx.window.pointerIsTouch()) {
            paintTouchCard(canvas, inspected.bounds, lines);
        } else {
            const auto size = measureTooltip(lines);
            const auto at = tooltipAnchor(inspected.bounds, size, canvas.width(), canvas.height());
            paintTooltip(canvas, at.x, at.y, lines);
        }
    }

    // --- input -------------------------------------------------------------------
    // A cell held down keeps staging, faster and faster, for as long as the
    // press stays on it.
    if (heldPetal_ != kNoPetal) {
        const bool still = mouseDown && hovered && hovered->petalIndex == heldPetal_ &&
                           hovered->rarity == heldRarity_;
        if (!still) {
            heldPetal_ = kNoPetal;
        } else if (!waiting_ && nowMs >= heldNextMs_) {
            stage(profile, heldPetal_, heldRarity_, heldStep_);
            const double next = std::floor(static_cast<double>(heldStep_) * kHoldGrowth + 1.0);
            heldStep_ = static_cast<std::uint32_t>(
                std::clamp(next, 1.0, static_cast<double>(kHoldMaxStep)));
            heldNextMs_ = nowMs + kHoldRepeatMs;
        }
    }

    // On press, as the craft side's: the browser hit-tests in mousedown.
    if (!ctx.pressed()) return true;
    if (card.close.contains(mouse)) return false;
    if (switchRect.contains(mouse)) {
        confirming_ = false;
        password_.clear();
        passwordField_.blur();
        ctx.wantsText = false;
        switchPressed_ = true;
        return true;
    }
    // Nothing moves in or out of the slot while an absorb is out.
    if (waiting_) return true;
    if (confirming_ && needPassword && passwordBox.contains(mouse)) {
        passwordField_.focusAtEnd(password_, ctx.timeSeconds);
        ctx.wantsText = true;
        return true;
    }
    if (overExclusions) {
        editingExclusions_ = !editingExclusions_;
        heldPetal_ = kNoPetal;
        refusal_.clear();
        return true;
    }
    if (overWhitelist && editingExclusions_) {
        blacklist.clear();
        ctx.settings.settingsDirty = true;
        refusal_.clear();
        heldPetal_ = kNoPetal;
        return true;
    }
    if (overWhitelist) {
        ctx.settings.absorbWhitelistEnabled = !ctx.settings.absorbWhitelistEnabled;
        editingExclusions_ = false;
        ctx.settings.settingsDirty = true;
        heldPetal_ = kNoPetal;
        refusal_.clear();
        return true;
    }
    if (overTierPicker) {
        const int next = (rarityIndex(bulkTier_) + 1) % (rarityIndex(Rarity::Unique) + 1);
        bulkTier_ = static_cast<Rarity>(next);
        return true;
    }
    if (overBatch || overEternalBatch || overTierBatch || overThroughTier) {
        refusal_.clear();
        heldPetal_ = kNoPetal;
        confirming_ = false;
        password_.clear();
        passwordField_.blur();
        if (hasSelection) {
            staged_.clear();
            bulkSelected_ = false;
            ctx.wantsText = false;
        } else {
            const Rarity ceiling = (overTierBatch || overThroughTier) ? bulkTier_
                : (overEternalBatch ? Rarity::Unique : Rarity::Rare);
            const Rarity floor = overTierBatch ? bulkTier_ : Rarity::Common;
            const auto counts = bulkAbsorbCounts(profile, content(), ceiling, allowed, floor, &exclusions);
            if (counts.empty() || counts.size() > kMaxAbsorbStacks) {
                refusal_ = counts.empty() ? trEnZh("No eligible spare petals.", "所选品质范围内没有可批选的重复花瓣。")
                                          : trEnZh("Too many stacks for one batch.", "可选种类过多，请分开吸收。");
                refusalUntil_ = nowMs + kRefusalMs;
                return true;
            }
            for (const auto& stack : profile.inventory) {
                const auto at = counts.find(absorbStackKey(stack.petalIndex, stack.rarity));
                if (at != counts.end()) staged_.push_back({stack.petalIndex, stack.rarity, at->second});
            }
            bulkSelected_ = true;
        }
        return true;
    }
    if (overButton) {
        if (bulkSelected_) {
            const auto counts = bulkAbsorbCounts(profile, content(), Rarity::Unique, allowed, Rarity::Common, &exclusions);
            for (const Staged& s : staged_) {
                const auto at = counts.find(absorbStackKey(s.petalIndex, s.rarity));
                if (at != counts.end() && at->second >= s.count) continue;
                staged_.clear();
                bulkSelected_ = false;
                confirming_ = false;
                password_.clear();
                passwordField_.blur();
                refusal_ = trEnZh("Inventory changed. Select the batch again.", "库存或装备已变动，请重新批选。");
                refusalUntil_ = nowMs + kRefusalMs;
                return true;
            }
        }
        if (!confirming_) {
            confirming_ = true;
            password_.clear();
            refusal_.clear();
            // Focus immediately so typing the password cannot trip menu
            // hotkeys (X = talents, Z = inventory). #3978 only blocked
            // hotkeys once a field was already focused.
            if (needPassword) {
                passwordField_.focusAtEnd(password_, ctx.timeSeconds);
                ctx.wantsText = true;
            } else {
                passwordField_.blur();
            }
            return true;
        }
        if (needPassword && password_.empty()) {
            refusal_ = trEnZh("Enter your account password to absorb.", "请输入账户密码后再吸收。");
            refusalUntil_ = nowMs + kRefusalMs;
            passwordField_.focusAtEnd(password_, ctx.timeSeconds);
            ctx.wantsText = true;
            return true;
        }
        std::vector<NetClient::AbsorbStack> stacks;
        stacks.reserve(staged_.size());
        for (const Staged& s : staged_) stacks.push_back({s.petalIndex, s.rarity, s.count});
        ctx.net.requestAbsorb(stacks, needPassword ? password_ : std::string());
        waiting_ = true;
        waitStarted_ = nowMs;
        confirming_ = false;
        password_.clear();
        passwordField_.blur();
        refusal_.clear();
        return true;
    }
    if (bulkSelected_) return true;
    if (paged && !waiting_ && (prev.contains(mouse) || next.contains(mouse))) {
        previewPage_ = (previewPage_ + (prev.contains(mouse) ? pages - 1 : 1)) % pages;
        return true;
    }
    if (overTile) {
        // The whole stack back, florr's way.
        staged_.erase(std::remove_if(staged_.begin(), staged_.end(),
                                     [&](const Staged& s) {
                                         return absorbStackKey(s.petalIndex, s.rarity) == *overTile;
                                     }),
                      staged_.end());
        confirming_ = false;
        password_.clear();
        passwordField_.blur();
        return true;
    }
    if (hovered) {
        if (editingExclusions_) {
            const auto& id = content().petal(hovered->petalIndex).id;
            if (exclusions.count(hovered->petalIndex))
                blacklist.erase(std::remove(blacklist.begin(), blacklist.end(), id), blacklist.end());
            else
                blacklist.push_back(id);
            ctx.settings.settingsDirty = true;
            refusal_.clear();
            return true;
        }
        if (ctx.settings.absorbWhitelistEnabled) {
            toggleAbsorbWhitelistPetal(ctx.settings, hovered->petalIndex);
            refusal_.clear();
            return true;
        }
        stage(profile, hovered->petalIndex, hovered->rarity,
              ctx.window.shiftHeld() ? UINT32_MAX : 1u);
        heldPetal_ = hovered->petalIndex;
        heldRarity_ = hovered->rarity;
        heldNextMs_ = nowMs + kHoldDelayMs;
        heldStep_ = 1;
    }
    return true;
}

} // namespace flix

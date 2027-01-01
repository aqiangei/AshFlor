// Permanent next-tier forge, priced for 30 independent loot rolls.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>

#include "client/ui/item_tile.h"
#include "client/ui/draw.h"
#include "client/ui/touch_scroll.h"
#include "client/ui/menu_theme.h"
#include "client/ui/menu_widgets.h"
#include "client/ui/menus.h"
#include "client/ui/text.h"
#include "shared/game/config.h"
#include "shared/game/hyper_petal_techniques.h"
#include "shared/game/npc.h"

namespace flix {

using namespace flix::ui;

namespace {

/// The window: florr's 610, and as tall as its picker's rows under the
/// three lines, one row at the least. The picker is six cells wide and
/// starts 327.2 into the body (380.8 from the window's top); its rows are
/// 70 apart with 10 of padding top and bottom.
constexpr std::size_t kColumns = 6;
constexpr double kMaxHeight = 700.0;
constexpr double kSearchTop = 380.8;
constexpr double kGridTop = kSearchTop + 34.0;
constexpr double kGridPitch = 70.0;
constexpr double kGridPadding = 10.0;

/// The three lines: 16 units on a 22.4 line, the first at the body's 250
/// (its middle 261.2 into the body), centred.
constexpr double kBodyTop = 53.6;
constexpr double kFirstLineY = kBodyTop + 250.0 + 11.2;
constexpr double kLinePitch = 22.4;
constexpr std::array<const char*, 3> kLines = {
    "永久永恒：15个超级碎片兑换1个永恒碎片。",
    "普通花瓣首次10、之后固定15个超级。",
    "限时锤请切换上方独立入口，每把1小时，离线计时。",
};

/// The forge's spin: toward 10 rad/s while it is out, easing both ways at
/// the same rate; the least it spins before its answer shows is ours.
constexpr double kSpinTarget = 10.0;
constexpr double kSpinRate = 0.00632163093946958;
constexpr double kForgeSpinMs = 1000.0;
/// florr's forge throws its grains mostly upward, at any angle.
constexpr SlotBurstShape kBurst{200.0, 0.0, kTau};

/// How often the titan is asked again about a petal it has not answered
/// for: the server drops a query that comes too soon after the last.
constexpr double kHolderRetrySeconds = 0.3;
/// How long the slot waits on the titan before it gives up on the answer.
/// The forge resolved server-side either way, and the profile will say how.
constexpr double kForgeTimeoutSeconds = 8.0;
constexpr double kRefusalSeconds = 3.0;

/// An apex stack as the staging counts it, held below what an int holds.
int forgeCost(const Profile& profile, std::uint16_t index, bool hyper, const NetClient& net) {
    if(hyper)return std::max(net.hyperInputCost(index),
        hyperForgeCost(0,index<content().petalCount()?content().petal(index).id:std::string{}));
    return titanForgeCost(profile.titanForgeCount(index),
        index < content().petalCount() ? content().petal(index).id : std::string());
}
std::uint32_t forgeInputOwned(const Profile& profile, std::uint16_t petalIndex, Rarity tier=kTitanInputRarity) {
    return std::min<std::uint32_t>(profile.stackCount(petalIndex, tier),
                                   static_cast<std::uint32_t>(kMaxStackCount));
}

} // namespace

Vec2 TitanPanel::size(const Profile& profile) {
    const std::size_t rows = std::max({std::size_t{1},
        SlotTierGrid::rows(profile, kTitanInputRarity, kColumns),
        SlotTierGrid::rows(profile, Rarity::Unique, kColumns),
        SlotTierGrid::rows(profile, Rarity::Apex, kColumns),
        SlotTierGrid::rows(profile, Rarity::Ascendant, kColumns)});
    return {slotCardColumnsWidth(kColumns),
            std::min(kMaxHeight,
                     kGridTop + kGridPadding * 2.0 + static_cast<double>(rows) * kGridPitch)};
}

void TitanPanel::reset() {
    choosingRecipe_ = true;
    catalogueScroll_ = 0.0;
    approvedCost_ = 0;
    search_.clear();
    searchField_.blur();
    grid_.reset();
    motion_.clear();
    stagedPetal_ = kNoPetal;
    phase_ = Phase::Idle;
    resultPending_ = false;
    confirmForge_ = false;
    confirmBatch_ = false;
    confirmAll_ = false;
    allForgeSummary_.clear();
    refusal_.clear();
    askedPetal_ = kNoPetal;
    askedAt_ = -1.0;
}

bool TitanPanel::render(MenuContext& ctx) {
    if(askedAt_<0&&askedPetal_==kNoPetal&&phase_==Phase::Idle)ctx.net.clearTitanQuotes();
    Canvas& canvas = ctx.canvas;
    const Profile& profile = ctx.net.profile();
    const Vec2 mouse = ctx.mouse();
    const double now = ctx.timeSeconds;
    const bool eternalInput = hyper_ || permanentHyper_ || apexHammer_;
    const bool contested = hyper_ || apexHammer_;
    const auto quoteIndex = [&](std::uint16_t index) { return apexHammer_ ? kNoPetal : index; };
    const Rarity inputTier = apexHammer_ ? Rarity::Ascendant : eternalInput ? Rarity::Unique : kTitanInputRarity;
    const Rarity outputTier = apexHammer_ ? Rarity::Ascendant : permanentHyper_ ? Rarity::PermanentHyper
                             : hyper_ ? Rarity::Apex : kTitanOutputRarity;
    const auto costOf = [&](std::uint16_t index) {
        if (apexHammer_) return kApexHammerForgeCost;
        return permanentHyper_ ? kPermanentHyperCost : forgeCost(profile, index, hyper_, ctx.net);
    };
    const auto canUse = [&](std::uint16_t index) {
        const auto& petal = content().petal(index);
        if (apexHammer_) return petal.id == "fragment";
        if (permanentHyper_)
            return permanentHyperForgeEligible(petal.id) && !petal.isAdminPetal &&
                   petalComesAt(petal, Rarity::Unique);
        if (hyper_) return hyperForgeEligible(petal.id);
        return titanForgeEligible(petal.id) && (eternalFragment_ || petal.id == "fragment");
    };
    const double dtMs = std::max(0.0, ctx.dt) * 1000.0;

    // A result the server sent while this face of the menu was not showing
    // still has to land, so it is read here rather than in the click.
    TitanForgeOutcome& outcome = ctx.net.titanForgeOutcome();
    if (outcome.pending) {
        outcome.pending = false;
        if (uniqueForge_) {
            askedAt_ = -1.0;
            approvedCost_ = 0;
            refusal_ = outcome.success ? "" : outcome.reason;
            refusalUntil_ = now + kRefusalSeconds;
        } else if (outcome.petalIndex == kNoPetal) {
            if (phase_ == Phase::Forging && offeredPetal_ == kNoPetal) phase_ = Phase::Idle;
            if (outcome.success) {
                allForgeSummary_ = outcome.reason;
            } else {
                refusal_ = outcome.reason;
                refusalUntil_ = now + kRefusalSeconds;
            }
        } else if (outcome.success && knownPetal(outcome.petalIndex)) {
            resultPetal_ = outcome.petalIndex;
            resultQuantity_ = outcome.quantity;
            // Mid-spin the result is only recorded: the spin decides when it
            // has run long enough. Anywhere else it lands now.
            if (phase_ == Phase::Forging) {
                resultPending_ = true;
            } else {
                phase_ = Phase::Result;
            }
            // It is this flower's now, and the titan remembers it so.
            ctx.net.forgetTitanHolder(outcome.petalIndex);
            askedAt_ = -1.0;
        } else if (!outcome.success) {
            // Refused: nothing left the inventory, so the five go back into
            // the slot, with the reason in place of the lines.
            if (phase_ == Phase::Forging) {
                stagedPetal_ = offeredPetal_;
                phase_ = Phase::Idle;
            }
            resultPending_ = false;
            refusal_ = outcome.reason.empty() ? "The titan refused." : outcome.reason;
            refusalUntil_ = now + kRefusalSeconds;
        }
    }

    if (phase_ == Phase::Forging) {
        const double elapsed = now - phaseStarted_;
        if (elapsed * 1000.0 >= kForgeSpinMs && resultPending_) {
            resultPending_ = false;
            phase_ = Phase::Result;
        } else if (elapsed >= kForgeTimeoutSeconds) {
            phase_ = Phase::Idle;
        }
    }
    const bool forged = phase_ == Phase::Result && knownPetal(resultPetal_);
    motion_.stepRoll(dtMs, phase_ == Phase::Forging && offeredPetal_ != kNoPetal, forged, kSpinTarget, kSpinRate, kSpinRate);

    // The slot cannot hold five the account no longer has, nor a petal it now
    // holds at universal -- but never while a forge is out: those five are the
    // server's, and a profile landing a frame ahead of the result would empty
    // the ring under its own animation.
    if (!uniqueForge_ && !abandon_ && phase_ == Phase::Idle && knownPetal(stagedPetal_) &&
        (forgeInputOwned(profile, stagedPetal_, inputTier) < static_cast<std::uint32_t>(costOf(stagedPetal_)) ||
         !canUse(stagedPetal_))) {
        stagedPetal_ = kNoPetal;
        confirmForge_ = false;
        confirmBatch_ = false;
    }

    Rect bounds = ctx.bounds;
    if (choosingRecipe_)
        bounds.w = std::min(bounds.w, std::max(0.0, canvas.width() - bounds.x - 8.0));
    const SlotCardLayout card = drawSlotCard(canvas, bounds, kTitanSkin,
                                            choosingRecipe_ ? "泰坦工坊" : uniqueForge_ ? (uniqueHammer_ ? trEnZh("Unique Hammer", "唯一雷神锤") : trEnZh("Unique Forge", "唯一花瓣锻造")) : apexHammer_ ? "Apex 雷神之锤争夺" : abandon_ ? "解除超凡花瓣" : permanentHyper_ ? "永久超凡兑换" :
                                            hyper_ ? "超凡争夺锻造" : eternalFragment_ ? "永久永恒锻造" : "限时永恒锤（1小时）",
                                            "Forge", mouse);
    const Rect panel = card.panel;
    if (choosingRecipe_) {
        struct Recipe { const char* title; const char* detail; const char* petal; Rarity tier; };
        const Recipe recipes[] = {
            {"永久永恒", "超级花瓣 → 永恒", "rose", Rarity::Unique},
            {"永久超凡", "永恒花瓣 → 永久超凡", "rose", Rarity::PermanentHyper},
            {"限时永恒锤", "超级碎片 · 使用 1 小时", "timed_mjolnir", Rarity::Unique},
            {"Apex 雷神锤", "Apex 碎片 · 争夺持有权", "mjolnir", Rarity::Ascendant},
            {"争夺超凡", "查看材料与当前持有者", "rock", Rarity::Apex},
            {"解除持有", "查看可放弃的超凡", "rock", Rarity::Apex},
            {trEnZh("Unique Petal", "唯一花瓣"), trEnZh("Same Apex → Unique", "同种 Apex → 唯一"), "rose", Rarity::Zenith},
            {trEnZh("Unique Hammer", "唯一雷神锤"), trEnZh("Apex Shards → Unique", "Apex 碎片 → 唯一锤"), "mjolnir", Rarity::Zenith}
        };
        const char* groups[] = {"永久兑换", "雷神之锤", "持有权管理", trEnZh("Unique Forge", "唯一锻造")};
        const double gap = 12.0, margin = 20.0;
        const bool single = panel.w < 460.0;
        const double width = single ? panel.w - 2 * margin : (panel.w - 2 * margin - gap) * .5;
        const Rect view{panel.x + 4, panel.y + 58, panel.w - 8, std::max(0.0, panel.h - 65)};
        const double pitch = single ? 178.0 : std::clamp((panel.h - 70.0) / 4.0, 96.0, 130.0);
        const double overflow = std::max(0.0, pitch * 4 - view.h);
        if (view.contains(mouse)) catalogueScroll_ -= ctx.wheel() * 44;
        catalogueScroll_ -= touchScroll(ctx.window, view, overflow > 0);
        catalogueScroll_ = std::clamp(catalogueScroll_, 0.0, overflow);
        canvas.save();
        canvas.beginPath();
        canvas.roundRect(view.x, view.y, view.w, view.h, 0.0);
        canvas.clip();
        TextStyle label;
        label.baseline = Baseline::Middle;
        label.strokeWidth = 0.0;
        for (int i = 0; i < 8; ++i) {
            const auto& recipe = recipes[i];
            const double top = panel.y + 61 + (i / 2) * pitch - catalogueScroll_;
            if (i % 2 == 0) {
                label.size = 15; label.fill = 0xD6CBB9u;
                text(canvas, groups[i / 2], panel.x + margin, top + 10, label);
            }
            const Rect tile{panel.x + margin + (single ? 0 : i % 2) * (width + gap),
                            top + 29 + (single ? (i % 2) * 72 : 0),
                            width, single ? 64.0 : std::min(80.0, pitch - 39)};
            const bool hover = view.contains(mouse) && tile.contains(mouse);
            plate(canvas, tile, hover ? 0x535452u : 0x414341u, 8.0,
                  hover ? 0xC9B99Du : 0x565956u, hover ? 2.0 : 1.0);
            const double side = std::min(46.0, tile.h - 12.0);
            ItemTile icon;
            icon.petalIndex = content().petalIndex(recipe.petal);
            icon.rarity = recipe.tier; icon.showName = false;
            drawItemTile(canvas, ctx.sprites, {tile.x + 10, tile.y + (tile.h-side)*0.5, side, side}, icon);
            const double left = tile.x + side + 22;
            label.size = 17; label.fill = kPaper;
            text(canvas, recipe.title, left, tile.y + tile.h * .37, label);
            label.size = 12; label.fill = 0xD2D7D2u;
            text(canvas, recipe.detail, left, tile.y + tile.h * .69, label);
            if (ctx.pressed() && hover) {
                canvas.restore();
                reset();
                choosingRecipe_ = false;
                uniqueForge_ = i >= 6; uniqueHammer_ = i == 7;
                permanentHyper_ = i == 1; apexHammer_ = i == 3;
                hyper_ = i == 4; abandon_ = i == 5; eternalFragment_ = i != 2;
                return true;
            }
        }
        canvas.restore();
        return !(ctx.pressed() && (card.close.contains(mouse) || !panel.contains(mouse)));
    }
    const Rect back{panel.x + 16, panel.y + 60, 118, 34};
    drawSlotButton(canvas, back, "返回目录", 0x515651u, back.contains(mouse),
                   back.contains(mouse) && ctx.window.mouseDown(MouseButton::Left));
    if (ctx.pressed() && back.contains(mouse) && phase_ != Phase::Forging) {
        reset();
        return true;
    }

    const Rect searchRect{panel.x + 16.0, panel.y + kSearchTop, panel.w - 32.0, 28.0};
    if (!(uniqueForge_ && uniqueHammer_) && editSlotSearch(ctx, searchRect, search_, searchField_)) grid_.reset();

    if (uniqueForge_) {
        Rect preview{};
        const auto hammer = content().petalIndex("mjolnir");
        if (uniqueHammer_) stagedPetal_ = hammer;
        const bool staged = knownPetal(stagedPetal_);
        const auto material = uniqueHammer_ ? content().petalIndex("fragment") : stagedPetal_;
        const auto query = static_cast<std::uint16_t>(material | kZenithQuery);
        if (staged && (askedPetal_ != query || now - askedAt_ > 1.0)) {
            ctx.net.requestTitanHolder(query);
            askedPetal_ = query;
            askedAt_ = now;
        }
        const auto* holder = staged ? ctx.net.titanHolder(query) : nullptr;
        const bool garden = ctx.net.zenithGarden(query);
        const unsigned cost = ctx.net.hyperInputCost(query);
        const unsigned quote = cost * 2 + garden;
        const auto wait = ctx.net.hyperProtectionLeft(query);
        const auto owned = profile.stackCount(material, Rarity::Ascendant);
        if (!holder || approvedCost_ != quote) approvedCost_ = 0;
        SlotCardLayout line = card;
        line.lineY = panel.y + 125;
        if (!refusal_.empty() && now < refusalUntil_) drawSlotLine(canvas, line, refusal_, kSlotCardRefusalInk);
        else if (holder) drawSlotLine(canvas, line, std::string(garden ? "花园" : "丛林与镜渊共享") +
            "泰坦 · " + (holder->empty() ? "暂无持有者" : "持有者 " + *holder) + " · 下次 +1");
        else drawSlotLine(canvas, line, trEnZh("Garden separate. Jungle and Mirror share one. 5 Apex, then +1.", "花园独立，丛林与镜渊共享。首件 5 个 Apex，易主 +1"));
        if (staged) {
            const double mid = panel.x + panel.w * 0.5;
            const Rect recipe{panel.x + 20, panel.y + 153, panel.w - 40, 133};
            plate(canvas, recipe, 0x3E403Eu, 9, 0x555955u, 1);
            TextStyle caption;
            caption.align = Align::Centre; caption.baseline = Baseline::Middle;
            caption.strokeWidth = 0; caption.size = 14;
            const double fromX = mid - 100, toX = mid + 100;
            text(canvas, "所需材料", fromX, recipe.y + 15, caption);
            text(canvas, "锻造结果", toX, recipe.y + 15, caption);
            ItemTile item;
            item.petalIndex = material; item.rarity = Rarity::Ascendant;
            item.badge = holder ? "x" + std::to_string(cost) : "?"; item.showName = true;
            drawItemTile(canvas, ctx.sprites, {fromX - 32, recipe.y + 30, 64, 64}, item);
            item.petalIndex = stagedPetal_; item.rarity = Rarity::Zenith; item.badge.clear();
            preview = {toX - 32, recipe.y + 30, 64, 64};
            drawItemTile(canvas, ctx.sprites, preview, item);
            caption.size = 22;
            text(canvas, "→", mid, recipe.y + 61, caption);
            caption.size = 13;
            text(canvas, "背包持有 " + stackCountText(owned), fromX, recipe.y + 112, caption);
            text(canvas, !holder ? "查询中" : wait > 0 ? "保护剩余 " + std::to_string(int(std::ceil(wait / 60000))) + " 分钟" : "争夺后保护 " + std::to_string(ctx.net.nextProtectionHours(query)) + " 小时", toX, recipe.y + 112, caption);
            const Rect action{mid - 115, recipe.bottom() + 15, 230, 42};
            bool held = profile.stackCount(stagedPetal_, Rarity::Zenith) > 0;
            for (const auto& slot : profile.loadout)
                if (slot.petalIndex == stagedPetal_ && slot.rarity == Rarity::Zenith) held = true;
            const bool canPay = holder && !held && wait <= 0 && owned >= cost;
            const char* actionLabel = !holder ? "查询中" : held ? trEnZh("Unique already owned", "已持有同款唯一") :
                wait > 0 ? "保护期内" : owned < cost ? "材料不足" : approvedCost_ ? "确认消耗材料" : trEnZh("Forge Unique", "锻造唯一");
            drawSlotButton(canvas, action, actionLabel,
                           canPay ? std::optional<std::uint32_t>(0x68776Bu) : std::nullopt,
                           canPay && action.contains(mouse), false);
            if (ctx.pressed() && canPay && action.contains(mouse)) {
                if (approvedCost_ == quote) {
                    ctx.net.requestZenithForge(material, cost, garden);
                    ctx.net.forgetTitanHolder(query);
                    approvedCost_ = 0;
                } else approvedCost_ = quote;
                return true;
            }
        } else {
            line.lineY = panel.y + 198;
            drawSlotLine(canvas, line, "选择 Apex 花瓣，未持有也可搜索查价");
        }
        if (!uniqueHammer_) {
            const auto pick = grid_.render(ctx, card, kTitanSkin, Rarity::Ascendant, kColumns, kGridTop,
                [&](std::uint16_t index, std::uint32_t count) {
                    SlotCell cell;
                    cell.count = count;
                    cell.greyed = !petalForgesToZenith(content(), index);
                    cell.badge = "x" + stackCountText(count);
                    return cell;
                }, search_, true);
            if (ctx.pressed() && pick && !pick->greyed) {
                stagedPetal_ = pick->petalIndex;
                approvedCost_ = 0;
            }
        }
        if (staged && preview.contains(mouse)) {
            const double reload = profile.skills.reloadScale() * (1.0 - barReloadCut(
                content(), [&](int i) { return profile.equipped(content(), i); }, &profile.skills));
            const auto lines = petalTooltipLines(stagedPetal_, Rarity::Zenith, profile.skills, reload);
            if (ctx.window.pointerIsTouch()) {
                paintTouchCard(canvas, preview, lines, ctx.altMode);
            } else {
                const auto size = measureTooltip(lines, 0.0, 0.0, ctx.altMode);
                const auto at = tooltipAnchor(preview, size, canvas.width(), canvas.height());
                paintTooltip(canvas, at.x, at.y, lines, 0.0, 0.0, ctx.altMode);
            }
        }
        return !(ctx.pressed() && card.close.contains(mouse));
    }
    if (abandon_) {
        if (knownPetal(stagedPetal_) && now - askedAt_ > 1) {
            ctx.net.requestTitanHolder(stagedPetal_);
            askedAt_ = now;
        }
        const auto* holder = knownPetal(stagedPetal_) ? ctx.net.titanHolder(stagedPetal_) : nullptr;
        const bool ownedHere = holder && !holder->empty() && *holder == profile.username;
        const Rect releaseButton{panel.x+panel.w*0.5+12,panel.y+225,panel.w*0.5-32,46};
        const Rect releaseSlot{panel.x+panel.w*0.25-45,panel.y+207,90,90};
        const bool hammer=knownPetal(stagedPetal_)&&content().petal(stagedPetal_).id=="mjolnir";
        const bool missingCopy = knownPetal(stagedPetal_) &&
                                 profile.stackCount(stagedPetal_, Rarity::Apex) == 0;
        SlotCardLayout line = card;
        line.lineY = panel.y + 139;
        drawSlotLine(canvas, line, "选择在这位泰坦处持有的超凡花瓣。");
        line.lineY += kLinePitch;
        drawSlotLine(canvas, line, hammer ? "解除会永久销毁花费的10个永恒碎片。" : "解除会永久销毁花费的5个永恒。");
        line.lineY += kLinePitch;
        drawSlotLine(canvas, line,
                     missingCopy ? "花瓣已不在库存时仍可解除并释放名额；材料不返还。"
                                 : "材料不予返还；所选超凡也会销毁，并释放名额。",
                     kSlotCardRefusalInk);
        if (knownPetal(stagedPetal_)) {
            ItemTile tile;
            tile.petalIndex = stagedPetal_;
            tile.rarity = Rarity::Apex;
            tile.timeSeconds = now;
            drawItemTile(canvas, ctx.sprites, releaseSlot, tile);
        }
        drawSlotButton(canvas, releaseButton, confirmForge_ && ownedHere ? "确认永久销毁，不返还" : "解除所选超凡",
                       ownedHere ? std::optional<std::uint32_t>(0xA34137u) : std::nullopt,
                       releaseButton.contains(mouse), false);
        line.lineY = panel.y + kFirstLineY;
        drawSlotLine(canvas, line, !knownPetal(stagedPetal_) ? "请从下方选择" :
                     !holder ? "正在查询持有记录…" : ownedHere ? "此处持有，可解除" : "此处没有你的持有记录");
        const Rect listClaims{panel.x + (panel.w - 240.0) * 0.5, panel.y + 336.0, 240.0, 34.0};
        drawSlotButton(canvas, listClaims, "已换币？查看解除编号", 0x7653ABu,
                       listClaims.contains(mouse), false);
        const auto hovered = grid_.render(ctx, card, kTitanSkin, Rarity::Apex, kColumns, kGridTop,
            [](std::uint16_t, std::uint32_t count) {
                SlotCell cell; cell.count = count;
                if (count > 1) cell.badge = "x" + stackCountText(count);
                return cell;
            }, search_);
        if (!ctx.pressed()) return true;
        if (card.close.contains(mouse)) return false;
        if (hovered) {
            stagedPetal_ = askedPetal_ = hovered->petalIndex;
            ctx.net.forgetTitanHolder(stagedPetal_);
            askedAt_ = -10;
            confirmForge_ = false;
        } else if (listClaims.contains(mouse)) {
            confirmForge_ = false;
            ctx.net.sendChat("/hyper-abandon");
        } else if (ownedHere && releaseButton.contains(mouse)) {
            if (!confirmForge_) confirmForge_ = true;
            else {
                ctx.net.sendChat("/hyper-abandon here " + content().petal(stagedPetal_).id + " confirm");
                ctx.net.forgetTitanHolder(stagedPetal_);
                reset();
            }
        } else confirmForge_ = false;
        return true;
    }

    // --- the slot ----------------------------------------------------------
    // The five, staged or out with the titan, as one apex tile counting them;
    // the universal in their place once it is forged.
    const std::uint16_t shown = phase_ == Phase::Forging ? offeredPetal_ : stagedPetal_;
    ItemTile shownTile;
    shownTile.petalIndex = shown;
    shownTile.rarity = inputTier;
    shownTile.badge = "x" + std::to_string(phase_ == Phase::Forging ? offeredCost_ : costOf(shown));
    shownTile.timeSeconds = now;
    // Lit under the cursor only while the slot is at rest.
    shownTile.hovered =
        motion_.spin() < 0.05 && phase_ == Phase::Idle && card.slotRect.contains(mouse);
    ItemTile forgedTile;
    forgedTile.petalIndex = resultPetal_;
    forgedTile.rarity = outputTier;
    if (resultQuantity_ > 1) forgedTile.badge = "x" + stackCountText(resultQuantity_);
    forgedTile.timeSeconds = now;
    motion_.drawSlotScene(canvas, ctx.sprites, card, kTitanSkin, (now - phaseStarted_) * 1000.0,
                          dtMs, !forged && knownPetal(shown) ? &shownTile : nullptr, shown,
                          forged ? &forgedTile : nullptr,
                          static_cast<std::uint32_t>(resultPetal_) | 0x80000000u, kBurst);

    // --- forge button ------------------------------------------------------
    // The colour of the tier it forges toward once five are in the slot --
    // florr's forge wears its top tier's grey.
    const bool permanent = !eternalInput && eternalFragment_;
    Rect button = card.button;
    const bool hyperBatch = permanentHyper_ && knownPetal(stagedPetal_);
    Rect batchButton{};
    if (permanent || hyperBatch) {
        constexpr double gap = 10.0;
        constexpr double width = 110.0;
        const double centre = button.x + button.w * 0.5;
        button.x = centre - gap * 0.5 - width;
        button.w = width;
        batchButton = {centre + gap * 0.5, button.y, width, button.h};
    }
    const auto* holder=knownPetal(stagedPetal_)?ctx.net.titanHolder(quoteIndex(stagedPetal_)):nullptr;
    const bool canForge = phase_ == Phase::Idle && knownPetal(stagedPetal_) &&
        (!contested || (holder&&ctx.net.hyperHoldings()<kMaxHyperHoldings&&ctx.net.hyperProtectionLeft(quoteIndex(stagedPetal_))<=0 &&
                     *holder!=profile.username));
    const bool fragment=knownPetal(stagedPetal_)&&content().petal(stagedPetal_).id=="fragment";
    const char* action=fragment&&!eternalInput?(eternalFragment_?(confirmForge_ && !confirmBatch_?"确认：E碎片":"兑换E碎片"):(confirmForge_ && !confirmBatch_?"确认：限时锤":"制作限时锤")):(confirmForge_ && !confirmBatch_?"确认锻造":"锻造");
    drawSlotButton(canvas, button, action,
                   canForge ? std::optional<std::uint32_t>(rarityColor(outputTier))
                            : std::nullopt,
                   button.contains(mouse),
                   button.contains(mouse) && ctx.window.mouseDown(MouseButton::Left));
    TitanForgeBatch batch;
    if (permanent && canForge) {
        const auto owned = forgeInputOwned(profile, stagedPetal_);
        const auto held = std::min(profile.stackCount(stagedPetal_, outputTier),
                                   static_cast<std::uint32_t>(kMaxStackCount));
        batch = titanForgeBatch(static_cast<int>(owned), kMaxStackCount - static_cast<int>(held),
                                profile.titanForgeCount(stagedPetal_), content().petal(stagedPetal_).id);
    }
    if (hyperBatch && canForge) {
        const auto held = std::min(profile.stackCount(stagedPetal_, outputTier),
                                   static_cast<std::uint32_t>(kMaxStackCount));
        batch.quantity = std::min<int>(profile.stackCount(stagedPetal_, inputTier) / kPermanentHyperCost,
                                       kMaxStackCount - held);
        if (confirmBatch_ && (batch.quantity != confirmedBatchLimit_ ||
                              confirmedBatchIndex_ != stagedPetal_)) confirmBatch_ = confirmForge_ = false;
        if (confirmBatch_) batch.quantity = batchWanted_;
        batch.cost = batch.quantity * kPermanentHyperCost;
    }
    const bool canBatch = batch.quantity > 1;
    constexpr double allWidth = 230.0;
    const Rect allButton{card.button.x + (card.button.w - allWidth) * 0.5,
                         button.bottom() + 8.0, allWidth, button.h};
    const auto excludedFromBulk = [&](std::uint16_t index) {
        const auto& ids = ctx.settings.craftBlacklist;
        return std::find(ids.begin(), ids.end(), content().petal(index).id) != ids.end();
    };
    const bool canForgeAll = (permanent || permanentHyper_) && phase_ == Phase::Idle &&
        std::any_of(profile.inventory.begin(), profile.inventory.end(), [&](const auto& stack) {
            if (stack.rarity != inputTier || !knownPetal(stack.petalIndex) ||
                !canUse(stack.petalIndex) || excludedFromBulk(stack.petalIndex)) return false;
            if (permanentHyper_ && content().petal(stack.petalIndex).id == "fragment") return false;
            return stack.count >= static_cast<std::uint32_t>(costOf(stack.petalIndex)) &&
                profile.stackCount(stack.petalIndex, outputTier) <
                    static_cast<std::uint32_t>(kMaxStackCount);
        });
    if (permanent || hyperBatch) {
        drawSlotButton(canvas, batchButton, confirmBatch_ && canBatch ? "确认批量" : hyperBatch ? "单种批量" : "批量兑换",
                       canBatch ? std::optional<std::uint32_t>(rarityColor(outputTier)) : std::nullopt,
                       batchButton.contains(mouse),
                       batchButton.contains(mouse) && ctx.window.mouseDown(MouseButton::Left));
    }
    // While editing one type, the bulk action is neither drawn nor clickable.
    const bool choosingCount = hyperBatch && confirmBatch_ && canBatch;
    if (choosingCount) {
        const char* labels[] = {"-10", "-1", "+1", "+10", "最大"};
        for (int i = 0; i < 5; ++i) {
            const Rect adjust{allButton.x + i * 47.0, allButton.y, 42.0, allButton.h};
            const bool over = adjust.contains(mouse);
            drawSlotButton(canvas, adjust, labels[i], rarityColor(outputTier), over,
                           over && ctx.window.mouseDown(MouseButton::Left));
            if (over && ctx.pressed()) {
                constexpr int steps[] = {-10, -1, 1, 10, 0};
                batchWanted_ = i == 4 ? confirmedBatchLimit_
                                      : std::clamp(batchWanted_ + steps[i], 2, confirmedBatchLimit_);
                return true;
            }
        }
    } else if (permanent || permanentHyper_) {
        const bool working = phase_ == Phase::Forging && offeredPetal_ == kNoPetal;
        const char* label = permanentHyper_
            ? (confirmAll_ && canForgeAll ? "确认兑换（不含碎片）" : "一键兑换（不含碎片）")
            : (confirmAll_ && canForgeAll ? "确认锻造全部永恒" : "一键锻造全部永恒");
        drawSlotButton(canvas, allButton, working ? "正在兑换…" : label,
                       canForgeAll ? std::optional<std::uint32_t>(rarityColor(outputTier)) : std::nullopt,
                       allButton.contains(mouse), allButton.contains(mouse) && ctx.window.mouseDown(MouseButton::Left));
    }
    // A refusal stands in place of the card's lines, on the middle one, until
    // it expires.
    if (refusal_.empty() || now >= refusalUntil_) {
        refusal_.clear();
        for (std::size_t i = 0; i < kLines.size(); ++i) {
            SlotCardLayout line = card;
            line.lineY = panel.y + kFirstLineY + kLinePitch * static_cast<double>(i);
            if (i == 0 && confirmAll_ && canForgeAll) {
                if (!ctx.settings.craftBlacklist.empty())
                    drawSlotLine(canvas, line, permanentHyper_ ? "一键跳过永恒碎片和黑名单花瓣。" : "一键兑换会跳过批量合成黑名单中的花瓣。");
                else
                    drawSlotLine(canvas, line, permanentHyper_ ? "确认后将消耗可兑换的永恒花瓣，跳过碎片。"
                                                               : "确认后将消耗背包内所有可锻造的超级材料。");
                continue;
            }
            if ((permanent || permanentHyper_) && i == 0 && !allForgeSummary_.empty()) {
                line.line2Y = line.lineY;
                drawSlotLine(canvas, line, allForgeSummary_, std::nullopt, true);
                continue;
            }
            if (apexHammer_) {
                constexpr std::array<const char*, 3> rules = {
                    "5 个未装备的 Apex 碎片 → 1 把 Apex 雷神之锤",
                    "Apex 碎片：普通合成 5 个永久超凡碎片（2.5%），或海洋神使 120 个必换 1 个",
                    "锤无到期时间。首保15小时，逐次减至1小时；被夺返4个Apex碎片。"
                };
                drawSlotLine(canvas, line, rules[i]);
                continue;
            }
            if (permanentHyper_) {
                constexpr std::array<const char*, 3> rules = {
                    "30 个未装备的同种永恒 → 1 个永久超凡",
                    "选中碎片可单独批量兑换，两种雷神锤不参与",
                    "数值与技能等同超凡，永久归属"
                };
                drawSlotLine(canvas, line, rules[i]);
                continue;
            }
            if(!hyper_ && i==0 && knownPetal(stagedPetal_) && content().petal(stagedPetal_).id=="fragment"){drawSlotLine(canvas,line,eternalFragment_?"15个超级碎片 → 1个永久永恒碎片":"15个超级碎片 → 1把永恒限时锤（1小时）");continue;}
            if (hyper_ && i == 0 && knownPetal(stagedPetal_)) {
                const auto& id = content().petal(stagedPetal_).id;
                if (const auto* technique = hyperTechniqueInfo(id, outputTier)) {
                    line.line2Y = line.lineY;
                    drawSlotLine(canvas, line, language() == Language::Zh ? technique->chinese
                                                                          : technique->english,
                                 rarityColor(outputTier), true);
                    continue;
                }
            }
            drawSlotLine(canvas, line, hyper_?std::array<const char*,3>{"超凡锤需10个永恒碎片；限时锤不能参与争夺。","争夺超凡上限为5份，背包、装备与两处泰坦登记均计入。","首保15小时，每次争夺减1小时，最低1小时。"}[i]:!eternalFragment_?std::array<const char*,3>{"15个超级碎片 → 1把永恒限时锤（1小时）","限时锤不能用于超凡争夺，不返还碎片。","可持有多把，每把独立计时1小时，离线计时。"}[i]:kLines[i]);
        }
    } else {
        SlotCardLayout line = card;
        line.lineY = panel.y + kFirstLineY + kLinePitch * static_cast<double>(kLines.size() / 2);
        drawSlotLine(canvas, line, refusal_, kSlotCardRefusalInk);
    }

    if (knownPetal(stagedPetal_)) {
        SlotCardLayout line = card;
        line.lineY = (card.slotRect.bottom() + panel.y + kFirstLineY - kLinePitch * 0.5) * 0.5;
        if (confirmBatch_ && canBatch)
            drawSlotLine(canvas, line, std::to_string(batch.cost) + (hyperBatch ? " 同种永恒 → " : " 个超级 → ") +
                         std::to_string(batch.quantity) + (hyperBatch ? " 永久超凡" : " 个永久永恒"));
        else {
            const auto hours = contested && holder ? ctx.net.nextProtectionHours(quoteIndex(stagedPetal_)) : 0;
            const std::string material = apexHammer_ ? " 个 Apex 碎片" : eternalInput ? " 个同种永恒" : " 个同种超级";
            drawSlotLine(canvas, line, "本次消耗：" + std::to_string(costOf(stagedPetal_)) + material +
                         "，成功率100%" + (hours ? "，争夺后保护 " + std::to_string(hours) + " 小时" : ""));
        }
    }

    if (contested && knownPetal(stagedPetal_)) {
        if (now - askedAt_ > 1) {
            ctx.net.requestTitanHolder(quoteIndex(stagedPetal_));
            askedAt_ = now;
        }
        SlotCardLayout line = card;
        line.lineY = panel.y + 113;
        const auto held = ctx.net.hyperHoldings();
        const auto wait = ctx.net.hyperProtectionLeft(quoteIndex(stagedPetal_));
        if (!holder) {
            drawSlotLine(canvas, line, "正在查询泰坦…请站在泰坦附近。");
        } else if (held >= kMaxHyperHoldings) {
            drawSlotLine(canvas, line, "争夺超凡已持有 " + std::to_string(held) + "/" +
                         std::to_string(kMaxHyperHoldings) + "，已达上限。", kSlotCardRefusalInk);
        } else if (*holder == profile.username) {
            drawSlotLine(canvas, line, apexHammer_ ? "你已经持有这位泰坦的 Apex 雷神之锤。" : "你已经持有这位泰坦的该超凡。", kSlotCardRefusalInk);
        } else {
            drawSlotLine(canvas, line, std::string("持有者：") + (holder->empty() ? "暂无" : *holder) +
                         "  保护剩余：" + std::to_string(static_cast<int>(std::ceil(wait / 60000))) +
                         "分钟  已持有 " + std::to_string(held) + "/" + std::to_string(kMaxHyperHoldings));
        }
    }

    // --- the grid ----------------------------------------------------------
    // Restrict dedicated hammer recipes before scrolling and hit testing.
    std::optional<std::uint16_t> only;
    if (apexHammer_ || (!eternalInput && !eternalFragment_)) only = content().petalIndex("fragment");
    const std::optional<SlotTierGrid::Pick> hovered = grid_.render(
        ctx, card, kTitanSkin, inputTier, kColumns, kGridTop,
        [&](std::uint16_t petalIndex, std::uint32_t owned) {
            SlotCell cell;
            cell.count = owned;
            if (petalIndex == stagedPetal_) {
                const std::uint32_t staged = static_cast<std::uint32_t>(costOf(stagedPetal_));
                cell.count = owned > staged ? owned - staged : 0;
            }
            cell.greyed = cell.count < static_cast<std::uint32_t>(costOf(petalIndex)) ||
                          !canUse(petalIndex);
            // A lone petal carries no badge, as in the inventory.
            if (cell.count > 1) cell.badge = "x" + stackCountText(cell.count);
            return cell;
        }, search_, false, only);

    // Tiles on their way out go over everything but the words.
    motion_.drawVanishing(canvas, ctx.sprites, dtMs);

    // --- input -------------------------------------------------------------
    // On press, as the forge, the oracle and the trader answer.
    const bool rightPressed = panel.contains(mouse) && ctx.window.mousePressed(MouseButton::Right);
    if (phase_ == Phase::Idle && rightPressed) {
        confirmForge_ = confirmBatch_ = confirmAll_ = false;
        stagedPetal_ = kNoPetal;
        askedPetal_ = kNoPetal;
        return true;
    }
    if (!ctx.pressed() && !rightPressed) return true;
    if (card.close.contains(mouse) && ctx.pressed()) return false;

    // The universal sits there until it is dismissed, and the press that
    // dismisses it does nothing else.
    if (phase_ == Phase::Result && panel.contains(mouse)) {
        phase_ = Phase::Idle;
        resultPetal_ = kNoPetal;
        return true;
    }

    if (!choosingCount && (permanent || permanentHyper_) && allButton.contains(mouse) && ctx.pressed()) {
        if (canForgeAll) {
            if (confirmAll_) {
                phase_ = Phase::Forging;
                phaseStarted_ = now;
                offeredPetal_ = kNoPetal;
                resultPending_ = false;
                allForgeSummary_.clear();
                refusal_.clear();
                std::vector<std::uint16_t> excluded;
                for (const auto& id : ctx.settings.craftBlacklist) {
                    const auto index = content().petalIndex(id);
                    if (knownPetal(index) && std::find(excluded.begin(), excluded.end(), index) == excluded.end())
                        excluded.push_back(index);
                }
                ctx.net.requestTitanForgeAll(excluded, permanentHyper_);
            }
            confirmAll_ = !confirmAll_;
            confirmForge_ = false;
            confirmBatch_ = false;
        }
        return true;
    }
    confirmAll_ = false;
    const bool batchPressed = (permanent || hyperBatch) && batchButton.contains(mouse);
    if (button.contains(mouse) || batchPressed) {
        if (batchPressed ? canBatch : canForge) {
            const bool confirmed = confirmForge_ && confirmBatch_ == batchPressed;
            confirmForge_ = !confirmed;
            confirmBatch_ = !confirmed && batchPressed;
            if (!confirmed && hyperBatch && batchPressed) {
                confirmedBatchLimit_ = batch.quantity;
                confirmedBatchIndex_ = stagedPetal_;
                batchWanted_ = batch.quantity;
            }
            if (!confirmed) return true;
            phase_ = Phase::Forging;
            phaseStarted_ = now;
            offeredPetal_ = stagedPetal_;
            offeredCost_ = batchPressed ? batch.cost : costOf(stagedPetal_);
            resultPending_ = false;
            refusal_.clear();
            if (apexHammer_) ctx.net.requestApexHammerForge(stagedPetal_);
            else if (hyperBatch && batchPressed) ctx.net.requestPermanentHyperBatch(stagedPetal_, batch.quantity);
            else if (permanentHyper_) ctx.net.requestPermanentHyperForge(stagedPetal_);
            else ctx.net.requestTitanForge(stagedPetal_, hyper_, eternalFragment_, batchPressed);
            // Handed over: the ring draws the offer from here, and a refusal
            // is what puts it back.
            stagedPetal_ = kNoPetal;
        }
        return true;
    }

    if (phase_ == Phase::Idle && card.slotRect.contains(mouse)) {
        stagedPetal_ = kNoPetal;
        askedPetal_ = kNoPetal;
        return true;
    }

    if (hovered && phase_ == Phase::Idle && ctx.pressed()) {
        // Whatever is picked, the titan is asked afresh who it forged it for:
        // somebody may have forged it since it was last asked.
        askedPetal_ = hovered->petalIndex;
        askedAt_ = -1.0;
        ctx.net.forgetTitanHolder(quoteIndex(askedPetal_));
        // Explain a disabled stack; colour alone cannot explain a recipe.
        // Any other one REPLACES the ring -- one forge takes five of one petal.
        if (!hovered->greyed) {
            confirmForge_ = false;
            confirmBatch_ = false;
            stagedPetal_ = hovered->petalIndex;
            refusal_.clear();
        } else {
            const auto& id=content().petal(hovered->petalIndex).id;
            refusal_=apexHammer_?"需要5个未装备的Apex碎片。":permanentHyper_?"需要 30 个未装备的同种永恒花瓣。雷神之锤和限时锤不参与兑换。":
                hyper_&&(id=="timed_mjolnir"||id=="mjolnir")?"超凡锤子需10个永恒碎片，限时锤不能参与争夺。":
                hyper_ ? "材料不足或不可锻造；超凡需5个未装备的同种永恒。" :
                "材料不足或不可锻造。";
            refusalUntil_=now+kRefusalSeconds;
        }
    }
    return true;
}

} // namespace flix

// Account rankings.
//
// Ranked over accounts rather than over who happens to be online, so the board
// is a record of progress and not a snapshot of the lobby. The server answers
// on request; the panel asks once when it opens and again only when told to.

#include "shared/game/wave.h"
#include "shared/game/achievements.h"
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <string>

#include "client/ui/content_i18n.h"
#include "client/ui/i18n.h"
#include "client/ui/menu_theme.h"
#include "client/ui/menus.h"
#include "client/ui/text.h"

namespace flix {

using namespace flix::ui;

std::string medalListTitle(int i, bool done, bool zh) {
    const auto& medal = kAchievements[i];
    if (medal.secret && !done) return zh ? "隐藏成就" : "Hidden medal";
    const std::string title = zh ? medalNames[i] : medal.name;
    if (!medal.secret) return title;
    return (zh ? "【隐藏】" : "[Hidden] ") + title;
}

namespace {

/// The card is a fixed 500x500 pinned under the top icon row, and every metric
/// here is measured off it rather than off the window.
constexpr double kHeaderHeight = 90.0;   ///< chrome above the scrolling body
constexpr double kRowHeight = 40.0;
constexpr double kColumnHeader = 30.0;
constexpr double kScrollbarWidth = 10.0;
/// ui::scrollbar measures its viewport as the track plus this: the track stops
/// this much short of the bottom of the span the board scrolls through.
constexpr double kTrackBottomInset = 5.0;
/// A thumb drag maps the pointer over the card height less this, which is the
/// two insets the track sits between rather than the track's own length.
constexpr double kThumbTravelInset = 45.0;
/// A wheel notch carries no pixel count of its own here, but the browser panel
/// scrolls by the wheel event's raw delta -- ~100px a notch in Chrome -- so
/// the distance is spelled out to land on the same place.
constexpr double kWheelStep = 100.0;

/// Gold, silver, bronze. The only three rows that get a colour, because a
/// board where every row is coloured has no podium.
std::uint32_t rankColor(int rank) {
    switch (rank) {
        case 1: return 0xFFD700u;
        case 2: return 0xC0C0C0u;
        case 3: return 0xCD7F32u;
        default: return 0xFFFFFFu;
    }
}

/// The board's own number format: tenths of a K or an M, and nothing above.
/// `abbreviate` is nearly this but erases a trailing ".0" and has B and T
/// tiers, so the same total would read differently here than it did in the
/// browser.
std::string formatHours(double seconds) {
    const auto total = static_cast<std::uint64_t>(seconds / 60);
    return std::to_string(total / 60) + "h " + (total % 60 < 10 ? "0" : "") + std::to_string(total % 60) + "m";
}

std::string formatXp(double xp) {
    char buffer[32];
    if (xp >= 1e12) std::snprintf(buffer, sizeof buffer, "%.2fT", xp / 1e12);
    else if (xp >= 1e9) std::snprintf(buffer, sizeof buffer, "%.2fB", xp / 1e9);
    else if (xp >= 1e6) std::snprintf(buffer, sizeof buffer, "%.1fM", xp / 1e6);
    else if (xp >= 1e3) std::snprintf(buffer, sizeof buffer, "%.1fK", xp / 1e3);
    else std::snprintf(buffer, sizeof buffer, "%.0f", xp);
    return buffer;
}

double practiceRowHeight(const PracticeBoardRow& row) {
    return kRowHeight + 18.0 * ((row.loadout.size() + 1) / 2) +
        (row.breakdown.empty() ? 22.0 : 105.0 + 20.0 * row.breakdown.size());
}

std::string practiceDate(double millis) {
    if (millis <= 0.0) return {};
    const auto seconds = static_cast<std::time_t>(millis / 1000.0);
    const auto* utc = std::gmtime(&seconds);
    char buffer[28]{};
    if (utc) std::strftime(buffer, sizeof buffer, "%Y-%m-%d %H:%M UTC", utc);
    return buffer;
}

struct BarDrag {
    bool active = false;
    double anchorY = 0;
    double anchorScroll = 0;
};

BarDrag& barDrag() {
    static BarDrag drag;
    return drag;
}

} // namespace

double LeaderboardPanel::preferredWidth() { return 500.0; }

void LeaderboardPanel::reset() {
    scroll_ = {};
    requested_ = false;
    hyper_ = false;
    playtime_ = false;
    damage_ = false;
    chartRecord_ = 0;
    chartPlayer_.clear();
    chartSource_ = 0;
    pendingDeleteRecord_ = 0;
    pendingDeleteUntil_ = 0;
    barDrag() = {};
}

bool LeaderboardPanel::render(MenuContext& ctx) {
    Canvas& canvas = ctx.canvas;
    const Rect panel = ctx.bounds;
    const Vec2 mouse = ctx.mouse();

    // Asked for on the way in rather than every frame: the server walks its
    // whole account table to answer, and the board does not move that fast.
    if (!requested_) {
        requested_ = true;
        ctx.net.requestLeaderboard(ctx.settings.showAdminsOnLeaderboard);
    }

    const std::vector<LeaderboardRow>& rows = playtime_ ? ctx.net.playtimeLeaderboard() : ctx.net.leaderboard();
    const auto& holdings = ctx.net.hyperBoard();
    const bool legacyHoldings = !holdings.empty() && !holdings.front().petal.empty();
    const bool showLegacyHoldings = hyper_ && legacyHoldings;
    const auto& practice = ctx.net.practiceBoard();
    const bool pending = damage_ ? practice.pending : ctx.net.leaderboardPending();
    const std::size_t rowCount = hyper_ ? holdings.size() : rows.size();
    const Rect xpTab{panel.x+12, panel.y+50, 60, 28};
    const Rect hyperTab{panel.x+77, panel.y+50, 100, 28};
    const Rect timeTab{panel.x+182, panel.y+50, 105, 28};
    const Rect damageTab{panel.x+294, panel.y+50, 83, 28};
    const Rect prevPage{panel.right()-99, panel.y+50, 26, 28};
    const Rect nextPage{panel.right()-39, panel.y+50, 26, 28};
    const Rect startTrial{panel.right()-113, panel.y+50, 100, 28};

    const Rect closeRect = closeButtonRect(panel);
    const Rect refreshRect{panel.right() - 140.0, panel.y + 10.0, 80.0, 30.0};
    // Inside the card's border on three sides, so neither the rows nor the
    // track ever paint over the frame.
    const double bodyTop = kHeaderHeight + (damage_ ? 0.0 : 28.0);
    const Rect view{panel.x + kMenuBorder, panel.y + bodyTop, panel.w - kMenuBorder * 2,
                    std::max(0.0, panel.h - bodyTop - kMenuBorder)};
    const Rect bar{view.right() - kScrollbarWidth, view.y, kScrollbarWidth, view.h};

    // An empty board still reserves a row's worth of height, which is what
    // keeps its one line of prose from being the only thing that can scroll.
    scroll_.contentHeight = rowCount == 0 && !pending
                                ? kRowHeight
                                : kColumnHeader + static_cast<double>(rowCount) * kRowHeight;
    if (damage_) {
        scroll_.contentHeight = 2 * kColumnHeader;
        for (const auto& row : practice.own) scroll_.contentHeight += practiceRowHeight(row);
        for (const auto& row : practice.published) scroll_.contentHeight += practiceRowHeight(row);
        if (practice.published.empty()) scroll_.contentHeight += kRowHeight;
    }
    // Clamped against the viewport ui::scrollbar measures, not against the
    // clipped view, so the thumb lands on the end of its track exactly when
    // the board does; at the end of a long board that last 5px of content
    // sits under the card's border.
    scroll_.viewHeight = view.h + kTrackBottomInset;
    const bool scrollable = scroll_.contentHeight > scroll_.viewHeight;

    // Positive wheel delta means up: move toward the first row.
    if (panel.contains(mouse)) scroll_.offset -= ctx.wheel() * kWheelStep;
    // A finger is not inverted: the board follows it. Everything but the
    // track, which a finger drags the other way.
    scroll_.offset -=
        touchScroll(ctx.window, Rect{view.x, view.y, bar.x - view.x, view.h}, scrollable);

    // Press, not release: the browser panel acts on mousedown, and a press
    // that reaches the track is one the two buttons did not take.
    BarDrag& drag = barDrag();
    bool closing = false;
    if (ctx.pressed()) {
        if (closeRect.contains(mouse)) {
            closing = true;
        } else if (xpTab.contains(mouse) || hyperTab.contains(mouse) ||
                   timeTab.contains(mouse) || damageTab.contains(mouse)) {
            playtime_ = timeTab.contains(mouse);
            hyper_ = hyperTab.contains(mouse);
            damage_ = damageTab.contains(mouse);
            scroll_.offset = 0;
            drag.active = false;
            if (damage_) ctx.net.requestPracticeBoard(ctx.settings.showAdminsOnLeaderboard);
            else ctx.net.requestLeaderboard(ctx.settings.showAdminsOnLeaderboard);
            return true;
        } else if (hyper_ && !pending && (prevPage.contains(mouse) || nextPage.contains(mouse))) {
            const auto offset = ctx.net.hyperHoldingsOffset();
            if (prevPage.contains(mouse) && offset > 0)
                ctx.net.requestLeaderboard(ctx.settings.showAdminsOnLeaderboard, offset-kHyperBoardPageSize);
            if (nextPage.contains(mouse) && offset+kHyperBoardPageSize<ctx.net.hyperHoldingsTotal())
                ctx.net.requestLeaderboard(ctx.settings.showAdminsOnLeaderboard, offset+kHyperBoardPageSize);
            scroll_.offset = 0;
        } else if (damage_ && !pending && startTrial.contains(mouse)) {
            ctx.net.requestPracticeBoard(ctx.settings.showAdminsOnLeaderboard, net::PracticeBoardAction::Start);
        } else if (refreshRect.contains(mouse)) {
            if (damage_) ctx.net.requestPracticeBoard(ctx.settings.showAdminsOnLeaderboard);
            else ctx.net.requestLeaderboard(ctx.settings.showAdminsOnLeaderboard,
                hyper_ ? ctx.net.hyperHoldingsOffset() : 0);
        } else if (scrollable && bar.contains(mouse)) {
            drag.active = true;
            drag.anchorY = mouse.y;
            drag.anchorScroll = scroll_.offset;
        }
    }
    if (!ctx.window.mouseDown(MouseButton::Left)) drag.active = false;
    if (drag.active) {
        // Anywhere in the track column starts the drag and the content follows
        // the pointer from there; the thumb is never snapped under the cursor.
        const double ratio = (mouse.y - drag.anchorY) / (panel.h - kThumbTravelInset);
        scroll_.offset = drag.anchorScroll + ratio * scroll_.maxOffset();
    }
    scroll_.offset = clamp(scroll_.offset, 0.0, scroll_.maxOffset());

    if (closing) return false;

    panelCard(canvas, panel, kLeaderboardSkin);

    panelHeading(canvas, panel, menuTitle(MenuId::Leaderboard));

    // The count of every account the server holds, beside the title. It comes
    // with the board rather than being derived from it: the board is the top
    // 50 and this is the whole table. The active-today half only ever arrives
    // for an admin, which is how the browser's payload omits the field.
    if (ctx.net.totalAccounts() > 0) {
        TextStyle stats;
        stats.size = 13.0;
        stats.baseline = Baseline::Top;
        stats.strokeWidth = 0.0;
        std::string line = std::to_string(ctx.net.totalAccounts()) + " accounts";
        if (ctx.net.dailyActiveUsers() > 0) {
            // U+00B7, a middle dot, not a hyphen.
            line += " · " + std::to_string(ctx.net.dailyActiveUsers()) + " active today";
        }
        textAtAlpha(canvas, line, panel.x + 160.0, panel.y + 25.0, stats, 0.7);
    }

    pillButton(canvas, refreshRect, tipRefresh(), kLeaderboardSkin.border);
    panelClose(canvas, closeRect, closeRect.contains(mouse));
    pillButton(canvas, xpTab, trEnZh("Levels", "等级榜"), !hyper_ && !playtime_ && !damage_ ? 0x85530Cu : kLeaderboardSkin.border);
    pillButton(canvas, hyperTab, legacyHoldings ? trEnZh("Apex", "超凡持有") : trEnZh("Total Unique", "Unique 总数"), hyper_ ? 0x85530Cu : kLeaderboardSkin.border);
    pillButton(canvas, timeTab, trEnZh("Playtime", "有效游玩时间"), playtime_ ? 0x85530Cu : kLeaderboardSkin.border);
    pillButton(canvas, damageTab, trEnZh("Damage", "伤害统计"), damage_ ? 0x85530Cu : kLeaderboardSkin.border);
    if (!damage_) {
        const auto rank = ctx.net.ownLeaderboardRank(playtime_, hyper_);
        const std::string status = pending ? trEnZh("Loading", "查询中") : rank ? trEnZh("Rank ", "第 ") + std::to_string(rank) + trEnZh("", " 名") : trEnZh("Unranked", "未上榜");
        TextStyle info;
        info.size = 15;
        text(canvas, trEnZh("My rank: ", "我的排行  ") + status, panel.x + 15.0, panel.y + 103.0, info);
    }
    if (hyper_) {
        const auto pages = std::max(1u, (ctx.net.hyperHoldingsTotal()+kHyperBoardPageSize-1)/kHyperBoardPageSize);
        TextStyle info; info.size=12; info.strokeWidth=0;
        text(canvas, std::to_string(ctx.net.hyperHoldingsOffset()/kHyperBoardPageSize+1)+" / "+std::to_string(pages),
            panel.right()-70, panel.y+64, info);
        pillButton(canvas, prevPage, "<", kLeaderboardSkin.border);
        pillButton(canvas, nextPage, ">", kLeaderboardSkin.border);
    }

    if (damage_) pillButton(canvas, startTrial, trEnZh("10s test", "10 秒测试"), kLeaderboardSkin.border);

    canvas.save();
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(view.x), static_cast<float>(view.y),
                     static_cast<float>(view.w), static_cast<float>(view.h), 8.0f);
    canvas.clip();

    double y = view.y - scroll_.offset;

    if (damage_) {
        TextStyle label;
        label.size = 14.0;
        label.baseline = Baseline::Middle;
        const double left = panel.x + 18.0;
        const double right = panel.right() - 28.0;
        const auto fit = [&](const std::string& value, double maxWidth, double size) {
            return std::min(size, size * maxWidth / std::max(1.0, measure(value, size)));
        };
        const std::string header = pending ? trEnZh("Loading history…", "正在读取历史成绩…") :
            practice.ownRank == 0 ? trEnZh("My history · Test at the jungle Apex dummy", "我的历史 · 到丛林 Apex 木桩开始测试") :
            trEnZh("My history · Overall rank #", "我的历史 · 总排名 #") + std::to_string(practice.ownRank);
        text(canvas, header, left, y + 15.0, label);
        y += kColumnHeader;
        const auto draw = [&](const auto& entries, bool own) {
            for (std::size_t i = 0; i < entries.size(); ++i) {
                const auto& row = entries[i];
                const double top = y;
                y += practiceRowHeight(row);
                if (y < view.y || top > view.bottom()) continue;
                setFill(canvas, kPaper, i % 2 == 0 ? 0.15 : 0.08);
                canvas.fillRect(static_cast<float>(panel.x + 10), static_cast<float>(top),
                                static_cast<float>(panel.w - 20), static_cast<float>(y - top));
                label.align = Align::Left;
                label.fill = own ? kPaper : rankColor(static_cast<int>(i) + 1);
                const auto name = own ? (row.historical ? trEnZh("Legacy result", "旧版成绩") : (row.published ? trEnZh("Published", "已公开") : trEnZh("Private build", "私密配装"))) :
                    std::to_string(i + 1) + ". " + row.name;
                label.size = fit(name, (right - left) * 0.48, 15.0);
                text(canvas, name, left, top + 12.0, label);
                label.size = 11.0;
                label.fill = kPaper;
                textAtAlpha(canvas, practiceDate(row.atMillis), left, top + 29.0, label, 0.75);
                const Rect remove{right - 78.0, top + 7.0, 78.0, 24.0};
                const Rect share{remove.x - 80.0, top + 7.0, 72.0, 24.0};
                const double scoreRight = own ? share.x - 9.0 : right;
                label.align = Align::Right;
                label.size = 14.0;
                text(canvas, formatCompact(row.damage / net::kPracticeWindowSeconds) + " DPS",
                     scoreRight, top + 18.0, label);
                if (own) {
                    if (!row.historical) pillButton(canvas, share, row.published ? trEnZh("Unpublish", "设为私密") : trEnZh("Publish", "公开"), kLeaderboardSkin.border);
                    const bool confirm = pendingDeleteRecord_ == row.id && ctx.timeSeconds < pendingDeleteUntil_;
                    pillButton(canvas, remove, confirm ? trEnZh("Confirm", "确认删除") : trEnZh("Delete", "删除"),
                               confirm ? 0xB74A40u : kLeaderboardSkin.border);
                    if (!pending && ctx.pressed() && view.contains(mouse) && remove.contains(mouse)) {
                        if (confirm) {
                            ctx.net.requestPracticeBoard(ctx.settings.showAdminsOnLeaderboard,
                                net::PracticeBoardAction::Delete, row.id);
                            pendingDeleteRecord_ = 0;
                            if (chartPlayer_.empty() && chartRecord_ == row.id) chartRecord_ = 0;
                        } else {
                            pendingDeleteRecord_ = row.id;
                            pendingDeleteUntil_ = ctx.timeSeconds + 4.0;
                        }
                    }
                    if (!row.historical && !pending && ctx.pressed() && view.contains(mouse) && share.contains(mouse))
                        ctx.net.requestPracticeBoard(ctx.settings.showAdminsOnLeaderboard,
                            row.published ? net::PracticeBoardAction::Hide : net::PracticeBoardAction::Publish, row.id);
                }
                const double half = (right - left) * 0.5;
                label.align = Align::Left;
                for (std::size_t j = 0; j < row.loadout.size(); ++j) {
                    const auto& item = row.loadout[j];
                    const auto& petal = content().petal(content().petalIndex(item.petal));
                    const auto itemLabel = std::to_string(item.slot) + ". " + rarityTr(item.rarity) +
                        " " + petalNameTr(item.petal, petal.name.c_str());
                    label.size = fit(itemLabel, half - 9.0, 13.0);
                    text(canvas, itemLabel, left + (j % 2) * half, top + kRowHeight + 18.0 * (j / 2) + 8.0, label);
                }
                const double details = top + kRowHeight + 18.0 * ((row.loadout.size() + 1) / 2);
                label.size = 12;
                if (row.breakdown.empty()) {
                    text(canvas, trEnZh("Legacy result · No per-second data", "旧成绩 · 无逐秒明细"), left, details + 10, label);
                    continue;
                }
                std::array<double, net::kPracticeWindowSeconds> seconds{};
                const Rect wholeChart{left, details + 20 * row.breakdown.size(), right - left, 20};
                if (ctx.pressed() && view.contains(mouse) && wholeChart.contains(mouse)) {
                    chartRecord_ = 0;
                    chartSource_ = 0;
                }
                for (std::size_t j = 0; j < row.breakdown.size(); ++j) {
                    const auto& source = row.breakdown[j];
                    for (std::size_t k = 0; k < seconds.size(); ++k) seconds[k] += source.seconds[k];
                    const auto index = content().petalIndex(source.petal);
                    const auto name = source.petal.empty() ? std::string(trEnZh("Other damage", "其他伤害")) :
                        std::string(rarityTr(source.rarity)) + " " +
                        petalNameTr(source.petal, index == kInvalidIndex ? source.petal.c_str() :
                                     content().petal(index).name.c_str());
                    const double at = details + 20 * j + 10;
                    const Rect sourceRow{left, at - 10, right - left, 20};
                    const bool selected = chartRecord_ == row.id && chartPlayer_ == row.name &&
                                          chartSource_ == j + 1;
                    if (ctx.pressed() && view.contains(mouse) && sourceRow.contains(mouse)) {
                        chartRecord_ = selected ? 0 : row.id;
                        chartPlayer_ = row.name;
                        chartSource_ = selected ? 0 : j + 1;
                    }
                    label.fill = selected ? 0x7EEFC6u : kPaper;
                    label.align = Align::Left;
                    label.size = fit(name, (right - left) * 0.65, 12);
                    text(canvas, name, left, at, label);
                    char percent[32];
                    std::snprintf(percent, sizeof(percent), "%.1f%%",
                                  100 * source.total / std::max(1.0, row.damage));
                    label.align = Align::Right;
                    label.size = 12;
                    text(canvas, formatCompact(source.total) + "  " + percent, right, at, label);
                }
                const bool single = chartRecord_ == row.id && chartPlayer_ == row.name &&
                                    chartSource_ > 0 && chartSource_ <= row.breakdown.size();
                if (single) seconds = row.breakdown[chartSource_ - 1].seconds;
                label.fill = kPaper;
                const double chartTop = details + 20 * row.breakdown.size() + 12;
                const double chartBottom = chartTop + 64;
                const double peak = *std::max_element(seconds.begin(), seconds.end());
                label.align = Align::Left;
                text(canvas, std::string(single ? trEnZh("Petal DPS · Select for loadout · ", "单花瓣 DPS · 点此看全套 · ") : trEnZh("Loadout DPS · Select a petal · ", "全套 DPS · 点花瓣查看 · ")) +
                     trEnZh("Peak ", "峰值 ") + formatCompact(peak), left, chartTop, label);
                canvas.beginPath();
                for (std::size_t j = 0; j < seconds.size(); ++j) {
                    const double x = left + (right - left) * j / (seconds.size() - 1);
                    const double pointY = chartBottom - 45 * seconds[j] / peak;
                    if (j == 0) canvas.moveTo(x, pointY);
                    else canvas.lineTo(x, pointY);
                }
                setStroke(canvas, 0x7EEFC6u);
                canvas.setLineWidth(2.0f);
                canvas.stroke();
                text(canvas, "1 s", left, chartBottom + 14, label);
                label.align = Align::Right;
                text(canvas, std::to_string(net::kPracticeWindowSeconds) + " s", right, chartBottom + 14, label);
            }
        };
        draw(practice.own, true);
        label.align = Align::Left;
        label.size = 14.0;
        label.fill = kPaper;
        text(canvas, trEnZh("Public builds · Apex dummy · 10s", "公开配装榜 · Apex 木桩 10 秒"), left, y + 15.0, label);
        y += kColumnHeader;
        if (practice.published.empty() && !pending)
            text(canvas, trEnZh("No public builds yet.", "还没有玩家公开配装。"), left, y + 15.0, label);
        draw(practice.published, false);
    } else if (rowCount == 0) {
        TextStyle empty;
        empty.size = 14.0;
        empty.align = Align::Centre;
        empty.baseline = Baseline::Top;
        empty.strokeWidth = 0.0;
        textAtAlpha(canvas, pending ? trEnZh("Loading…", "加载中…") : (hyper_ ? trEnZh("No Unique petals yet", "暂无 Unique 持有记录") : trEnZh("No accounts yet", "暂无账号")),
                    panel.x + panel.w * 0.5, y + 20.0, empty, 0.7);
    } else {
        const double rankX = panel.x + 15.0;
        const double nameX = panel.x + 60.0;
        const double levelX = panel.right() - 170.0;
        const double xpX = panel.right() - 30.0;

        TextStyle header;
        header.size = 14.0;
        header.baseline = Baseline::Top;
        header.strokeWidth = 0.0;
        textAtAlpha(canvas, showLegacyHoldings ? trEnZh("Total H", "总H") : "#", rankX, y + 8.0, header, 0.8);
        textAtAlpha(canvas, trEnZh("Player", "玩家"), nameX, y + 8.0, header, 0.8);
        textAtAlpha(canvas, showLegacyHoldings ? trEnZh("Petal", "花瓣") : (hyper_ || playtime_ ? "" : trEnZh("Level", "等级")), levelX, y + 8.0, header, 0.8);
        header.align = Align::Right;
        textAtAlpha(canvas, hyper_ ? (showLegacyHoldings ? trEnZh("Count", "数量") : trEnZh("Total Unique", "Unique 总数")) : (playtime_ ? trEnZh("Active hours", "活跃小时") : "XP"), xpX, y + 8.0, header, 0.8);
        y += kColumnHeader;

        for (std::size_t i = 0; i < rowCount; ++i) {
            const Rect row{panel.x + 10.0, y, panel.w - 20.0, kRowHeight};
            y += kRowHeight;
            if (row.bottom() < view.y || row.y > view.bottom()) continue;

            // Alternating bands. Both are white at low alpha rather than one
            // being the panel colour, so the stripe survives any panel hue.
            setFill(canvas, kPaper, (i % 2 == 0) ? 0.15 : 0.08);
            canvas.fillRect(static_cast<float>(row.x), static_cast<float>(row.y),
                            static_cast<float>(row.w), static_cast<float>(row.h));

            const auto rank = i + 1 + (hyper_ ? ctx.net.hyperHoldingsOffset() : 0);
            const double middle = row.y + kRowHeight * 0.5;
            if (rank<=3 && !showLegacyHoldings) {
                const auto medal=rankColor(static_cast<int>(rank));
                setFill(canvas,medal,0.16);
                canvas.fillRect(row.x,row.y,row.w,row.h);
                setFill(canvas,medal);
                canvas.fillRect(row.x,row.y,4,row.h);
            }

            TextStyle cell;
            cell.size = 16.0;
            cell.fill = rankColor(static_cast<int>(std::min<std::size_t>(rank, 4)));
            text(canvas, std::to_string(showLegacyHoldings ? holdings[i].ownerTotal : rank), rankX, middle, cell);

            cell.size = 14.0;
            const auto& name = hyper_ ? holdings[i].name : rows[i].name;
            cell.size = std::min(14.0, 14.0 * (levelX-nameX-12) / std::max(1.0, measure(name,14.0)));
            text(canvas, name, nameX, middle, cell);

            // The level travels with the row; the panel does not re-derive it
            // from XP with a curve that could drift from the server's.
            cell.fill = kPaper;
            const auto label = showLegacyHoldings ? petalNameTr(holdings[i].petal, holdings[i].petal.c_str()) : (hyper_ || playtime_ ? std::string() : std::to_string(rows[i].level));
            cell.size = std::min(14.0, 14.0 * (xpX-levelX-35) / std::max(1.0, measure(label,14.0)));
            text(canvas, label, levelX, middle, cell);

            cell.align = Align::Right;
            cell.size = 13.0;
            const auto hours = playtime_ ? formatHours(rows[i].totalXp) : std::string();
            textAtAlpha(canvas, hyper_ ? std::to_string(holdings[i].count) : (playtime_ ? hours : formatXp(rows[i].totalXp)), xpX, middle, cell, 0.8);
        }
    }
    canvas.restore();

    if (scrollable) {
        scrollbar(canvas, view, scroll_.contentHeight, scroll_.offset, kLeaderboardSkin.accent,
                  kScrollbarWidth);
    }
    return true;
}

bool MedalPanel::render(MenuContext& ctx) {
    auto& c = ctx.canvas;
    const Rect r = ctx.bounds;
    const auto close = closeButtonRect(r);
    if (ctx.pressed() && ctx.over(close)) return false;
    constexpr PanelSkin skin{0x218F81u, 0x16695Fu, 0x10554Fu};
    panelCard(c, r, skin);
    panelHeading(c, r, menuTitle(MenuId::Medals));
    panelClose(c, close, ctx.over(close));
    const double x = r.x + 14, w = r.w - 28, y = r.y;
    const auto& state = ctx.net.collection;
    const bool zh = language() == Language::Zh;
    auto label = [&](std::string s, double left, double mid, double maxWidth,
                     double size = 15, unsigned colour = 0xFFFFFFu) {
        TextStyle t;
        t.fill = colour;
        t.size = std::min(size, size * maxWidth / std::max(1., measure(s, size)));
        t.align = Align::Left;
        t.baseline = Baseline::Middle;
        text(c, s, left, mid, t);
    };
    auto action = [&](Rect b, const std::string& s, bool active, unsigned colour) {
        pillButton(c, b, s, active ? colour : 0x567470u);
        return active && ctx.clicked(b);
    };
    auto send = [&](const std::string& cmd) {
        if (ctx.timeSeconds >= nextAction_ && ctx.net.haveSession()) {
            ctx.net.sendChat(cmd);
            nextAction_ = ctx.timeSeconds + .45;
        }
    };
    if (!requested_ && ctx.net.haveSession()) {
        send("/collection");
        requested_ = true;
    }
    const double half = (w-8)*.5;
    if (action({x,y+46,half,34},trEnZh("Medals","成就名牌"),true,
               hunting_ ? skin.border : 0xD49329u)) hunting_ = false;
    if (action({x+half+8,y+46,half,34},trEnZh("Hunt shop","狩猎商店"),true,
               hunting_ ? 0xD49329u : skin.border)) hunting_ = true;
    if (action({x+w-80,y+88,80,27},hunting_ && !state.rewards.empty()
                   ? trEnZh("Rates","查看概率") : trEnZh("Refresh","刷新"),
               ctx.timeSeconds>=nextAction_,skin.accent)) {
        if (hunting_ && !state.rewards.empty()) ctx.net.collection.rewards.clear();
        else send("/collection");
    }
    if (!state.ready) {
        label(trEnZh("No progress yet. Refresh in the lobby.","暂无进度，请在大厅刷新。"),x,y+102,w-84);
        return true;
    }
    if (hunting_) {
        label(trEnZh("Hunt coins   ","狩猎币   ")+std::to_string(state.coins),x,y+102,w-86,19,0xFFE289u);
        const double h=(r.h-136)/8.;
        const auto num=[](int n){return std::to_string(n);};
        const auto line=[&](int row,const std::string& value,unsigned ink=0xFFFFFFu) {
            label(value,x+8,y+121+(row+.5)*h,w-16,15,ink);
        };
        fillQuadRound(c,{x,y+120,w,h*2},8,skin.border);
        line(0,std::string(trEnZh("Wild coins today ","今日野外获币 "))+num(state.earned)+
            trEnZh("/100 · 00:00 UTC+8, balance kept","/100 · 北京零点重置，余额保留"));
        line(1,state.ceiling>=8 ? trEnZh("Guaranteed Super or better","每抽必得超级或以上") : state.ceiling==7 ? std::string(trEnZh("Super or better within ","超级及以上保底还剩 "))+
            num(kHuntPity-state.misses)+trEnZh(" draws"," 抽") :
            trEnZh("Super collection unlocks pity","持有超级花瓣后开启 30 抽保底"),0xFFE289u);
        if (!state.rewards.empty()) {
            for (int i=0;i<int(state.rewards.size());++i) {
                const auto& prize=state.rewards[i];
                const auto& petal=content().petal(prize.petal);
                const double left=x+4+(i%2)*(w*.5),mid=y+121+(2.5+i/2)*h;
                const auto ink=rarityColor(prize.tier);
                fillQuadRound(c,{left,mid-4,8,8},3,ink);
                label(std::string(rarityTr(prize.tier))+" "+petalNameTr(petal.id,petal.name.c_str()),
                      left+12,mid,w*.5-21,15,ink);
            }
        } else {
            line(2,trEnZh("Eternal +1    Hyper +4    Apex +10","永恒 +1    超凡 +4    Apex +10"));
            line(3,trEnZh("Boss contribution 1.5% earns 10 extra","世界讨伐贡献达 1.5% 额外获得 10 币"));
            line(4,state.ceiling>=8 ? trEnZh("Eternal pool · up to Apex","永恒及以上奖池 · 最高 Apex")
                : trEnZh("Pool follows owned petals","按当前持有最高花瓣品质分档"));
            const auto weights=huntWeights(state.ceiling);
            std::string odds[2];
            int n=0;
            for (int i=0;i<kRarityCount;++i) if (weights[i]) {
                const int v=weights[i];
                odds[n++/(state.ceiling>=8 ? 2 : 3)]+=std::string(rarityTr(static_cast<Rarity>(i)))+" "+num(v/10)+
                    (v%10?"."+num(v%10):"")+"%   ";
            }
            line(5,odds[0]); line(6,odds[1]);
        }
        const double bh=std::min(40.,h), by=y+r.h-bh-12;
        const bool ready=ctx.timeSeconds>=nextAction_;
        if (action({x,by,half,bh},trEnZh("Draw · 5","单抽 · 5 币"),state.coins>=5 && ready,0xD49329u))
            send("/hunt roll");
        if (action({x+half+8,by,half,bh},trEnZh("Draw 10 · 50","十连 · 50 币"),state.coins>=50 && ready,0xD49329u))
            send("/hunt ten");
        return true;
    }
    const int rows = std::clamp(int((r.h-170)/62), 1, 5);
    const int pages = (kAchievementCount+rows-1)/rows;
    page_ = std::clamp(page_, 0, pages-1);
    const int completed = std::count(state.unlocked.begin(),state.unlocked.begin()+kAchievementCount,true);
    label(trEnZh("Unlocked  ","已解锁  ")+std::to_string(completed)+" / "+std::to_string(kAchievementCount),
          x,y+102,w-88,16,0xFFE289u);
    const double step = (r.h-170)/rows;
    for (int j=0;j<rows && page_*rows+j<kAchievementCount;++j) {
        const int i=page_*rows+j;
        const auto& a=kAchievements[i];
        const bool done=state.unlocked[i], worn=state.style==i+1, secret=a.secret && !done;
        const double top=y+123+j*step;
        const auto colour=secret ? 0x85A9A5u : achievementDifficultyColor(a.difficulty);
        fillQuadRound(c,{x,top,w,step-6},7,worn?0x15544Cu:skin.border);
        fillQuadRound(c,{x+5,top+7,5,step-20},2,colour);
        label(medalListTitle(i, done, zh),
              x+18,top+step*.27,w-140,17,worn?0xFFE289u:0xFFFFFFu);
        label(worn ? (a.goal == AchievementGoal::RankHonor ? trEnZh("Title beside name","称号显示在名字旁") : trEnZh("Name colour active","已改变名字颜色，需开启名称显示")) : secret?trEnZh("Discover its secret to unlock.","达成条件后揭晓"):(zh?medalGoals[i]:a.description),
              x+18,top+step*.66,w-140,14,0xCAEEE7u);
        if (done) {
            if (action({x+w-102,top+(step-36)/2,92,30},
                       worn ? trEnZh("Remove","卸下") : (a.goal == AchievementGoal::RankHonor ? trEnZh("Use title","佩戴称号") : trEnZh("Tint name","名字变色")),
                       ctx.timeSeconds>=nextAction_,worn?0xD49329u:0x46AB69u))
                send("/style "+std::to_string(worn?0:i+1));
        } else if (!secret) {
            label(std::to_string(state.progress[i])+" / "+std::to_string(int(a.target)),
                  x+w-105,top+step*.31,94,14);
            fillQuadRound(c,{x+w-105,top+step*.62,94,6},3,skin.accent);
            const double width=94*std::clamp(state.progress[i]/a.target,0.,1.);
            if (width>0) fillQuadRound(c,{x+w-105,top+step*.62,width,6},2,colour);
        }
    }
    const double foot=r.bottom()-41;
    if (action({x,foot,94,30},trEnZh("Prev","上一页"),page_>0,skin.accent)) --page_;
    if (action({x+w-94,foot,94,30},trEnZh("Next","下一页"),page_+1<pages,skin.accent)) ++page_;
    label(std::to_string(page_+1)+" / "+std::to_string(pages),x+w*.5-22,foot+15,w-198,15);
    return true;
}

bool WavePanel::render(MenuContext& ctx) {
    const Rect panel = ctx.bounds;
    const Rect close = closeButtonRect(panel);
    const double x = panel.x + 16.0;
    const double y = panel.y;
    const double buttonWidth = (panel.w - 40.0) / 2.0;
    const Rect start{x, y + 94.0, buttonWidth, 30.0};
    const Rect leave{start.right() + 8.0, start.y, buttonWidth, start.h};
    const Rect field{x, y + 140.0, panel.w - 135.0, 32.0};
    const Rect join{field.right() + 8.0, field.y, 94.0, field.h};
    const Vec2 mouse = ctx.mouse();
    if (ctx.pressed() && close.contains(mouse)) return false;

    trackTextMouse(ctx.window, field_, field, inputFieldRun(field, code_, field_),
                   code_, ctx.timeSeconds);
    if (ctx.timeSeconds >= nextStatusRequest_) {
        ctx.net.requestWaveRoomStatus();
        nextStatusRequest_ = ctx.timeSeconds + 2.5;
    }
    const bool typing = field_.focused;
    if (typing) {
        TextEditOptions options;
        options.maxBytes = 6;
        options.asciiOnly = true;
        editText(ctx.window, code_, field_, ctx.timeSeconds, options);
        ctx.wantsText = true;
    }
    const bool valid = code_.size() == 6 &&
        std::all_of(code_.begin(), code_.end(), [](char c) { return c >= '0' && c <= '9'; });
    const auto& status = ctx.net.waveRoomStatus;
    const bool full = status.known && status.occupied >= kWaveRoomCount;
    static constexpr const char* themes[] = {"","chaos","garden","desert","ocean","jungle","computer","hel","sewers","pyramid","veil_void","veil_arctic","jurassic"};
    static constexpr const char* names[] = {"当前地图","混沌轮换","花园","沙漠","海洋","丛林","电脑","地狱","下水道","金字塔","虚空","极地","侏罗纪"};
    constexpr int count = std::size(themes);
    const Rect prev{x,y+184,44,30}, next{panel.right()-60,y+184,44,30};
    if (ctx.clicked(prev)) theme_=(theme_+count-1)%count;
    if (ctx.clicked(next)) theme_=(theme_+1)%count;
    if (!full && ctx.pressed() && start.contains(mouse)) {
        ctx.net.sendChat(theme_==1?"/wave chaos":theme_==0?std::string("/wave start"):std::string("/wave start ")+themes[theme_]);
        return false;
    }
    if (ctx.pressed() && leave.contains(mouse)) {
        ctx.net.sendChat("/wave leave");
        return false;
    }
    if (valid && ((ctx.pressed() && join.contains(mouse)) ||
                  (typing && ctx.window.keyPressed(Key::Enter)))) {
        ctx.net.sendChat("/wave join " + code_);
        return false;
    }

    Canvas& canvas = ctx.canvas;
    panelCard(canvas, panel, kLeaderboardSkin);
    panelHeading(canvas, panel, trEnZh("Wave trial", "Wave 试炼"));
    panelClose(canvas, close, close.contains(mouse));
    TextStyle info;
    info.size = 14.0;
    const auto lamp = [&](double left, const std::string& label, std::uint32_t colour) {
        fillQuadRound(canvas, {left, y + 49.0, 10.0, 10.0}, 5.0, colour);
        text(canvas, label, left + 16.0, y + 54.0, info);
    };
    lamp(x, !status.known ? trEnZh("Checking rooms", "查询房间中") :
             trEnZh("Rooms used: ", "房间已占用 ") + std::to_string(status.occupied) + "/" + std::to_string(kWaveRoomCount),
         !status.known ? 0x9BA4AAu : full ? 0xF47776u : 0x8EE26Au);
    lamp(panel.x + panel.w * .46,
         trEnZh("All enemies can drop loot", "每只怪物都可掉落"), 0x8EE26Au);
    text(canvas, full ? trEnZh("Rooms full. Create when one is free.", "所有房间已占用，释放后可开房。") :
         trEnZh("Up to ", "最多 ") + std::to_string(kWaveMaxPlayers) + trEnZh(" players; starts 30s after creation.", " 人，开房 30 秒后开打。"),
         x, y + 74.0, info);
    pillButton(canvas, start, trEnZh("Create", "创建房间"), full ? 0x767676u : kLeaderboardSkin.border);
    pillButton(canvas, leave, trEnZh("Leave", "离开房间"), kLeaderboardSkin.border);
    inputField(canvas, field, code_, trEnZh("6-digit code", "六位房号"), typing, ctx.timeSeconds, &field_);
    pillButton(canvas, join, trEnZh("Join", "加入"), valid ? kLeaderboardSkin.border : 0x767676u);
    pillButton(canvas,prev,"<",kLeaderboardSkin.border);
    pillButton(canvas,next,">",kLeaderboardSkin.border);
    const std::string theme = language()==Language::Zh ? names[theme_] : (theme_==0?"Current map":themes[theme_]);
    text(canvas,trEnZh("Theme    ","主题    ")+theme,x+66,y+199,info);
    text(canvas, theme_==1 ? trEnZh("Switch themes every 5 waves.","每五波更换一次怪物主题。") :
         trEnZh("Start wave = half the average player level.", "起始波按队员等级的一半取平均。"), x, y + 235.0, info);
    text(canvas, trEnZh("Eternal and higher loot shares a server-wide limit.", "永恒及以上掉落由同服所有试炼房间共用额度。"), x, y + 256.0, info);
    return true;
}

} // namespace flix

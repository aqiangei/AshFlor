#include "shared/game/berry_projectile.h"
#include "shared/game/hyper_petal_techniques.h"
#include "shared/game/computer_set.h"
#include "shared/game/monstera.h"
// The petal inventory.
//
// The screen players spend the most time in, so the muscle memory is real and
// the layout is held to the reference shot: a five-column grid of 60px cells
// grouped under a centred tier label with a rule running out to either edge of
// the grid, a Stack toggle and a search box above them, and a scroll thumb in
// the strip the grid leaves free on the right.

#include "client/ui/egg_preview.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include "client/ease.h"
#include "client/render/art_cache.h"
#include "client/ui/content_i18n.h"
#include "client/ui/gallery_drop_preview.h"
#include "client/ui/gallery_map_mobs.h"
#include "client/ui/item_tile.h"
#include "client/ui/menu_theme.h"
#include "client/ui/menus.h"
#include "client/ui/gallery_drop_preview.h"
#include "client/ui/text.h"
#include "client/ui/text_input.h"
#include "shared/core/text.h"
#include "shared/game/chromosome.h"
#include "shared/game/config.h"
#include "shared/game/shop.h"
#include "shared/game/dark_mark.h"
#include "shared/game/domino.h"
#include "shared/game/map_elements.h"
#include "shared/game/npc.h"
#include "shared/game/rarity.h"
#include "shared/game/summon_combat_stats.h"
#include "shared/game/unique_petal_techniques.h"
#include "shared/game/veil_mana.h"

namespace flix {

using namespace flix::ui;

namespace {
// Only the painted count changes. Keep the grid and authoritative inventory intact.
std::uint32_t inventoryVisibleStack(const DragState& drag, std::uint16_t index,
                                    Rarity tier, std::uint32_t count, bool catalog) {
    if (catalog || !count || drag.source != DragState::Source::Inventory ||
        drag.petalIndex != index || drag.rarity != tier) return count;
    return count - 1;
}


/// The stack toggle's knob: a quarter of the way per 60 fps frame, the
/// browser's rate.
const double kStackToggleEaseSeconds = easeTimeConstant(0.25);

/// The grid's margins. NOT equal: the right one also has to clear the scroll
/// thumb, so the five columns sit a touch left of the panel's own centre and
/// the thumb rides in the strip they leave. Centring the block on the panel
/// instead puts the last column under the thumb.
constexpr double kGridPadding = 26.0;
constexpr double kGridGutter = 42.0;
/// The air above the first heading and below the last row. Its own constant
/// rather than kGridPadding: the side margins are set by the scroll thumb and
/// this one is not.
constexpr double kGridTopPad = 12.0;
constexpr double kSectionGap = 14.0;
/// The band a tier heading occupies, and how far the tiles under it clear its
/// baseline. Both grew with the cells: a 60px tile needs more air above it
/// than a 56px one before the heading stops looking stuck to it.
constexpr double kLabelHeight = 26.0;
constexpr double kLabelToGrid = 12.0;
constexpr int kColumns = 5;

/// The controls row and everything above it. Fixed, because the grid below
/// scrolls and the header must not.
constexpr double kHeaderHeight = 173.0;
constexpr double kControlsY = 91.0;
constexpr double kControlsHeight = 33.0;
constexpr double kToggleBoxSize = 29.0;
constexpr double kToggleHitWidth = 95.0;

/// The controls row's own inset, wider than `kMenuPadding`: the toggle lines
/// up with the grid's left margin rather than with the title's, so the header
/// and the cells under it share one left edge.
constexpr double kControlsPad = kGridPadding;
constexpr double kControlsRightPad = 22.0;
/// The word beside the toggle, and the tier heading over each run of cells.
/// Both sized to the taller controls and larger cells around them.
constexpr double kToggleLabelSize = 16.0;
constexpr double kSectionLabelSize = 15.0;

/// Keep one row of end padding for the scrollbar and final scroll position.
/// Painting and pointer input use the full clipped viewport.
constexpr double kViewBottomPad = kCellSize + kCellGap;

/// One wheel notch is a raw ~100px deltaY in the browser; SDL reports ±1, so
/// the step is spelled out here.
constexpr double kWheelStep = 100.0;

/// The thumb, and how far in from the panel's right edge its RIGHT side sits.
/// There is no track: the panel paints the thumb alone, in the skin's accent
/// so it reads as part of the frame rather than as content.
constexpr double kThumbWidth = 8.0;
constexpr double kThumbInset = 14.0;
constexpr double kThumbMinHeight = 20.0;

/// Long enough that no player reaches it. The field scrolls its own head out
/// of view rather than refusing keys, exactly as the DOM input does.
constexpr std::size_t kSearchLimit = 128;

/// The tier heading's rules: their ink, and the air they leave either side of
/// the word. Round-capped, so the gap reads as a gap and not as a cut.
constexpr double kRuleWidth = 5.0;
constexpr double kRuleGap = 13.0;

/// How wide the hover tooltip's body text wraps. Its dwell before it appears
/// is TooltipDelay::kDelaySeconds.
constexpr double kTooltipWrapWidth = 230.0;

/// One laid-out cell. In stacked mode a cell stands for a petal TYPE at the
/// best tier the account holds, rather than for one stack.
struct Cell {
    Rect rect;
    std::uint16_t petalIndex = kNoPetal;
    Rarity rarity = Rarity::Common;
    std::uint32_t count = 0;
};

struct Section {
    Rarity rarity = Rarity::Common;
    double labelY = 0;
};

struct Grid {
    std::vector<Cell> cells;
    std::vector<Section> sections;
    double contentHeight = 0;
};

/// The tooltip's dwell timer.
///
/// File-local rather than a panel field because InventoryPanel's members are
/// declared in menus.h, which this file does not own -- and there is exactly
/// one inventory panel in the client, so one timer is the right number.
TooltipDelay tooltipDelay;
TooltipDelay runLootTooltipDelay;
TouchInspectDelay runListTouchInspect;

std::vector<ui::TooltipLine> runKillTooltipLines(const NetClient::RunKill& kill, int orbTier) {
    const auto& mob = content().mob(kill.mobIndex);
    std::vector<ui::TooltipLine> lines;
    lines.emplace_back(mobNameTr(mob.id, mob.name.c_str()), 20.0);
    lines.emplace_back(rarityTr(kill.rarity), 14.0, rarityColor(kill.rarity));
    lines.emplace_back(std::string(trEnZh("Defeated this run: ", "本局击杀：")) +
                       withSeparators(kill.count), 14.0);
    const auto stats = content().mobStats(kill.mobIndex, kill.rarity);
    lines.emplace_back(std::string(tipHp()) + abbreviate(stats.health), 12.0);
    lines.emplace_back(std::string(tipDamage()) + abbreviate(stats.damage * mobContactScale(kill.rarity)), 12.0);
    if (stats.armor > 0.0)
        lines.emplace_back(std::string(tipArmor()) + abbreviate(stats.armor), 12.0);
    if (mob.id == "garbage") {
        lines.emplace_back(trEnZh("Drops depend on the items visible in the bag.",
                                  "掉落种类取决于袋中可见的物品。"), 12.0);
        return lines;
    }
    if (mob.id == "leech_body") {
        lines.emplace_back(trEnZh("Drops are awarded once for the whole Leech.",
                                  "掉落按整条水蛭结算一次。"), 12.0);
        return lines;
    }
    std::vector<std::uint16_t> seen;
    for (const auto& drop : galleryDropPreview(kill.mobIndex, kill.rarity, orbTier)) {
        if (drop.probability <= 0 || std::find(seen.begin(), seen.end(), drop.petalIndex) != seen.end())
            continue;
        seen.push_back(drop.petalIndex);
    }
    if (seen.empty()) {
        lines.emplace_back(trEnZh("No drops listed in the Gallery.", "图鉴无掉落条目。"), 12.0);
        return lines;
    }
    TooltipLine summary{trEnZh("Possible drops: ", "可能掉落："), 12.0};
    summary.maxWidth = 250.0;
    for (const auto index : seen) {
        const auto& petal = content().petal(index);
        if (index != seen.front()) summary.text += trEnZh(", ", "、");
        summary.text += petalNameTr(petal.id, petal.name.c_str());
    }
    lines.push_back(std::move(summary));
    return lines;
}
TouchInspectDelay touchInspect;

bool matchesOrderedLetters(std::string_view value, std::string_view needle) {
    if (needle.size() < 3 || !std::all_of(needle.begin(), needle.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        })) return false;
    std::size_t next = 0;
    for (const char c : value)
        if (c == needle[next] && ++next == needle.size()) return true;
    return false;
}

bool matchesPetalPinyin(std::string_view id, std::string_view needle) {
    static constexpr std::pair<std::string_view, std::string_view> names[] = {
#include "inventory_pinyin.inc"
    };
    const auto row = std::lower_bound(std::begin(names), std::end(names), id,
        [](const auto& entry, std::string_view key) { return entry.first < key; });
    return row != std::end(names) && row->first == id &&
           row->second.find(needle) != std::string_view::npos;
}

bool matchesSearch(std::uint16_t petalIndex, const std::string& needle) {
    if (needle.empty()) return true;
    const PetalConfig& config = content().petal(petalIndex);
    const std::string name = titleCase(config.name);
    const std::string english = lowerCase(petalNameEn(config.id, name.c_str()));
    return lowerCase(petalNameTr(config.id, name.c_str())).find(needle) != std::string::npos ||
           english.find(needle) != std::string::npos ||
           lowerCase(config.id).find(needle) != std::string::npos ||
           std::string_view(petalNameZh(config.id)).find(needle) != std::string_view::npos ||
           std::string_view(previousPetalName(config.id)).find(needle) != std::string_view::npos ||
               lowerCase(petalSearchAliases(config.id)).find(needle) != std::string_view::npos ||
           matchesOrderedLetters(english, needle) ||
           matchesPetalPinyin(config.id, needle) ||
           lowerCase(petalDescTr(config.id, config.description.c_str())).find(needle) != std::string::npos ||
           lowerCase(config.description).find(needle) != std::string::npos;
}

std::vector<bool> mapDropTypes(const MapData& map) {
    std::vector<bool> drops(content().petalCount(), false);
    for (const auto mob : mapMobIndices(map)) {
        for (int tier = 0; tier < kRarityCount; ++tier) {
            const auto rarity = clampRarity(tier);
            if (tier >= kLadderRarityCount && rarity != Rarity::Ascendant) continue;
            // This filters owned petals by possible source. Use the gallery's
            // Eternal orb preview alongside ordinary drops, regardless of equipment.
            for (const int orbTier : {kRarityCount, rarityIndex(Rarity::Unique)}) {
                for (const auto& drop : galleryDropPreview(mob, rarity, orbTier))
                    if (drop.petalIndex < drops.size() && drop.probability > 0.0)
                        drops[drop.petalIndex] = true;
            }
        }
    }
    return drops;
}

/// Centre each row within the scrolling content area, including partial rows.
void layoutRun(Grid& grid, const std::vector<Cell>& entries, double left, double innerWidth,
               double& y) {
    if (entries.empty()) return;
    const double pitch = kCellSize + kCellGap;
    const int columns = std::max(1, static_cast<int>((innerWidth + kCellGap) / pitch));
    const int rows = static_cast<int>((entries.size() + columns - 1) / columns);

    for (std::size_t i = 0; i < entries.size(); ++i) {
        const int row = static_cast<int>(i) / columns;
        const int column = static_cast<int>(i) % columns;
        const int rowCount = std::min(columns, static_cast<int>(entries.size()) - row * columns);
        const double rowWidth = rowCount * kCellSize + (rowCount - 1) * kCellGap;
        const double rowStart = left + (innerWidth - rowWidth) * 0.5;
        Cell cell = entries[i];
        cell.rect = {rowStart + column * (kCellSize + kCellGap), y + row * (kCellSize + kCellGap),
                     kCellSize, kCellSize};
        grid.cells.push_back(cell);
    }
    y += rows * kCellSize + (rows - 1) * kCellGap;
}

/// Builds the grid in CONTENT space: y = 0 is the top of the scrolling area,
/// so the scroll offset is applied once, when drawing, and never leaks into
/// the layout or the hit test.
///
/// Petals only, and not because the panel is unfinished: Profile::Stack
/// carries a petal index alone. Mobs drop no consumables, and the TypeScript
/// build's speed boosts, health potions and shields became powder, roses and
/// shells where an account loads (server/db.cpp).
using InventoryCounts = std::vector<std::array<std::uint32_t, kRarityCount>>;
enum class InventorySort { Default, Quantity, Reload, Durability, EnglishName };

InventoryCounts snapshotInventoryCounts(const Profile& profile) {
    InventoryCounts counts(content().petalCount());
    for (auto it = profile.inventory.rbegin(); it != profile.inventory.rend(); ++it) {
        const int tier = rarityIndex(it->rarity);
        if (it->petalIndex < counts.size() && tier >= 0 && tier < kRarityCount)
            counts[it->petalIndex][tier] = it->count;
    }
    return counts;
}

std::vector<TooltipLine> inventoryQuantityLines(const Profile& profile, const Cell& cell, bool stacked) {
    std::vector<TooltipLine> rows;
    rows.push_back({trEnZh("In inventory: ", "背包持有：") + std::to_string(cell.count), 14.0});
    if (!stacked) return rows;
    for (int tier = rarityIndex(cell.rarity) - 1; tier >= 0; --tier) {
        const Rarity rarity = clampRarity(tier);
        const auto count = profile.stackCount(cell.petalIndex, rarity);
        if (count == 0) continue;
        rows.push_back({std::string(rarityTr(rarity)) + " ×" + std::to_string(count),
                        12.0, rarityColor(rarity)});
    }
    return rows;
}

Grid buildGrid(const Profile& profile, double innerWidth, bool stacked, InventorySort sort,
               const std::string& needle, const std::vector<bool>* dropTypes) {
    const auto query = parseCraftSearch(needle);
    const int highestTier = query.rarity ? rarityIndex(*query.rarity) : kRarityCount - 1;
    const int lowestTier = query.rarity ? highestTier : 0;
    Grid grid;
    double y = kGridTopPad;
    const auto visible = [&](std::uint16_t petal) {
        return (!dropTypes || (petal < dropTypes->size() && (*dropTypes)[petal])) &&
               matchesSearch(petal, query.name);
    };

    const auto layoutEntries = [&](std::vector<Cell>& entries) {
        if (sort == InventorySort::EnglishName) {
            // Internal IDs can differ from the English names shown on the cards.
            std::vector<std::string> names(content().petalCount());
            for (const Cell& cell : entries) {
                const auto& petal = content().petal(cell.petalIndex);
                names[cell.petalIndex] = lowerCase(titleCase(petalNameEn(petal.id, petal.name.c_str())));
            }
            std::stable_sort(entries.begin(), entries.end(), [&](const Cell& a, const Cell& b) {
                return names[a.petalIndex] < names[b.petalIndex];
            });
        } else if (sort == InventorySort::Reload || sort == InventorySort::Durability) {
            const auto sortValue = [sort](const Cell& cell) {
                if (sort == InventorySort::Durability)
                    return -static_cast<double>(content().petalStats(cell.petalIndex, cell.rarity).health);
                return content().petal(cell.petalIndex).noPhysics
                    ? std::numeric_limits<double>::infinity()
                    : content().petalStats(cell.petalIndex, cell.rarity).reloadMillis;
            };
            std::stable_sort(entries.begin(), entries.end(), [&](const Cell& a, const Cell& b) {
                const double av = sortValue(a), bv = sortValue(b);
                return av == bv ? a.petalIndex < b.petalIndex : av < bv;
            });
        } else if (sort == InventorySort::Quantity) {
            // Compare the quantity printed on this card. In stacked mode
            // the displayed tier can change when its last copy is equipped.
            std::stable_sort(entries.begin(), entries.end(), [](const Cell& a, const Cell& b) {
                return a.count > b.count;
            });
        }
        layoutRun(grid, entries, kGridPadding, innerWidth, y);
    };

    if (stacked) {
        // One cell per petal TYPE, shown at the best tier the account holds.
        // Deliberately no tier headings: the point of this mode is a compact
        // catalogue of what you own, not where it sits on the ladder. Petal
        // indices are assigned in sorted-id order, which is the canonical
        // ordering this mode is sorted by in the browser too.
        const InventoryCounts counts = snapshotInventoryCounts(profile);
        std::vector<Cell> entries;
        for (std::size_t i = 0; i < content().petalCount(); ++i) {
            const auto petalIndex = static_cast<std::uint16_t>(i);
            if (!visible(petalIndex)) continue;
            for (int tier = highestTier; tier >= lowestTier; --tier) {
                const Rarity rarity = clampRarity(tier);
                const std::uint32_t count = counts[i][tier];
                if (count == 0) continue;
                entries.push_back({Rect{}, petalIndex, rarity, count});
                break;
            }
        }
        layoutEntries(entries);
        y += kSectionGap;
        grid.contentHeight = y + kGridTopPad;
        return grid;
    }

    for (int tier = highestTier; tier >= lowestTier; --tier) {
        const Rarity rarity = clampRarity(tier);
        std::vector<Cell> entries;
        // Left in the profile's own order, which is the order the server sent
        // and therefore acquisition order. Sorting it here would arrange the
        // same account's grid differently from the browser's.
        for (const Profile::Stack& stack : profile.inventory) {
            if (stack.rarity != rarity || stack.count == 0) continue;
            if (!visible(stack.petalIndex)) continue;
            entries.push_back({Rect{}, stack.petalIndex, stack.rarity, stack.count});
        }
        if (entries.empty()) continue;

        y += kLabelHeight;
        grid.sections.push_back({rarity, y - kLabelToGrid});
        layoutEntries(entries);
        y += kSectionGap;
    }

    grid.contentHeight = y + kGridTopPad;
    return grid;
}

/// Hit / paint box of the thumb strip: right-inset column over the grid view.
Rect thumbTrack(Rect panel, double contentTop, double visibleH) {
    return {panel.right() - kThumbInset - kThumbWidth, contentTop, kThumbWidth, visibleH};
}

/// The scroll thumb, and only the thumb: a square-cornered quarter-black bar
/// inset from the panel's right edge.
///
/// Local rather than ui::scrollbar(), whose rounded, tracked, opaque bar is
/// what the other panels are drawn with. This one has no track at all.
void scrollThumb(Canvas& canvas, Rect panel, double contentTop, double visibleH,
                 double contentHeight, double scroll) {
    if (contentHeight <= visibleH || visibleH <= 0) return;
    const double travel = contentHeight - visibleH;
    const double thumbHeight = std::max(kThumbMinHeight, visibleH * (visibleH / contentHeight));
    const double thumbY = contentTop + clamp(scroll / travel, 0.0, 1.0) * (visibleH - thumbHeight);
    setFill(canvas, kInventorySkin.accent);
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(panel.right() - kThumbInset - kThumbWidth),
                     static_cast<float>(thumbY), static_cast<float>(kThumbWidth),
                     static_cast<float>(thumbHeight), static_cast<float>(kThumbWidth * 0.5));
    canvas.fill();
}

/// Scrollbar drag state.
///
/// Belongs on InventoryPanel, but menus.h is not this change's to edit.
/// One inventory panel in the process, so a file-local record is the same
/// state under another name (gallery / leaderboard do the same).
struct ThumbDrag {
    bool active = false;
    double startY = 0;
    double startOffset = 0;
};

ThumbDrag& thumbDrag() {
    static ThumbDrag drag;
    return drag;
}

/// A whole number with no separators, for the ALT variant of a stat row. The
/// browser prints the raw value there; commas would be a second abbreviation.
std::string exactNumber(double value) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.0f", value);
    return buffer;
}

std::string tooltipStatNumber(double value) {
    char buffer[96];
    std::snprintf(buffer, sizeof buffer, "%.6f", value);
    std::string number = buffer;
    if (const auto decimal = number.find('.'); decimal != std::string::npos) {
        const auto last = number.find_last_not_of('0');
        number.resize(last == decimal ? decimal : last + 1);
    }
    return number == "-0" ? "0" : number;
}

std::string compactCombatStat(double value) {
    if (std::abs(value) < 0.01) return tooltipStatNumber(value);
    const double rounded = std::round(value * 100.0) / 100.0;
    if (language() == Language::Zh) return std::abs(rounded) < 9999.5 ? tooltipStatNumber(rounded) : abbreviate(rounded);
    if (std::abs(rounded) < 1000.0) return tooltipStatNumber(rounded);
    for (double unit : {1e6, 1e9, 1e12})
        if (std::abs(rounded) >= unit * 0.99995 && std::abs(rounded) < unit)
            return abbreviate(std::copysign(unit, rounded));
    return abbreviate(rounded);
}

/// A fraction as a percentage to a tenth, the tenth dropped when it is zero:
/// a golden leaf's 17.5% would round to a figure florr never prints.
std::string percentNumber(double fraction) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%g", std::round(fraction * 1000.0) / 10.0);
    return buffer;
}

std::string uniqueRoleText(UniqueRole role) {
    const auto percent = [](double value) { return percentNumber(value) + "%"; };
    switch (role) {
    case UniqueRole::Copy:
        return trEnZh("Copies the resolved petal's Unique effect. Matching effects do not stack.",
                      "随复制目标获得对应的唯一效果，同类效果不叠加。");
    case UniqueRole::Vision:
        return trEnZh("On attack, ring reach +", "攻击时，花环半径 +") + tooltipStatNumber(kUniqueReach);
    case UniqueRole::Escort:
        return trEnZh("On attack, pet movement speed +", "攻击时，随从移速 +") + percent(kUniquePetPace);
    case UniqueRole::Recovery:
        return trEnZh("Below half HP, healing received bonus +", "生命低于一半时，受治疗加成 +") + percent(kUniqueHealing);
    case UniqueRole::Guard:
        return trEnZh("On defense, collision damage taken −", "防御时，受到的碰撞伤害 −") + percent(kUniqueGuard);
    case UniqueRole::Mobility:
        return trEnZh("On defense, movement speed +", "防御时，移动速度 +") + percent(kUniqueMobility);
    case UniqueRole::Mana:
        return trEnZh("Below half mana, mana recovery +", "法力低于一半时，魔力恢复 +") + percent(kUniqueMana);
    case UniqueRole::Ranged:
        return trEnZh("On attack, movement speed +", "攻击时，移动速度 +") + percent(kUniqueRangedStride);
    case UniqueRole::Field:
        return trEnZh("On attack, pool and radiation radii +", "攻击时，液池和辐射半径 +") + percent(kUniqueFieldRadius);
    case UniqueRole::Blast:
        return trEnZh("On attack, base blast radius +", "攻击时，基础爆炸半径 +") + percent(kUniqueBlastRadius);
    case UniqueRole::Harvest:
        return trEnZh("With attack and defense released, pickup range +", "松开攻防时，拾取距离 +") + tooltipStatNumber(kUniquePickupReach);
    case UniqueRole::Purge:
        return trEnZh("On defense, poison and burn damage taken −", "防御时，受到的中毒和灼烧伤害 −") + percent(kUniqueStatusReduction);
    case UniqueRole::Anchor:
        return trEnZh("Defend without moving to reduce knockback by ", "原地防御时，受到的击退减少 ") + percent(kUniqueKnockbackReduction);
    case UniqueRole::Orbit:
        return trEnZh("On attack, ring rotation speed +", "攻击时，花环转速 +") + percent(kUniqueSpin);
    case UniqueRole::Count: break;
    }
    return {};
}

/// One decimal, dropped when it is zero: a blueberry's 1.2 mana would read as
/// 1 through abbreviate().
std::string oneDecimal(double value) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.1f", value);
    std::string text = buffer;
    if (text.size() > 2 && text.compare(text.size() - 2, 2, ".0") == 0) text.erase(text.size() - 2);
    return text;
}

/// Seconds as florr's header prints them: always one decimal, "2.0s".
// Keep the header in seconds at every duration, including sub-100 ms
// reloads. Round once to milliseconds and retain at least one decimal.
std::string petalTimerSeconds(double millis) {
    const auto ms = std::llround(millis);
    std::string fraction = std::to_string(1000 + ms % 1000).substr(1);
    while (fraction.size() > 1 && fraction.back() == '0') fraction.pop_back();
    return std::to_string(ms / 1000) + "." + fraction + "s";
}

std::string reloadSeconds(double millis) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.1fs", millis / 1000.0);
    return buffer;
}

/// florr's colour markup around `text`, for a TooltipLine with `markup` set.
std::string colourMarkup(const std::string& text, std::uint32_t rgb) {
    char open[24];
    std::snprintf(open, sizeof open, "<c val=\"#%06X\">", rgb & 0xFFFFFFu);
    return open + text + "</c>";
}

} // namespace

namespace ui {

std::uint64_t inventoryTileVariant(std::uint16_t index, Rarity rarity, std::uint32_t badge) {
    // Scrolling paints live text. Settled frames must reuse only the matching name mode.
    const auto lang = language();
    const bool previous = lang == Language::Zh && usePreviousPetalNames();
    return (std::uint64_t{badge} << 32) | (std::uint64_t{previous} << 31) |
           (static_cast<std::uint64_t>(lang) << 24) |
           (static_cast<std::uint64_t>(rarity) << 16) | index;
}


void appendDnaLuckTooltip(std::vector<TooltipLine>& lines, std::uint16_t petalIndex, const NetClient& net) {
    if (petalIndex >= content().petalCount()) return;
    const auto& id = content().petal(petalIndex).id;
    if (id != "dna" && id != "magic_dna") return;
    if (net.status() != NetClient::Status::Playing || !net.view().self().netId) {
        lines.emplace_back(trEnZh("Enter a map to see the chance at your current Luck.",
                                 "进入地图后显示当前幸运对应的突变概率。"), 12.0);
        return;
    }
    const double luck = net.view().self().luck;
    std::vector<TooltipLine> current;
    current.emplace_back(std::string(trEnZh("Current total Luck: ", "当前总幸运：")) + tooltipStatNumber(luck), 12.0);
    current.emplace_back(std::string(trEnZh("Mutation chance per eligible DNA at current Luck: ",
                                          "单片按当前幸运的突变概率：")) +
                         tooltipStatNumber(dnaMutationChance(1, luck) * 100.0) + "%", 12.0);
    current.emplace_back(trEnZh("Add eligible DNA copies for the target egg; the combined chance cannot exceed 100%.",
                               "对可突变的目标蛋，按符合品质的 DNA 片数合计，最高为 100%。"), 12.0);
    for (auto& line : current) line.maxWidth = kTooltipWrapWidth;
    lines.insert(lines.begin() + std::min<std::size_t>(3, lines.size()), current.begin(), current.end());
}

static std::vector<TooltipLine> petalTooltipLinesForCombination(std::uint16_t petalIndex, Rarity rarity,
        const SkillSet& skills, double reloadScale, int slot, double triangleBonus,
        bool showHyperTechnique, std::optional<double> baseReloadMillis, ArcticCombination combination);

void showTimedHammerExpiry(std::vector<TooltipLine>& lines, const Profile& profile, int slot) {
    const double now = renderClockMillis();
    double soonest = 0.0;
    int copies = 0;
    for (const auto& lease : profile.timedHammerLeases) {
        if (lease.slot != slot || lease.readyAtMillis <= now) continue;
        if (soonest == 0.0 || lease.readyAtMillis < soonest) soonest = lease.readyAtMillis;
        ++copies;
    }
    if (copies == 0) return;

    const auto seconds = static_cast<unsigned>(std::ceil((soonest - now) / 1000.0));
    char clock[32];
    std::snprintf(clock, sizeof clock, "%u:%02u", seconds / 60, seconds % 60);
    const char* label = copies > 1 ? trEnZh("Next hammer expires in ", "下一把到期还剩 ")
                                   : trEnZh("Time left ", "剩余时间 ");
    lines.insert(lines.begin() + std::min<std::size_t>(1, lines.size()),
                 TooltipLine(std::string(label) + clock));
}

/// Name / tier / description / HP / damage, in the shared petal tooltip's
/// order. HP and damage carry the account's skill tiers, since that is the
/// number the player will actually see in the field, and the reload carries
/// `reloadScale` -- the Reload talent and the bar's golden leaves -- for the
/// same reason.
std::vector<TooltipLine> equippedPetalTooltipLines(std::uint16_t originalIndex,
        const EquippedPetal& equipped, const SkillSet& skills, double reloadScale, int slot,
        double triangleBonus, double slotCounter, const ArcticCombination* combination, double manaScale) {
    const auto effectiveStats = equippedPetalStats(content(), equipped);
    const auto& config = content().petal(equipped.configIndex);
    const bool copiedSawblade = originalIndex != equipped.configIndex && config.id == "sawblade";
    const bool showHyperTechnique = samePetalTier(equipped.reloadRarity, equipped.rarity) && !copiedSawblade;
    auto lines = petalTooltipLinesForCombination(equipped.configIndex, equipped.rarity, skills, reloadScale,
        slot, triangleBonus, showHyperTechnique, effectiveStats.reloadMillis,
        combination ? *combination : ArcticCombination{});
    if (std::abs(manaScale - 1.0) > 1e-9 &&
        (!combination || combination->copies > 0)) {
        const auto addManaLine = [&](double mana, const char* label) {
            if (mana <= 0.0) return;
            TooltipLine line{label + abbreviate(mana * manaScale), 12.0};
            line.altText = label + tooltipStatNumber(mana * manaScale);
            line.maxWidth = kTooltipWrapWidth;
            lines.push_back(std::move(line));
        };
        const int copies = combination ? std::max(1, combination->copies) : 1;
        addManaLine(effectiveStats.requiredMana / copies,
                    trEnZh("Formation mana with loadout: ", "计入配装的基础生成耗魔："));
        addManaLine(effectiveStats.petManaCost,
                    trEnZh("Summon mana with loadout: ", "计入配装的基础召唤耗魔："));
    }
    if (slotCounter >= 0 && config.id == "magic_bone") {
        TooltipLine bonus{trEnZh("Current bone multiplier (wild mobs / training dummies): ",
                                "当前骨头倍率（野怪／训练木桩）：") +
                          oneDecimal(1.0 + slotCounter / 100.0) + "x", 12.0};
        bonus.maxWidth = kTooltipWrapWidth;
        lines.push_back(std::move(bonus));
    }
    if (!lines.empty() && slotCounter >= 0 &&
        (isPermanentSandstormStick(config) || config.id == "arctic_snow_stick")) {
        const int wanted = configuredSummonCount(config, equipped.rarity, &skills, slot);
        TooltipLine summons{trEnZh("Summons here: ", "当前地图召唤物：") +
                            std::to_string(slotCounter) + "/" + std::to_string(wanted), 12.0};
        lines.insert(lines.begin() + 1, std::move(summons));
    }
    if (originalIndex != equipped.configIndex && !lines.empty()) {
        const auto& original = content().petal(originalIndex);
        const std::string enName = titleCase(original.name);
        lines.front().text = petalNameTr(original.id, enName.c_str());
        if (copiedSawblade) {
            lines.emplace_back(trEnZh("Effective copy: Sawblade", "实际复制效果：锯片"));
        }
    }
    return lines;
}

std::vector<TooltipLine> petalTooltipLines(std::uint16_t petalIndex, Rarity rarity,
                                           const SkillSet& skills, double reloadScale, int slot, double triangleBonus,
                                           bool showHyperTechnique, std::optional<double> baseReloadMillis) {
    return petalTooltipLinesForCombination(petalIndex, rarity, skills, reloadScale, slot, triangleBonus,
                                          showHyperTechnique, baseReloadMillis, {});
}

static std::vector<TooltipLine> petalTooltipLinesForCombination(std::uint16_t petalIndex, Rarity rarity,
        const SkillSet& skills, double reloadScale, int slot, double triangleBonus, bool showHyperTechnique,
        std::optional<double> baseReloadMillis, ArcticCombination combination) {
    const PetalConfig& config = content().petal(petalIndex);
    const PetalStats stats = content().petalStats(petalIndex, rarity);
    const bool fragment = config.id == "fragment";
    // These bursts rearm without an ordinary break cooldown. Delivery also
    // depends on mana deficit and travel, so charge isn't a sustained rate.
    const bool rechargeOnly = config.id == "mana_orb" || config.id == "magic_pumpkin_seed";
    const auto* technique = showHyperTechnique && !fragment ? hyperTechniqueInfo(config.id, rarity) : nullptr;
    const double chargeScale = hyperAmount(technique, HyperTechnique::QuickCharge);
    const double health = std::round(stats.health > 1.0 ? stats.health * skills.healthScale(SkillId::PetalHealth) : stats.health);
    const double damageScale = skills.effectScale(SkillId::Damage);
    const double fireScale = skills.effectScale(SkillId::FirePower);
    // Cryo petals are consumed before normal contact damage is applied.
    const bool cryo = config.id == "arctic_cryo_bomb" || config.id == "void_cryo_bomb" ||
                      config.id == "magic_void_cryo_bomb";
    const double baseDamage = cryo ? 0.0 : petalContactDamage(config, stats, rarity);
    const double lightningScale = config.lightningDamage ? skills.effectScale(SkillId::LightningPower) : 1.0;
    const double damage = std::round((baseDamage + triangleBonus) * damageScale * lightningScale);

    std::vector<TooltipLine> lines;
    // florr's header: on the name's right, what bringing the petal out costs
    // in mana and how long its reload is, then the wait between spawning and
    // acting -- a rose's heal, an orb's mana -- when it has one ("3.5s +
    // 1.5s"). A worn petal has no reload and florr prints nothing for it.
    const std::string enName = titleCase(config.name);
    TooltipLine title{petalNameTr(config.id, enName.c_str()), 20.0};
    if (!config.noPhysics) {
        if (stats.requiredMana > 0.0) {
            // Paid on spawn, not on use -- see PetalConfig::requiredMana.
            title.badges.push_back({tooltipStatNumber(stats.requiredMana), kStatMana, TooltipIcon::Mana});
            title.badges.push_back({" +"});
        }
        const double reloadMillis = ordinaryPetalReloadMillis(baseReloadMillis.value_or(stats.reloadMillis), reloadScale);
        std::string reload = petalTimerSeconds(reloadMillis);
        const double charge = stats.mana > 0.0                         ? stats.manaChargeMillis
                              : (stats.heal > 0.0 || stats.shield > 0.0) ? stats.healChargeMillis
                                                                         : 0.0;
        if (config.id == "mana_orb" && charge > 0.0)
            reload = std::string(trEnZh("Charge ", "蓄力 ")) + petalTimerSeconds(charge * chargeScale);
        else if (config.id == "marble" || config.id == "magic_marble")
            reload += " + " + petalTimerSeconds(config.id == "marble" ? kMarblePreparationMillis : kMagicMarblePreparationMillis);
        else if (charge > 0.0)
            reload += " + " + petalTimerSeconds(charge * chargeScale);
        title.badges.push_back({reload, kPaper, TooltipIcon::Reload});
    }
    lines.push_back(title);
    lines.push_back({rarityTr(rarity), 14.0, rarityColor(rarity)});
    if (rarity == Rarity::Zenith) {
        lines.push_back({ui::language() == ui::Language::Zh ? "被夺全额退还实付材料，主动放弃不退。" :
            "Taken by another player: full refund. Giving up: no refund.", 12.0});
        const auto role = uniqueRole(config, stats);
        std::string text = trEnZh("Unique · ", "唯一 · ") + uniqueRoleText(role);
        if (role != UniqueRole::Copy) text += trEnZh(" (does not stack)", "（同类不叠加）");
        TooltipLine effect{text, 12.0, kStatGeneric, 4.0};
        effect.maxWidth = kTooltipWrapWidth;
        lines.push_back(effect);
    }
    if (rarity == Rarity::Zenith && (config.id == "air" || petalSharesFlowerDamage(config))) {
        const bool air = config.id == "air";
        const char* note = language() == Language::Zh
            ? (air ? "600 范围内的玩家共享放大效果，同类取最高。" : "600 范围内的玩家获得遗物生命加成，可与同区域队友分伤。")
            : (air ? "Enlarges nearby players within 600 units. Strongest applies." : "Players within 600 gain relic health and can share damage with squadmates.");
        TooltipLine line{note, 12.0, kPaper, 6.0};
        line.maxWidth = 230.0;
        lines.push_back(line);
    }
    if (rarity == Rarity::Ascendant && (petalForgesToZenith(content(), petalIndex) || config.id == "mjolnir") && !config.isAdminPetal) {
        lines.push_back({language() == Language::Zh ? "前往泰坦查看唯一争夺价格" : "Visit a Titan for the Unique price", 12.0, kPaper});
    }
    if (!config.description.empty()) {
        // florr's descriptions, from its English table, colour markup and
        // all. "{rarity}" is the card's own tier in its colour, as florr's
        // {0:rarity} is: a champion's crown hands out a Basic of whatever tier
        // the crown is.
        std::string description = petalDescTr(config.id, config.description.c_str());
        if (config.id == "bio_parasite_egg" || config.id == "void_white_hole_egg") {
            const auto& mob = content().mob(config.petMobIndex);
            const int count = configuredSummonCount(config, rarity, &skills, slot);
            description = language() == Language::Zh
                ? "孵化数量：" + std::to_string(count) + "（" + mobNameTr(mob.id, mob.name.c_str()) + "）。"
                : "Hatch count: " + std::to_string(count) + " (" + mob.name + ").";
        }
        if (rarity == Rarity::Zenith && config.id == "magic_sponge") {
            description = language() == Language::Zh
                ? "花瓣耗魔先付一半，其余在 4 秒内偿还，最多暂存法力上限的 " + percentNumber(kUniqueManaDeferral) + "%。"
                : "Defer half of each petal cost for 4 seconds, up to " + percentNumber(kUniqueManaDeferral) + "% of maximum mana.";
        } else if (rarity == Rarity::Zenith && config.id == "magic_mysterious_relic") {
            description += std::string(trEnZh(" When an ally shares your cost, the total drops by ", "有队友分担你的耗魔时，总消耗降低 ")) +
                percentNumber(kUniqueManaShareDiscount) + "%";
        } else if (rarity == Rarity::Zenith && config.id == "magic_antennae") {
            description += std::string(trEnZh(" Mana per second: ", " 每秒耗魔 ")) + tooltipStatNumber(kUniqueAimUpkeep);
        } else if (config.id == "corruption") {
            const bool cn = language() == Language::Zh;
            description = cn
                ? "达到 20 级后，装备可主动参加腐化对战。对其他玩家造成的腐化伤害降低 20%。腐化对战倒地后，等待 15 秒可手动就近复活。"
                : "Equip at level 20 or above to opt into Corruption PvP. Deals 20% less damage to players in Corruption combat. When downed in that combat, you can respawn nearby after 15 seconds.";
        } else if (config.id == "magic_corruption") {
            if (rarity == Rarity::Zenith)
                description += std::string(trEnZh(" Charge time: ", " 蓄力时间 ")) +
                    tooltipStatNumber(kUniqueCorruptionChargeMillis / 1000.0) + "s";
            description += language() == Language::Zh
                ? " 对其他玩家造成的腐化伤害降低 20%。"
                : " Deals 20% less damage to players in Corruption combat.";
        }
        if (config.id == "mjolnir" && rarity == Rarity::Zenith) {
            description = trEnZh("Contact strikes one target with lightning. Check the Titan for the current price in Apex Fragments and protection time.",
                                 "接触时对单个目标落雷。当前争夺所需的 Apex 碎片数量和保护时间可在泰坦处查看。");
        } else if (config.id == "mjolnir" && rarity == Rarity::Ascendant) {
            const std::string cost = std::to_string(kApexHammerForgeCost);
            const std::string refund = std::to_string(hyperForgeRefund(kApexHammerForgeCost));
            description = language() == Language::Zh
                ? "Apex 争夺成品。锻造消耗 " + cost + " 个 Apex 碎片，被夺返还 " + refund
                    + " 个。首保 15 小时，每次被夺后缩短 1 小时，最低 1 小时。接触时落下单目标雷击。"
                : "Contested Apex reward. Forging costs " + cost + " Apex fragments and returns "
                    + refund + " if taken. Protection starts at 15 hours, dropping one hour per takeover "
                      "to a minimum of one hour. Contact strikes one target with lightning.";
        } else if (config.id == "paranormal_goggles") {
            const double zoom = hyperAmount(technique, HyperTechnique::GhostSight, 1.25);
            const std::string loss = std::to_string(std::lround(100.0 * (1.0 - 1.0 / zoom)));
            description = language() == Language::Zh
                ? "装备在主栏可看见并攻击同品质或更低品质的幽灵。可见范围的宽和高各缩小约 " + loss + "%。"
                : "Equip on the active bar to see and hit ghosts at this rarity or below. "
                  "Visible width and height are about " + loss + "% smaller.";
        } else if (config.id == "laser") {
            const bool pulses = technique && technique->technique == HyperTechnique::LaserPulse;
            if (language() == Language::Zh) {
                description = pulses ? "造成接触伤害和连续闪电光束伤害，攻击时还会额外发射短促脉冲。"
                                     : "造成接触伤害，并持续向外发射闪电光束。";
            } else {
                description = pulses ? "Deals contact damage and fires a continuous lightning beam. Attacking also fires a brief pulse."
                                     : "Deals contact damage and fires a continuous lightning beam.";
            }
        }
        if (fragment) {
            const bool zh = language() == Language::Zh;
            if (rarity == Rarity::PermanentHyper) {
                description = zh
                    ? "普通合成：每次投入 5 个永久超凡碎片，2.5% 概率获得 1 个 Apex 碎片。\n海洋神使：120 个永久超凡碎片必换 1 个 Apex 碎片。"
                    : "Crafting: offer 5 Permanent Hyper Fragments per attempt, with a 2.5% chance for 1 Apex Fragment.\nOcean Oracle: trade 120 Permanent Hyper Fragments for 1 guaranteed Apex Fragment.";
            } else if (petalGameplayRarity(rarity) == Rarity::Ascendant) {
                description = zh
                    ? "泰坦的 Apex 雷神锤页签：5 个未装备的 Apex 碎片锻造 1 把 Apex 雷神之锤。"
                    : "At the Titan's Apex Hammer tab, forge 1 Apex Mjolnir with 5 unequipped Apex Fragments.";
            } else if (rarity == Rarity::Unique) {
                description = zh
                    ? "泰坦：10 个永恒碎片参与超凡雷神之锤争夺，或用 30 个永恒碎片兑换 1 个永久超凡碎片。"
                    : "At the Titan, use 10 Eternal Fragments to contest Hyper Mjolnir or trade 30 for 1 Permanent Hyper Fragment.";
            } else if (rarity == Rarity::Super) {
                description = zh
                    ? "泰坦：15 个超级碎片兑换 1 小时限时永恒雷神之锤，或兑换 1 个永恒碎片。"
                    : "At the Titan, trade 15 Super Fragments for a 1-hour Eternal Mjolnir or 1 Eternal Fragment.";
            } else {
                description = zh ? "泰坦锻造材料。" : "Titan forging material.";
            }
        }
        if (config.id == "triangle") {
            description = language() == Language::Zh
                ? "主栏每多装备一片同稀有度的三角，该档每片增加自身 80% 的基础伤害。"
                : "Each extra same-tier Triangle on the active bar adds 80% of base damage to each Triangle of that tier.";
        }
        if (petalLendsBasic(config)) {
            const auto basicRarity = crownBasicRarity(rarity);
            const std::string tier = colourMarkup(rarityTr(basicRarity), rarityColor(basicRarity));
            const std::string count = std::to_string(crownBasicCount(rarity));
            description = language() == Language::Zh
                ? "为自己和附近花朵各附加 " + count + " 枚" + tier +
                      "品质的基本花瓣。\n这些花瓣造成的伤害计入你的贡献。"
                : "Adds " + count + " × " + tier +
                      " Basic to your ring and each nearby flower's ring.\nYou receive credit for their damage.";
        }
        static const std::string kRaritySlot = "{rarity}";
        for (std::size_t at = description.find(kRaritySlot); at != std::string::npos;
             at = description.find(kRaritySlot, at)) {
            const std::string tier = colourMarkup(rarityTr(rarity), rarityColor(rarity));
            description.replace(at, kRaritySlot.size(), tier);
            at += tier.size();
        }
        TooltipLine body{description, 12.0};
        body.gapBefore = 10.0;
        body.maxWidth = kTooltipWrapWidth;
        body.markup = true;
        lines.push_back(body);
    }

    if (computerWeapon(config.id)) {
        const bool zh = language() == Language::Zh;
        const auto addSetLine = [&](const char* text) {
            TooltipLine line{text, 12.0, kPaper};
            line.maxWidth = kTooltipWrapWidth;
            lines.push_back(line);
        };
        addSetLine(zh ? "电脑套装：主装备栏中，同阶或更高阶的组件按类别计数。"
                      : "Computer set: count distinct part types of this tier or higher on the active bar.");
        addSetLine(zh ? "六类组件：程序、内存、芯片、电容器、光标、几何体。"
                      : "Six part types: software, RAM, chip, capacitor, cursor, and geometry.");
        addSetLine(zh ? "3/4/5/6 类分别提升 12%/16%/20%/24% 正伤害（含电容放电）。拟态不计数。"
                      : "3/4/5/6 types boost positive damage by 12%/16%/20%/24%, including discharge. Mimic does not count.");
        addSetLine(zh ? "4 类起耐久 +15%（原耐久须大于 1），5 类起装填时间缩短 10%。"
                      : "4+ types give +15% durability if above 1. 5+ types shorten reload by 10%.");
        if (config.id == "bomb") {
            addSetLine(zh ? "普通炸弹的固定爆炸伤害不受套装增幅。"
                          : "Fixed bomb blast damage receives no set damage bonus.");
        }
        if (!computerPart(config.id)) {
            addSetLine(zh ? "这枚花瓣享受套装加成，自身不计作组件。"
                          : "This petal receives set bonuses and contributes no part type.");
        }
    }

    const bool magicStick = config.id == "magic_stick";
    const bool summons = config.petMobIndex != kInvalidIndex || config.id == "pharaoh_s_crown" ||
                         config.id == "magic_blood_sacrifice";
    if (config.id == "corruption" && rarity == Rarity::Zenith) {
        const auto delay = tooltipStatNumber(kCorruptionGamblerDelayMillis / 1000);
        const auto recovery = tooltipStatNumber(kCorruptionGamblerRecoveryMillis / 1000);
        TooltipLine escort{language() == Language::Zh
            ? "生效 " + delay + " 秒后召唤 1 只 Apex 赌徒，仅用接触攻击野怪。占 1 个普通召唤名额，无法叠加。阵亡或收回后冷却 " + recovery + " 秒。"
            : "After " + delay + "s, summon one Apex Gambler. It hits wild mobs by contact only. Uses one standard summon slot. Does not stack. Death or recall starts a " + recovery + "s cooldown.",
            12.0, kStatHealth, 6.0};
        escort.maxWidth = kTooltipWrapWidth;
        lines.push_back(escort);
    }
    if (summons && rarity == Rarity::Zenith) {
        const double healthBonus = ascendantSummonHealthScale(rarity) /
                                   ascendantSummonHealthScale(Rarity::Ascendant) - 1.0;
        const double damageBonus = configuredSummonDamageScale(config, rarity) /
                                   configuredSummonDamageScale(config, Rarity::Ascendant) - 1.0;
        std::string bonus = std::string(magicStick
            ? trEnZh("Per storm vs Apex: HP +", "相比 Apex，沙暴生命 +")
            : trEnZh("Per summon vs Apex: HP +", "相比 Apex，召唤物生命 +")) +
            percentNumber(healthBonus) + "%";
        if (config.petMobIndex == kInvalidIndex || content().mob(config.petMobIndex).damage > 0) {
            bonus += std::string(trEnZh(", contact damage +", "，接触伤害 +")) +
                     percentNumber(damageBonus) + "%";
        }
        TooltipLine comparison{bonus, 12.0, kStatHealth, 6.0};
        comparison.maxWidth = kTooltipWrapWidth;
        lines.push_back(comparison);
    }
    if (rarity == Rarity::Zenith && !summons) {
        const auto& apex = content().petalStats(petalIndex, Rarity::Ascendant);
        std::string gains;
        const auto compare = [&](const char* label, double value, double baseline) {
            if (!(baseline > 0 && value > baseline)) return;
            if (!gains.empty()) gains += trEnZh(", ", "，");
            gains += std::string(label) + " +" + percentNumber(value / baseline - 1.0) + "%";
        };
        compare(trEnZh("base contact damage", "基础接触伤害"), baseDamage,
                petalContactDamage(config, apex, Rarity::Ascendant));
        if (stats.breakable) compare(trEnZh("HP", "生命"), stats.health, apex.health);
        compare(trEnZh("healing", "治疗量"), stats.heal, apex.heal);
        compare(trEnZh("passive healing", "被动治疗"), stats.passiveHealPerSecond, apex.passiveHealPerSecond);
        compare(trEnZh("conditional healing", "条件治疗"), stats.conditionalHealPerSecond, apex.conditionalHealPerSecond);
        compare(trEnZh("shield", "护盾"), stats.shield, apex.shield);
        compare(trEnZh("poison DPS", "每秒毒伤"), stats.poisonPerSecond, apex.poisonPerSecond);
        if (config.id == "magic_eye")
            compare(trEnZh("damage per mana", "每点法力伤害"), magicEyeDamagePerMana(rarity),
                    magicEyeDamagePerMana(Rarity::Ascendant));
        compare(trEnZh("heal bonus", "治疗加成"), stats.healBonus, apex.healBonus);
        compare(trEnZh("poison blocked", "毒伤抵消"), stats.modifiers.poisonArmor, apex.modifiers.poisonArmor);
        compare(trEnZh("spread duration", "分摊时长"), stats.spongeDamageDurationMillis, apex.spongeDamageDurationMillis);
        compare(trEnZh("lightning", "单次雷击伤害"), stats.lightningDamagePerHit, apex.lightningDamagePerHit);
        if (config.id == "capacitor") {
            compare(trEnZh("discharge", "放电伤害"), petalDamageScale(rarity), petalDamageScale(Rarity::Ascendant));
        }
        if (stats.reloadMillis > 0 && stats.reloadMillis < apex.reloadMillis) {
            if (!gains.empty()) gains += trEnZh(", ", "，");
            gains += std::string(trEnZh("base reload", "基础装填时间")) + " -" +
                     percentNumber(1.0 - stats.reloadMillis / apex.reloadMillis) + "%";
        }
        if (!gains.empty()) {
            TooltipLine comparison{trEnZh("Compared with Apex: ", "相比 Apex，") + gains, 12.0, kStatHealth, 6.0};
            comparison.maxWidth = kTooltipWrapWidth;
            lines.push_back(comparison);
        }
    }
    if (technique && technique->technique != HyperTechnique::GhostSight &&
        !(rarity == Rarity::Zenith && (magicStick || config.id == "corruption"))) {
        const bool zh = language() == Language::Zh;
        const bool apexOverride = petalGameplayRarity(rarity) == Rarity::Ascendant &&
            technique != hyperTechniqueInfo(config.id, Rarity::Apex);
        const bool uniqueOverride = rarity == Rarity::Zenith &&
            technique != hyperTechniqueInfo(config.id, Rarity::Ascendant);
        const char* title = uniqueOverride ? trEnZh("Unique technique · ", "唯一机制 · ")
                              : apexOverride ? trEnZh("Apex technique · ", "Apex 机制 · ")
                                        : trEnZh("Hyper technique · ", "超凡机制 · ");
        TooltipLine special{std::string(title) +
                            (zh ? technique->chinese : technique->english), 12.0, kPaper};
        special.gapBefore = 6.0;
        special.maxWidth = kTooltipWrapWidth;
        lines.push_back(special);
        if (rarity != Rarity::Zenith) {
            TooltipLine hint{std::string(zh ? "神秘提示 · " : "Mysterious hint · ") +
                             hyperMysteryHint(technique->technique, zh), 12.0, kPaper};
            hint.alpha = 0.78;
            hint.maxWidth = kTooltipWrapWidth;
            lines.push_back(hint);
        }
    }

    // Dimmed to gardn's 0xffffff90 rather than a pre-mixed grey, and spaced
    // off the description when there is one, off the tier row when there is not.
    TooltipLine hp{std::string(tipHp()) + abbreviate(health), 12.0, kPaper,
                   config.description.empty() ? 10.0 : 4.0};
    hp.alpha = 0.56;
    hp.labelColor = kStatHealth;
    hp.altText = std::string(tipHp()) + exactNumber(health);
    if (!stats.breakable) { hp.text = std::string(tipHp()) + (language() == Language::Zh ? "不可破坏" : "Unbreakable"); hp.altText = hp.text; }
    lines.push_back(hp);

    const bool stinger = config.id == "stinger" || config.id == "magic_stinger" ||
                         config.id == "blood_stinger" || config.id == "magic_blood_stinger";
    const std::string damageLabel = stinger
        ? trEnZh("Contact damage per stinger: ", "单根刺接触伤害：")
        : config.id == "flower"
        ? (language() == Language::Zh ? "花瓣接触伤害：" : "Petal contact damage: ")
        : config.id == "battery" || config.id == "lightning" ||
        config.id == "mecha_missile" || config.id == "magic_peas" || config.id == "bomb" || petalIsLaser(config)
        ? (language() == Language::Zh ? "接触伤害：" : "Contact damage: ") : tipDamage();
    TooltipLine hit{damageLabel + abbreviate(damage), 12.0};
    hit.alpha = 0.56;
    hit.labelColor = kStatDamage;
    hit.altText = damageLabel + exactNumber(damage);
    const bool magicTomato = config.id == "magic_tomato";
    if (petalGrowsOverTime(config) || magicTomato) {
        const double grown = std::round(damage * (magicTomato ? kMagicTomatoGrowth : kTomatoMaxGrowth));
        hit.text = damageLabel + abbreviate(damage) + " ~ " + abbreviate(grown);
        hit.altText = damageLabel + exactNumber(damage) + " ~ " + exactNumber(grown);
    }
    // Blueberries land every hit as lightning: florr's
    // Petal/Attribute/Damage/Lightning, "Damage: X (lightning)" with the
    // note in lightning cyan.
    if (config.lightningDamage) {
        const std::string label = colourMarkup(damageLabel, kStatDamage);
        const std::string note = " " + colourMarkup(tipLightning(), kStatLightning);
        hit.text = label + " " + abbreviate(damage) + note;
        hit.altText = label + " " + exactNumber(damage) + note;
        hit.markup = true;
    }
    const bool omitZeroDamage = magicStick || config.spill.kind == SpillKind::Latrine ||
                                (rarity == Rarity::Zenith && (summons || !stats.breakable));
    if (cryo) {
        lines.emplace_back(language() == Language::Zh
            ? (config.blastDamage > 0 ? "触发时造成爆炸伤害并冻结，不另计接触伤害。" : "触发时只冻结，不造成接触或爆炸伤害。")
            : (config.blastDamage > 0 ? "Deals blast damage and freezes, without a separate contact hit." : "Freezes only. No contact or blast damage."), 12.0);
    } else if (!omitZeroDamage || damage != 0.0) lines.push_back(hit);

    // Wiki Laser: beam DPS is lightning, separate from emitter contact, 10×.
    if (petalIsLaser(config)) {
        const double beam = laserBeamDamagePerSecond(stats);
        const std::string beamLabel = language() == Language::Zh ? "光束伤害：" : "Beam damage: ";
        const std::string note = " " + colourMarkup(tipLightning(), kStatLightning);
        TooltipLine beamLine{beamLabel + abbreviate(beam) + "/s" + note, 12.0};
        beamLine.alpha = 0.56;
        beamLine.labelColor = kStatLightning;
        beamLine.altText = beamLabel + exactNumber(beam) + "/s" + note;
        beamLine.markup = true;
        lines.push_back(beamLine);
    }
    if (config.projectile.present) {
        const bool zh = language() == Language::Zh;
        lines.push_back({zh ? "发射物伤害加成：宠物伤害天赋。" :
            "Projectile damage scales with the Pet Damage talent.", 12.0});
        lines.push_back({zh ? "耐久天赋提高环上花瓣耐久；已发射物使用该阶基础耐久。" :
            "Health talents affect the ring petal. Shots use the tier's base health.", 12.0});
    } else if (!cryo && config.petMobIndex == kInvalidIndex && stats.damage > 0.0) {
        lines.push_back({language() == Language::Zh ? "接触伤害加成：花瓣伤害天赋。" :
            "Contact damage scales with the Petal Damage talent.", 12.0});
    }

    // Burst / passive heal: field value includes kPlayerHealMultiplier (and the
    // Healing talent for the amount the flower actually receives).
    const double healTalent = skills.effectScale(SkillId::Medic);
    if (stats.heal > 0.0) {
        const double heal = std::round(stats.heal * healTalent * kPlayerHealMultiplier);
        TooltipLine line{std::string(tipHeal()) + abbreviate(heal), 12.0};
        line.alpha = 0.56;
        line.labelColor = kStatHeal;
        line.altText = std::string(tipHeal()) + exactNumber(heal);
        lines.push_back(line);
    }
    if (stats.passiveHealPerSecond > 0.0) {
        const double heal =
            std::round(stats.passiveHealPerSecond * healTalent * kPlayerHealMultiplier * 100.0) /
            100.0;
        TooltipLine line{std::string(tipHealPerSec()) + abbreviate(heal), 12.0};
        line.alpha = 0.56;
        line.labelColor = kStatHeal;
        line.altText = std::string(tipHealPerSec()) + oneDecimal(heal);
        lines.push_back(line);
    }
    if (healTalent * kPlayerHealMultiplier != 1.0 && (stats.heal > 0 || stats.passiveHealPerSecond > 0)) {
        const bool zh = language() == Language::Zh;
        const double base = stats.heal > 0 ? stats.heal : stats.passiveHealPerSecond;
        lines.push_back({std::string(zh ? "基础治疗：" : "Base healing: ") + exactNumber(base) +
            (stats.heal > 0 ? "" : (zh ? "/秒" : "/s")),12.0});
        lines.push_back({std::string(zh ? "本服治疗倍率：x" : "Server healing multiplier: x") + oneDecimal(kPlayerHealMultiplier),12.0});
        if (healTalent != 1) lines.push_back({std::string(zh ? "治疗天赋倍率：x" : "Healing talent: x") + oneDecimal(healTalent),12.0});
    }
    if (config.id == "blood_rose") {
        const auto seconds = std::to_string(2 + ladderIndex(rarity));
        lines.push_back({std::string(trEnZh("Self-blindness on absorption: ", "吸收后自身失明：")) +
            seconds + trEnZh("s base (black screen)", " 秒基础时长（黑屏）"), 12.0});
    }
    if (stats.shield > 0.0) {
        const double shield = std::round(stats.shield);
        TooltipLine line{std::string(tipShield()) + abbreviate(shield), 12.0};
        line.alpha = 0.56;
        line.labelColor = kStatGeneric;
        line.altText = std::string(tipShield()) + exactNumber(shield);
        lines.push_back(line);
    }
    if (stats.poisonPerSecond > 0.0 && stats.poisonDurationMillis > 0.0) {
        const double concentration = skills.concentratedPoison() ? kConcentratedPoisonRate : 1.0;
        const double pps = stats.poisonPerSecond * (1.0 + skills.poisonBonus()) * concentration;
        const double secs = stats.poisonDurationMillis / (1000.0 * concentration);
        const char* sep = language() == Language::Zh ? "/秒 · " : "/s · ";
        TooltipLine line{std::string(tipPoison()) + compactCombatStat(pps) + sep + tooltipStatNumber(secs) + "s",
                         12.0};
        line.alpha = 0.56;
        line.labelColor = kStatPoison;
        line.altText =
            std::string(tipPoison()) + tooltipStatNumber(pps) + sep + tooltipStatNumber(secs) + "s";
        lines.push_back(line);
        const bool zh = language() == Language::Zh;
        const bool stacks = contactPoisonStacksByPetal(config.id);
        lines.push_back({stacks
            ? (zh ? "接触毒对怪：不同瓣体可叠加，同一瓣体续时。" : "Contact poison on mobs stacks across petals. The same petal refreshes.")
            : (zh ? "接触毒对怪：同一玩家共用一层，持续更久的替换。" : "Contact poison on mobs shares a layer per player. A later expiry replaces it."), 12.0});
        lines.push_back({zh ? "对玩家：新毒替换旧毒。" : "On players, new poison replaces existing poison.", 12.0});
    }

    if (config.id == "magic_grapes") {
        const char* label = language() == Language::Zh ? "连锁电击中毒持续：" : "Chain lightning poison duration: ";
        TooltipLine line{std::string(label) + tooltipStatNumber(kLightningPoisonDurationMillis / 1000.0) + "s", 12.0};
        line.labelColor = kStatPoison;
        lines.push_back(line);
    }

    // Report the same effective numbers the server uses, including passive
    // effects that do not belong to the petal's contact damage or HP.
    const bool chinese = language() == Language::Zh;
    const auto combatStat = [&](const char* zh, const char* en, double value, std::uint32_t color = kPaper) {
        const std::string label = chinese ? zh : en;
        TooltipLine line{label + compactCombatStat(value), 12.0, color};
        line.altText = label + tooltipStatNumber(value);
        if (color == kPaper) {
            line.alpha = 0.72;
            line.labelColor = kStatGeneric;
        }
        lines.push_back(std::move(line));
    };
    const auto special = [&](const char* zhLabel, const char* enLabel, double value,
                             const std::string& suffix = "", const char* format = nullptr) {
        char number[32];
        if (format) std::snprintf(number, sizeof number, format, value);
        TooltipLine line{std::string(chinese ? zhLabel : enLabel) + (format ? std::string(number) : tooltipStatNumber(value)) + suffix, 12.0};
        line.alpha = 0.72;line.labelColor = kStatGeneric;lines.push_back(line);
    };
    if (config.id == "meteor") {
        const double baseReload = content().petalStats(petalIndex, rarity).reloadMillis;
        special("基础装填：", "Base reload: ", baseReload / 1000.0, "s");
    }
    if (const double upkeep = wornMagicManaPerSecond(config.id, rarity); upkeep > 0.0) {
        special("持续法力消耗：", "Mana upkeep: ", upkeep, "/s", "%.8g");
        lines.push_back({chinese ? "装备时持续生效，破碎期间也会耗蓝。蓝量不足时暂停效果。"
                                 : "Works while equipped, including during reload. Pauses when mana is too low.", 12.0});
    }
    if (config.id == "capacitor") {
        special("满蓄力基础放电伤害：", "Base discharge at full charge: ",
                kCapacitorChargeLimit * petalDamageScale(rarity));
    }
    if (config.id == "mimic" || config.id == "magic_mimic" || config.id == "fission" ||
        config.id == "arctic_fission" || config.id == "magic_arctic_fission") {
        TooltipLine note{chinese ? "拟态复制裂变时，按拟态品质判断能否裂变。右侧花瓣保留自身品质。"
                                 : "When Mimic copies Fission, its tier limits eligible targets. The petal on the right keeps its own tier.", 12.0};
        note.maxWidth = kTooltipWrapWidth;
        lines.push_back(note);
    }
    if (config.id == "mimic") {
        lines.push_back({chinese ? "首槽从主栏最后一个已解锁槽向左找。连续拟态可接力，遇空槽停止。" :
            "The first slot wraps to the last unlocked primary slot. Mimics chain left until a gap.",12.0});
        lines.push_back({chinese ? "重瓣按拟态所在槽计算，不继承来源槽的额外数量。" :
            "Duplicator uses the mimic's own slot, not the copied slot.",12.0});
    }
    if (config.id == "magic_arctic_splitter") {
        special("后续轨道内拉偏移：", "Inward offset for following orbit: ",
                arcticOrbitSeparation(rarity), "", "%.1f");
        lines.push_back({chinese ? "装备时调整右侧花瓣的轨道，无需消耗法力。"
                                 : "Adjusts the orbit of petals to its right while equipped. Costs no mana.", 12.0});
    } else if (config.id == "arctic_splitter") {
        special("后续轨道外推偏移：", "Outward offset for following orbit: ",
                arcticOrbitSeparation(rarity), "", "%.1f");
    }
    if (petalLendsBasic(config)) {
        const auto basicIndex = content().petalIndex(kCrownLentPetalId);
        if (basicIndex != kNoPetal) {
            const auto borrowedTier = crownBasicRarity(rarity);
            const auto basicStats = content().petalStats(basicIndex, borrowedTier);
            const double baseDamage = petalContactDamage(content().petal(basicIndex), basicStats, borrowedTier);
            special("借出基本每枚基础伤害：", "Base damage per loaned Basic: ", baseDamage);
            special("借出基本每枚基础生命：", "Base health per loaned Basic: ", basicStats.health);
            special("借出基本基础装填：", "Base reload for a loaned Basic: ",
                    basicStats.reloadMillis / 1000.0, "s");
        }
    }
    if (config.id == "void_horn") {
        special("当前召唤物伤害：+", "Summon damage at this rarity: +",
                voidHornBonusPercent(rarity), "%", "%.1f");
    }
    if (stats.flowerHealthBonus > 0) special("增加花朵生命：+", "Flower health: +", stats.flowerHealthBonus);
    if (magicTomato) {
        char cost[32];
        std::snprintf(cost, sizeof cost, "%g", magicTomatoRipeningMana(rarity));
        lines.push_back({std::string(chinese ? "催熟消耗法力：" : "Mana to ripen: ") + cost, 12.0});
    }
    if (config.id == "palm_leaf" || config.id == "magic_palm_leaf") {
        char rate[32];
        std::snprintf(rate, sizeof rate, "%g", palmLeafShieldPerSecond(rarity));
        TooltipLine line{std::string(chinese ? "回盾/秒：" : "Shield restored per second: ") + rate, 12.0};
        line.alpha = 0.72;
        line.labelColor = kStatGeneric;
        lines.push_back(line);
        special("回盾上限（最大生命）：", "Shield recovery cap (% of max health): ",
                100.0 * kPalmLeafShieldCapFraction, "%");
    }
    if (config.passivePetHeal > 0.0) {
        special("每只召唤物回血/秒：", "Healing per summon per second: ",
                passivePetHealAmount(config, rarity) * 1000.0 / kPassivePetHealIntervalMillis);
    }
    if (config.id == "magic_crystal_leaf") {
        special("每只召唤物护盾：", "Shield per summon: ", crystalLeafShieldAmount(rarity));
        special("护盾上限（召唤物最大生命）：", "Shield cap (% of summon max HP): ",
                kCrystalLeafShieldCap * 100.0, "%");
        special("每次补盾耗蓝：", "Mana per shield refresh: ", crystalLeafShieldMana(rarity));
        special("护盾持续：", "Shield duration: ", kSupportShieldDurationMillis / 1000.0, "s");
    }
    if (config.id == "magic_chromosome") {
        special("每片花瓣单份护盾：", "Shield per petal per charge: ", chromosomeShieldAmount(rarity));
        special("每份护盾耗蓝：", "Mana per shield charge: ", chromosomeShieldMana(rarity));
        special("每次最多发放份数：", "Maximum charges per pulse: ", 2);
        special("护盾上限（花瓣最大生命）：", "Shield cap (% of petal max HP): ",
                kChromosomeShieldCap * 100.0, "%");
        special("护盾持续：", "Shield duration: ", kSupportShieldDurationMillis / 1000.0, "s");
    }
    if (config.id == "chloroplast")
        special("护盾补充量：+", "Shield gain: +", chloroplastShieldBonus(rarity) * 100.0, "%");
    if (config.id == "stem_cell") {
        special("每次跨生命阈值的基础回血概率：", "Base heal chance per HP threshold: ",
                stemCellHealChance(rarity) * 100.0, "%");
        special("回血概率上限：", "Heal chance cap: ", kStemCellHealChanceCap * 100.0, "%");
    }
    if (config.id == "magic_starfish") {
        special("魔力低于一半时每秒回魔：", "Mana per second below half mana: ",
                magicStarfishManaPerSecond(rarity));
        special("魔力低于一半时额外每秒回血：", "Additional healing per second below half mana: ",
                magicStarfishHealPerSecond(rarity));
    }
    if (config.id == "magic_void_zodiac") {
        special("主栏每片增加的基础耗魔：+", "Base mana cost increase per active copy: +",
                magicZodiacManaSurcharge(rarity) * 100.0, "%");
        lines.push_back({chinese ? "同栏多片加成相加，再结算法力消耗减免。"
                                 : "Add active copies together, then apply mana cost reductions.", 12.0});
    }
    if (config.id == "magic_dna") {
        special("魔法宠物变为奥术的概率：", "Arcane chance per magical hatchling: ", kMagicDnaArcaneHatchChance * 100.0, "%");
        lines.push_back({language() == Language::Zh
            ? "需消耗法力完成装填，花瓣就绪时才生效。"
            : "Requires mana to reload. Takes effect while the petal is ready.", 12.0});
    }
    if (config.id == "dna" || config.id == "magic_dna") {
        special("单片每次孵化基础突变概率：", "Base mutation chance per hatch with one DNA: ",
                kDnaChancePerSource * 100.0, "%");
        lines.push_back({chinese
            ? "对可突变的蛋，实际概率为基础概率 × 符合品质的 DNA 片数 × 角色总幸运（至少为 1）。"
            : "For eggs that can mutate, multiply the base chance by eligible DNA copies and your total Luck (at least 1).", 12.0});
    }
    if ((config.id == "dna" || config.id == "magic_dna") && petalGameplayRarity(rarity) == Rarity::Ascendant) {
        special("每片为原生 Apex 蛋宠增加生命与伤害：+", "Health and damage per copy for eggs that hatch at Apex: +",
                kApexDnaStrengthPerSource * 100.0, "%");
        special("原生 Apex 蛋宠加成上限：+", "Apex hatchling bonus cap: +",
                kApexDnaStrengthPerSource * kApexDnaStrengthMaxSources * 100.0, "%");
    }
    if (config.id == "oxygen" || config.id == "void_cyanide") {
        if (config.id == "oxygen")
            special("每次延长已有灼烧：", "Existing burn extension per hit: ",
                    oxygenBurnExtensionMillis(rarity) / 1000.0, "s");
        else
            special("每次延长已有中毒：", "Existing poison extension per hit: ",
                    cyanidePoisonExtensionMillis(rarity) / 1000.0, "s");
        special("延长后的剩余时间上限：", "Extension cap on remaining time: ",
                kAfflictionExtensionCapMillis / 1000.0, "s");
    }
    if (config.id == "monstera") {
        special("范围治疗（每秒）：", "Area healing per second: ",
                monsteraHealPerSecond(rarity) * healTalent * kPlayerHealMultiplier);
        special("治疗半径：", "Healing radius: ", monsteraHealRadius(rarity));
    }
    if (config.id == "rna") {
        char bonus[16];
        std::snprintf(bonus, sizeof bonus, "%g%%", rnaPetSpeedBonus(rarity) * 100.0);
        TooltipLine line{std::string(chinese ? "宠物移速：+" : "Pet movement speed: +") + bonus, 12.0};
        line.alpha = 0.72;
        line.labelColor = kStatGeneric;
        lines.push_back(line);
    }
    if (config.id == "iodine") {
        special("每跳基础治疗：", "Base healing per pulse: ",
                iodineHealAmount(rarity) * kPlayerHealMultiplier);
        special("治疗间隔：", "Healing interval: ", kIodineHealIntervalMillis / 1000.0, "s");
        special("治疗半径：", "Healing radius: ", iodineHealRadius(rarity));
    }
    if (config.id == "magic_iodine") {
        special("每跳基础回魔：", "Base mana restored per pulse: ", 2.0 * petalManaScale(rarity));
        special("回魔间隔：", "Mana pulse interval: ", kIodineHealIntervalMillis / 1000.0, "s");
        special("回魔半径：", "Mana pulse radius: ", iodineHealRadius(rarity));
    }
    if(config.burrowDurationMillis>0){
        special("潜地准备：", "Burrow charge: ",
                config.burrowChargeMillis * hyperAmount(technique, HyperTechnique::QuickDig) / 1000.0, "s");
        special("潜地持续：", "Burrow duration: ",config.burrowDurationMillis/1000.0,"s");
        lines.push_back({chinese?"准备后按防御潜地。墙体依然阻挡移动。":"Defend after charging to burrow. Walls remain solid.",12.0});
    }
    if(config.id=="arctic_nuke") {
        special("整套爆炸基础总预算：", "Total base blast budget: ",210.0 * referenceOffenseScale(config, rarity));
        lines.push_back({chinese?"主爆炸约占总伤害的64%，其余由外围子爆炸平分。子爆炸数量增加时，整套总伤害不变。":"The main blast deals about 64% of the total damage. The sub-blasts share the rest. More sub-blasts leave the total damage unchanged.",12.0});
    }
    if (config.id == "bubble_bomb" || config.id == "magic_bubble_bomb") {
        const bool magic = config.id == "magic_bubble_bomb";
        const double radius = bubbleBombBaseRadius(rarity, magic);
        special("单次爆炸基础伤害：", "Base damage per blast: ",
                magic ? magicBubbleBombBaseDamage(rarity) : bubbleBombBaseDamage(rarity));
        special("爆炸击退倍率：", "Blast knockback: ", bubbleBombKnockbackScale(rarity, magic), "x");
        special("基础爆炸半径：", "Base blast radius: ", radius);
        special("击退半径（含天赋）：", "Knockback radius with talents: ",
                radius + skills.statScale(SkillId::ExplosionReach));
    }
    if (config.id == "yggdrasil" || config.id == "bloom")
        special("复活目标获得的无敌时间：", "Invulnerability granted to revived allies: ",
                kRespawnInvulnerabilitySeconds, "s");
    if (config.id == "magic_arctic_fission") {
        special("裂变自身基础生成耗魔：", "Base mana to form Fission: ", stats.requiredMana, "", "%.8g");
        lines.push_back({chinese ? "宝珠回蓝不算破碎，魔法棉花也不会触发分裂。"
                                 : "Mana Orb delivery and Magic Cotton do not trigger splits.", 12.0});
        const std::string second = std::to_string(magicFissionFragmentBudget(rarity) - 2);
        lines.push_back({chinese ? "每个原花瓣的两批碎片：2 片、" + second + " 片"
                                 : "Fragments per original petal: 2 in the first wave, " + second +
                                       " in the second.", 12.0});
    }
    const double explosionReach = skills.statScale(SkillId::ExplosionReach);
    if (config.id == "bomb" && config.blastRadiusPerTier <= 0.0)
        special("单次爆炸基础伤害：", "Base damage per blast: ", kFallbackBombBlastDamage);
    if (config.id == "gas_bomb" || config.id == "magic_gas_bomb") {
        special("单次爆炸基础伤害：", "Base damage per blast: ", gasBombBaseBlastDamage(config, rarity));
        combatStat("毒气基础伤害/秒：", "Base gas poison damage per second: ", gasBombBasePoisonPerSecond(config, rarity));
        special("中毒持续：", "Poison duration: ", kGasBombPoisonDurationMillis / 1000.0, "s");
        special("爆炸半径（含天赋）：", "Blast radius with talents: ", gasBombBaseRadius(config, rarity) + explosionReach);
    } else if (config.blastRadiusPerTier > 0.0) {
        special("单次爆炸基础伤害：", "Base damage per blast: ",
                config.blastDamage * referenceOffenseScale(config, rarity));
        if (config.blastChance < 1.0)
            special("爆炸概率：", "Explosion chance: ", config.blastChance * 100.0, "%");
        if (!isFireBomb(config)) {
            const double radius = config.blastRadiusPerTier * (1 + ladderIndex(rarity));
            special("爆炸半径（含天赋）：", "Blast radius with talents: ", radius + explosionReach);
        }
    }
    if (config.burnPerSecond > 0.0 && config.burnMillis > 0.0) {
        special("基础灼烧伤害/秒：", "Base burn damage per second: ", petalBaseBurnRate(config, rarity));
        special("灼烧持续：", "Burn duration: ", config.burnMillis / 1000.0, "s");
    }
    if (config.id == "magic_cherry" || config.id == "magic_grapes" ||
        config.id == "magic_arctic_blueberries") {
        // PetalSystem::strikeLightning counts the initial hit separately.
        special("每目标基础雷伤：", "Base lightning per target: ", 3.0 * referenceOffenseScale(config, rarity));
        special("最多额外跳跃：", "Max extra jumps: ", config.id == "magic_cherry" ? 5 : 3);
        special("连锁距离：", "Chain reach: ", kChainSearchRange * .6);
    }
    if (config.id == "magic_arctic_blueberries") {
        special("连锁闪电基础灼烧伤害/秒：", "Chain lightning base burn damage per second: ",
                magicBlueberryLightningBurnRate(config, rarity));
        special("连锁闪电灼烧持续：", "Chain lightning burn duration: ",
                kLightningBurnDurationMillis / 1000.0, "s");
    }
    if (isFireBomb(config)) {
        char burnRate[32];
        std::snprintf(burnRate, sizeof burnRate, "%.8g",
                      fireBombBaseBurnRate(config) * referenceOffenseScale(config, rarity));
        TooltipLine burn{std::string(chinese ? "每层基础燃烧伤害/秒：" : "Base burn damage per second per stack: ") +
                         burnRate, 12.0};
        burn.alpha = 0.72;
        burn.labelColor = kStatGeneric;
        lines.push_back(burn);
        special("燃烧持续时间：", "Burn duration: ", kFireBombBurnMillis / 1000.0, "s");
        special("燃烧半径：", "Burn radius: ", fireBombRadius(config, rarity) + explosionReach);
        if (config.id == "magic_void_fire_bomb") {
            lines.push_back({trEnZh("Each distinct fire field applies one stack, outside the normal fire-bomb limit. The shared burn limit still applies.",
                                   "每片独立火场计一层，会刷新自身。普通燃烧炸弹的三层上限不适用，仍受通用灼烧上限。"), 12.0});
        } else {
            special("同一玩家对单个目标的叠火上限：", "Max stacks per player on one target: ",
                    kFireBombBurnLayers);
        }
    }
    if (config.spill.kind != SpillKind::None) {
        special("基础最大半径：", "Base maximum pool radius: ", spillBaseRadius(config.spill, rarity), "", "%.8g");
        if (config.spill.growthPerSecond(rarity) > 0.0)
            special("基础扩散速度：", "Base radial growth: ", config.spill.growthPerSecond(rarity), "/s", "%.8g");
        const double radius = spillBaseRadius(config.spill, rarity);
        if (const double reach = skills.effectScale(SkillId::FluidReach); reach > 1.0)
            special("流体半径（仅计天赋）：", "Spill radius with talent only: ", radius * reach);
        special("液池持续：", "Pool lifetime: ", spillLifetimeMillis(config.spill) / 1000.0, "s");
        special("每朵花同时铺池上限：", "Active pools per flower: ", kFluidPoolLimit);
        if (!config.spill.onHit && config.spill.chargeMillis > 0.0) {
            const double rate = skills.effectScale(SkillId::SpillRate) * skills.effectScale(SkillId::SecondaryReload);
            special("铺池准备时间：", "Pool charge time: ",
                    std::max(config.spill.chargeMillis / rate, net::kTickMillis) / 1000.0, "s");
        }
        if (config.id == "acid" || config.id == "lava" ||
            config.id == "acid_bomb" || config.id == "lava_bomb") {
            TooltipLine trigger{config.spill.onHit
                ? (chinese ? "命中野怪或训练木桩时，在目标脚下铺池。"
                           : "Hitting a wild mob or practice dummy creates a pool at its feet.")
                : (chinese ? "花瓣出现并准备完成后，按攻击或防御在花瓣所在处铺池。提前破损时没有池。"
                           : "After the petal spawns and charges, attack or defend to place a pool at the petal. Breaking early leaves no pool."),
                12.0};
            trigger.maxWidth = kTooltipWrapWidth;
            lines.push_back(trigger);
            TooltipLine reach{chinese
                ? "泡沫皂加快液池向外扩散。流体范围天赋扩大覆盖。"
                : "Foam Soap speeds up spreading. Fluid Reach scales the pool coverage.",
                12.0};
            reach.maxWidth = kTooltipWrapWidth;
            lines.push_back(reach);
        }
        if (config.spill.kind == SpillKind::Elixir) {
            special("液池基础治疗/秒：", "Base pool healing per second: ",
                    config.spill.strength * petalHealScale(rarity));
        } else if (config.spill.kind != SpillKind::Blood) {
            const double scale = config.spill.onHit || config.spill.kind == SpillKind::Nitrogen
                ? petalStrengthScale(rarity) : referenceOffenseScale(config, rarity);
            const double basePoolDamage = config.spill.strength * scale * fluidDamageScale(config.spill.kind);
            if (config.spill.kind == SpillKind::Latrine) {
                combatStat("单滩基础毒伤/秒：", "Base poison per second per pool: ", basePoolDamage);
            } else if (config.spill.kind == SpillKind::Acid) {
                combatStat("酸池基础毒伤/秒：", "Base acid pool poison damage per second: ", basePoolDamage);
            } else if (config.spill.kind == SpillKind::Lava) {
                special("熔岩基础灼烧/秒：", "Base lava pool burn damage per second: ", basePoolDamage);
            } else {
                special("液池基础伤害/秒：", "Base pool damage per second: ", basePoolDamage);
            }
            if (technique && technique->technique == HyperTechnique::AcidPoolBoost) {
                special("专属酸池伤害/秒：", "Pool damage per second with technique: ",
                        basePoolDamage * technique->amount);
                TooltipLine duration{std::string(chinese ? "酸池持续时间：" : "Pool duration: ") +
                                     reloadSeconds(spillLifetimeMillis(config.spill)), 12.0};
                duration.alpha = 0.72;
                duration.labelColor = kStatGeneric;
                lines.push_back(duration);
            }
        }
    }
    if (config.id == "void_dizzy") {
        special("直接伤害与溢出伤害：+", "Direct and spill damage: +",
                voidDizzyDamageBonus(rarity) * 100.0, "%", "%.0f");
        TooltipLine scope{trEnZh("Regular projectile hits gain no bonus. Direct petal hits and eligible spills still gain it.",
                                    "常规发射物命中不加伤；花瓣近身直接命中与符合条件的溢出伤害仍加成。"), 12.0};
        scope.maxWidth = 260.0;
        lines.push_back(std::move(scope));
    }
    if (config.id == "wound") {
        special("未破损时直接伤害：+", "Direct damage while intact: +",
                woundDirectDamageBonus(rarity) * 100.0, "%", "%.0f");
    }
    if (config.id == "void_soap") {
        special("前两块各自增加液池半径：+", "Pool radius per soap for the first two: +", soapCoverageBonus(rarity) * 100.0, "%");
        special("液池扩散速度：+", "Liquid spread speed: +", soapSpillRateBonus(rarity) * 100.0, "%", "%.8g");
        TooltipLine stacking{chinese ? "按肥皂强度排序。第三块起，依次获得各自半径加成的 1/2、1/3、1/4……扩散速度直接相加。"
                                    : "Strongest soaps count first. From the third soap onward, radius bonuses contribute 1/2, 1/3, 1/4, and so on. Spread speed adds up.", 12.0};
        stacking.maxWidth = kTooltipWrapWidth;
        lines.push_back(std::move(stacking));
    }
    if (config.id == "spikeball" || config.id == "arctic_pinecone") {
        const double burst = stats.damage * damageScale;
        special("每次散射针数：", "Needles per burst: ", spikeballNeedleCount(config));
        special("单针伤害：", "Damage per needle: ", burst / spikeballNeedleCount(config));
        special("全针命中合计：", "All needles combined: ", burst);
    }
    if ((rarity == Rarity::Super || rarity == Rarity::Unique) &&
        shopSellsPetal(petalIndex) && petalComesAt(config, rarity)) {
        special("星星商店原价：", "Star shop base price: ", shopPrice(petalIndex, rarity), "", "%.0f");
        if (rarity == Rarity::Super) {
            TooltipLine discount{chinese
                ? "超级每张卡原价概率 80%，九折、八折、七折各约 6.67%。"
                : "Super offers: 80% full price. Each of 10%, 20% and 30% off has about a 6.67% chance.", 12.0};
            discount.maxWidth = kTooltipWrapWidth;
            lines.push_back(std::move(discount));
        }
    }
    if (config.id == "opal" || config.id == "void_opal") {
        special("同档花瓣暴击率：", "Equal-tier petal crit chance: ",
                opalGrantedCritChance(rarity) * 100.0, "%", "%.2f");
        special("同档花瓣暴击伤害倍率：", "Equal-tier petal crit multiplier: ",
                opalGrantedCritMultiplier(rarity), "×", "%.8g");
        TooltipLine rule{chinese
            ? "覆盖同档及以下的花瓣接触与花瓣发射物。两种蛋白石覆盖同档时只判定一次。"
            : "Covers equal or lower-tier petal contact and petal projectiles. Overlapping Opals grant one roll.", 12.0};
        rule.maxWidth = kTooltipWrapWidth;
        lines.push_back(std::move(rule));
        TooltipLine extra{chinese
            ? "进攻液池生成时判定。召唤物自身的攻击不继承，已有暴击的接触效果沿用自身规则。"
            : "Offensive pools roll on creation. Summoned mobs do not inherit it. Contact effects with built-in crit keep their own rules.", 12.0};
        extra.maxWidth = kTooltipWrapWidth;
        lines.push_back(std::move(extra));
    }
    if (config.id == "opal" || config.id == "void_opal" || config.id == "ruby") {
        lines.push_back({chinese ? "主栏被动：破碎装填时仍生效，移出主栏后结束。"
                                 : "Active-slot passive: stays active during reload and ends when removed.", 12.0});
    }
    if (stats.flowerRadiusBonus > 0) special("增加花朵半径：+", "Flower radius: +", stats.flowerRadiusBonus);
    if (stats.summonRangeBonus > 0) special("召唤物追击范围：+", "Summon pursuit range: +", stats.summonRangeBonus);
    if (stats.passiveManaDrain > 0) special("每秒法力消耗：", "Mana drain per second: ", stats.passiveManaDrain);
    if (!petalSharesFlowerDamage(config) && stats.modifiers.maxHealth != 1.0)
        special("最大生命：", "Max health: ", (stats.modifiers.maxHealth - 1.0) * 100.0, "%");
    if (config.id == "void_relativity" || config.id == "magic_void_relativity") {
        const bool magic = config.id == "magic_void_relativity";
        const double percent = magic ? 10.0 + 7.0 * petalEffectTier(rarity)
                                     : (voidRelativityMaxReloadScale(rarity) - 1.0) * 100.0;
        if (magic)
            special("二次蓄力计时最高加速：+", "Maximum secondary charge rate: +", percent, "%", "%.0f");
        else
            special("装填计时最高加速：+", "Maximum reload rate: +", percent, "%", "%.0f");
        TooltipLine speed{chinese
            ? "实际加速 = 上述上限 × min(当前移速 ÷ 五倍基础移速, 1)。同种取最高加成。"
            : "Actual bonus = cap × min(current speed / (5 × base speed), 1). Uses the highest bonus of the same type.", 12.0};
        speed.maxWidth = kTooltipWrapWidth;
        lines.push_back(std::move(speed));
    }
    if (config.id == "void_gunpowder") {
        special("导弹飞行速度：+", "Missile flight speed: +", voidGunpowderMissileSpeedBonus(rarity), "%");
        TooltipLine scope{chinese
            ? "适用于导弹、魔法导弹和机甲导弹等导弹花瓣。提高飞行速度，射程不变。"
            : "Missile, Magic Missile and Mecha Missile fly faster with the same range.", 12.0};
        scope.maxWidth = kTooltipWrapWidth;
        lines.push_back(std::move(scope));
    }
    if (config.id == "void_powder") {
        const double speed = stats.modifiers.speed * (1.0 + voidPowderFlatSpeed(rarity) / kPlayerMaxSpeed);
        special("单枚移速加成：+", "Speed bonus with one equipped: +", (speed - 1.0) * 100.0, "%", "%.1f");
    } else if (stats.modifiers.speed != 1.0) {
        special("移速变化：", "Movement speed: ", (stats.modifiers.speed - 1.0) * 100.0, "%");
    }
    if (config.id == "air" || config.id == "magic_air") {
        const double extraReach = kPlayerBaseRadius * (std::min(stats.modifiers.playerRadius, kMaxPlayerSizeScale) - 1.0);
        special("单枚待机时花瓣环半径增加：", "Extra resting orbit radius with one equipped: ", extraReach);
        special("花朵半径叠加倍率上限：", "Maximum stacked flower radius: ", kMaxPlayerSizeScale, "x");
        lines.emplace_back(chinese ? "占用花瓣环的一个位置，自身不会生成环绕花瓣。"
                                   : "Reserves one position on the ring and creates no orbiting petal.", 12.0);
    }
    if (stats.modifiers.playerRadius != 1.0)
        special("花朵半径变化：", "Flower radius: ", (stats.modifiers.playerRadius - 1.0) * 100.0, "%");
    if (stats.modifiers.rotationSpeed != 1.0) {
        const double spinBonusPercent = (stats.modifiers.rotationSpeed - 1.0) * 100.0;
        special("旋转速度变化：", "Rotation speed: ", spinBonusPercent, "%");
        if (technique && technique->technique == HyperTechnique::FastOrbit) {
            special("攻击时旋转速度变化：", "Rotation speed while attacking: ",
                    spinBonusPercent * hyperAmount(technique, HyperTechnique::FastOrbit), "%");
        }
    }
    if (config.id == "golden_cactus") {
        special("花瓣最大耐久：+", "Maximum petal durability: +",
                goldenCactusDurabilityBonus(rarity) * 100.0, "%");
    }
    if (config.id == "dead_leaf") {
        special("花瓣耐久：+", "Petal durability: +", deadLeafDurabilityBonus(rarity) * 100.0, "%");
        lines.push_back({chinese ? "重装时间 +5%，耐久与金仙人掌只取最高加成。"
                                 : "Reload time +5%. Only the strongest durability bonus from Dead Leaf or Golden Cactus applies.", 12.0});
    }
    if (stats.modifiers.attackRange > 0) special("攻击范围：+", "Attack range: +", stats.modifiers.attackRange);
    if (config.id == "ring_magnet") {
        special("牵引半径：", "Pull radius: ", stats.modifiers.magnetism);
        lines.push_back({chinese ? "普通磁铁扩大直接拾取范围；戒指的牵引半径单独计算。"
                                 : "Normal magnets extend direct pickup range. The ring has its own pull radius.", 12.0});
    } else if (stats.modifiers.magnetism > 0) {
        special("拾取范围：+", "Pickup range: +", stats.modifiers.magnetism);
    }
    if (config.id == "magic_yggdrasil") {
        lines.push_back({chinese ? "抵挡致命伤后的生命：最大生命的 10%，至少 1 点。"
                                 : "Health after a lethal hit: 10% of maximum health, minimum 1 HP.", 12.0});
    }
    if (config.id == "pharaoh_s_crown") {
        const auto summonRarity = pharaohCrownSummonLabelRarity(rarity);
        const auto seconds = std::to_string(pharaohCrownSummonSeconds(rarity));
        lines.push_back({chinese ? "存活／致命伤后续命：各 " + seconds + " 秒"
                                 : "Lifetime / after lethal damage: " + seconds + " s each", 12.0});
        lines.push_back({std::string(chinese ? "召唤物稀有度：" : "Summon rarity: ") +
                         rarityTr(summonRarity), 12.0, rarityColor(summonRarity)});
        const auto mummy = content().mobIndex("mummy_beetle");
        if (mummy != kInvalidIndex) {
            const auto stats = pharaohCrownCombatStats(config, content().mob(mummy), rarity, &skills);
            combatStat("召唤物生命：", "Summon health: ", stats.health);
            combatStat("召唤物接触伤害：", "Summon contact damage: ", stats.contactDamage);
        }
    }
    if (config.id == "magic_blood_sacrifice") {
        const auto summonRarity = configuredSummonRarity(config, rarity);
        lines.push_back({std::string(chinese ? "召唤物稀有度：" : "Summon rarity: ") +
                         rarityTr(summonRarity), 12.0, rarityColor(summonRarity)});
    }
    if (config.petMobIndex != kInvalidIndex) {
        const auto& summon=content().mob(config.petMobIndex);
        const bool apex=ladderRarity(rarity)==Rarity::Apex;
        const auto summonRarity = rarity == Rarity::PermanentHyper && petalIsEgg(config) && !config.petSummonTiers
            ? rarity : configuredSummonRarity(config, rarity);
        const auto statsTier = configuredSummonStatsRarity(config, rarity);
        const double summonScale = petalStatScale(statsTier) * configuredSummonStrength(config, rarity, &skills, slot) *
            eggSummonCombatScale(config) * hyperSummonPromotionScale(config, statsTier);
        TooltipLine pet{std::string(chinese ? "召唤：" : "Summons: ") +
            mobNameTr(content().mob(config.petMobIndex).id, content().mob(config.petMobIndex).name.c_str()) +
            " x" + std::to_string(configuredSummonCount(config, rarity, &skills, slot)),12.0};lines.push_back(pet);
        if (config.petLifetimeMillis <= 0.0 && summonUsesDuplicator(config)) {
            special("每次基础孵化数量：", "Base hatch count: ",
                    configuredSummonCount(config, rarity, nullptr, -1));
            const auto brood = config.rarityOverrides[ladderIndex(rarity)].petCount.value_or(config.petCount);
            if (brood == 1 && config.stackable) {
                const bool high = petalTier(rarity) >= rarityIndex(Rarity::Unique);
                lines.push_back({chinese
                    ? (high ? "单枚蛋：重瓣四级仅主栏最左槽生效。" : "单枚蛋：重瓣三级起仅主栏最左槽生效。")
                    : (high ? "Single egg: Duplicator IV, first active slot only." :
                              "Single egg: Duplicator III+, first active slot only."), 12.0});
            }
            if (slot < 0) {
                const int first = configuredSummonCount(config, rarity, &skills, 0);
                const int other = configuredSummonCount(config, rarity, &skills, 1);
                if (first != other) {
                    special("主栏左一孵化数量：", "Hatch count in the first active slot: ", first);
                    special("主栏其他槽孵化数量：", "Hatch count in other active slots: ", other);
                }
            }
        }
        if (fixedBroodEgg(config)) {
            lines.push_back({chinese ? "重瓣不增加这枚蛋的孵化数量，按槽位计算。" :
                "Duplicator does not increase this egg's hatch count per slot.",12.0});
        }
        const double summonHealth = summon.health * summonScale * summon.petHealthScale *
            kSummonedMobHealthScale * skills.healthScale(SkillId::Summoner) *
            eggSummonHealthScale(config) * ascendantSummonHealthScale(rarity);
        lines.push_back({std::string(chinese ? "召唤物稀有度：" : "Summon rarity: ") + rarityTr(summonRarity), 12.0});
        if (rarity == Rarity::PermanentHyper && petalIsEgg(config) && statsTier == Rarity::Apex) {
            lines.push_back({chinese ? "永久指蛋不会到期，召唤物按超凡档计算。"
                                    : "The egg never expires. Stats use the Hyper tier.", 12.0});
        }
        const double summonContactDamage = hatchContactBase(config, summon) * summonScale * summon.petDamageScale *
            summonDamageScale(config, rarity) * configuredSummonDamageScale(config, rarity) *
            skills.effectScale(SkillId::PetDamage);
        if (magicStick) {
            combatStat("单只沙暴生命：", "HP per storm: ", summonHealth, kStatHealth);
            combatStat("单只沙暴接触伤害：", "Contact damage per storm: ", summonContactDamage, kStatDamage);
        } else {
            combatStat("召唤物生命：", "Summon health: ", summonHealth);
            combatStat("召唤物接触伤害：", "Summon contact damage: ", summonContactDamage);
        }
        const auto& species = content().mob(config.petMobIndex);
        if (species.segmentCount > 0 && !species.sharedSegmentHealth &&
            species.segmentBodyIndex != kInvalidIndex) {
            const auto count = std::to_string(species.segmentCount);
            lines.push_back({chinese ? "以上为头部数值，另有最多 " + count + " 节身体，各自受伤。"
                                     : "Head stats shown. Up to " + count + " body segments take damage separately.", 12.0});
        }
        if (config.id == "jurassic_fossil_egg")
            lines.push_back({chinese ? "外围三根骨头仅作装饰，没有独立伤害或耐久。" :
                "The three orbiting bones are decorative. No separate damage or health.", 12.0});
        if (config.id == "jurassic_volcano_egg")
            lines.push_back({chinese ? "外围四块岩石仅作装饰，没有独立伤害或耐久。" :
                "The four orbiting rocks are decorative with no damage or health.", 12.0});
        if (config.id == "arctic_nuke_egg") {
            special("每只核弹基础爆炸半径：", "Base blast radius per nuke: ", summon.deathBlastRadius);
            TooltipLine burst{chinese
                ? "每只核弹被击败时在原地爆炸一次，仅命中范围内的野怪，基础爆炸伤害与该核弹接触伤害相同。"
                : "Each nuke explodes once where it is defeated. The blast hits only wild mobs in range and deals the nuke's contact damage before reductions.",
                12.0};
            burst.maxWidth = kTooltipWrapWidth;
            lines.push_back(std::move(burst));
        }
        if (isPermanentSandstormStick(config) || config.id == "arctic_snow_stick") {
            TooltipLine use{trEnZh("Equip in an active slot to summon automatically. Leave room under the pet cap.",
                                  "放入主装备栏后自动召唤。召唤已满时，需要先腾出名额。"), 12.0};
            use.maxWidth = kTooltipWrapWidth;
            lines.push_back(std::move(use));
        }
        if (config.id == "magic_stick") {
            special("普通召唤物共用上限：", "Shared standard summon cap: ", kMaxPetEntitiesPerPlayer);
            TooltipLine cap{trEnZh("Other standard summons use the same cap. Permanent sandstorms reserve their places first.",
                                  "其他普通召唤物也会占用名额，常驻沙尘暴优先占位。"), 12.0};
            cap.maxWidth = kTooltipWrapWidth;
            lines.push_back(std::move(cap));
        }
        if(apex && petalIsEgg(config))lines.push_back({chinese?"H护甲：己方召唤物受到不高于蛋稀有度的野怪体伤时，单次最多损失35%最大生命；不抵挡玩家、毒素或技能。":"H escort armour: wild body hits up to the egg tier deal at most 35% of summon max health per hit; no protection from players, poison or abilities.",12.0});
        if(config.id=="egg"||config.id=="beetle_egg")lines.push_back({chinese?"蛋壳不造成接触伤害；蛋壳破碎不会收回已孵化召唤物。":"The shell deals no contact damage; breaking it does not recall hatched pets.",12.0});
        if (config.petLifetimeMillis > 0) special("召唤持续：", "Summon lifetime: ", config.petLifetimeMillis / 1000.0, "s");
        if (config.petSummonIntervalMillis > 0.0)
            special("召唤间隔：", "Summon interval: ", config.petSummonIntervalMillis / 1000.0, "s");
        if (config.petLifetimeMillis <= 0.0 && !config.petSummonTiers &&
            config.id != "egg" && config.id != "beetle_egg") {
            special("装填后首次召唤准备：", "First summon after loading: ",
                    hyperAmount(technique, HyperTechnique::EarlySummon), "s", "%.2f");
            TooltipLine timing{chinese
                ? "标题显示装填时间。首次装备会先快速装填，召唤物存活时不会按此间隔重复召唤。"
                : "The header shows reload time. Initial equip uses a short reload. A living summon does not repeat on this timer.", 12.0};
            timing.maxWidth = kTooltipWrapWidth;
            lines.push_back(std::move(timing));
        }
        if (config.petSummonTiers || config.id == "egg" || config.id == "beetle_egg") {
            const double authoredDelay = config.petSummonTiers ? baseReloadMillis.value_or(stats.reloadMillis) : 1000.0;
            const double incubation = authoredDelay * (config.petSummonTiers ? skills.reloadScale() : 1.0);
            const double rate = petalIsEgg(config) ? skills.effectScale(SkillId::SecondaryReload) : 1.0;
            special("孵化等待：", "Hatch delay: ", std::max(incubation / rate, net::kTickMillis) / 1000.0, "s");
            if (config.petSummonTiers && petalIsEgg(config)) {
                TooltipLine timing{chinese
                    ? "标题旁是蛋壳的装填时间，金叶只缩短装填。蛋壳出现后开始孵化。"
                    : "The header shows shell reload. Golden Leaves shorten shell reload. Incubation begins once the shell appears.", 12.0};
                timing.maxWidth = kTooltipWrapWidth;
                lines.push_back(std::move(timing));
            }
        }
        if (summon.ai != AiKind::Sandstorm) lines.push_back({chinese
            ? "自动索敌优先主人 600 范围内的高阶怪。主人侧上限 1250，灯泡可提高。空闲离主人 900、战斗中 1650 后回跟。光标指挥优先。"
            : "Prioritises high-tier mobs within 600 of the owner. The owner's range cap is 1250 before Bulb. Returns beyond 900 while idle or 1650 in combat. Cursor commands take priority.",12.0});
        if(config.id=="egg"||config.id=="beetle_egg")lines.push_back({chinese?"孵化准备的1秒内蛋壳受保护，不会被战斗打断。":"The shell is protected during its one-second incubation.",12.0});
    }
    if (config.projectile.summonMobIndex != kInvalidIndex) {
        const auto& summon = content().mob(config.projectile.summonMobIndex);
        const double scale = petalStatScale(rarity) * strengthBoost(rarity) * hyperSummonPromotionScale(config, rarity);
        lines.push_back({std::string(chinese ? "召唤物稀有度：" : "Summon rarity: ") +
                         rarityTr(rarity == Rarity::Zenith ? rarity : petalGameplayRarity(rarity)), 12.0});
        special("每人召唤上限：", "Summon cap per player: ", config.projectile.summonMax);
        combatStat("召唤物生命：", "Summon health: ", summon.health * scale * summon.petHealthScale * kSummonedMobHealthScale * skills.healthScale(SkillId::Summoner) * ascendantSummonHealthScale(rarity));
        combatStat("召唤物伤害：", "Summon damage: ", summon.damage * scale * summon.petDamageScale * skills.effectScale(SkillId::PetDamage) * ascendantSummonDamageScale(rarity));
    }
    if (config.id == "domino") {
        lines.push_back({chinese ? "伤害栏为平均值；每次重装独立掷两端0至6点，伤害随点数乘积变化，与幸运无关。" : "Damage shows the mean. Each reload rolls two independent ends from 0 to 6; their product determines damage, unaffected by Luck.",12.0});
        if (dominoHasReroll(rarity)) lines.push_back({chinese ? "H稳牌：每个零点端补掷一次，降低空牌概率；期望伤害仍为同种E的1.5倍。" : "H steady hand: reroll each zero end once, reducing blanks. Expected damage remains 1.5x the same Eternal petal.",12.0});
    }
    const bool darkMark = config.id == "dark_mark";
    const bool voidMark = config.id == "void_mark" || config.id == "void_void_mark";
    const bool frozenMark = config.id == "arctic_frozen_mark";
    if (darkMark || voidMark || frozenMark) {
        special("印记蓄力：", "Mark delay: ", (frozenMark ? frozenMarkDelayMillis(rarity) : darkMarkDelayMillis(rarity)) / 1000.0, "s");
        if (darkMark) {
            lines.push_back({chinese ? "靠近倒下的玩家并按攻击放置印记，蓄力后将其送往地狱。" : "Attack near a fallen flower to place a mark. After charging, sends them to Hel.", 12.0});
        }
        lines.push_back({chinese ? "目标提前复活或印记被打破时取消传送。" : "Revival or breaking the mark during the charge cancels transport.", 12.0});
        lines.push_back({chinese ? "双方需达到20级。分身、副本和地狱内无法使用。传送成功后目标5分钟内免疫印记。" : "Both flowers must be level 20+. Cannot target split flowers, dungeon runs or flowers in Hel. Target gains 5 minutes of Mark immunity.",12.0});
        lines.push_back({chinese ? "主栏装备期间暂停靠近自动救援，移到备用栏可恢复。"
                                 : "While equipped in an active slot, disables proximity rescue. Move to reserve to resume.", 12.0});
        if (const int seconds = markHoldSeconds(rarity)) {
            const auto duration = seconds % 60 == 0
                ? std::to_string(seconds / 60) + (chinese ? " 分钟" : " minutes")
                : std::to_string(seconds) + (chinese ? " 秒" : " seconds");
            lines.push_back({chinese ? "传送后目标在目的地滞留 " + duration + "，之后可传送或使用 /mark-return。"
                                     : "Holds the target on the destination map for " + duration + ". Portals and /mark-return unlock afterward.", 12.0});
        } else {
            lines.push_back({chinese ? "传送后可立即使用 /mark-return 返回原处。" : "Use /mark-return immediately after transport to go back.",12.0});
        }
    }
    if (config.id == "bubble" || config.id == "magic_bubble") {
        // A normal pop is detected when the ring folds on the next tick.
        // Magic bubbles schedule their own reload on the tick of the pop.
        const bool magic = config.id == "magic_bubble";
        const double reload = ordinaryPetalReloadMillis(baseReloadMillis.value_or(stats.reloadMillis), reloadScale);
        const double ticks = std::ceil(reload / net::kTickMillis) + (magic ? 0 : 1);
        const std::string label = magic
            ? trEnZh("Reforms with enough mana: ", "魔力充足时，破裂后重新生成：")
            : trEnZh("Reforms after popping: ", "破裂后重新生成：");
        lines.push_back({label + petalTimerSeconds(ticks * net::kTickMillis), 12.0});
    }
    if (config.id == "magic_bubble") {
        lines.push_back({chinese ? "按住防御并移动时向该方向冲刺，攻击与防御可以同时按住。" : "Hold defend and move to dash in that direction. You can hold attack at the same time.",12.0});
    }
    if (config.id == "corruption") {
        lines.push_back({chinese ? "装备腐化期间仍可遁地。"
                                 : "You can burrow while Corruption is equipped.", 12.0});
        if (ladderRarity(rarity) == Rarity::Apex) {
            special("卸下后的破绽：", "Exposure after unequipping: ",
                    kHyperCorruptionExposureMillis / 1000.0, "s");
            lines.push_back({chinese ? "卸下后仍会短暂暴露，可被主动参与腐化对战的玩家反击。"
                                     : "After unequipping, you briefly remain vulnerable to opted-in opponents.", 12.0});
        }
        if (petalGameplayRarity(rarity) == Rarity::Ascendant) {
            special("腐化光环半径：", "Corruption aura radius: ", kApexCorruptionAuraRadius);
            lines.push_back({chinese ? "可与光环内达到 20 级的玩家互相攻击。"
                                     : "You can fight level 20+ players inside the aura.", 12.0});
            lines.push_back({chinese ? "未主动参战的玩家只与光环来源互伤，离开范围即解除。"
                                     : "Bystanders can fight only the aura wearer until they leave its range.", 12.0});
            lines.push_back({chinese ? "任一方在同图野生 Apex 的 600 范围内时，腐化对战暂停。"
                                     : "Corruption PvP pauses if either player is within 600 of a wild Apex on the same map.", 12.0});
        }
        lines.push_back({chinese ? "腐化会使绷带续命时间减半。" :
                                   "Corruption halves Bandage's Undead duration.",12.0});
    }
    if (config.id == "bandage") {
        lines.push_back({chinese ? "腐化使续命时长减半。若在续命期间陷入腐化，剩余时间减半，每次续命最多一次。" :
                                   "Corruption halves Undead duration. Becoming corrupted during Undead halves the remaining time once per Undead window.",12.0});
        if (isHyperPetal(rarity)) {
            lines.push_back({chinese ? "同档或更高档的蚀痕命中时，剩余续命时间缩短 25%，每次续命最多一次。"
                                     : "An Eclipse Scar of the same tier or higher cuts the remaining Undead time by 25% once per Undead window.", 12.0});
        }
    }
    if ((config.id == "sawblade" && ladderRarity(rarity) >= Rarity::Unique) ||
        (config.id == "rock" && isHyperPetal(rarity))) {
        lines.push_back({chinese ? "对野怪接触命中且花瓣未碎时，追加半伤害并承受半反伤。" :
                                   "After landing a contact hit on a wild mob, a surviving petal strikes again at half damage and takes half recoil.", 12.0});
    }
    if (stats.count > 1) {
        special("每组基础数量：", "Base petals per cluster: ", stats.count);
        const int count = previewPetalCopies(config, stats.count, &skills, slot, rarity);
        special("天赋后每组数量（未计裂变）：", "Petals per cluster with talents (before fission): ", count);
        if (count>1 && damage>0 && !config.projectile.present) {
            special("单片接触伤害：", "Contact damage per piece: ",damage);
            special("全组同时命中合计（未计裂变）：", "All pieces hitting once (before fission): ",damage*count);
        }
    }
    if (config.id == "blood_stinger" || config.id == "magic_blood_stinger") {
        lines.push_back({chinese
            ? "每次同一槽补出血刺只扣血一次：取血刺基础伤害的 5% 与花朵最大生命的 2.5% 中较低者，至少保留 1 点生命。"
            : "Pay once when a slot replenishes: 5% of base stinger damage, capped at 2.5% of your maximum health. Leaves at least 1 HP.", 12.0});
    }
    if (hasBerryLoadAnimation(config.id) || config.id == "arctic_blueberries" ||
        config.id == "magic_arctic_blueberries") {
        // The ring notices spent ammunition on the following simulation tick.
        // Peas can carry partial preparation credit, so show their base wait only.
        if (config.id == "peas") {
            const std::string label = chinese ? "生成后基础准备时间：" : "Base preparation after spawning: ";
            lines.push_back({label + petalTimerSeconds(kBerryLoadMillis), 12.0});
        } else {
            const double reload = ordinaryPetalReloadMillis(baseReloadMillis.value_or(stats.reloadMillis), reloadScale);
            const double formation = (1 + std::ceil(reload / net::kTickMillis)) * net::kTickMillis;
            const double preparation = hasBerryLoadAnimation(config.id) ? kBerryLoadMillis : 0.0;
            const std::string label = chinese ? "持续发射间隔（资源充足时）：" : "Volley interval with sufficient resources: ";
            lines.push_back({label + petalTimerSeconds(formation + preparation), 12.0});
            if (preparation > 0) {
                const std::string note = chinese ? "含生成后准备时间：" : "Includes preparation after spawning: ";
                lines.push_back({note + petalTimerSeconds(preparation), 12.0});
            }
        }
    }
    if (config.id == "magic_peas") {
        special("每颗蓝莓的基础生成耗魔：", "Base mana per blueberry formed: ", stats.requiredMana);
        special("整组基础生成耗魔：", "Base mana for the full cluster: ", stats.requiredMana * stats.count);
        TooltipLine repeat{chinese ? "蓝莓命中算闪电伤害。红宝石可追加电击，不改变面板单发伤害。"
                                   : "Blueberry hits deal lightning damage. Ruby can add strikes without changing the damage shown per hit.", 12.0};
        repeat.maxWidth = kTooltipWrapWidth;
        lines.push_back(repeat);
    }
    if (config.id == "magic_blood_stinger" && stats.count > 1)
        special("每根血刺的基础生成耗魔：", "Base mana per stinger formed: ", stats.requiredMana);
    if (config.id == "vampire_fang" || config.id == "magic_vampire_fang") {
        const double healing = (config.id == "vampire_fang" ? 1.2 : 0.5) * petalHealScale(rarity);
        special("每次承受野怪体伤的基础回复：", "Base healing per incoming mob body hit: ",
                healing * kPlayerHealMultiplier, " HP");
        if (config.id == "magic_vampire_fang") {
            special("每次承受野怪体伤的基础回魔：", "Base mana per incoming mob body hit: ",
                    magicVampireFangBodyHitMana(rarity));
        }
    }
    if (stats.armorPerStack > 0) {
        special("每层护甲：", "Armor per stack: ", stats.armorPerStack);
        special("护甲叠层间隔：", "Armor stack interval: ", 2.0, "s");
        special("护甲层数上限：", "Armor stack limit: ", 10);
    }
    if (stats.noHealDurationMillis > 0) special("禁止治疗持续：", "Healing suppression: ", stats.noHealDurationMillis / 1000.0, "s");
    if (config.armorPiercing && !config.lightningDamage)
        lines.push_back({chinese ? "穿甲：直接命中无视护甲。" : "Armor piercing: direct hits ignore armor.", 12.0});
    if (config.armorDamageFraction > 0.0)
        special("额外伤害（野怪有效护甲）：", "Bonus damage (% of effective wild-mob armor): ",
                config.armorDamageFraction * 100.0, "%");
    if (config.contactSelfDamage > 0.0)
        special("每次有效接触的基础自伤：", "Base self-damage per landed contact: ",
                petalContactSelfDamage(config, rarity));
    if (stats.damageIntervalMillis != kPetalHitIntervalMillis)
        special("同一目标接触伤害间隔：", "Contact damage interval per target: ",
                stats.damageIntervalMillis / 1000.0, "s");
    if (!config.noPhysics && stats.knockback != 0) special("击退强度：", "Knockback: ", stats.knockback);
    if (stats.attractionForce > 0) special("花瓣吸引强度：", "Petal attraction strength: ", stats.attractionForce);
    if (stats.modifiers.damage != 1) special("伤害变化：", "Damage bonus: ", (stats.modifiers.damage - 1) * 100, "%");
    if (stats.modifiers.aggroRadius != 0) special("额外警觉范围：", "Extra aggro range: ", stats.modifiers.aggroRadius);
    if (stats.modifiers.petalAttractionRadius > 0) special("花瓣吸引范围：", "Petal attraction radius: ", stats.modifiers.petalAttractionRadius);
    if (!stats.breakable) lines.push_back({chinese ? "耐久：不可被攻击击碎" : "Durability: unbreakable",12.0});
    if (config.id == "magic_void_scar")
        special("符合条件的击杀招募概率：", "Recruit chance on eligible kills: ", kMagicScarRecruitChance * 100.0, "%");
    if (stats.webRadius > 0) {
        special("蛛网半径：", "Web radius: ", stats.webRadius);
        special("蛛网减速：", "Web slow: ", (1.0 - kPlayerWebMoveFactor) * 100.0, "%");
    }
    if (!cryo && stats.slowFactor < 1.0) {
        special("减速比例：", "Slow: ", (1.0 - stats.slowFactor) * 100.0, "%");
        if (stats.slowDurationMillis > 0) special("减速持续：", "Slow duration: ", stats.slowDurationMillis / 1000.0, "s");
    }
    if (stats.spongeDamageDurationMillis > 0)
        special("伤害分摊时间：", "Damage spread duration: ", stats.spongeDamageDurationMillis / 1000.0, "s");
    if (config.id == "chromosome") {
        special("每槽单次修复上限：", "Repair per slot per pulse: ", chromosomeRepairPerPulse(rarity));
        special("每槽耐久比例上限：", "Slot durability cap: ",
                kChromosomeRepairHealthCap * 100.0, chinese ? "%（至少保留基础修复量）" : "% (at least base repair)");
    }
    if (config.id == "magic_bone") {
        TooltipLine stacking{chinese
            ? "每多一个就绪的龙骨符装备槽，所有龙骨符对野怪和训练木桩的接触伤害加算 50%。重瓣不额外计槽。"
            : "Each additional ready Dragonbone Rune slot adds 50% contact damage to all runes against wild mobs and training dummies. Extra copies in one slot do not count.", 12.0};
        stacking.maxWidth = 290.0;
        lines.push_back(std::move(stacking));
    }
    const double cameraZoom = config.id == "magic_void_sad" ? petalCameraZoom(content(), petalIndex, rarity) :
        config.id == "antennae" && !showHyperTechnique && isHyperPetal(rarity)
        ? petalCameraZoom(content(), petalIndex, Rarity::Unique) : stats.cameraZoom;
    if (cameraZoom != 1.0) {
        if (config.id == "magic_void_sad") {
            lines.push_back({std::string(chinese ? "可见距离增幅：" : "Visible distance bonus: ") +
                (cameraZoom <= 1.0 ? "+" : "") + percentNumber(1.0 / cameraZoom - 1.0) + "%", 12.0});
        } else {
            lines.push_back({std::string(chinese ? "视野缩放：" : "Camera zoom: ") +
                percentNumber(cameraZoom) + "%", 12.0});
        }
        lines.push_back({std::string(chinese ? "可见范围倍率：" : "Vision range: ") +
            oneDecimal(1.0 / cameraZoom) + "x", 12.0});
        if (cameraZoom > 0.0 && cameraZoom <= 0.2) {
            lines.push_back({chinese ? "大视野下若卡顿，可在设置中调低渲染分辨率。"
                                     : "For smoother wide views, lower render resolution in Settings.", 12.0});
        }
    }
    if (config.id == "observer") lines.push_back({chinese ?
        "机械导弹发射时自动瞄准同地图内的敌方目标。" :
        "Mecha Missiles automatically aim at hostile targets in the same map on launch.",12.0});
    if (config.id == "clover") {
        if (craftsOutOf(rarity) && rarity != Rarity::PermanentHyper) {
            const std::string route = std::string(rarityTr(rarity)) + " → " + rarityTr(upgradeRarity(rarity));
            lines.emplace_back(std::string(chinese ? "主栏合成加成：" : "Primary bar craft bonus: ") + route, 12.0);
            char value[128];
            auto points = [&](int n) { return 100.0 * (equippedCraftChance(rarity,n) - craftSuccessChance(rarity)); };
            std::snprintf(value, sizeof value, chinese ? "每枚 +%.2f 个百分点，上限 +%.2f 个百分点" :
                "+%.2f percentage points each, +%.2f max", points(1), points(kLoadoutActiveSlots));
            TooltipLine bonus{value, 12.0};
            bonus.maxWidth = 280.0;
            lines.push_back(bonus);
        } else {
            lines.push_back({chinese ? "本品质不增加合成成功率。" : "No crafting bonus at this tier.", 12.0});
        }
    }
    if (stats.modifiers.luck != 0.0) {
        const bool positiveLuck = stats.modifiers.luck > 0;
        const char* label = chinese ? (positiveLuck ? "幸运加成：+" : "幸运变化：")
                                    : (positiveLuck ? "Luck: +" : "Luck: ");
        char value[32];
        std::snprintf(value, sizeof value, "%g", stats.modifiers.luck);
        TooltipLine line{std::string(label) + value, 12.0};
        line.alpha = 0.72;
        line.labelColor = kStatGeneric;
        lines.push_back(line);
    }
    if (stats.modifiers.aggroRange != 1.0)
        special("怪物警觉范围变化：", "Mob detection range: ", (stats.modifiers.aggroRange - 1.0) * 100.0, "%");
    if (config.id == "void_copper_rod")
        special("每次固定抵消雷电伤害（取最高）：", "Lightning damage blocked per hit (highest applies): ",
                voidCopperLightningReduction(rarity));
    if (config.id == "magic_quartz") {
        special("跳过二次蓄力概率：", "Chance to skip secondary charge: ", magicQuartzSkipChance(rarity) * 100.0, "%");
        lines.emplace_back(
            std::string(trEnZh("Highest eligible petal rarity: ", "最高适用花瓣品质：")) +
                rarityTr(petalGameplayRarity(rarity)), 12.0);
    }
    if (config.id == "mysterious_powder")
        lines.push_back({trEnZh("Bonuses from multiple Mysterious Powders add together.",
                               "多片神秘粉末的移速加成相加。"), 12.0});
    if (config.id == "magic_hemoglobin") {
        special("受到治疗加成：", "Healing received bonus: ", magicHemoglobinHealBonus(rarity) * 100.0, "%");
        special("法力回复加成（同类取最高）：", "Mana regeneration bonus (highest applies): ",
                (magicHemoglobinManaRegenScale(rarity) - 1.0) * 100.0, "%");
    }
    if (config.id == "bulb") {
        lines.push_back({chinese ? "遁地时亮着的灯泡仍能引怪，但不会让普通地表怪击中地下的你。"
                                 : "A lit Bulb can lure surface mobs while you burrow. They still cannot hit you underground.", 12.0});
        special("单片召唤物索敌范围：", "Summon targeting range with one Bulb: ",
                (bulbSummonTargetRangeScale(stats.modifiers.aggroRange - 1.0, petalGameplayRarity(rarity) == Rarity::Ascendant) - 1.0) * 100.0, "%");
        special("额外灯泡的引怪增量生效比例：", "Extra bulb aggro bonus retained: ",
                kAdditionalBulbAggroScale * 100.0, "%");
        special("叠加上限（基础警觉范围）：", "Stack cap (base aggro range): ",
                kAdditionalBulbAggroCap * 100.0, "%");
    }
    if (stats.modifiers.poisonArmor > 0) special("每秒抵消毒伤：", "Poison damage blocked per second: ", stats.modifiers.poisonArmor);
    if (config.projectile.present) {
        if (config.id == "marble" || config.id == "magic_marble") {
            const double wait = config.id == "marble" ? kMarblePreparationMillis : kMagicMarblePreparationMillis;
            special("装填完成后发射准备：", "Shot preparation after reload: ", wait / 1000.0, "s");
        }
        if (config.id == "mecha_missile") {
            combatStat("单发伤害：", "Damage per missile: ", baseDamage * skills.effectScale(SkillId::PetDamage));
            lines.push_back({chinese ? "单发伤害随召唤物伤害天赋提升。" :
                                       "Missile damage scales with the summon damage talent.", 12.0});
        }
        if (config.id != "mecha_missile" && config.id != "magic_peas") {
            const double baseProjectileDamage = config.lightningDamage && stats.lightningDamagePerHit > 0.0
                ? stats.lightningDamagePerHit : stats.damage;
            if (baseProjectileDamage > 0.0)
                combatStat("单发基础伤害（含召唤物伤害天赋）：", "Base shot damage with Pet Damage: ",
                        baseProjectileDamage * skills.effectScale(SkillId::PetDamage));
        }
        if (config.id == "spaceship") {
            lines.push_back({chinese ? "攻击发射，命中怪物召唤故障花。打空或击中训练假人不召唤。"
                                     : "Attack to fire. Mob hits summon Glitch Flowers. Misses and practice dummies do not.", 12.0});
            lines.push_back({chinese ? "飞船单发基础伤害未计电脑套装加成。"
                                     : "Base Spaceship shot damage excludes computer set bonuses.", 12.0});
        }
        special("每颗花瓣每次发射弹数：", "Shots per petal per volley: ", config.projectile.count);
        special("弹速：", "Projectile speed: ", config.projectile.speed);
        if (config.id == "magic_marble") {
            special("玻璃碎片 ×3 · 每枚基础伤害：", "3 glass shards · Base damage each: ",
                    60.0 * referenceOffenseScale(config, rarity));
            special("每枚碎片基础耐久：", "Base durability per shard: ", 1.0);
            special("未碎裂时的最大飞行路程：", "Maximum travel before shattering: ",
                    config.projectile.distance);
            lines.push_back({chinese ? "射弹耐久耗尽会提前碎裂。"
                                     : "The projectile can shatter early if it runs out of durability.", 12.0});
        } else {
            if (config.id == "marble")
                special("最大飞行路程：", "Maximum travel distance: ", config.projectile.distance);
            else
                special("基础飞行距离：", "Base projectile travel distance: ", config.projectile.distance);
        }
        if (config.id == "marble" || config.id == "magic_marble") {
            lines.push_back({chinese ? "反弹前后共用总路程，攻击范围天赋不会延长路程。"
                                     : "Bounces share the same travel budget. Attack range does not extend it.", 12.0});
        }
        if (config.projectile.seekRange > 0)
            special("基础锁定半径：", "Base targeting radius: ", config.projectile.seekRange);
    }
    if (config.id == "magic_eye") {
        special("每次消耗当前魔力：", "Current mana spent per cast: ", kMagicEyeManaFraction * 100.0, "%");
        special("每点耗蓝转化闪电伤害：", "Lightning damage per mana spent: ",
                magicEyeDamagePerMana(rarity));
        special("闪电索敌距离：", "Lightning targeting range: ",
                kChainSearchRange * hyperAmount(technique, HyperTechnique::WideMagicEye));
        special("最多连锁目标：", "Maximum lightning targets: ",
                std::clamp(std::min(rarityIndex(rarity), rarityIndex(Rarity::Unique)) - 3, 1, 5));
    }
    if (config.id == "blood") {
        special("血池基础最大半径：", "Base maximum blood pool radius: ", bloodPoolRadius(rarity), "", "%.8g");
        special("基础扩散速度：", "Base radial growth: ", bloodSpillRate(rarity), "/s", "%.8g");
        const double rate = skills.effectScale(SkillId::SpillRate) * skills.effectScale(SkillId::SecondaryReload);
        if (const double reach = skills.effectScale(SkillId::FluidReach); reach > 1.0)
            special("血池半径（仅计天赋）：", "Blood pool radius with talent only: ", bloodPoolRadius(rarity) * reach);
        special("血池准备时间：", "Blood pool charge time: ", std::max(1000.0 / rate, net::kTickMillis) / 1000.0, "s");
        special("血池持续：", "Blood pool lifetime: ", 2.0, "s");
    }
    if (fireScale > 1.0 && (config.burnPerSecond > 0.0 || config.radiation.burnDamage > 0.0))
        special("火伤天赋倍率：", "Fire talent multiplier: ", fireScale, "x");
    if (config.radiation.present) {
        const double radiationReach = skills.effectScale(SkillId::RadiationReach);
        const double radiationPower = skills.effectScale(SkillId::RadiationPower);
        const double radiationStrength = combination.strength;
        if (combination.copies == 0) {
            lines.emplace_back(trEnZh("Included in the fusion to the left. This slot emits no radiation on its own.",
                                      "已并入左侧聚变，此槽不会单独释放辐射。"), 12.0);
        } else if (radiationStrength > 1.0) {
            special("聚变辐射强度倍率：", "Fusion radiation strength: ", radiationStrength, "x");
        } else if (combination.copies > 1) {
            special("裂变单瓣辐射倍率：", "Fission radiation per piece: ", radiationStrength, "x");
        }
        if (config.id == "uranium")
            special("基础辐射伤害/秒：", "Base radiation damage per second: ", uraniumRadiationDps(content(), rarity) * kRadiationDamageScale * radiationStrength);
        if(config.id=="uranium")
            special("辐射自伤上限（每秒最大生命）：", "Self-radiation cap (% max HP/s): ", 4.0, "%");
        const double poison = config.radiation.burnDamage > 0.0 ? config.radiation.poisonDamage :
            config.radiation.poisonPerSecond;
        if (poison > 0.0)
            combatStat("基础辐射毒伤/秒：", "Base radiation poison per second: ", poison * referenceOffenseScale(config, rarity) * kRadiationDamageScale * radiationStrength);
        if (poison > 0.0 || config.id == "uranium") {
            lines.push_back({chinese ? "辐射毒对怪：同一玩家共用一层，不同玩家可叠加。"
                                     : "Radiation poison on mobs shares a layer per player. Different players stack.", 12.0});
        }
        if (config.radiation.burnDamage > 0.0) {
            const double baseBurn = config.radiation.burnDamage * referenceOffenseScale(config, rarity) *
                kRadiationDamageScale * radiationStrength;
            if (config.id == "pyrite") {
                const double rate = baseBurn * (2000.0 / kFireBombBurnMillis);
                special("基础灼烧伤害/秒：", "Base burn damage per second: ", rate);
                if (damageScale * radiationPower * fireScale != 1.0)
                    special("灼烧伤害/秒（含天赋）：", "Burn damage per second with talents: ",
                            rate * damageScale * radiationPower * fireScale);
                special("对野怪与训练木桩灼烧倍率：", "Burn multiplier against wild mobs and dummies: ", kPyriteWildBurnMultiplier, "×");
                special("离开火圈后的灼烧持续：", "Burn after leaving the ring: ", kFireBombBurnMillis / 1000.0, "s");
            } else {
                special("基础辐射灼烧强度：", "Base radiation burn strength: ", baseBurn);
            }
            if (config.id == "arctic_plutonium") {
                special("辐射灼烧强度（含伤害天赋）：", "Radiation burn strength with talents: ",
                        baseBurn * damageScale * radiationPower * fireScale);
                TooltipLine burnRule{chinese
                    ? "钚与堆芯的辐射灼烧共用一层，取最强。离开辐射区后最多持续 3 秒，伤害随灼烧时间上升。"
                    : "Plutonium and Corium share the strongest radiation burn on each target. It lasts up to 3 seconds after leaving the field and ramps up over time.", 12.0};
                burnRule.maxWidth = kTooltipWrapWidth;
                lines.push_back(std::move(burnRule));
            }
        }
        if (config.id == "void_stardust")
            special("中毒持续：", "Poison duration: ", config.radiation.poisonDurationMillis / 1000.0, "s");
        const double baseRadius = baseRadiationRadius(config, rarity);
        special("基础辐射半径：", "Base radiation radius: ", baseRadius);
        if (technique && technique->technique == HyperTechnique::WideRadiation) {
            special("专属辐射半径：", "Radiation radius with technique: ", baseRadius * technique->amount);
        }
        if (radiationReach > 1.0) {
            const double techniqueScale = technique && technique->technique == HyperTechnique::WideRadiation
                ? technique->amount : 1.0;
            special("实战辐射半径（含天赋）：", "Radiation radius with talent: ",
                    baseRadius * techniqueScale * radiationReach);
        }
        if (radiationPower > 1.0)
            special("辐射增幅倍率：", "Radiation Power multiplier: ", radiationPower, "x");
        special("辐射间隔：", "Radiation interval: ", config.radiation.intervalMillis / 1000.0, "s");
        if (config.radiation.selfPoisonScale > 0)
            special("自身中毒倍率：", "Self-poison multiplier: ", config.radiation.selfPoisonScale * selfDamageRatio(rarity));
    }
    if (config.id == "magic_candlestick") {
        const double success = magicCandlestickSuccessChance(rarity) * 100.0;
        special("回满法力概率：", "Full mana chance: ", success, "%");
        special("扣血概率：", "Health loss chance: ", 100.0 - success, "%");
        special("失败扣除最大生命：", "Max health lost on failure: ", 15.0, "%");
    }
    if (config.id == "feather") {
        special("移动时移速加成：+", "Movement speed while moving: +",
                100.0 * featherMoveSpeedBonus(rarity), "%");
        special("移动时每秒扣除最大生命：", "Max health lost per second while moving: ",
                100.0 * featherHealthCostPerSecond(rarity), "%");
        lines.emplace_back(chinese ? "未破损时生效，多枚各项取最高值，最多扣至 1 点生命。"
                                   : "Works while intact, uses the highest equipped amount per effect, and leaves at least 1 HP.", 12.0);
    }
    if (config.id == "electron_missile" || config.id == "magic_electron_missile" ||
        config.id == "arctic_electron_missile") {
        special("命中后基础闪电连锁次数：", "Base lightning chain bounces on impact: ",
                electronMissileChainBounces(config.id, rarity));
    }
    if (config.id == "void_lithium") {
        special("基础闪电首击伤害：", "Base first lightning hit: ",
                config.radiation.pulseDamage * referenceOffenseScale(config, rarity) * kRadiationDamageScale);
        special("基础闪电连锁次数：", "Base lightning chain bounces: ",
                config.radiation.lightningBounces + ladderIndex(rarity) / 2);
    }
    if (config.id == "magic_void_scythe")
        special("耗蓝附伤上限：", "Mana-powered damage bonus cap: ",
                kMagicScytheBaseManaDamageCap * referenceOffenseScale(config, rarity));
    if (config.id == "bugatti")
        special("基础最高移速加成：", "Base max movement speed bonus: ",
                bugattiSpeedBonus(rarity) * 100.0 / kPlayerMaxSpeed, "%");
    if (config.id == "magic_pearl")
        special("滑行达双倍伤害所需速度：", "Slide speed for double damage: ", kPearlLaunchSpeed);
    if (config.id == "magic_void_trident") {
        const double speedRatio = kMagicTridentSpeedForMaxDamage / kPlayerMaxSpeed;
        special("每倍基础移速增加的直接伤害：", "Direct damage per base movement speed: ",
                (magicTridentSpeedDamageMultiplier(kPlayerMaxSpeed) - 1.0) * 100.0, "%");
        special("达到最大伤害所需移速：", "Movement speed for maximum direct damage: ", speedRatio, "×");
        special("直接伤害倍率上限：", "Maximum direct damage multiplier: ",
                magicTridentSpeedDamageMultiplier(kMagicTridentSpeedForMaxDamage), "×");
    }
    if (config.id == "arctic_ice_rose") {
        special("治疗后自身移速和花瓣转速降低：", "Self movement and petal rotation reduction after healing: ",
                (1.0 - kIceRoseSelfFrostFactor) * 100.0, "%");
        special("自身霜冻时长：", "Self-frost duration: ", kIceRoseSelfFrostMs / 1000.0, "s");
    }
    if (config.id == "magic_arctic_ice_rose")
        special("回收法力时自身霜冻时长：", "Self-frost on mana return: ", kMagicIceRoseReturnFrostMs / 1000.0, "s");
    if (config.id == "void_kitty")
        special("未被观察时四倍伤害基础概率：", "Base 4x damage chance while unobserved: ",
                kVoidKittyBaseDirectHitChance * 100.0, "%");
    if (config.id == "magic_bloom")
        special("向同图最远存活队友传送距离：", "Distance toward farthest living teammate on this map: ",
                magicBloomTravelFraction(rarity) * 100.0, "%");
    if (config.id == "arctic_ice")
        special("单片每秒抵消灼烧伤害：", "Burn damage blocked per second per petal: ",
                arcticIceBurnReductionPerSecond(rarity));
    if (config.id == "magic_nazar_amulet")
        special("每次装填可为宠物挡下的直接攻击：", "Direct pet hits blocked per reload: ", magicNazarBlockedHits(rarity));
    if (config.id == "amber")
        special("所保护花瓣的伤害减免：", "Protected petal damage reduction: ", amberDamageReduction(rarity) * 100.0, "%");
    if (config.id == "scales")
        special("野怪接触伤害减免：", "Wild mob contact damage reduction: ", scalesContactDamageReduction(rarity) * 100.0, "%");
    if (config.id == "magic_citron")
        special("单片花瓣尺寸缩小：", "Petal size reduction per source: ",
                magicPetalAndFlowerSizeReduction(rarity) * 100.0, "%");
    if (config.id == "void_zodiac")
        special("单片装填时长增加：", "Reload time increase per source: ",
                (1.0 / voidZodiacReloadSpeedFactor(rarity) - 1.0) * 100.0, "%");
    if (config.id == "magic_void_balloon")
        special("向右漂移速度：", "Rightward drift speed: ", balloonDriftSpeed(rarity));
    if (config.id == "magic_void_singularity")
        special("单片花朵体型减幅：", "Flower size reduction per petal: ",
                magicPetalAndFlowerSizeReduction(rarity) * 100.0, "%");
    if (config.id == "void_elemental") {
        special("单片基础移速加成：", "Base movement speed bonus per source: ", voidElementalSpeedBonus(rarity) * 100.0, "%");
        special("单片护盾回复：", "Shield recovery per source: ", voidElementalShieldPerSecond(rarity), "/s");
        if (voidElementalDamageBonus(rarity) > 0)
            special("单片花瓣伤害加成：", "Petal damage bonus per source: ", voidElementalDamageBonus(rarity) * 100.0, "%");
    }
    if (config.id == "void_antimatter") {
        special("死亡爆炸基础伤害：", "Base death blast damage: ", kVoidAntimatterBaseBlastDamage * referenceOffenseScale(config, rarity));
        special("死亡爆炸基础半径：", "Base death blast radius: ", voidAntimatterBlastRadius(rarity));
    }
    if (config.id == "magic_void_antimatter") {
        special("反击爆炸基础伤害：", "Base retaliation blast damage: ", magicAntimatterBlastDamage(rarity));
        special("反击爆炸基础半径：", "Base retaliation blast radius: ", kMagicAntimatterBlastRadius);
    }
    if (config.id == "void_landmine") {
        special("地雷爆炸基础半径：", "Base mine blast radius: ", voidLandmineBlastRadius(rarity));
        special("地雷爆炸基础伤害：", "Base mine blast damage: ", kVoidLandmineBaseDamage * referenceOffenseScale(config, rarity));
        special("地雷击退基础冲量：", "Base mine knockback impulse: ", voidLandmineBaseImpulse(rarity));
    }
    if (config.id == "magic_void_gunpowder")
        special("爆炸半径增幅：", "Explosion radius bonus: ", (magicGunpowderBlastScale(rarity) - 1.0) * 100.0, "%");
    if (config.id == "magic_rubber")
        special("单片击退减幅：", "Knockback reduction per petal: ", magicRubberKnockbackReduction(rarity) * 100.0, "%");
    if (config.id == "magic_lily_pad")
        special("首位倒下队友提供的每秒回魔：", "Mana per second from the first downed teammate: ",
                magicLilyPadFirstAllyMana(rarity));
    if (config.id == "magic_sunflower") {
        special("种植后范围内每秒回魔：", "Mana per second within range after planting: ", magicSunflowerPlantedMana(rarity));
        lines.push_back({trEnZh("Lasts 15 seconds. Stay within 240 units on the same map.",
                               "种下后持续 15 秒，主人须在同图 240 单位内。"), 12.0});
    }
    if (config.id == "magic_topaz")
        special("召唤物护甲（取最高）：", "Summon armor (highest applies): ", magicTopazSummonArmor(rarity));
    if (config.id == "hel_honey" || config.id == "irey") {
        if (config.id == "hel_honey")
            special("诱饵每秒灼烧伤害：", "Bait burn damage per second: ", hellHoneyBurnPerSecond(rarity));
        else
            combatStat("诱饵每秒毒伤：", "Bait poison damage per second: ", poisonHoneyDamagePerSecond(rarity));
        lines.push_back({trEnZh("The effect applies to bait thrown with an equipped Honey petal.",
                               "装备蜂蜜并投出诱饵时生效。"), 12.0});
        lines.push_back({trEnZh("Effect radius: twice the bait radius.",
                               "作用半径为诱饵半径的 2 倍。"), 12.0});
        lines.push_back({trEnZh("Magic Honey shrinks this area too.",
                               "魔法蜂蜜也会缩小作用范围。"), 12.0});
    }
    if (config.id == "dice" || config.id == "magic_dice")
        special("按当前幸运天赋的基础暴击率：", "Base crit chance with current Luck talent: ",
                100.0 * diceBaseCriticalChance(config.id == "magic_dice", skills.luck()), "%");
    if (config.id == "pollen" || config.id == "magic_pollen")
        special("普通和魔法花粉共用场上上限：", "Shared normal and magic pollen cloud limit: ",
                kMaxPollenCloudsPerBody);
    if (config.id == "arctic_ears")
        special("主栏花瓣伸展距离增加：", "Extra active petal reach: ", arcticEarsAttackReach(rarity));
    if (cryo)
        special("基础冻结时间：", "Base freeze duration: ", cryoBombFreezeMillis(rarity, config.id == "magic_void_cryo_bomb") / 1000.0, "s");
    if (config.id == "void_dark_matter")
        special("预留环绕空位：", "Reserved orbit positions: ", voidDarkMatterEmptySlots(rarity));
    if (config.id == "void_relativity")
        special("满速装填速度增加：", "Reload speed bonus at full speed: ", (voidRelativityMaxReloadScale(rarity) - 1.0) * 100.0, "%");
    if (config.id == "magic_neurotoxin") {
        special("最大转向偏角：", "Maximum steering deflection: ", kMagicNeurotoxinMaxBendRadians * 180.0 / (kTau / 2.0), "°");
        special("转向偏移持续：", "Steering deflection duration: ", kMagicNeurotoxinMillis / 1000.0, "s");
    }
    if (config.id == "magic_void_blood_scythe") {
        const double scale = referenceOffenseScale(config, rarity);
        combatStat("自身每秒毒伤上限前：", "Self poison per second before cap: ", kMagicBloodScytheRawPoison * scale);
        special("自身每秒灼烧上限前：", "Self burn per second before cap: ", kMagicBloodScytheRawBurn * scale);
        special("自身中毒和灼烧持续：", "Self poison and burn duration: ", kMagicBloodScytheMillis / 1000.0, "s");
        special("两项自伤合计上限：", "Combined self-damage cap: ", kMagicBloodScytheMaxHealthFraction * 100.0, "%");
    }
    if(config.id=="void_balloon")
        special("向上漂移速度：","Upward drift speed: ",balloonDriftSpeed(rarity));
    if(config.id=="arctic_nitro") {
        special("喷口方向推进速度：","Nozzle-directed boost speed: ",nitroDriftSpeed(rarity));
        special("持续喷射时间：","Boost duration: ",nitroUseMillis(rarity)/1000.0,"s");
    }
    if (stats.conditionalHealPerSecond > 0) {
        special("额外回血低于此生命比例时生效：", "Bonus healing activates below: ",
            100.0 * hyperAmount(technique, HyperTechnique::StarfishWindow, 0.75), "%");
        special("生效时额外治疗：", "Bonus healing while active: ",
            stats.conditionalHealPerSecond * healTalent * kPlayerHealMultiplier, chinese ? "/秒" : "/s");
        special("基础条件治疗：", "Base conditional healing: ", stats.conditionalHealPerSecond, chinese ? "/秒" : "/s");
    }
    if (stats.totemHealPerSecond > 0) {
        special("每次击杀增加回血：", "Heal per kill: ", stats.totemHealPerSecond * healTalent * kPlayerHealMultiplier,
                chinese ? "/秒，持续10秒，可叠加" : "/s for 10s, stacking");
    }
    if (config.id == "fractal")
        special("单目标基础闪电伤害：", "Base lightning damage per target: ", fractalBaseLightningDamage(config, rarity));
    if (stats.wildContactDamageScale > 1.0) {
        special("对野怪接触伤害：+", "Contact damage against wild mobs: +",
                (stats.wildContactDamageScale - 1.0) * 100.0, "%");
        special("野怪接触反伤减免：", "Wild contact recoil reduction: ",
                (1.0 - stats.wildRecoilScale) * 100.0, "%");
    }
    if (stats.lightningDamagePerHit > 0) {
        if (config.id == "magic_peas") {
            lines.push_back({chinese ? "四颗蓝莓分别造成闪电伤害，不会连锁跳跃。" :
                "Four blueberries deal lightning damage individually, with no chain jumps.", 12.0});
            const double berryDamage = stats.lightningDamagePerHit * skills.effectScale(SkillId::PetDamage) *
                skills.effectScale(SkillId::LightningPower);
            special("单颗发射伤害：", "Projectile damage per berry: ", berryDamage);
            lines.back().altText = std::string(chinese ? "单颗发射伤害：" : "Projectile damage per berry: ") + exactNumber(berryDamage);
        }
        lines.push_back({chinese ? "闪电无视护甲和闪避。" : "Lightning bypasses armor and dodge.",12.0});
        special("基础闪电伤害：", "Base lightning damage: ", stats.lightningDamagePerHit);
        if (config.id == "magic_hel_lightning")
            special("每跳基础灼烧伤害/秒：", "Base burn damage per second per hit: ",
                    helLightningBaseBurnRate(config, rarity));
        if (showHyperTechnique && stats.wildLightningScale > 1.0) {
            special("对野怪单次雷击：", "Lightning per hit on wild mobs: ",
                    stats.lightningDamagePerHit * stats.wildLightningScale * damageScale);
            special("野怪接触反伤减免：", "Wild contact recoil reduction: ",
                    (1.0 - stats.wildRecoilScale) * 100.0, "%");
        }
        special("连锁跳跃次数：", "Chain bounces: ", stats.lightningBounces);
        special("每段索敌范围：", "Range per jump: ", stats.lightningRange);
        if (stats.batteryCharges > 0) {
            special("每轮放电次数：", "Discharges per reload: ", stats.batteryCharges);
            lines.push_back({chinese ? "装备槽数字显示当前剩余放电次数。"
                                     : "The loadout counter shows remaining discharges.", 12.0});
            TooltipLine mechanism{chinese ? "花朵实际掉血时触发。海绵延后野怪直接伤害时，原击可触发，分摊扣血不重复触发。两次放电至少间隔 0.5 秒，期间受到的有效伤害最多保留一次，等间隔结束再放电。3 次用完才开始重装；重装天赋只缩短回满时间。仅接触、护盾全吸收、自伤和无敌不触发。" :
                "Triggers on actual HP loss. When Sponge defers a direct hit from a wild mob, the original hit can trigger it; repayments cannot. Discharges are at least 0.5s apart, and one qualifying hit can wait until the interval ends. Reload talent only shortens the refill after all 3 charges are spent. Touching alone, fully shielded hits, self-damage and invulnerability do not trigger it.",12.0};
            mechanism.maxWidth=kTooltipWrapWidth; lines.push_back(mechanism);
        }
    }
    if(stats.lightningRepeatChance>0){
        special("闪电重复概率：", "Lightning repeat chance: ",stats.lightningRepeatChance*100.0,"%");
        special("最多追加电击：", "Maximum extra strikes: ",stats.maxLightningRepeats);
        TooltipLine repeat{chinese ? "只取最强红宝石。对野怪和训练木桩的闪电伤害可追加电击。每次重判，失败即停，不另开连锁。"
                                   : "Only the strongest Ruby applies. Lightning hits on wild mobs and training dummies can repeat. Each repeat rolls again. A failed roll stops repeats. No new chain starts.", 12.0};
        repeat.maxWidth = kTooltipWrapWidth;
        lines.push_back(repeat);
    }

    // Relic. The whole petal is this one number.
    if (petalSharesFlowerDamage(config)) {
        TooltipLine bonus{std::string(tipFlowerHealth()) + "+" +
                              exactNumber((stats.modifiers.maxHealth - 1.0) * 100.0) + "%",
                          12.0};
        bonus.alpha = 0.56;
        bonus.labelColor = kStatHealth;
        lines.push_back(bonus);
    }

    // Rubber. Its price is printed beside what it buys.
    if (stats.flowerKnockback > 0.0) {
        TooltipLine shove{std::string(chinese ? "花朵受击击退：+" : "Flower Knockback: +") + exactNumber(stats.flowerKnockback * 100.0) + "%",
                          12.0};
        shove.alpha = 0.56;
        shove.labelColor = kStatGeneric;
        lines.push_back(shove);
    }

    // Amulet. florr's own line, and the whole of what the petal does.
    if (stats.overhealShield > 0.0) {
        TooltipLine convert{std::string(chinese ? "溢出治疗转护盾：+" : "Overheal Conversion: +") + exactNumber(stats.overhealShield * 100.0) +
                                "%",
                            12.0};
        convert.alpha = 0.56;
        convert.labelColor = kStatGeneric;
        lines.push_back(convert);
    }

    // Basil. Percentage of each heal (after kPlayerHealMultiplier), not a flat.
    if (stats.healBonus > 0.0) {
        TooltipLine bonus{std::string(tipHealBonus()) + percentNumber(stats.healBonus) + "%", 12.0};
        bonus.alpha = 0.56;
        bonus.labelColor = kStatHeal;
        lines.push_back(bonus);
    }

    if (config.id == "magic_golden_leaf") {
        special("耗魔降低：", "Mana costs reduced: ", stats.reloadCut * 100.0 / kMagicGoldenLeafReloadShare, "%");
        lines.push_back({chinese ? "减免生成和召唤耗魔，不减佩戴时的持续耗魔。" :
            "Reduces formation and summon costs, but not ongoing upkeep.", 12.0});
    }

    // Golden leaf, florr's line: what it takes off the rest of the bar.
    if (petalCutsReload(config)) {
        lines.push_back({chinese ? "装填天赋先缩短装填时间；每枚金叶再按剩余时间折减。"
                                 : "Reload talent shortens the time first. Each Golden Leaf then reduces the remaining time.", 12.0});
    }
    if (stats.reloadCut > 0.0) {
        TooltipLine cut{std::string(chinese ? "全局冷却缩减：-" : "Reload: -") + percentNumber(stats.reloadCut) + "%", 12.0};
        cut.alpha = 0.56;
        cut.labelColor = kStatGeneric;
        lines.push_back(cut);
    }

    // Disc, florr's line, and the whole of what the petal does.
    if (stats.collisionResist > 0.0) {
        TooltipLine resist{std::string(chinese ? "碰撞伤害减免：" : "Collision Damage Resistance: ") +
                               percentNumber(stats.collisionResist) + "%",
                           12.0};
        resist.alpha = 0.56;
        resist.labelColor = kStatGeneric;
        lines.push_back(resist);
    }

    // Bandage, florr's three lines: how long Undead lasts, what the body hits
    // for meanwhile, and how long the flower then cannot be revived.
    if (stats.undeadMillis > 0.0) {
        const auto seconds = [](double millis) {
            char buffer[32];
            std::snprintf(buffer, sizeof buffer, "%g", std::round(millis / 10.0) / 100.0);
            return std::string(buffer) + "s";
        };
        TooltipLine undead{std::string(chinese ? "不死持续：" : "Undead: ") + seconds(stats.undeadMillis), 12.0};
        undead.alpha = 0.56;
        undead.labelColor = kStatUndead;
        lines.push_back(undead);
        TooltipLine body{std::string(tipBodyDamage()) + "-" +
                             percentNumber(stats.undeadBodyDamageCut) + "%",
                         12.0};
        body.alpha = 0.56;
        body.labelColor = kStatDamage;
        lines.push_back(body);
    }

    // Bur alone. Its description says the petal debuffs armour and cannot say
    // by how much, and how much is the entire question a player has about it:
    // whether this one out-strips the tier standing in front of them.
    if (stats.armorReduction > 0.0) {
        const char* debuff = language() == Language::Zh ? "护甲削弱: -" : "Armor Debuff: -";
        TooltipLine strip{std::string(debuff) + abbreviate(stats.armorReduction), 12.0};
        strip.alpha = 0.56;
        strip.labelColor = kStatArmor;
        strip.altText = std::string(debuff) + exactNumber(stats.armorReduction);
        lines.push_back(strip);
    }
    if (config.id == "bur") {
        const auto* technique = hyperTechniqueInfo(config.id, rarity);
        const double seconds = kArmorShredMillis * hyperAmount(technique, HyperTechnique::WildShred) / 1000.0;
        special("对野怪破甲持续：", "Armor shred duration against wild mobs: ", seconds, "s", "%g");
    }
    if (config.id == "magic_bur") {
        special("削甲占目标接触伤害：", "Armor shred from target contact damage: ",
                100.0 * magicBurArmorShredShare(rarity), "%");
        special("单次削甲上限：", "Armor shred cap per hit: ", magicBurArmorShredCap(rarity));
    }

    // Bone. Its armour is the whole of what the petal is for and it climbs the
    // mob armour ladder, so the figure a player is weighing belongs here.
    if (config.id == "bone") lines.push_back({chinese ? "骨头的护甲不会因受击而衰减。" : "Bone keeps its armor after taking a hit.",12.0});
    if (triangleBonus > 0.0) {
        const double bonus = triangleBonus * damageScale;
        const std::string label = chinese ? "三角叠加伤害：+" : "Triangle stacking damage: +";
        TooltipLine line{label + abbreviate(bonus), 12.0};
        line.altText = label + exactNumber(bonus);
        lines.push_back(std::move(line));
    }

    if (stats.petalArmor > 0.0) {
        TooltipLine armor{std::string(tipArmor()) + abbreviate(stats.petalArmor), 12.0};
        armor.alpha = 0.56;
        armor.labelColor = kStatArmor;
        armor.altText = std::string(tipArmor()) + exactNumber(stats.petalArmor);
        lines.push_back(armor);
    }

    // Claw. Petal damage like the line above, so it carries the same talent.
    if (stats.critDamage > 0.0) {
        const double crit = std::round(stats.critDamage * damageScale);
        TooltipLine bonus{std::string(tipCritDamage()) + "+" + abbreviate(crit), 12.0};
        bonus.alpha = 0.56;
        bonus.labelColor = kStatDamage;
        bonus.altText = std::string(tipCritDamage()) + "+" + exactNumber(crit);
        lines.push_back(bonus);
    }

    // Fang. landHeal multiplies the stolen amount by kPlayerHealMultiplier, so
    // the card shows the effective share of damage returned as HP.
    if (stats.lifesteal > 0.0) {
        special("基础吸血比例：", "Base lifesteal: ", stats.lifesteal * 100.0, "%");
        const double pct = stats.lifesteal * 100.0 * kPlayerHealMultiplier;
        TooltipLine steal{std::string(tipLifesteal()) + exactNumber(pct) + "%", 12.0};
        steal.alpha = 0.56;
        steal.labelColor = kStatHeal;
        lines.push_back(steal);
    }

    if (config.id == "magic_fang" || config.id == "magic_tooth") {
        const bool fang = config.id == "magic_fang";
        const char* label = fang
            ? (chinese ? "有效咬中野怪／训练木桩回魔：" : "Mana per damaging wild mob / dummy bite: ")
            : (chinese ? "每次重装至多回复法力：" : "Mana restored at most once per reload: ");
        const double amount = fang ? magicFangManaPerBite(rarity) : magicToothManaPerReload(rarity);
        TooltipLine refund{label + oneDecimal(amount), 12.0};
        refund.alpha = 0.72;
        refund.labelColor = kStatGeneric;
        lines.push_back(refund);
    }

    if (stats.petalEvasion > 0.0) {
        lines.push_back({std::string(chinese ? "花瓣自身闪避：" : "Petal evasion: ") + exactNumber(stats.petalEvasion * 100.0) + "%", 12.0});
        lines.push_back({chinese ? "仅保护花瓣自身；闪电不可闪避。" : "Protects this petal only; lightning bypasses evasion.", 12.0});
    }
    if (stats.petalPoisonImmune) lines.push_back({chinese ? "花瓣自身免疫中毒。" : "This petal is immune to poison.", 12.0});

    // Talisman. The chance grows a step every tier and nothing in play shows
    // it -- a dodge is a hit that simply did not happen -- so it is printed.
    if (stats.modifiers.evasion > 0.0) {
        TooltipLine dodge{std::string(chinese ? "闪避概率：" : "Evasion: ") + exactNumber(stats.modifiers.evasion * 100.0) + "%", 12.0};
        dodge.alpha = 0.56;
        dodge.labelColor = kStatGeneric;
        lines.push_back(dodge);
    }

    if (stats.modifiers.damageReflection > 0.0) {
        const bool wide = config.id == "magic_salt";
        const auto hint = [&](const char* zh, const char* en) {
            TooltipLine line{chinese ? zh : en, 12.0};
            line.maxWidth = 245.0;
            lines.push_back(line);
        };
        special("同档基础反伤：", "Base reflection at equal tier: ",
                stats.modifiers.damageReflection * 100.0, "%");
        hint("按自身直接损失的生命计算，不含持续毒伤或延迟扣血。",
             "Based on HP lost to direct hits. Poison ticks and deferred damage do not count.");
        hint("按来袭物品质计，低一档乘 3，高一档除以 3，逐档累乘。超凡及以上按同档。",
             "Per tier of the incoming hit: ×3 for each tier below, ÷3 for each above. Hyper and higher share a tier.");
        if (wide) {
            special("范围反伤半径：", "Reflection radius: ", kSeaSaltRadius);
            hint("以自身为中心，反伤范围内的非宠物怪物，不直接反击玩家。",
                 "Hits nearby non-pet mobs around you, not the attacking player.");
        } else {
            hint("反击伤害来源。海盐晶生效时改为范围反伤。",
                 "Returns damage to the attacker. Active Sea Salt switches this to area reflection.");
        }
    }

    // The magic petals. Every one of these figures moves with rarity and none
    // of them can be read off the ring in play -- a player comparing two orbs
    // has nothing else to go on -- so they belong on the card. What a reload
    // costs is in the header, beside the reload; see the title above.
    //
    // The magic stick: paid per storm rather than per reload of the petal,
    // and the storm's span is what the payment buys. florr's
    // Petal/Attribute/SpawnManaCost, "Spawn Cost: X mana".
    if (stats.petManaCost > 0.0) {
        const std::string label = colourMarkup(chinese ? "每次召唤消耗：" : "Summon cost:", kStatGeneric) + " ";
        const std::string unit = " " + colourMarkup(chinese ? "法力" : "mana", kStatMana);
        TooltipLine summon{label + abbreviate(stats.petManaCost) + unit, 12.0};
        summon.alpha = 0.56;
        summon.markup = true;
        summon.altText = label + exactNumber(stats.petManaCost) + unit;
        lines.push_back(summon);
    }
    if (config.petLifetimeMillis > 0.0 && config.petMobIndex == kInvalidIndex) {
        TooltipLine span{std::string(chinese ? "召唤持续：" : "Summon Lifetime: ") + exactNumber(config.petLifetimeMillis / 1000.0) + "s",
                         12.0};
        span.alpha = 0.56;
        span.labelColor = kStatDuration;
        lines.push_back(span);
    }
    if (stats.maxMana > 0.0) {
        TooltipLine pool{std::string(chinese ? "魔法值上限：+" : "Max Mana: +") + abbreviate(stats.maxMana), 12.0};
        pool.alpha = 0.56;
        pool.labelColor = kStatMana;
        pool.altText = std::string(chinese ? "魔法值上限：+" : "Max Mana: +") + exactNumber(stats.maxMana);
        lines.push_back(pool);
    }
    if (config.id == "honey") {
        lines.push_back({chinese ? "投出的蜂蜜持续 12 秒，期间不会被怪物咬碎。" :
                                   "Thrown honey lasts 12 seconds and cannot be broken by mobs.", 12.0});
    }
    if (config.id == "magic_cotton") {
        TooltipLine absorption{
            std::string(chinese ? "每点法力吸收伤害：" : "Damage absorbed per mana: ") +
                oneDecimal(magicCottonDamagePerMana(rarity)), 12.0
        };
        absorption.alpha = 0.56;
        absorption.labelColor = kStatMana;
        absorption.altText = std::string(chinese ? "每点法力吸收伤害：" : "Damage absorbed per mana: ") +
            exactNumber(magicCottonDamagePerMana(rarity));
        lines.push_back(absorption);
    }
    const double manaTalent = skills.effectScale(SkillId::ManaRegen);
    if (stats.mana > 0.0) {
        TooltipLine burst{std::string(chinese ? "单次恢复魔法值：" : "Mana per Burst: ") + abbreviate(stats.mana * manaTalent), 12.0};
        burst.alpha = 0.56;
        burst.labelColor = kStatMana;
        burst.altText = std::string(chinese ? "单次恢复魔法值：" : "Mana per Burst: ") + exactNumber(stats.mana * manaTalent);
        lines.push_back(burst);
        const double reload = ordinaryPetalReloadMillis(baseReloadMillis.value_or(stats.reloadMillis), reloadScale);
        const double cycle = reload + stats.manaChargeMillis * chargeScale;
        if (rechargeOnly) {
            if (config.id == "magic_pumpkin_seed")
                lines.push_back({trEnZh("Reload applies on breakage only.", "只有破碎才需重新装填。"), 12.0});
            lines.push_back({trEnZh("Recharges after a burst. Mana returns on delivery when below full.",
                                    "回蓝后重新蓄力。魔力未满时，送达才会回蓝。"), 12.0});
        } else if (cycle > 0.0) {
            TooltipLine average{std::string(chinese ? "完整周期平均回蓝/秒：" : "Full-cycle Mana/s: ") +
                                oneDecimal(stats.mana * manaTalent * 1000.0 / cycle), 12.0};
            average.alpha = 0.56;
            average.labelColor = kStatMana;
            lines.push_back(average);
        }
    }
    if (stats.passiveManaPerSecond > 0.0) {
        TooltipLine regen{std::string(chinese ? "魔法恢复/秒：" : "Mana/s: ") + oneDecimal(stats.passiveManaPerSecond * manaTalent), 12.0};
        regen.alpha = 0.56;
        regen.labelColor = kStatMana;
        const double base = stats.passiveManaPerSecond * manaTalent;
        regen.altText = std::string(chinese ? "魔法恢复/秒：" : "Mana/s: ") + tooltipStatNumber(base);
        lines.push_back(regen);
        TooltipLine passive{chinese ? "主栏被动回魔在花瓣破碎、装填期间仍生效，移出主栏后停止。"
                                    : "Passive mana recovery continues while broken or reloading. Moving the petal out of the active row stops it.", 12.0};
        passive.maxWidth = kTooltipWrapWidth;
        lines.push_back(passive);
        const double low = hyperAmount(technique, HyperTechnique::ManaLeafRecovery);
        const bool basil = config.id == "magic_basil";
        if (low > 1.0) {
            if (basil)
                special("魔力 25% 至不足 50% 时每秒恢复：", "Mana/s at 25% to below 50%: ", base * low);
            else
                special("魔力不足 50% 时每秒恢复：", "Mana/s below 50%: ", base * low);
        }
        // Below a quarter the server replaces the half-mana bonus with 2x.
        if (basil)
            special("魔力不足 25% 时每秒恢复：", "Mana/s below 25%: ", base * 2.0);
    }

    // Only the cutters have one, and theirs moves with rarity, so the number
    // has to be on the card -- the description alone cannot say how much.
    const double bodyDamage = config.id == "magic_cutter" ? magicCutterBodyDamage(rarity) : stats.bodyDamage;
    if (bodyDamage > 0.0) {
        const double body = std::round(bodyDamage);
        TooltipLine slam{std::string(tipBodyDamage()) + "+" + abbreviate(body), 12.0};
        slam.alpha = 0.56;
        slam.labelColor = kStatDamage;
        slam.altText = std::string(tipBodyDamage()) + "+" + exactNumber(body);
        lines.push_back(slam);
        if (config.id == "cutter" || config.id == "magic_cutter") {
            TooltipLine rule{trEnZh(
                "Regular Cutters use the highest body bonus. Active Magic Cutters add their highest bonus separately.",
                "普通切割器的体伤加值只取最高。生效中的魔法切割器另取最高值，与前者相加。"), 12.0};
            rule.maxWidth = kTooltipWrapWidth;
            lines.push_back(rule);
        }
    }
    if (Fonts::dataDirectory().empty()) return lines;
    // The gallery enumerates potential sources across tiers, including magic conversion.
    // Keep only indices so switching the UI language also updates the tooltip.
    static const auto possibleSources = [] {
        std::vector<std::vector<std::uint16_t>> result(content().petalCount());
        for (std::uint16_t m = 0; m < content().mobCount(); ++m) {
            if (content().mob(m).id == "garbage") continue;
            for (int tier = 0; tier <= kLadderRarityCount; ++tier) {
                const auto rank = tier == kLadderRarityCount ? Rarity::Ascendant : clampRarity(tier);
                for (int orb : {kRarityCount, rarityIndex(Rarity::Unique)}) {
                    for (const auto& drop : galleryDropPreview(m, rank, orb)) {
                        if (drop.petalIndex >= result.size() || drop.probability <= 0.0) continue;
                        auto& sources = result[drop.petalIndex];
                        if (sources.empty() || sources.back() != m) sources.push_back(m);
                    }
                }
            }
        }
        return result;
    }();
    if (petalIndex < possibleSources.size() && !possibleSources[petalIndex].empty()) {
        const auto& sources = possibleSources[petalIndex];
        std::string text = trEnZh("Possible sources (all tiers): ", "可能来源（各品质合计）：");
        for (std::size_t i = 0; i < sources.size() && i < 3; ++i) {
            if (i) text += trEnZh(", ", "、");
            const auto& mob = content().mob(sources[i]);
            text += mobNameTr(mob.id, mob.name.c_str());
        }
        if (sources.size() > 3) text += trEnZh(" and more", "等");
        if (content().isMagicForm(petalIndex))
            text += trEnZh(" (includes magic conversion)", "（含魔法转化）");
        TooltipLine source{text, 12.0};
        source.maxWidth = kTooltipWrapWidth;
        lines.push_back(source);
    }
    return lines;
}

} // namespace ui


// Plan in server request order. Never take a higher tier from another slot.
static auto upgradePlan(const Profile& profile, unsigned skipped) {
    std::array<Profile::Slot,kLoadoutSlots> plan{};
    auto bag=profile.inventory;
    for (int i=0; i<kLoadoutSlots && i<int(profile.loadout.size()); ++i) {
        auto old=profile.loadout[i];
        if (old.empty() || i%kLoadoutActiveSlots>=profile.loadoutSlotCount() || (skipped&(1u<<i))) continue;
        Profile::Stack *best=nullptr, *returned=nullptr;
        for (auto& stack:bag) {
            if (stack.petalIndex!=old.petalIndex) continue;
            if (stack.rarity==old.rarity) returned=&stack;
            if (stack.count && petalRank(stack.rarity)>petalRank(best?best->rarity:old.rarity))
                best=&stack;
        }
        if (!best || (returned && returned->count>=kMaxStackCount)) continue;
        plan[i]={old.petalIndex,best->rarity};
        --best->count;
        if (returned) ++returned->count;
        else bag.push_back({old.petalIndex,old.rarity,1});
    }
    return plan;
}
struct InventoryPanel::LayoutCache {
    bool upgrade=false;
    unsigned skipped=0;
    std::string runQuery;
    std::vector<Profile::Stack> runStacks;
    std::vector<std::size_t> runMatches;
    double lastPaintScroll = -1;
    Grid grid;
    const WorldMaps* dropMapSource = nullptr;
    std::vector<const MapData*> dropMaps;
    std::vector<Profile::Stack> stacks;
    std::array<std::uint64_t, kRarityCount> inventoryTotals{};
    std::string search;
    double width = -1;
    bool stacked = false;
    InventorySort sort = InventorySort::Default;
    Language lang = Language::Zh;
    const std::vector<bool>* drops = nullptr;

    const Grid& get(const Profile& profile, double nextWidth, bool nextStacked,
                    const std::string& nextSearch, const std::vector<bool>* nextDrops) {
        const auto sameStack = [](const Profile::Stack& a, const Profile::Stack& b) {
            return a.petalIndex == b.petalIndex && a.rarity == b.rarity && a.count == b.count;
        };
        if (width == nextWidth && stacked == nextStacked && search == nextSearch &&
            lang == language() && drops == nextDrops &&
            std::equal(stacks.begin(), stacks.end(), profile.inventory.begin(),
                       profile.inventory.end(), sameStack)) return grid;

        grid = buildGrid(profile, nextWidth, nextStacked, sort,
                         trimmed(lowerCase(nextSearch)), nextDrops);
        stacks = profile.inventory;
        inventoryTotals.fill(0);
        for (const auto& stack : stacks) {
            const auto tier = rarityIndex(stack.rarity);
            if (tier < kRarityCount) inventoryTotals[tier] += stack.count;
        }
        width = nextWidth;
        stacked = nextStacked;
        search = nextSearch;
        lang = language();
        drops = nextDrops;
        return grid;
    }
};

double InventoryPanel::preferredWidth() {
    // Five cells, their gaps, and the two unequal margins. The panel is sized
    // to the grid rather than the grid fitted to the panel, so a change to the
    // cell size moves the card's edge instead of crowding its contents.
    return kColumns * kCellSize + (kColumns - 1) * kCellGap + kGridPadding + kGridGutter;
}

void InventoryPanel::reset() {
    if (layout_) {
        layout_->upgrade=false;
        layout_->width = -1;
    }
    confirmUnequipAll_ = false;
    inspectedDropPetal_.reset();
    dropLookupPressed_ = false;
    // Only the hover and the field's focus. Scroll position, search text and
    // Stack mode all survive a close and reopen in the browser -- the panel is
    // a window onto the account, not a wizard that starts over.
    searchField_.blur();
    tooltipDelay.reset();
    touchInspect.reset();
    thumbDrag() = {};
    runLootField_.blur();
    showRunLoot_ = false;
    showRunKills_ = false;
    runLootScroll_ = {};
}

void InventoryPanel::openRunLoot(DragState& drag) {
    runLootTooltipDelay.reset();
    runListTouchInspect.reset();
    confirmUnequipAll_ = false;
    searchField_.blur();
    drag.clear();
    runLootScroll_ = {};
    showRunLoot_ = true;
    showRunKills_ = false;
    requestedRunStatsRevision_.reset();
}

static std::vector<std::size_t> matchingRunLoot(const std::vector<Profile::Stack>& stacks,
                                                const std::string& search) {
    const auto query = parseCraftSearch(trimmed(lowerCase(search)));
    std::vector<std::size_t> matches;
    for (std::size_t i = 0; i < stacks.size(); ++i) {
        const auto& stack = stacks[i];
        if (query.rarity && stack.rarity != *query.rarity) continue;
        if (matchesSearch(stack.petalIndex, query.name)) matches.push_back(i);
    }
    return matches;
}

bool InventoryPanel::renderRunLoot(MenuContext& ctx) {
    auto& canvas = ctx.canvas;
    const Rect panel = ctx.bounds;
    const Vec2 mouse = ctx.mouse();
    const bool zh = language() == Language::Zh;
    panelCard(canvas, panel, kInventorySkin);
    panelTitle(canvas, panel, zh ? "本局" : "This Run", "");
    const Rect close = closeButtonRect(panel);
    panelClose(canvas, close, close.contains(mouse));
    if (drawPanelExpand(ctx, close.y + close.h * 0.5, kInventorySkin.fill, expanded_)) {
        expanded_ = !expanded_;
        runLootScroll_.thumbGrab.reset();
        return true;
    }
    const Rect back{panel.x + kControlsPad, panel.y + kControlsY, 100.0, kControlsHeight};
    drawSlotButton(canvas, back, zh ? "返回背包" : "Back", kInventorySkin.fill,
                   back.contains(mouse), false);
    if (ctx.pressed() && (close.contains(mouse) || back.contains(mouse))) {
        runLootField_.blur();
        showRunLoot_ = false;
        runLootTooltipDelay.reset();
        runListTouchInspect.reset();
        return true;
    }

    constexpr double gap = 6.0;
    const double tabWidth = (panel.right() - kControlsPad - back.right() - 2.0 * gap) * 0.5;
    for (int i = 0; i < 2; ++i) {
        const bool kills = i == 1;
        const Rect tab{back.right() + gap + i * (tabWidth + gap), back.y, tabWidth, back.h};
        if (ctx.pressed() && tab.contains(mouse) && showRunKills_ != kills) {
            runLootField_.blur();
            showRunKills_ = kills;
            runLootTooltipDelay.reset();
            runListTouchInspect.reset();
            runLootScroll_ = {};
        }
        const char* label = kills ? (zh ? "本局击杀" : "Kills") : (zh ? "本局收集" : "Collected");
        drawSlotButton(canvas, tab, label, kInventorySkin.fill, tab.contains(mouse),
                       showRunKills_ == kills);
    }

    // Profile updates invalidate the server's run totals. Coalesce bursts
    // without polling while idle or replacing the current grid with a spinner.
    constexpr double kRunStatsRefreshSeconds = 0.75;
    const auto revision = ctx.net.runStatsRevision();
    const bool opening = !requestedRunStatsRevision_;
    if (opening || (*requestedRunStatsRevision_ != revision && ctx.timeSeconds >= nextRunStatsRefreshAt_)) {
        ctx.net.requestRunLoot(opening);
        requestedRunStatsRevision_ = revision;
        nextRunStatsRefreshAt_ = ctx.timeSeconds + kRunStatsRefreshSeconds;
    }

    const auto& loot = ctx.net.runLootOverview();
    const auto& kills = ctx.net.runKillsOverview();
    const bool ready = showRunKills_ ? kills.has_value() : loot.has_value();
    double top = back.bottom() + 10.0;
    if (!showRunKills_) {
        const Rect field{back.x, top, panel.w - 2 * kControlsPad, kControlsHeight};
        trackTextMouse(ctx.window, runLootField_, field, inputFieldRun(field, runLootSearch_, runLootField_),
                       runLootSearch_, ctx.timeSeconds);
        if (runLootField_.focused) {
            ctx.wantsText = true;
            const auto previous = runLootSearch_;
            TextEditOptions typing;
            typing.maxBytes = kSearchLimit;
            editText(ctx.window, runLootSearch_, runLootField_, ctx.timeSeconds, typing);
            if (previous != runLootSearch_) {
                runLootScroll_ = {};
                runLootTooltipDelay.reset();
                runListTouchInspect.reset();
            }
            if (ctx.window.keyPressed(Key::Enter) || ctx.window.keyPressed(Key::Escape)) runLootField_.blur();
        }
        if (field.contains(mouse)) ctx.window.setCursorShape(CursorShape::Text);
        inputField(canvas, field, runLootSearch_, zh ? "搜索花瓣或品质" : "Search petals or rarity",
                   runLootField_.focused, ctx.timeSeconds, &runLootField_);
        top = field.bottom() + 8.0;
    }
    const bool filtering = ready && !showRunKills_ && !runLootSearch_.empty();
    if (!layout_) layout_ = std::make_shared<LayoutCache>();
    // Match names once per query or stack change. Counts come from the live list.
    if (filtering && (layout_->runQuery != runLootSearch_ ||
        !std::equal(loot->begin(), loot->end(), layout_->runStacks.begin(), layout_->runStacks.end(),
                    [](const auto& a, const auto& b) {
                        return a.petalIndex == b.petalIndex && a.rarity == b.rarity;
                    }))) {
        layout_->runMatches = matchingRunLoot(*loot, runLootSearch_);
        layout_->runStacks = *loot;
        layout_->runQuery = runLootSearch_;
    }
    const auto& filtered = layout_->runMatches;
    const std::size_t size = filtering ? filtered.size() : ready ? (showRunKills_ ? kills->size() : loot->size()) : 0;
    if (size == 0) {
        runLootTooltipDelay.reset();
        runListTouchInspect.reset();
        TextStyle style;
        style.size = 16.0;
        style.align = Align::Centre;
        const char* status = filtering ? (zh ? "没有匹配的花瓣" : "No matching petals") : !ready ? (zh ? "正在读取本局记录…" : "Loading this run…")
            : showRunKills_ ? (zh ? "本局还没有击杀" : "No kills yet")
                            : (zh ? "本局还没有收集到花瓣" : "No petals collected yet");
        text(canvas, status, panel.x + panel.w * 0.5, top + 24.0, style);
        return true;
    }

    constexpr double side = 50.0;
    constexpr double pitch = 60.0;

    const Rect view{panel.x + kGridPadding, top, panel.w - 2.0 * kGridPadding,
                    std::max(0.0, panel.bottom() - top - 12.0)};
    const auto columnsFor = [&](double width) {
        return std::max<std::size_t>(1, static_cast<std::size_t>(std::max(0.0, width + pitch - side) / pitch));
    };
    const auto rowsFor = [size](std::size_t columns) { return (size + columns - 1) / columns; };
    auto columns = columnsFor(view.w);
    if (rowsFor(columns) * pitch - (pitch - side) > view.h)
        columns = columnsFor(view.w - kListScrollbarGutter);
    runLootScroll_.viewHeight = view.h;
    runLootScroll_.contentHeight = rowsFor(columns) * pitch - (pitch - side);
    if (view.contains(mouse)) runLootScroll_.offset -= ctx.window.wheelDelta() * pitch;
    ctx.scrollbarOwnsPointer |= updateListScroll(ctx.window, view, runLootScroll_);
    const Rect body = listScrollContent(view, runLootScroll_);

    canvas.save();
    canvas.beginPath();
    canvas.rect(body.x, body.y, body.w, body.h);
    canvas.clip();
    const auto first = static_cast<std::size_t>(runLootScroll_.offset / pitch) * columns;
    const Profile::Stack* hovered = nullptr;
    const NetClient::RunKill* hoveredKill = nullptr;
    std::vector<std::pair<std::size_t, Rect>> visibleEntries;
    Rect hoveredCell;
    for (std::size_t i = first; i < size; ++i) {
        const double y = body.y + (i / columns) * pitch - runLootScroll_.offset;
        if (y >= body.bottom()) break;
        const auto rowCount = std::min(columns, size - (i / columns) * columns);
        const double rowWidth = rowCount * pitch - (pitch - side);
        const Rect cell{body.x + (body.w - rowWidth) * 0.5 + (i % columns) * pitch, y, side, side};
        ItemTile tile;
        tile.timeSeconds = ctx.timeSeconds;
        if (showRunKills_) {
            const auto& kill = (*kills)[i];
            if (ctx.window.pointerIsTouch()) visibleEntries.emplace_back(i, cell);
            if (body.contains(mouse) && cell.contains(mouse)) {
                hoveredKill = &kill;
                hoveredCell = cell;
            }
            tile.rarity = kill.rarity;
            tile.showName = false;
            drawItemTile(canvas, ctx.sprites, cell, tile);
            const double radius = content().mobStats(kill.mobIndex, Rarity::Common).radius;
            ctx.sprites.drawMobPicture(canvas, kill.mobIndex, kill.rarity,
                cell.x + side * 0.5, cell.y + side * 0.64, side * 0.72, side * 0.52,
                ctx.timeSeconds, radius);

            // Reserve the top strip for the count and paint it after the mob.
            const std::string count = "x" + stackCountText(kill.count);
            TextStyle label;
            label.size = 13.0;
            const double countWidth = measure(count, label.size);
            if (countWidth > side - 8.0) label.size *= (side - 8.0) / countWidth;
            label.fill = kPaper;
            label.stroke = kInk;
            label.strokeWidth = 2.5;
            label.roundJoin = true;
            label.align = Align::Centre;
            label.baseline = Baseline::Top;
            text(canvas, count, cell.x + side * 0.5, cell.y + 4.0, label);
        } else {
            const auto lootIndex = filtering ? filtered[i] : i;
            const auto& item = (*loot)[lootIndex];
            if (ctx.window.pointerIsTouch()) visibleEntries.emplace_back(lootIndex, cell);
            if (body.contains(mouse) && cell.contains(mouse)) {
                hovered = &item;
                hoveredCell = cell;
            }
            tile.petalIndex = item.petalIndex;
            tile.rarity = item.rarity;
            if (item.count > 1) tile.badge = "x" + stackCountText(item.count);
            drawItemTile(canvas, ctx.sprites, cell, tile);
        }
    }
    canvas.restore();
    drawListScrollbar(canvas, view, runLootScroll_, kPaper);
    bool heldLoot = false;
    if (runListTouchInspect.touch(ctx.window, ctx.timeSeconds, [&](Vec2 point) {
            if (!body.contains(point)) return -1;
            const auto hit = std::find_if(visibleEntries.begin(), visibleEntries.end(),
                [&](const auto& entry) { return entry.second.contains(point); });
            return hit == visibleEntries.end() ? -1 : static_cast<int>(hit->first);
        }, ctx.window.touchScrolling() || ctx.scrollbarOwnsPointer)) {
        const auto inspected = std::find_if(visibleEntries.begin(), visibleEntries.end(),
            [&](const auto& entry) { return entry.first == static_cast<std::size_t>(runListTouchInspect.target); });
        if (inspected != visibleEntries.end() && !showRunKills_) {
            hovered = &(*loot)[inspected->first];
            hoveredCell = inspected->second;
            heldLoot = true;
        } else if (inspected != visibleEntries.end()) {
            const auto lines = runKillTooltipLines((*kills)[inspected->first], galleryOrbTier(ctx.net.profile()));
            const Vec2 size = measureTooltip(lines);
            const Vec2 at = tooltipAnchor(inspected->second, size, canvas.width(), canvas.height());
            paintTooltip(canvas, at.x, at.y, lines);
            return true;
        }
    }
    int hoverKey = -1;
    if (hovered) hoverKey = hovered->petalIndex * kRarityCount + rarityIndex(hovered->rarity);
    if (hoveredKill) {
        hoverKey = (static_cast<int>(content().petalCount()) + hoveredKill->mobIndex) *
            kRarityCount + rarityIndex(hoveredKill->rarity);
    }
    if ((heldLoot || (!ctx.window.pointerIsTouch() &&
        runLootTooltipDelay.update(hoverKey, ctx.timeSeconds, ctx.window.mouseDown(MouseButton::Left)))) &&
        (hovered || hoveredKill) && !ctx.scrollbarOwnsPointer) {
        const auto& profile = ctx.net.profile();
        if (hoveredKill) {
            const auto lines = runKillTooltipLines(*hoveredKill, galleryOrbTier(profile));
            const Vec2 size = measureTooltip(lines);
            const Vec2 at = tooltipAnchor(hoveredCell, size, canvas.width(), canvas.height());
            paintTooltip(canvas, at.x, at.y, lines);
            return true;
        }
        const double reloadScale =
            profile.skills.reloadScale() *
            (1.0 - barReloadCut(content(), [&](int i) { return profile.equipped(content(), i); }, &profile.skills));
        auto lines = petalTooltipLines(hovered->petalIndex, hovered->rarity, profile.skills, reloadScale);
        appendDnaLuckTooltip(lines, hovered->petalIndex, ctx.net);
        if (lines.size() >= 2) {
            lines.insert(lines.begin() + 2, TooltipLine{
                std::string(trEnZh("Collected this run: ", "本局收集：")) + withSeparators(hovered->count),
                14.0});
        }
        const Vec2 size = measureTooltip(lines, 0.0, 0.0, ctx.altMode);
        const Vec2 at = tooltipAnchor(hoveredCell, size, canvas.width(), canvas.height());
        paintTooltip(canvas, at.x, at.y, lines, 0.0, 0.0, ctx.altMode);
    }
    return true;
}

bool InventoryPanel::render(MenuContext& ctx) {
    Canvas& canvas = ctx.canvas;
    const Profile& profile = ctx.net.profile();
    const Rect panel = ctx.bounds;
    const Vec2 mouse = ctx.mouse();
    const bool canViewRunLoot = ctx.net.status() == NetClient::Status::Playing && !ctx.net.dead();
    if (!canViewRunLoot) {
        runLootField_.blur();
        showRunLoot_ = false;
    }
    if (showRunLoot_) return renderRunLoot(ctx);
    // Leave the drag live while the bag is hidden so the loadout can still
    // receive it, including when a desktop slot overlaps the bag.
    if (ctx.drag.source == DragState::Source::Inventory &&
        ((!ctx.window.pointerIsTouch() && ctx.drag.inventoryDragMoved(mouse)) || !panel.contains(mouse))) {
        return true;
    }

    // The grid's own span, and its centre. Not the panel's: the scroll thumb
    // takes a strip off the right, so the cells -- and the tier headings and
    // rules that introduce them -- sit slightly left of the card's middle.
    const double gridLeft = panel.x + kGridPadding;
    const double gridRight = panel.right() - kGridGutter;
    const double centre = (gridLeft + gridRight) * 0.5;

    panelCard(canvas, panel, kInventorySkin);
    const bool riftBag = ctx.net.inRiftMap();
    const bool chinese = language() == Language::Zh;
    Rect titleArea = panel;
    titleArea.y -= 6.0;
    panelTitle(canvas, titleArea,
               riftBag ? (chinese ? "裂隙临时背包" : "Temporary Rift Bag") : menuTitle(MenuId::Inventory),
               riftBag ? (chinese ? "对局材料不会带回主背包" : "Match items stay in the Rift")
                       : (chinese ? "拖动花瓣以装备" : "Drag a petal to equip it"), 29.0);

    // --- header controls ---------------------------------------------------
    const Rect closeRect = closeButtonRect(panel);
    if (drawPanelExpand(ctx, closeRect.y + closeRect.h * 0.5, kInventorySkin.fill, expanded_)) {
        expanded_ = !expanded_;
        confirmUnequipAll_ = false;
        searchField_.blur();
        scroll_.thumbGrab.reset();
        return true;
    }
    const bool hasEquippedPetals = std::any_of(profile.loadout.begin(), profile.loadout.end(),
        [](const Profile::Slot& slot) { return !slot.empty(); });
    if (hasEquippedPetals && !riftBag && ctx.net.view().realm() != Realm::Arena &&
        ctx.net.view().realm() != Realm::Maze) {
        const Rect clear{panel.right() - kControlsRightPad - 136.0, panel.y + 62.0, 136.0, 26.0};

        if (!layout_) layout_=std::make_shared<LayoutCache>();
        auto button=[&](Rect r,const char* label,uint32_t tint) {
            const bool hot=r.contains(mouse);
            drawSlotButton(canvas,r,label,tint,hot,hot && ctx.pressed());
            return hot && ctx.pressed();
        };
        const Rect upgrade{clear.x-clear.w-6,clear.y,clear.w,clear.h};
        if (layout_->upgrade) {
            const auto plan=upgradePlan(profile,layout_->skipped);
            if (button(clear,trEnZh("Cancel","取消"),kInventorySkin.fill) || ctx.window.keyPressed(Key::Escape)) {
                layout_->upgrade=false;
                return true;
            }
            if (button(upgrade,trEnZh("Apply","确认换装"),0x48A96Bu)) {
                layout_->upgrade=false;
                for (int i=0;i<kLoadoutSlots;++i)
                    if (!plan[i].empty()) ctx.net.setLoadoutSlot(i,plan[i].petalIndex,plan[i].rarity);
                return true;
            }
            const double w=(panel.w-44)/5;
            for (int i=0;i<kLoadoutSlots;++i) {
                const int j=i%kLoadoutActiveSlots;
                if (j>=profile.loadoutSlotCount() || i>=int(profile.loadout.size()) || profile.loadout[i].empty()) continue;
                const bool skip=layout_->skipped&(1u<<i);
                const bool reserve=i>=kLoadoutActiveSlots;
                const Rect r{panel.x+22+w*(j%5),panel.y+134+(3*reserve+j/5)*38.0,w-3,34};
                const auto label=std::string(reserve?trEnZh("R","备"):trEnZh("M","主"))+std::to_string(j+1)
                    +(skip?" ×":plan[i].empty()?" –":" ↑");
                if (button(r,label.c_str(),skip?0xAB674Du:plan[i].empty()?kInventorySkin.fill:0x48A96Bu))
                    layout_->skipped^=1u<<i;
            }
            drawSlotButton(canvas,{panel.x+22,panel.y+95,panel.w-44,28},
                trEnZh("Tap to skip · ↑ Upgrade · – Keep","点击跳过或恢复 · ↑ 升档 · – 不变"),kInventorySkin.fill,false,false);
            return true;
        }
        if (!confirmUnequipAll_ && button(upgrade,trEnZh("Best tier","一键换最高"),kInventorySkin.fill)) {
            searchField_.blur();
            layout_->upgrade=true;
            layout_->skipped=0;
            return true;
        }
        const bool hovered = clear.contains(mouse);
        if (ctx.window.keyPressed(Key::Escape)) confirmUnequipAll_ = false;
        const char* label = confirmUnequipAll_ ? trEnZh("Cancel", "取消") : trEnZh("Unequip all", "卸下全部");
        drawSlotButton(canvas, clear, label, kInventorySkin.fill, hovered, hovered && ctx.pressed());
        if (hovered && ctx.pressed()) {
            confirmUnequipAll_ = !confirmUnequipAll_;
            return true;
        }
        if (confirmUnequipAll_) {
            const Rect confirm{clear.x - clear.w - 6.0, clear.y, clear.w, clear.h};
            const bool onConfirm = confirm.contains(mouse);
            drawSlotButton(canvas, confirm, trEnZh("Confirm unequip", "确认卸下"), kInventorySkin.fill,
                           onConfirm, onConfirm && ctx.pressed());
            if (ctx.pressed()) {
                confirmUnequipAll_ = false;
                if (onConfirm) {
                    ctx.net.clearCurrentLoadout();
                    return true;
                }
            }
        }
    } else {
        confirmUnequipAll_ = false;
    }
    const Rect toggleBoxRect{panel.x + kControlsPad,
                             panel.y + kControlsY + (kControlsHeight - kToggleBoxSize) * 0.5,
                             kToggleBoxSize, kToggleBoxSize};
    const Rect toggleHit{panel.x + kControlsPad, panel.y + kControlsY, kToggleHitWidth,
                         kControlsHeight};
    const double searchX = panel.x + kControlsPad + kToggleHitWidth;
    const double controlsRight = panel.right() - kControlsRightPad;
    const Rect runLootButton{controlsRight - 132.0, panel.y + kControlsY, 132.0, kControlsHeight};
    const double searchRight = canViewRunLoot ? runLootButton.x - 6.0 : controlsRight;
    const Rect searchRect{searchX, panel.y + kControlsY,
                          std::max(60.0, searchRight - searchX), kControlsHeight};
    if (canViewRunLoot) {
        const bool hovered = runLootButton.contains(mouse);
        drawSlotButton(canvas, runLootButton, trEnZh("This Run", "本局收集"), kInventorySkin.fill,
                       hovered, hovered && ctx.pressed());
        if (hovered && ctx.pressed()) {
            openRunLoot(ctx.drag);
            return true;
        }
    }

    // Eased rather than snapped: the toggle is the only animated control on
    // the panel and a hard flip reads as a redraw glitch. The rate matches the
    // browser's per-frame quarter-of-the-gap at 60fps.
    const double target = stacked_ ? 1.0 : 0.0;
    easeToward(stackLerp_, target, kStackToggleEaseSeconds);
    if (std::fabs(stackLerp_ - target) < 0.01) stackLerp_ = target;

    toggleBox(canvas, toggleBoxRect, stackLerp_);
    TextStyle toggleLabel;
    toggleLabel.size = kToggleLabelSize;
    toggleLabel.roundJoin = true;
    text(canvas, tr(Msg::Stack), toggleBoxRect.right() + 5.0,
         toggleBoxRect.y + kToggleBoxSize * 0.5 + 1.0, toggleLabel);

    // No placeholder: the browser's field is a bare white box until it is typed
    // into, and a grey "Search" there reads as a value the filter is applying.
    inputField(canvas, searchRect, search_, "", searchField_.focused, ctx.timeSeconds,
               &searchField_);
    panelClose(canvas, closeRect, closeRect.contains(mouse));

    if (!layout_) layout_ = std::make_shared<LayoutCache>();
    const WorldMaps* maps = riftBag ? nullptr : ctx.renderer.worldMaps();
    if (layout_->dropMapSource != maps) {
        layout_->dropMapSource = maps;
        layout_->dropMaps.clear();
        mapDrops_.clear();
        layout_->width = -1;
        if (maps) for (const auto& map : maps->maps()) {
            if (map.id() != map.templateId() || map.id().rfind("rift_", 0) == 0) continue;
            if (std::none_of(map.elements().begin(), map.elements().end(),
                             [](const MapElement& e) { return e.isSpawnBand(); })) continue;
            layout_->dropMaps.push_back(&map);
        }
    }
    const auto& dropMaps = layout_->dropMaps;
    const std::vector<bool>* dropTypes = nullptr;
    if (!dropMaps.empty()) {
        if (dropMap_ > dropMaps.size()) dropMap_ = 0;
        const Rect left{gridLeft, 132.0 + panel.y, 32.0, 30.0};
        const Rect right{controlsRight - 32.0, left.y, 32.0, left.h};
        if (ctx.pressed() && (left.contains(mouse) || right.contains(mouse))) {
            const std::size_t options = dropMaps.size() + 1;
            dropMap_ = (dropMap_ + (right.contains(mouse) ? 1 : options - 1)) % options;
            scroll_.offset = 0.0;
            tooltipDelay.reset();
            touchInspect.reset();
        }
        drawSlotButton(canvas, left, "‹", kInventorySkin.fill, left.contains(mouse),
                       left.contains(mouse) && ctx.pressed());
        drawSlotButton(canvas, right, "›", kInventorySkin.fill, right.contains(mouse),
                       right.contains(mouse) && ctx.pressed());
        std::string label = chinese ? "地图掉落：全部" : "Map drops: All";
        if (dropMap_ != 0) {
            const auto& map = *dropMaps[dropMap_ - 1];
            label = (chinese ? "地图掉落：" : "Map drops: ") +
                    std::string(biomeTr(map.id(), map.displayName().c_str()));
            auto found = mapDrops_.find(map.id());
            if (found == mapDrops_.end())
                found = mapDrops_.emplace(map.id(), mapDropTypes(map)).first;
            dropTypes = &found->second;
        }
        TextStyle style;
        style.size = 15.0;
        style.align = Align::Centre;
        style.baseline = Baseline::Middle;
        text(canvas, label, (left.right() + right.x) * 0.5, left.y + left.h * 0.5, style);
    }

    constexpr double inventoryHeaderHeight = kHeaderHeight + 26.0;
    const Rect sortButton{gridLeft, panel.y + inventoryHeaderHeight - 25.0, 152.0, 24.0};
    const bool sortHovered = sortButton.contains(mouse);
    if (sortHovered && ctx.pressed()) {
        switch (layout_->sort) {
            case InventorySort::Default: layout_->sort = InventorySort::Quantity; break;
            case InventorySort::Quantity: layout_->sort = InventorySort::Reload; break;
            case InventorySort::Reload: layout_->sort = InventorySort::Durability; break;
                case InventorySort::Durability: layout_->sort = InventorySort::EnglishName; break;
            case InventorySort::EnglishName: layout_->sort = InventorySort::Default; break;
        }
        layout_->width = -1;
        scroll_.offset = 0.0;
        tooltipDelay.reset();
        touchInspect.reset();
    }
    const char* order = trEnZh("Sort: Default", "排序：默认");
    if (layout_->sort == InventorySort::Quantity) order = trEnZh("Sort: Quantity", "排序：数量");
    if (layout_->sort == InventorySort::Durability) order = trEnZh("Sort: Base HP", "排序：基础耐久");
    if (layout_->sort == InventorySort::Reload) order = trEnZh("Sort: Reload time", "排序：装填时间");
    if (layout_->sort == InventorySort::EnglishName) order = trEnZh("Sort: A-Z", "排序：英文 A-Z");
    drawSlotButton(canvas, sortButton, order, kInventorySkin.fill,
                   sortHovered, sortHovered && ctx.pressed());

    // --- content -----------------------------------------------------------
    const Rect view{panel.x + kMenuBorder, panel.y + inventoryHeaderHeight, panel.w - kMenuBorder * 2,
                    std::max(0.0, panel.bottom() - (panel.y + inventoryHeaderHeight) - kMenuBorder)};
    const double visibleH =
        std::max(0.0, panel.bottom() - (panel.y + inventoryHeaderHeight) - kViewBottomPad);
    const double innerWidth = panel.w - kGridPadding - kGridGutter;
    // Leading and trailing whitespace is dropped before matching: the browser
    // trims the field's value, so a stray space must not filter the grid
    // empty. The shared trim takes spaces, tabs, CRs and LFs, which is every
    // blank this field can hold -- editText lets no other control byte into a
    // single-line field.
    const Grid& grid = layout_->get(ctx.craftInventory ? *ctx.craftInventory : profile,
                                    innerWidth, stacked_, search_, dropTypes);
    if (dropTypes && grid.cells.empty()) {
        TextStyle hint;
        hint.size = 14.0;
        hint.align = Align::Centre;
        text(canvas, trEnZh("No matching petals", "没有符合条件的花瓣"), centre, view.y + 26.0, hint);
    }

    constexpr int summaryColumns = 2;
    constexpr double summaryRowHeight = 20.0;
    constexpr double summaryTopPad = 16.0;
    constexpr double summaryHeadingHeight = 24.0;
    constexpr int summaryTierCount = kRarityCount - 2; // Devine and Admin are retired.
    const bool showSummary = !ctx.net.isSkinAdmin();
    const double summaryHeight = summaryTopPad + summaryHeadingHeight +
        ((summaryTierCount + summaryColumns - 1) / summaryColumns) * summaryRowHeight;
    scroll_.contentHeight = grid.contentHeight + (showSummary ? summaryHeight : 0.0);
    scroll_.viewHeight = visibleH;
    const double maxScroll = scroll_.maxOffset();
    const Rect track = thumbTrack(panel, view.y, visibleH);

    // Thumb drag: grab anywhere in the right strip (gallery's rule). Applied
    // before wheel / touch so a press on the bar is not also a grid fling.
    ThumbDrag& drag = thumbDrag();
    if (!ctx.window.mouseDown(MouseButton::Left)) drag.active = false;
    if (ctx.pressed() && maxScroll > 0 && track.contains(mouse) &&
        !closeRect.contains(mouse) && !toggleHit.contains(mouse) && !searchRect.contains(mouse)) {
        drag.active = true;
        drag.startY = mouse.y;
        drag.startOffset = scroll_.offset;
    }
    if (drag.active) {
        scroll_.offset =
            drag.startOffset + (mouse.y - drag.startY) * (maxScroll / std::max(1.0, visibleH));
    } else if (panel.contains(mouse)) {
        // The browser's wheel listener is on the whole canvas, so the title and
        // the controls row scroll the grid too.
        scroll_.offset -= ctx.wheel() * kWheelStep;
    }
    // Scroll/hold gestures may suppress the synthetic mouse press that normally
    // blurs search. Release the caret on the real grid touch before the app's
    // per-frame keyboard ensure can reopen the IME while inspecting a petal.
    for (const auto& touch : ctx.window.touchEvents()) {
        if (touch.phase == TouchPhase::Began &&
            view.contains({touch.point.x, touch.point.y})) {
            searchField_.blur();
            break;
        }
    }
    // A finger drags the grid itself, not the header: the search field and
    // the toggle keep answering the moment they are touched. Skip while the
    // thumb is held -- that contact already owns the scroll.
    if (!drag.active) {
        scroll_.offset -= touchScroll(ctx.window, view, maxScroll > 0);
    }
    scroll_.offset = clamp(scroll_.offset, 0.0, maxScroll);

    const double originX = panel.x;
    const double originY = view.y - scroll_.offset;
    const double viewBottom = view.bottom();

    // The browser rejects the header strip and then tests every laid-out cell,
    // including one the cull below will not paint, so the hit test is its own
    // pass rather than a side effect of drawing.
    //
    // Not while a finger is dragging the grid (gallery's rule): the cell under
    // it rides with the scroll, and a tip that followed would be noise. A TAP
    // still hits -- on a phone that is how petal stats are read at all.
    // Also quiet while the thumb is dragged: the strip is not a petal cell.
    int hovered = -1;
    Rect hoveredRect{};
    const bool touchPointer = ctx.window.pointerIsTouch();
    const bool touchScrolling = ctx.window.touchScrolling();
    if (view.contains(mouse) && !drag.active &&
        !(touchPointer && touchScrolling) && !track.contains(mouse)) {
        const double localY = mouse.y - originY;
        const auto row = std::lower_bound(grid.cells.begin(), grid.cells.end(), localY,
            [](const Cell& cell, double y) { return cell.rect.bottom() < y; });
        for (auto it = row; it != grid.cells.end() && it->rect.y <= localY; ++it) {
            const Cell& cell = *it;
            const Rect rect{originX + cell.rect.x, originY + cell.rect.y, cell.rect.w,
                            cell.rect.h};
            if (!rect.contains(mouse)) continue;
            hovered = static_cast<int>(it - grid.cells.begin());
            hoveredRect = rect;
            break;
        }
    }

    canvas.save();
    canvas.beginPath();
    canvas.rect(static_cast<float>(view.x), static_cast<float>(view.y), static_cast<float>(view.w),
                static_cast<float>(view.h));
    canvas.clip();

    for (const Section& section : grid.sections) {
        const double labelY = originY + section.labelY;
        if (labelY < view.y - kLabelHeight || labelY >= viewBottom) continue;

        TextStyle label;
        label.size = kSectionLabelSize;
        label.align = Align::Centre;
        label.baseline = Baseline::Bottom;
        label.fill = rarityColor(section.rarity);
        const std::string caption = rarityTr(section.rarity);

        // The heading's outline is 60% black, not solid -- solid reads a whole
        // weight heavier. TextStyle carries no stroke alpha, so the outlined
        // text goes down once under a global alpha and the fill is then laid
        // over it opaque, which leaves exactly the browser's two layers.
        canvas.setGlobalAlpha(0.6f);
        text(canvas, caption, centre, labelY, label);
        canvas.setGlobalAlpha(1.0f);
        label.strokeWidth = 0.0;
        text(canvas, caption, centre, labelY, label);

        // Rules out to the grid's own edges, stopping clear of the text. They
        // are what makes a tier read as a section rather than a stray heading,
        // and running them to the GRID rather than to the panel is what keeps
        // the heading centred over the cells it introduces.
        const double half = measure(caption, label.size) * 0.5;
        const double ruleY = labelY - 6.0;
        setStroke(canvas, kInventorySkin.accent);
        canvas.setLineWidth(static_cast<float>(kRuleWidth));
        canvas.setLineCap("round");
        if (centre - half - kRuleGap > gridLeft) {
            canvas.beginPath();
            canvas.moveTo(static_cast<float>(gridLeft), static_cast<float>(ruleY));
            canvas.lineTo(static_cast<float>(centre - half - kRuleGap), static_cast<float>(ruleY));
            canvas.moveTo(static_cast<float>(centre + half + kRuleGap), static_cast<float>(ruleY));
            canvas.lineTo(static_cast<float>(gridRight), static_cast<float>(ruleY));
            canvas.stroke();
        }
        canvas.setLineCap("butt");
    }

#ifdef __EMSCRIPTEN__
    const bool settled = layout_->lastPaintScroll == scroll_.offset;
    layout_->lastPaintScroll = scroll_.offset;
#endif
    const auto firstVisible = std::lower_bound(grid.cells.begin(), grid.cells.end(), view.y - originY,
        [](const Cell& cell, double top) { return cell.rect.bottom() < top; });
    for (auto it = firstVisible; it != grid.cells.end(); ++it) {
        const Cell& cell = *it;
        const Rect rect{originX + cell.rect.x, originY + cell.rect.y, cell.rect.w, cell.rect.h};
        if (rect.y >= viewBottom) break;
        if (rect.bottom() <= view.y) continue;

        const bool catalog = ctx.net.isSkinAdmin();
        const auto remaining = inventoryVisibleStack(ctx.drag, cell.petalIndex, cell.rarity, cell.count, catalog);
        if (!catalog && cell.count && !remaining) continue;
        const std::uint32_t badgeCount = !catalog && remaining > 1 ? remaining : 0;
        const auto paintTile = [&](Canvas& target, Rect bounds) {
            ItemTile tile;
            tile.petalIndex = cell.petalIndex;
            tile.rarity = cell.rarity;
            tile.timeSeconds = ctx.timeSeconds;
            if (badgeCount) tile.badge = "x" + stackCountText(badgeCount);
            drawItemTile(target, ctx.sprites, bounds, tile);
        };
#ifdef __EMSCRIPTEN__
        if (settled && Fonts::ready() && !ctx.sprites.petalAnimated(cell.petalIndex)) {
            // Only inventory cells have this fixed appearance. The padding
            // includes the tilted count badge outside the upper corner.
            static const char inventoryArt = 0;
            const auto variant = inventoryTileVariant(cell.petalIndex, cell.rarity, badgeCount);
            const double pad = rect.w * 0.25;
            if (drawCachedPicture(canvas, &inventoryArt, variant, rect.x - pad, rect.y - pad,
                                  rect.w + 2 * pad, rect.h + 2 * pad, [&](Canvas& bitmap) {
                    paintTile(bitmap, {pad, pad, rect.w, rect.h});
                })) continue;
        }
#endif
        paintTile(canvas, rect);
    }
    const double summaryY = originY + grid.contentHeight + summaryTopPad;
    if (showSummary && summaryY < viewBottom) {
        TextStyle heading;
        heading.size = 14.0;
        heading.align = Align::Centre;
        heading.baseline = Baseline::Middle;
        text(canvas, trEnZh("Bag totals by rarity", "背包各品质总数"), centre, summaryY + 9.0, heading);
        TextStyle count;
        count.size = 12.0;
        count.align = Align::Centre;
        count.baseline = Baseline::Middle;
        const double columnWidth = (gridRight - gridLeft) / summaryColumns;
        int cell = 0;
        for (int tier = 0; tier < kRarityCount; ++tier) {
            const auto rarity = static_cast<Rarity>(tier);
            if (rarity == Rarity::Universal || rarity == Rarity::Admin) continue;
            const std::string label = std::string(rarityTr(rarity)) + " × " +
                std::to_string(layout_->inventoryTotals[tier]);
            const double x = gridLeft + (cell % summaryColumns + 0.5) * columnWidth;
            const double y = summaryY + summaryHeadingHeight + (cell / summaryColumns + 0.5) * summaryRowHeight;
            ++cell;
            text(canvas, label, x, y, count);
        }
    }
    canvas.restore();

    scrollThumb(canvas, panel, view.y, visibleH, scroll_.contentHeight, scroll_.offset);

    // --- tooltip -----------------------------------------------------------
    // Anchored to the CELL rather than the cursor. Mouse: after the dwell, and
    // a press cancels it (drag starts next). Touch: gallery-style -- show
    // while the finger rests on a cell and is not pressing, dragging, or
    // scrolling. Press / drag / click-to-equip are unchanged; the tip is only
    // painted when those are idle.
    const bool pointerDown = ctx.window.mouseDown(MouseButton::Left) ||
                             ctx.window.mousePressed(MouseButton::Left) || ctx.drag.active();
    const auto& pan=ctx.window.touchPan();
    const bool holdTip = touchInspect.touch(ctx.window,ctx.timeSeconds,[&](Vec2 point){
        if(!view.contains(point)||track.contains(point))return -1;
        for(std::size_t i=0;i<grid.cells.size();++i){const auto& cell=grid.cells[i];
            if(Rect{originX+cell.rect.x,originY+cell.rect.y,cell.rect.w,cell.rect.h}.contains(point))return static_cast<int>(i);}
        return -1;
    },pan.active && view.contains({pan.originX,pan.originY}));
    if(holdTip && ctx.drag.source==DragState::Source::Inventory)ctx.drag.clear();
    if (holdTip) inspectedDropPetal_ = grid.cells[static_cast<std::size_t>(touchInspect.target)].petalIndex;
    if (pan.active && view.contains({pan.originX, pan.originY})) inspectedDropPetal_.reset();
    const auto lookup = [&](std::uint16_t petal) {
        ctx.galleryDropPetal = petal;
        ctx.openMenu = MenuId::Gallery;
    };
    if (!touchPointer && hovered >= 0 && view.contains(mouse) && !ctx.drag.active() &&
        ctx.window.mousePressed(MouseButton::Right)) {
        lookup(grid.cells[static_cast<std::size_t>(hovered)].petalIndex);
        return true;
    }
    const int tipIndex=holdTip?touchInspect.target:hovered;
    const bool showTooltip = holdTip || (hovered >= 0 &&
        (!touchPointer && tooltipDelay.update(hovered,ctx.timeSeconds,pointerDown)));
    if (showTooltip) {
        const Cell& cell = grid.cells[static_cast<std::size_t>(tipIndex)];
        // The reload the bar would actually run, as the slot wedge times it.
        const double reloadScale =
            profile.skills.reloadScale() *
            (1.0 - barReloadCut(content(), [&](int i) { return profile.equipped(content(), i); }, &profile.skills));
        auto lines =
            petalTooltipLines(cell.petalIndex, cell.rarity, profile.skills, reloadScale);
        appendDnaLuckTooltip(lines, cell.petalIndex, ctx.net);
        if (!ctx.net.isSkinAdmin()) {
            const auto quantities = inventoryQuantityLines(profile, cell, stacked_);
            lines.insert(lines.begin() + 2, quantities.begin(), quantities.end());
        }
        if (cell.petalIndex == content().petalIndex("timed_mjolnir")) {
            showTimedHammerExpiry(lines, profile, -1);
        }
        const bool alt = ctx.altMode;
        const Rect tipRect{originX+cell.rect.x,originY+cell.rect.y,cell.rect.w,cell.rect.h};
        if (holdTip) {
            paintTouchCard(canvas, tipRect, lines, alt);
        } else {
            const Vec2 at = tooltipAnchor(tipRect, measureTooltip(lines, 0.0, 0.0, alt), canvas.width(), canvas.height());
            paintTooltip(canvas, at.x, at.y, lines, 0.0, 0.0, alt);
        }
    }

    const double lookupWidth = std::min(206.0, view.w);
    const Rect lookupButton{view.x, view.bottom() - 36.0, lookupWidth, 32.0};
    if (!holdTip && inspectedDropPetal_ && view.h >= lookupButton.h) {
        if (ctx.pressed()) {
            dropLookupPressed_ = lookupButton.contains(mouse);
            if (!dropLookupPressed_) inspectedDropPetal_.reset();
        }
        if (inspectedDropPetal_) {
            drawSlotButton(canvas, lookupButton, trEnZh("View drop sources", "查看掉落来源"),
                           kInventorySkin.fill, lookupButton.contains(mouse), dropLookupPressed_);
            if (ctx.released() && dropLookupPressed_) {
                dropLookupPressed_ = false;
                if (lookupButton.contains(mouse)) lookup(*inspectedDropPetal_);
                return true;
            }
            if (ctx.pressed() && dropLookupPressed_) return true;
        }
    }

    // --- input -------------------------------------------------------------
    // The field's pointer handling runs unless Close or Stack is taking this
    // press: neither of those disturbs the caret in the browser, and blurring
    // on them would lose a half-typed filter to a stray click on the toggle.
    if (!(ctx.pressed() && (closeRect.contains(mouse) || toggleHit.contains(mouse)))) {
        trackTextMouse(ctx.window, searchField_, searchRect,
                       inputFieldRun(searchRect, search_, searchField_), search_,
                       ctx.timeSeconds);
    }
    if (searchField_.focused) {
        ctx.wantsText = true;
        TextEditOptions typing;
        typing.maxBytes = kSearchLimit;
        editText(ctx.window, search_, searchField_, ctx.timeSeconds, typing);
        if (ctx.window.keyPressed(Key::Enter) || ctx.window.keyPressed(Key::Escape)) {
            searchField_.blur();
        }
    }
    if (searchRect.contains(mouse)) ctx.window.setCursorShape(CursorShape::Text);
    // Held through a press as well: a drag starts on the press, and the hand
    // flipping back to an arrow the moment a petal is picked up reads as lost.
    if (hovered >= 0) ctx.window.setCursorShape(CursorShape::Hand);
    if (maxScroll > 0 && (track.contains(mouse) || drag.active)) {
        ctx.window.setCursorShape(CursorShape::Hand);
    }

    if (ctx.pressed()) {
        // Close and Stack act on PRESS, as the browser's mousedown handler
        // does. Both also swallow the press rather than letting it reach the
        // field or a cell, and neither disturbs the search focus -- the
        // browser's preventDefault leaves the input focused where it was.
        if (closeRect.contains(mouse)) return false;
        if (toggleHit.contains(mouse)) {
            // Scroll survives the flip: it is re-clamped against the new
            // content height on the next frame, which is all the browser does.
            stacked_ = !stacked_;
            return true;
        }
        // The field answered for its own press above.
        if (searchRect.contains(mouse)) return true;
        // Thumb strip owns the press: do not also pick up a petal under it.
        if (drag.active || track.contains(mouse)) return true;
        if (hovered >= 0 && !ctx.drag.active()) {
            const Cell& cell = grid.cells[static_cast<std::size_t>(hovered)];
            if (ctx.craftInventory != nullptr && ctx.craftInventory != &profile &&
                profile.stackCount(cell.petalIndex, cell.rarity) == 0) return true;
            ctx.drag.inventoryPress = mouse;
            ctx.drag.source = DragState::Source::Inventory;
            ctx.drag.petalIndex = cell.petalIndex;
            ctx.drag.rarity = cell.rarity;
            ctx.drag.slot = -1;
        }
    }

    if (ctx.released() && touchInspect.consumedRelease) {
        if(ctx.drag.source==DragState::Source::Inventory)ctx.drag.clear();
        return true;
    }
    if (ctx.released() && hovered >= 0 && ctx.drag.source == DragState::Source::Inventory &&
        ctx.drag.petalIndex == grid.cells[static_cast<std::size_t>(hovered)].petalIndex &&
        ctx.drag.rarity == grid.cells[static_cast<std::size_t>(hovered)].rarity) {
        // Released on the cell it was picked up from: a click, not a drag.
        // Equip it into the first free slot, which is what a player wants nine
        // times out of ten and saves the trip to the bar.
        for (std::size_t slot = 0; slot < kLoadoutSlots; ++slot) {
            if (slot % kLoadoutActiveSlots >= static_cast<std::size_t>(profile.loadoutSlotCount())) continue;
            if (slot < profile.loadout.size() && !profile.loadout[slot].empty()) continue;
            ctx.net.setLoadoutSlot(static_cast<int>(slot), ctx.drag.petalIndex, ctx.drag.rarity);
            break;
        }
        ctx.drag.clear();
    }
    return true;
}

} // namespace flix

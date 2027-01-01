#include <map>
#include "client/ui/gallery_drop_preview.h"
#include "client/ui/gallery_map_mobs.h"
// The bestiary.
//
// A row per mob, a column per tier, and a cell filled in only once the account
// has actually killed one. The empty cells are the point: the grid is a
// checklist of the world, and the gaps are what is left to find.
//
// Every mob is generated at every tier, so no cell is ever "this mob does not
// exist here": an unkilled cell is a bare plate in the card's own frame colour,
// which is what makes a part-filled row read at a glance. Hovering one that HAS
// been killed opens a tooltip carrying the full drop table: the same
// upgrade/downgrade pipeline the server rolls, run forwards and displayed as
// per-rarity percentages.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "client/ui/content_i18n.h"
#include "client/ui/item_tile.h"
#include "client/ui/menu_theme.h"
#include "client/ui/menus.h"
#include "shared/game/constants.h"
#include "client/ui/text.h"
#include "shared/core/json.h"
#include "shared/game/config.h"
#include "shared/game/drop_rates.h"
#include "shared/game/garbage_contents.h"
#include "shared/core/text.h"
#include "shared/game/map_elements.h"

namespace flix {

using namespace flix::ui;

bool galleryUniqueAvailable(std::uint16_t index) {
    const auto& registry = content();
    if (index >= registry.petalCount()) return false;
    const auto& item = registry.petal(index);
    return !item.isAdminPetal && item.id != "fragment" &&
           (item.id == "mjolnir" || petalForgesToZenith(registry, index));
}

namespace {

// ---------------------------------------------------------------------------
// Metrics
// ---------------------------------------------------------------------------

constexpr double kPad = kMenuPadding;
constexpr double kTitleHeight = 30.0;
constexpr double kControlsGap = 6.0;
constexpr double kControlsHeight = 32.0;
constexpr double kRowLabelHeight = 23.0;
constexpr double kGroupLabelHeight = 34.0;
/// The cell the shared item chrome is written in, and the gap the reference
/// leaves between two of them. The bestiary is a grid of SEPARATE plates, not
/// the edge-to-edge sheet the panel used to draw: neighbours never share a
/// rule, and the 4-unit rim each plate carries reaches 2 units into the gap.
constexpr double kCell = kCellSize;
constexpr double kGridGap = kCellGap;
constexpr double kCellRadius = 5.0;
constexpr double kCellRim = 4.0;
/// Reserved for the scrollbar when the grid is centred; the bar itself is
/// drawn narrower than the reserve, hard against the right padding.
constexpr double kScrollbarWidth = 12.0;
constexpr double kThumbWidth = 8.0;

/// Where the scrollable content starts, measured down from the card's top.
constexpr double kControlsTop = kPad + kTitleHeight + kControlsGap;
constexpr double kSearchTop = kControlsTop + kControlsHeight + kControlsGap;
constexpr double kSearchHeight = 30.0;
constexpr double kContentTop = kSearchTop + kSearchHeight + kControlsGap;

/// The card is a fixed size however big the window is. It is a corner overlay
/// now -- pinned under the top icon row rather than standing beside the icon
/// column -- so the height is literal too instead of two thirds of a viewport.
///
/// The width is DERIVED, not the reference shot's literal 603: that card holds
/// eight tiers and this game has ten (the reference has no unique or apex), so
/// a literal width would clip the last columns against the scrollbar. It is the
/// row, the padding either side, the scrollbar reserve, and the same ~4.5
/// units of slack the reference leaves at each end of a row.
constexpr double kGridSlack = 9.0;
constexpr double kCardHeight = 607.0;

/// The kill tally, top-right, tilted the way the reference shot draws it: it
/// reads as a sticker stuck on the plate rather than as part of the artwork,
/// and it deliberately overhangs the plate's right edge.
constexpr double kTallySize = 12.0;
constexpr double kTallyTilt = 19.0 * kPi / 180.0;
/// Its CENTRE, in from the plate's top-right corner. Centred rather than
/// right-aligned, which is what keeps "x9" and "x2.1k" sitting on the same
/// spot instead of growing leftwards from one edge.
constexpr double kTallyInset = 8.5;

/// A mob is drawn at its own size, as the world draws it -- a baby ant is a
/// speck inside its plate and a hornet nearly fills one, which is the one fact
/// about a mob the grid can show without being read. Common's radius, never
/// the cell's own rarity: a row would otherwise swell left to right and the
/// grid would read as a size chart.
constexpr double kIconZoom = 1.15;
constexpr double kIconCap = 48.0;
/// That size is the BODY's, and a spider's legs or a bee's sting reach well
/// past it, so the whole picture is then held inside the plate: drawn smaller
/// where it would spill onto the next tile. The inset clears the rim's inner
/// half and leaves a sliver of plate showing round the art.
constexpr double kIconInset = kCellRim * 0.5 + 2.0;

constexpr int kTierColumns = kLadderRarityCount + 1;
constexpr int kDropTiers = kLadderRarityCount - 1;
constexpr int kDropColumns = kDropTiers + 2;
constexpr Rarity dropColumnRarity(int column) {
    if (column == kDropTiers) return Rarity::PermanentHyper;
    if (column == kDropTiers + 1) return Rarity::Ascendant;
    return clampRarity(column);
}

constexpr double kGridWidth = kTierColumns * kCell + (kTierColumns - 1) * kGridGap;
constexpr double kCardWidth = kGridWidth + kPad * 2.0 + kScrollbarWidth + 4.0 + kGridSlack;

// Drop table, in the tooltip's own space.
constexpr double kDropsGapY = 6.0;
constexpr double kDropsHeaderH = 20.0;
constexpr double kColHeaderH = 16.0;
/// gardn's GalleryPetal size. Any smaller and the petal's name inside the
/// card shrinks to a smear.
constexpr double kCardSize = 45.0;
constexpr double kCardLabelH = 14.0;
constexpr double kDropCellW = 56.0;
constexpr double kDropRowH = kCardSize + 4.0 + kCardLabelH;
constexpr double kDropRowGapY = 4.0;

struct Cell {
    /// x is a screen coordinate; y is measured from the card's top, as the
    /// reference stores it, because the scroll cull compares against it raw.
    Rect rect;
    std::uint16_t mobIndex = 0;
    Rarity rarity = Rarity::Common;
    std::uint32_t kills = 0;
};

/// Every string on this panel is stroked with a ROUND join: the reference sets
/// `ctx.lineJoin = 'round'` before the title and never puts it back, so the
/// whole frame inherits it.
TextStyle galleryStyle(double size, std::uint32_t fill) {
    TextStyle style;
    style.size = size;
    style.fill = fill;
    style.stroke = kInk;
    style.roundJoin = true;
    return style;
}

/// `abbreviateNumber` from the reference. Deliberately not the shared
/// `abbreviate()`: this one stops at B rather than growing a T tier, and its
/// thousands suffix is a lowercase k.
std::string abbreviateNumber(double value) {
    if (!std::isfinite(value)) return "\xE2\x88\x9E";
    char buffer[32];
    const char* suffix = "";
    if (value < 1000.0) {
        std::snprintf(buffer, sizeof buffer, "%.0f", std::floor(value + 0.5));
        return buffer;
    }
    if (value < 1e6) {
        std::snprintf(buffer, sizeof buffer, "%.1f", value / 1e3);
        suffix = "k";
    } else if (value < 1e9) {
        std::snprintf(buffer, sizeof buffer, "%.1f", value / 1e6);
        suffix = "M";
    } else {
        std::snprintf(buffer, sizeof buffer, "%.1f", value / 1e9);
        suffix = "B";
    }
    std::string out = buffer;
    // "1.0k" reads worse than "1k", and the trailing zero is never news.
    if (out.size() > 2 && out.compare(out.size() - 2, 2, ".0") == 0) out.erase(out.size() - 2);
    return out + suffix;
}

// ---------------------------------------------------------------------------
// Drop tables
// ---------------------------------------------------------------------------

/// One authored row of mob_drops.json.
///
/// The server resolves the same file into rarity OFFSETS from the mob that
/// died (server/systems/loot.h), which is all a roll needs. The gallery needs
/// the authored ABSOLUTE rarity instead: every percentage in the tooltip is
/// the upgrade/downgrade pipeline run forwards from it.
struct DropDef {
    std::string type;        ///< as authored; every row that is kept is a petal
    std::string itemType;
    Rarity rarity = Rarity::Common;
    double probability = 0;
    int maxQuantity = 1;
    /// kInvalidIndex for anything that is not a petal, which is exactly the
    /// set of drops the browser build has no icon for either.
    std::uint16_t petalIndex = kInvalidIndex;
    DropRates rates, magicRates, sourceRates;
    std::uint16_t magicPetal = kInvalidIndex, sourcePetal = kInvalidIndex;
    int orbTier = kRarityCount;
};

/// The staged content directory.
///
/// Nothing a panel is handed carries the client's `--data` path, and
/// mob_drops.json is staged beside the font, so the directory the fonts were
/// initialised from is the one handle the UI layer has on it. A client without
/// the file finds no table and the tooltip degrades to its text rows rather
/// than failing.
std::string dataDirectory() {
    const std::string& dir = Fonts::dataDirectory();
    return dir.empty() ? std::string(".") : dir;
}

// ---------------------------------------------------------------------------
// Authored mob order and stats
// ---------------------------------------------------------------------------

/// The two things the ContentRegistry deliberately drops on the floor.
///
/// `order` is the bestiary's row order. ContentRegistry sorts its keys so an
/// index means the same thing on both ends of the wire (config.cpp
/// usableKeys), but the browser walks `Object.keys(MOB_CONFIG)` -- mobs.json's
/// own declaration order -- so the rows have to be recovered from the file.
/// Never resort the registry to fix this: those indices cross the wire.
///
/// `speed` is the authored figure, sign included. The loader keeps only the
/// magnitude because a negative speed is a direction the flee behaviour
/// already owns (moth ships -0.48), but the tooltip prints mobs.json verbatim.
struct MobRows {
    std::vector<std::uint16_t> order;
    std::vector<double> speed;
};

const MobRows& mobRows() {
    static const MobRows rows = [] {
        MobRows out;
        out.speed.reserve(content().mobCount());
        for (std::size_t i = 0; i < content().mobCount(); ++i) {
            out.speed.push_back(content().mob(static_cast<std::uint16_t>(i)).speed);
        }

        Json root;
        std::string error;
        // Json::keys() preserves insertion order -- that is how loadDropTables
        // reads the sibling file.
        if (Json::parseFile(dataDirectory() + "/mobs.json", root, error) && root.isObject()) {
            for (const std::string& mobId : root.keys()) {
                const std::uint16_t index = content().mobIndex(mobId);
                if (index >= content().mobCount()) continue;
                out.order.push_back(index);
                const Json& speed = root[mobId]["speed"];
                if (speed.isNumber()) out.speed[index] = speed.asDouble(out.speed[index]);
            }
        }
        // A partial read would silently hide mobs; fall back to the whole
        // registry rather than to a truncated bestiary.
        if (out.order.size() != content().mobCount()) {
            out.order.clear();
            for (std::size_t i = 0; i < content().mobCount(); ++i) {
                out.order.push_back(static_cast<std::uint16_t>(i));
            }
        }
        // The jungle body is authored near the end of the data file. Keep
        // it next to its head so players can actually find the chain's body.
        const auto head = content().mobIndex("jungle_centipede");
        const auto body = content().mobIndex("jungle_centipede_body");
        if (head != kInvalidIndex && body != kInvalidIndex) {
            const auto bodyRow = std::find(out.order.begin(), out.order.end(), body);
            if (bodyRow != out.order.end()) out.order.erase(bodyRow);
            const auto headRow = std::find(out.order.begin(), out.order.end(), head);
            if (headRow != out.order.end()) out.order.insert(std::next(headRow), body);
        }
        return out;
    }();
    return rows;
}

std::vector<std::vector<DropDef>> loadDropTables() {
    std::vector<std::vector<DropDef>> byMob(content().mobCount());
    Json root;
    std::string error;
    if (!Json::parseFile(dataDirectory() + "/mob_drops.json", root, error)) return byMob;
    if (!root.isObject()) return byMob;

    for (const std::string& mobId : root.keys()) {
        const std::uint16_t index = content().mobIndex(mobId);
        if (index >= byMob.size()) continue;
        const Json& drops = root[mobId]["drops"];
        if (!drops.isArray()) continue;
        for (const Json& entry : drops.items()) {
            DropDef def;
            def.type = entry["type"].asString("petal");
            def.itemType = entry["itemType"].asString();
            if (def.itemType.empty()) continue;
            // As the server reads it (server/systems/loot.cpp): mobs drop no
            // consumables, and every other row is a petal.
            if (def.type == "consumable") continue;
            def.rarity = parseRarity(entry["rarity"].asString("common"));
            def.probability = entry["probability"].asDouble(0.0);
            def.maxQuantity = entry["maxQuantity"].asInt(1);
            def.petalIndex = content().petalIndex(def.itemType);
            if(entry.contains("rarityChances")&&!parseDropRates(entry["rarityChances"],def.rates))continue;
            def.sourcePetal = def.petalIndex;
            def.sourceRates = def.rates;
            def.magicPetal = entry.contains("magicItemType")
                ? content().petalIndex(entry["magicItemType"].asString()) : content().magicFormOf(def.petalIndex);
            if(entry.contains("magicRarityChances") && !parseDropRates(entry["magicRarityChances"],def.magicRates))continue;
            byMob[index].push_back(std::move(def));
        }
    }

    // The guaranteed common egg is runtime content, generated per mob rather
    // than authored, so mob_drops.json does not hold it -- see
    // DropTables::resolve, which builds the same row on the server. It has to
    // be here too: above unusual a row's probability is its WEIGHT in the
    // draw for which item the kill is graded on, and leaving out the heaviest
    // row of all would overstate every other row on the card.
    for (std::size_t i = 0; i < byMob.size(); ++i) {
        const MobConfig& mob = content().mob(static_cast<std::uint16_t>(i));
        if(root[mob.id].contains("autoEggDrops")&&!root[mob.id]["autoEggDrops"].asBool(true))continue;
        if (mob.noEggDrop ||
            (mob.id.size() >= 4 && mob.id.compare(mob.id.size() - 4, 4, "_pet") == 0)) continue;
        const std::string eggId = mob.id + "_egg";
        const std::uint16_t egg = content().petalIndex(eggId);
        if (egg == kInvalidIndex) continue;
        std::vector<DropDef>& rows = byMob[i];
        auto existing = std::find_if(rows.begin(), rows.end(), [&](const DropDef& row) {
            return row.petalIndex == egg && row.rarity == Rarity::Common;
        });
        if (existing != rows.end()) {
            existing->probability = 1.0;
            continue;
        }
        DropDef def;
        def.type = "petal";
        def.itemType = eggId;
        def.rarity = Rarity::Common;
        def.probability = 1.0;
        def.petalIndex = egg;
        rows.insert(rows.begin(), std::move(def));
    }
    return byMob;
}

/// Parsed once, on the first tooltip. Content is immutable after load, so the
/// resolved indices cannot go stale.
const std::vector<DropDef>& mobDropTable(std::uint16_t mobIndex, int orbTier) {
    static const auto ordinary = loadDropTables();
    static std::map<int,std::vector<std::vector<DropDef>>> converted;
    static const std::vector<DropDef> none;
    if(mobIndex>=ordinary.size())return none;
    if(orbTier<0 || orbTier>=kRarityCount)return ordinary[mobIndex];
    auto found=converted.find(orbTier);
    if(found==converted.end()){
        auto tables=ordinary;
        for(auto& table:tables)for(auto& row:table){
            const auto magic=row.magicPetal;
            if(magic==kInvalidIndex || orbTier<rarityIndex(content().petal(magic).minRarity))continue;
            row.petalIndex=magic;row.itemType=content().petal(magic).id;row.orbTier=orbTier;
            if(!row.magicRates.empty())row.rates=row.magicRates;
        }
        found=converted.emplace(orbTier,std::move(tables)).first;
    }
    return found->second[mobIndex];
}

/// Crafting success at a tier, as a PERCENTAGE. The shared
/// `craftSuccessChance` is the same ladder expressed as a fraction; the drop
/// arithmetic below mixes it with literal 100s and needs this scale.
double craftPercent(int tier) { return 64.0 / std::pow(2.0, tier); }

/// The tier's column in the drop table, or -1 for a rarity items never take.
int dropTier(Rarity r) {
    const int i = rarityIndex(r);
    return i < kDropTiers ? i : -1;
}

double upgradePercent(Rarity r) {
    const int i = dropTier(r);
    return (i < 0 || i >= kDropTiers - 1) ? 0.0 : craftPercent(i) / 3.0;
}

double downgradePercent(Rarity r) {
    const int i = dropTier(r);
    return i <= 0 ? 0.0 : 100.0 / (1.0 + craftPercent(i - 1));
}

Rarity tierAbove(Rarity r) {
    const int i = dropTier(r);
    return (i >= 0 && i < kDropTiers - 1) ? static_cast<Rarity>(i + 1) : r;
}

Rarity tierBelow(Rarity r) {
    const int i = dropTier(r);
    return i > 0 ? static_cast<Rarity>(i - 1) : r;
}

/// One (item, rarity) square of the table.
struct DropCell {
    /// The entry whose multiplier the square shows. Later branches landing on
    /// the same square only add their probability, exactly as the reference's
    /// object spread keeps the first entry's fields.
    const DropDef* drop = nullptr;
    double probability = 0;   ///< percent, 0..100
};

struct DropRow {
    const DropDef* meta = nullptr;   ///< row identity: (type, itemType)
    std::array<DropCell, kDropColumns> cells{};
};

// The personal floor is conditional on the whole kill, never a per-row bonus.
std::string wildBossFloorNote(Rarity rarity) {
    if (rarity == Rarity::Ascendant)
        return trEnZh("Eligible wild kills with no Eternal or better drop grant one Eternal if the pool allows.",
                      "常规野外达标且未掉永恒或以上时，若奖池支持，补 1 件永恒。");
    if (rarity == Rarity::Apex)
        return trEnZh("Eligible wild kills with no Super or better drop grant one Super if the pool allows.",
                      "常规野外达标且未掉超级或以上时，若奖池支持，补 1 件超级。");
    return {};
}

/// Mirrors the server drop pipeline so the tooltip shows real rates.
///
/// A common mob rolls each authored row on its own at the listed probability;
/// an unusual one hands out its whole table. Both keep the row's authored
/// rarity and branch into the upgrade/downgrade split. Every mob above that
/// also drops one of EVERY item it has -- two authored lines naming the same
/// item merge first, as the server merges them -- but only ONE of those rows
/// is the kill's graded drop, drawn weighted by probability and landing a
/// tier below the mob 90% of the time. The rest are chaff, flat at two tiers
/// down. Every graded outcome is then clamped up to the mob's rarity floor;
/// chaff is not, which is what keeps it chaff.
std::vector<DropRow> computeMobDrops(std::uint16_t mobIndex, Rarity mobRarity,
                                     std::array<bool, kDropColumns>& usedTiers, int orbTier = kRarityCount) {
    std::vector<DropRow> rows;
    const std::vector<DropDef>& table = mobDropTable(mobIndex,orbTier);
    const Rarity rewardRarity = personalBossRewardRarity(mobRarity);
    if (mobRarity == Rarity::Ascendant) mobRarity = Rarity::Apex;
    if (table.empty()) return rows;

    const int tier = rarityIndex(mobRarity);
    const double upgradeMultiplier = dropUpgradeMultiplier(mobRarity);
    // Server-side floor on the graded drop: a rare mob never grades below one
    // tier under it, an epic or better below two. Chaff passes floorTier 0 --
    // it is the one thing the floor must not lift.
    const int minTier = tier >= 3 ? tier - 2 : (tier == 2 ? 1 : 0);

    bool hyperEternalCell=false;
    const auto push = [&](const DropDef& authored, Rarity rarity, double probability,
                          int floorTier = 0) {
        if (probability <= 0) return;
        const bool personalDrop = rarity == Rarity::Ascendant || rarity == Rarity::PermanentHyper;
        if (!personalDrop) rarity = payoutDropRarity(rarity, mobRarity);
        if (mobRarity == Rarity::Apex && rarity == Rarity::Unique && !hyperEternalCell) return;
        int column = dropTier(rarity);
        if (rarity == Rarity::PermanentHyper) column = kDropTiers;
        if (rarity == Rarity::Ascendant) column = kDropTiers + 1;
        if (column < 0) return;
        if (column < floorTier) column = floorTier;
        const DropDef* displayed = &authored;
        if (!personalDrop && authored.orbTier < kRarityCount && authored.petalIndex != kInvalidIndex) {
            const auto& magic = content().petal(authored.petalIndex);
            if (!magic.magicDropSource.empty() && column < rarityIndex(magic.minRarity)) {
                const auto& ordinary = mobDropTable(mobIndex,kRarityCount);
                const auto row = std::find_if(ordinary.begin(),ordinary.end(),[&](const DropDef& d) {
                    return d.petalIndex == authored.sourcePetal;
                });
                if (row != ordinary.end()) displayed = &*row;
            }
        }
        const DropDef& drop = *displayed;
        if (!personalDrop && drop.orbTier < kRarityCount)
            column = std::max(rarityIndex(content().petal(drop.petalIndex).minRarity),
                              std::min(column, drop.orbTier));
        // Below the petal's lowest tier the server drops nothing at all
        // (petalComesAt), so there is no chance to quote.
        if (drop.petalIndex != kInvalidIndex &&
            !petalComesAt(content().petal(drop.petalIndex), dropColumnRarity(column))) {
            return;
        }

        DropRow* row = nullptr;
        for (DropRow& candidate : rows) {
            if (candidate.meta->type == drop.type && candidate.meta->itemType == drop.itemType) {
                row = &candidate;
                break;
            }
        }
        if (row == nullptr) {
            rows.emplace_back();
            rows.back().meta = &drop;
            row = &rows.back();
        }
        DropCell& cell = row->cells[static_cast<std::size_t>(column)];
        if (cell.drop == nullptr) cell.drop = &drop;
        cell.probability += probability;
        usedTiers[static_cast<std::size_t>(column)] = true;
    };

    if (rewardRarity != Rarity::Common) {
        // The special roll picks one row, independent of all ordinary trials.
        const auto& authored = mobDropTable(mobIndex, kRarityCount);
        const auto inPool = [rewardRarity](const DropDef& drop) {
            return drop.itemType == "random" ||
                   (drop.petalIndex < content().petalCount() &&
                    allowsAuthoredApexReward(content().petal(drop.petalIndex)) &&
                    petalComesAt(content().petal(drop.petalIndex), rewardRarity));
        };
        const auto poolSize = std::count_if(authored.begin(), authored.end(), inPool);
        if (poolSize > 0 && authored.size() == table.size()) {
            for (std::size_t i = 0; i < authored.size(); ++i) {
                if (inPool(authored[i]))
                    push(table[i], rewardRarity, 100.0 * kApexPetalDropChance / poolSize);
            }
        }
    }

    if(mobRarity==Rarity::Apex){
        std::vector<const DropDef*> pool;
        const auto original=[](const DropDef& d){return d.sourcePetal!=kInvalidIndex?d.sourcePetal:d.petalIndex;};
        for(const auto& drop:table)if(original(drop)!=kInvalidIndex&&petalComesAt(content().petal(original(drop)),Rarity::Unique)&&
            std::none_of(pool.begin(),pool.end(),[&](const DropDef* other){return original(*other)==original(drop);} ))pool.push_back(&drop);
        hyperEternalCell=true;
        std::vector<HyperEternalDropWeight> weights;
        for (const auto* drop : pool) {
            weights.push_back(hyperEternalDropWeight(drop->sourceRates, content().petal(original(*drop)).minRarity));
        }
        const auto budget = rewardRarity == Rarity::Ascendant ? kAscendantEternalDropBudget : kHyperEternalDropBudget;
        const auto chances = hyperEternalChances(weights, budget / baseLootTrialsForRarity(mobRarity));
        for(std::size_t i=0;i<pool.size();++i)push(*pool[i],Rarity::Unique,100.0*chances[i]);
        hyperEternalCell=false;
    }
    // Exact reference tables are per independent trial, without the legacy
    // featured/chaff pipeline. Both payout and tooltip use this shared CDF.
    if(std::any_of(table.begin(),table.end(),[](const DropDef& d){return !d.rates.empty();})){
        for(const auto& drop:table)for(const auto& rate:ratesFor(drop.rates,mobRarity))
            push(drop,rate.rarity,rate.probability*100.0);
        return rows;
    }

    // An apex kill drops TEN of every row (LootSystem's `copies`): one base
    // rarity per row, then each copy rolls its own upgrade/downgrade. So a
    // graded square is the chance at least one of the ten lands on it -- at
    // one copy, just the branch's own chance, as every other tier shows.
    // Chaff needs nothing: its ten copies are all the same flat tier.
    const int copies = mobRarity == Rarity::Apex ? 10 : 1;

    // One graded drop: the mutually exclusive upgrade/downgrade split around
    // its base, every branch held up to the mob's floor. Branches the floor
    // lifts onto one square are one outcome for a copy, so they are summed
    // before the copies are.
    const auto outcomes = [&](Rarity base, double baseProb, const DropDef& drop) {
        const double up = std::min(100.0, upgradePercent(base) * upgradeMultiplier);
        // The server only rolls the downgrade when the upgrade missed.
        const double down = downgradePercent(base) * (100.0 - up) / 100.0;
        const double same = std::max(0.0, 100.0 - up - down);
        std::array<double, kDropTiers> perCopy{};
        const auto land = [&](Rarity rarity, double percent) {
            const int column = dropTier(rarity);
            if (column >= 0) perCopy[static_cast<std::size_t>(std::max(column, minTier))] += percent;
        };
        land(tierBelow(base), down);
        land(base, same);
        land(tierAbove(base), up);
        for (int column = 0; column < kDropTiers; ++column) {
            const double chance = std::min(1.0, perCopy[static_cast<std::size_t>(column)] / 100.0);
            if (chance <= 0) continue;
            push(drop, static_cast<Rarity>(column),
                 baseProb * 100.0 * (1.0 - std::pow(1.0 - chance, copies)));
        }
    };

    if (tier == rarityIndex(Rarity::Common)) {
        for (const DropDef& drop : table) outcomes(drop.rarity, drop.probability, drop);
        return rows;
    }

    // Rows naming one item are one drop, weighted by the chance that either
    // authored line would have fired.
    std::vector<std::pair<const DropDef*, double>> merged;
    for (const DropDef& drop : table) {
        const double probability = clamp(drop.probability, 0.0, 1.0);
        auto found = std::find_if(merged.begin(), merged.end(), [&](const auto& row) {
            return row.first->type == drop.type && row.first->itemType == drop.itemType;
        });
        if (found == merged.end()) {
            merged.emplace_back(&drop, probability);
        } else {
            found->second = 1.0 - (1.0 - found->second) * (1.0 - probability);
        }
    }

    // An unusual mob grades every row it hands out, so there is no draw and
    // no chaff -- the whole table pays out at its authored rarity.
    if (tier == rarityIndex(Rarity::Uncommon)) {
        for (const auto& [drop, probability] : merged) outcomes(drop->rarity, 1.0, *drop);
        return rows;
    }

    double totalWeight = 0;
    for (const auto& [drop, probability] : merged) totalWeight += probability;

    // Stepped by INDEX rather than through tierBelow() twice, which cannot
    // walk down from a tier the drop grid has no column for -- apex.
    const Rarity chaff = clampRarity(std::max(0, tier - 2));
    for (const auto& [drop, probability] : merged) {
        // The chance this is the row the kill is graded on.
        const double share = totalWeight > 0 ? probability / totalWeight : 0.0;
        const Rarity lower = clampRarity(std::min(tier - 1, kDropTiers - 1));
        outcomes(lower, share * 0.9, *drop);
        outcomes(drop->rarity, share * 0.1, *drop);
        // Every kill this row is NOT the graded drop, it still drops -- as
        // chaff, which the floor above deliberately does not reach.
        push(*drop, chaff, (1.0 - share) * 100.0);
    }
    return rows;
}

// ---------------------------------------------------------------------------
// Chrome
// ---------------------------------------------------------------------------

/// The gallery's own scrollbar: a bare thumb in the card's own frame colour,
/// with NO groove behind it. The reference draws only the thumb, so an
/// unscrolled panel shows one short bar in the top corner rather than a track
/// running the height of the card.
void galleryScrollbar(Canvas& canvas, Rect track, double contentHeight, double scroll,
                      double maxScroll) {
    const double thumbHeight = std::max(20.0, track.h * (track.h / contentHeight));
    const double thumbY = track.y + (scroll / maxScroll) * (track.h - thumbHeight);
    setFill(canvas, kGallerySkin.accent);
    canvas.beginPath();
    canvas.roundRect(static_cast<float>(track.x), static_cast<float>(thumbY),
                     static_cast<float>(track.w), static_cast<float>(thumbHeight), 4.0f);
    canvas.fill();
}

void drawDropCard(Canvas& canvas, const SpriteCache& sprites, double cellX, double rowY,
                  Rarity rarity, const DropCell& cell, double timeSeconds) {
    const double cardX = cellX + (kDropCellW - kCardSize) * 0.5;

    // Named, as gardn names every drop in its gallery: the tile lifts its
    // icon to make room for the name whether or not one is drawn, so a
    // nameless card reads as one with its label missing.
    ItemTile tile;
    tile.petalIndex = cell.drop->petalIndex;
    tile.rarity = rarity;
    if (rarity != Rarity::Ascendant && rarity != Rarity::PermanentHyper && cell.drop->maxQuantity > 1)
        tile.badge = "x" + std::to_string(cell.drop->maxQuantity);
    tile.timeSeconds = timeSeconds;
    drawItemTile(canvas, sprites, {cardX, rowY, kCardSize, kCardSize}, tile);

    if (cell.drop->itemType == "random" && cell.drop->petalIndex == kInvalidIndex) {
        auto mark = galleryStyle(20.0, kPaper);
        mark.align = Align::Centre;
        mark.baseline = Baseline::Middle;
        const double centre = cardX + kCardSize * 0.5;
        text(canvas, "?", centre, rowY + kCardSize * 0.40, mark);
        auto name = galleryStyle(9.0, kPaper);
        name.align = Align::Centre;
        name.baseline = Baseline::Middle;
        text(canvas, trEnZh("Random", "随机花瓣"), centre, rowY + kCardSize * 0.78, name);
    }

    // Aggregated branches can push the expected count past one drop per kill;
    // the display caps at 100% rather than printing a number no roll can mean.
    const std::string label = cell.probability < 0.01
                                  ? std::string("<0.01%")
                                  : fixedDecimals(std::min(100.0, cell.probability), 2) + "%";
    TextStyle probability = galleryStyle(10.0, kPaper);
    probability.align = Align::Centre;
    probability.baseline = Baseline::Top;
    text(canvas, label, cellX + kDropCellW * 0.5, rowY + kCardSize + 4.0, probability);
}

/// Scrollbar drag state.
///
/// It belongs on GalleryPanel, but menus.h declares that class and is not this
/// change's to edit. There is exactly one gallery panel in the process, so a
/// file-local record behaves identically until the fields can move onto it.
struct ScrollDrag {
    bool active = false;
    double startY = 0;
    double startOffset = 0;
};

ScrollDrag& scrollDrag() {
    static ScrollDrag drag;
    return drag;
}

} // namespace

std::vector<std::uint16_t> mapMobIndices(const MapData& map) {
    std::vector<bool> seen(content().mobCount(), false);
    std::vector<std::uint16_t> mobs;
    const auto addMob = [&](std::uint16_t mob) {
        if (mob >= seen.size() || seen[mob]) return;
        seen[mob] = true;
        mobs.push_back(mob);
    };
    const auto addGroup = [&](std::uint16_t group) {
        if (group == kInvalidIndex) return;
        for (const auto& member : content().mobGroup(group).members)
            if (member.weight > 0.0) addMob(member.mob);
    };
    bool useDefault = false;
    for (const auto& element : map.elements()) {
        if (!element.isSpawnBand() && !element.isMobRegion()) continue;
        if (element.isSpawnBand() && element.mobDistribution.empty()) useDefault = true;
        for (const auto& row : element.mobDistribution) {
            if (!(row.weight > 0.0)) continue;
            const auto group = content().mobGroupIndex(row.name);
            if (group != kInvalidIndex) addGroup(group);
            else addMob(content().mobIndex(row.name));
        }
    }
    if (useDefault) addGroup(content().mobGroupIndex(map.defaultMobGroup()));

    for (std::size_t i = 0; i < mobs.size(); ++i) {
        const auto& config = content().mob(mobs[i]);
        if (config.segmentCount > 0) addMob(config.segmentBodyIndex);
        for (const auto child : config.initialSpawns) addMob(child);
        for (const auto& wave : config.spawnWaves)
            for (const auto child : wave) addMob(child);
        for (const auto& rung : config.hurtSpawn)
            if (rung.count > 0) addMob(rung.mobIndex);
        if (config.periodicSpawn.present) addMob(config.periodicSpawn.mobIndex);
        const auto& brood = config.deathSpawn;
        if (brood.present && brood.chance > 0.0 && brood.count > 0) addMob(brood.mobIndex);
        for (const auto& rung : brood.byRarity)
            if (rung.count > 0) addMob(rung.mobIndex);
    }
    return mobs;
}

void GalleryPanel::buildBiomeRows(const WorldMaps& maps, bool byMap) {
    biomeRows_.clear();
    rowsByMap_ = byMap;
    std::vector<bool> assigned(content().mobCount(), false);
    for (const auto& map : maps.maps()) {
        // Runtime copies and prestige variants share the same authored map.
        if (map.id() != map.templateId()) continue;
        // These standalone modes borrow Garden terrain and have their own spawn pools.
        const auto& id = map.templateId();
        const bool separateMode = id == "swarm" || id == "super" || id == "dps_test";
        const auto& groupId = byMap || separateMode ? id : map.biome();
        auto group = std::find_if(biomeRows_.begin(), biomeRows_.end(),
            [&](const BiomeRows& row) { return row.id == groupId; });
        if (group == biomeRows_.end()) {
            biomeRows_.push_back({groupId, map.displayName(), {}});
            group = std::prev(biomeRows_.end());
        }
        const auto add = [&](std::uint16_t mob) {
            if (mob >= assigned.size()) return;
            assigned[mob] = true;
            if (std::find(group->mobs.begin(), group->mobs.end(), mob) == group->mobs.end())
                group->mobs.push_back(mob);
        };
        for (const auto mob : mapMobIndices(map)) add(mob);
        for (const auto& element : map.elements())
            if (element.kind == MapElementKind::Npc) add(content().mobIndex(element.npcId));
    }

    std::vector<std::size_t> rank(content().mobCount());
    const auto& order = mobRows().order;
    for (std::size_t i = 0; i < order.size(); ++i) rank[order[i]] = i;
    for (auto& group : biomeRows_)
        std::sort(group.mobs.begin(), group.mobs.end(), [&](auto a, auto b) { return rank[a] < rank[b]; });

    // Event and instance-only mobs may have no authored spawn band.
    BiomeRows other;
    for (const auto mob : order)
        if (!assigned[mob]) other.mobs.push_back(mob);
    if (!other.mobs.empty()) biomeRows_.push_back(std::move(other));
}

int galleryOrbTier(const Profile& profile) {
    if (profile.magicDropConversionOff) return kRarityCount;
    const auto legacy=content().petalIndex("magic_orb");
    const auto orb=legacy!=kInvalidIndex?legacy:content().petalIndex("mana_orb");
    int best=kRarityCount;
    for(int i=0;i<kLoadoutActiveSlots;++i){
        const auto item=profile.equipped(content(),i);
        if(item.empty()||item.configIndex!=orb)continue;
        const int tier=rarityIndex(item.rarity);
        if(best==kRarityCount||tier>best)best=tier;
    }
    return best;
}
std::vector<GalleryDropPreview> galleryDropPreview(std::uint16_t mob,Rarity rarity,int orbTier){
    std::array<bool, kDropColumns> used{};std::vector<GalleryDropPreview> out;
    for(const auto& row:computeMobDrops(mob,rarity,used,orbTier))
        for(int tier=0;tier<kDropColumns;++tier)if(row.cells[tier].drop)
            out.push_back({row.cells[tier].drop->petalIndex,dropColumnRarity(tier),row.cells[tier].probability});
    return out;
}

static std::uint16_t directDropSearchTiers(const MobConfig& mob, const std::uint16_t* dropTiers,
                                           const std::vector<std::uint16_t>& matches) {
    if (mob.id == "garbage") return 0;
    std::uint16_t tiers = 0;
    for (const auto petal : matches) tiers |= dropTiers[petal];
    return tiers;
}

void GalleryPanel::buildDropIndex(int orbTier) {
    indexedOrbTier_ = orbTier;
    const std::size_t petalCount = content().petalCount();
    dropIndex_.assign(content().mobCount() * petalCount, 0);
    static_assert(kTierColumns <= 16);
    for (std::uint16_t mob = 0; mob < content().mobCount(); ++mob) {
        for (int tier = 0; tier < kTierColumns; ++tier) {
            const Rarity rarity = tier == kLadderRarityCount ? Rarity::Ascendant : clampRarity(tier);
            const auto bit = static_cast<std::uint16_t>(1u << tier);
            const auto include = [&](std::uint16_t petal) {
                if (petal < petalCount) dropIndex_[mob * petalCount + petal] |= bit;
            };
            if (content().mob(mob).id == "garbage") {
                // Bags use their visible contents on the server, not the authored mob table.
                for (const auto petal : garbageEligiblePetals(content(), rarity)) include(petal);
            } else {
                for (const auto& drop : galleryDropPreview(mob, rarity, orbTier)) include(drop.petalIndex);
            }
        }
    }
}

double GalleryPanel::preferredWidth() { return kCardWidth; }

double GalleryPanel::preferredHeight() { return kCardHeight; }

void GalleryPanel::reset() {
    // Keep the current view and scroll position, but release the keyboard.
    dropSearchField_.blur();
}

static void prioritizeExactPreviewMatches(std::vector<std::uint16_t>& matches, const std::string& query) {
    if (query.empty()) return;
    std::stable_partition(matches.begin(), matches.end(), [&](std::uint16_t i) {
        const auto& petal = content().petal(i);
        return lowerCase(petal.id) == query || lowerCase(petal.name) == query ||
               std::string_view(petalNameZh(petal.id)) == query ||
               lowerCase(petalNameTr(petal.id, petal.name.c_str())) == query;
    });
}

void GalleryPanel::renderPetalPreview(MenuContext& ctx, const std::vector<std::uint16_t>& matches) {
    auto& canvas = ctx.canvas;
    const Rect panel = ctx.bounds;
    const Vec2 mouse = ctx.mouse();
    const double width = std::max(0.0, panel.w - 2.0 * kPad);
    const Rect petalRow{panel.x + kPad, panel.y + kControlsTop, width, kControlsHeight};
    auto labelStyle = galleryStyle(14.0, kPaper);
    labelStyle.align = Align::Centre;
    labelStyle.baseline = Baseline::Middle;
    if (matches.empty()) {
        previewPetal_ = 0;
        text(canvas, trEnZh("No matching petals", "没有匹配的花瓣"),
             petalRow.x + petalRow.w * 0.5, petalRow.y + petalRow.h * 0.5, labelStyle);
        return;
    }

    const auto arrows = [&](Rect row, std::size_t index, std::size_t count) {
        constexpr double arrowWidth = 38.0;
        const Rect prev{row.x, row.y, arrowWidth, row.h};
        const Rect next{row.right() - arrowWidth, row.y, arrowWidth, row.h};
        if (ctx.pressed()) {
            if (index > 0 && prev.contains(mouse)) --index;
            else if (index + 1 < count && next.contains(mouse)) ++index;
        }
        const auto draw = [&](Rect rect, bool enabled, const char* label) {
            drawSlotButton(canvas, rect, label,
                           enabled ? std::optional<std::uint32_t>(kGallerySkin.accent) : std::nullopt,
                           enabled && rect.contains(mouse));
        };
        draw(prev, index > 0, "<");
        draw(next, index + 1 < count, ">");
        return index;
    };

    const auto oldPetal = std::min(previewPetal_, matches.size() - 1);
    previewPetal_ = arrows(petalRow, oldPetal, matches.size());
    const Rect rarityRow{petalRow.x, panel.y + kContentTop, width, kControlsHeight};
    double detailTop = rarityRow.bottom() + kControlsGap;
    bool resultsOwnPointer = false;
    if (matches.size() > 1 && !trimmed(dropSearch_).empty() && width > kListScrollbarGutter) {
        constexpr double rowHeight = 27.0;
        constexpr double rowGap = 4.0;
        const int columns = std::clamp(static_cast<int>((width - kListScrollbarGutter) / 125.0), 1, 3);
        const std::size_t rows = (matches.size() + columns - 1) / columns;
        const double contentHeight = rows * rowHeight - rowGap;
        const double available = std::max(0.0, panel.bottom() - kPad - detailTop);
        const double resultsHeight = std::min({contentHeight, 3.0 * rowHeight - rowGap, available * 0.35});
        if (resultsHeight >= rowHeight - rowGap) {
            const Rect results{petalRow.x, detailTop, width, resultsHeight};
            auto& scroll = previewMatchesScroll_;
            scroll.viewHeight = results.h;
            scroll.contentHeight = contentHeight;
            if (results.contains(mouse)) scroll.offset -= ctx.wheel() * rowHeight;
            resultsOwnPointer = updateListScroll(ctx.window, results, scroll);
            const Rect list = listScrollContent(results, scroll);
            const double columnWidth = list.w / columns;
            auto resultStyle = labelStyle;
            resultStyle.size = 12.0;
            canvas.save();
            canvas.beginPath();
            canvas.rect(list.x, list.y, list.w, list.h);
            canvas.clip();
            for (std::size_t i = 0; i < matches.size(); ++i) {
                const double x = list.x + (i % columns) * columnWidth;
                const double y = list.y + (i / columns) * rowHeight - scroll.offset;
                const Rect choice{x, y, columnWidth - rowGap, rowHeight - rowGap};
                if (choice.bottom() <= list.y || choice.y >= list.bottom()) continue;
                const bool hovered = list.contains(mouse) && choice.contains(mouse);
                if (hovered && !resultsOwnPointer && ctx.released()) previewPetal_ = i;
                const auto& config = content().petal(matches[i]);
                const auto name = ellipsize(petalNameTr(config.id, config.name.c_str()),
                                           resultStyle.size, choice.w - 10.0);
                drawSlotButton(canvas, choice, "",
                               i == previewPetal_ ? std::optional{kGallerySkin.accent} : std::nullopt, hovered);
                text(canvas, name, choice.x + choice.w * 0.5, choice.y + choice.h * 0.5, resultStyle);
            }
            canvas.restore();
            drawListScrollbar(canvas, results, scroll, kGallerySkin.accent);
            detailTop = results.bottom() + kControlsGap;
        }
    }
    const auto petal = matches[previewPetal_];
    const auto& config = content().petal(petal);
    const std::string petalLabel = petalNameTr(config.id, config.name.c_str());
    text(canvas, ellipsize(petalLabel, labelStyle.size, std::max(0.0, width - 86.0)),
         petalRow.x + petalRow.w * 0.5, petalRow.y + petalRow.h * 0.5, labelStyle);

    std::vector<Rarity> choices;
    choices.reserve(kLadderRarityCount + 3);
    for (int i = 0; i < kLadderRarityCount; ++i) {
        const auto tier = clampRarity(i);
        if (petalComesAt(config, tier)) choices.push_back(tier);
    }
    for (const auto tier : {Rarity::PermanentHyper, Rarity::Ascendant}) {
        if (petalComesAt(config, tier) || (tier == Rarity::Ascendant && config.id == "mjolnir"))
            choices.push_back(tier);
    }
    if (galleryUniqueAvailable(petal)) choices.push_back(Rarity::Zenith);
    if (choices.empty()) return;
    const auto current = std::find(choices.begin(), choices.end(), previewRarity_);
    const auto tierIndex = current == choices.end() ? 0u
        : static_cast<std::size_t>(current - choices.begin());
    const auto chosen = choices[arrows(rarityRow, tierIndex, choices.size())];
    auto rarityStyle = labelStyle;
    rarityStyle.fill = rarityColor(chosen);
    text(canvas, rarityTr(chosen), rarityRow.x + rarityRow.w * 0.5,
         rarityRow.y + rarityRow.h * 0.5, rarityStyle);
    if (oldPetal != previewPetal_ || previewRarity_ != chosen) previewScroll_ = {};
    previewRarity_ = chosen;

    const Rect view{rarityRow.x, detailTop, width, std::max(0.0, panel.bottom() - kPad - detailTop)};
    if (view.w <= kListScrollbarGutter || view.h <= 0.0) return;
    auto lines = petalTooltipLines(petal, chosen, {}, 1.0);
    appendDnaLuckTooltip(lines, petal, ctx.net);
    TooltipLine scope{trEnZh("Base stats · no gear or talents", "基础属性（无装备和天赋加成）"), 12.0};
    scope.maxWidth = 245.0;
    lines.insert(lines.begin() + std::min<std::size_t>(2, lines.size()), std::move(scope));
    const Vec2 size = measureTooltip(lines);
    const double scale = std::min(1.0, (view.w - kListScrollbarGutter) / size.x);
    const double cardSide = std::min(48.0, view.w - kListScrollbarGutter);
    const double cardHeight = cardSide + 2.0 * kControlsGap;
    previewScroll_.viewHeight = view.h;
    previewScroll_.contentHeight = cardHeight + size.y * scale;
    if (view.contains(mouse)) previewScroll_.offset -= ctx.wheel() * 100.0;
    ctx.scrollbarOwnsPointer = updateListScroll(ctx.window, view, previewScroll_) || resultsOwnPointer;
    const Rect detail = listScrollContent(view, previewScroll_);
    canvas.save();
    canvas.beginPath();
    canvas.rect(detail.x, detail.y, detail.w, detail.h);
    canvas.clip();
    const double top = detail.y - previewScroll_.offset;
    ItemTile tile;
    tile.petalIndex = petal;
    tile.rarity = chosen;
    tile.showName = false;
    tile.timeSeconds = ctx.timeSeconds;
    drawItemTile(canvas, ctx.sprites,
                 {detail.x + (detail.w - cardSide) * 0.5, top + kControlsGap, cardSide, cardSide}, tile);
    canvas.translate(detail.x + (detail.w - size.x * scale) * 0.5, top + cardHeight);
    canvas.scale(scale, scale);
    paintTooltip(canvas, 0.0, 0.0, lines);
    canvas.restore();
    drawListScrollbar(canvas, view, previewScroll_, kGallerySkin.accent);
}

void GalleryPanel::selectDropSource(std::uint16_t petal) {
    const auto& config = content().petal(petal);
    dropSearch_ = petalNameTr(config.id, config.name.c_str());
    exactDropPetal_ = petal;
    dropSearchField_.blur();
    scroll_.offset = 0.0;
    garbageCatalog_ = false;
    previewMode_ = false;
}

bool GalleryPanel::render(MenuContext& ctx) {
    Canvas& canvas = ctx.canvas;
    const Profile& profile = ctx.net.profile();
    const Rect panel = ctx.bounds;
    const Vec2 mouse = ctx.mouse();
    // The reference's listeners live on the panel's own canvas, so hover,
    // wheel and press only exist while the pointer is over the card.
    const bool overPanel = panel.contains(mouse);

    // The overlay frame, not the tall list panels' 7px one: the bestiary is a
    // corner panel, and it sat in that row wearing a frame almost twice as
    // thick as settings' and changelog's either side of it.
    panelCard(canvas, panel, kGallerySkin);

    TextStyle title = galleryStyle(24.0, kPaper);
    title.align = Align::Centre;
    const auto* heading = previewMode_ ? trEnZh("Petal Preview", "花瓣预览") : menuTitle(MenuId::Gallery);
    text(canvas, heading, panel.x + panel.w * 0.5, panel.y + kPad + kTitleHeight * 0.5, title);

    const Rect closeRect = closeButtonRect(panel);
    panelClose(canvas, closeRect, closeRect.contains(mouse));

    const double searchWidth = std::max(0.0, panel.w - 2.0 * kPad);
    const double previewWidth = std::min(104.0, searchWidth * 0.35);
    const Rect searchRect{panel.x + kPad, panel.y + kSearchTop,
                          std::max(0.0, searchWidth - previewWidth - kControlsGap), kSearchHeight};
    const Rect previewButton{searchRect.right() + kControlsGap, searchRect.y, previewWidth, searchRect.h};
    if (ctx.pressed() && previewButton.contains(mouse)) {
        previewMode_ = !previewMode_;
        dropSearchField_.blur();
    }
    drawSlotButton(canvas, previewButton,
                   previewMode_ ? trEnZh("Bestiary", "怪物图鉴") : trEnZh("Preview", "花瓣预览"),
                   kGallerySkin.accent, previewButton.contains(mouse));
    const auto* placeholder = garbageCatalog_ || previewMode_
        ? trEnZh("Search petals", "查找花瓣")
        : trEnZh("Mob/drop name + mob rarity", "生物/掉落名 + 怪物品质");
    if (editSlotSearch(ctx, searchRect, dropSearch_, dropSearchField_, placeholder)) {
        exactDropPetal_.reset();
        scroll_.offset = 0.0;
        previewPetal_ = 0;
        previewScroll_ = {};
        previewMatchesScroll_ = {};
    }
    // In the bestiary, a rarity token selects the MONSTER column. Keep the
    // separate petal-preview and garbage-catalog searches unchanged.
    const auto tierQuery = !previewMode_ && !garbageCatalog_
        ? parseCraftSearch(dropSearch_) : CraftSearchQuery{trimmed(lowerCase(dropSearch_)), std::nullopt};
    const auto mobRarity = tierQuery.rarity;
    const std::string query = tierQuery.name;
    const bool searching = !query.empty();
    const int equippedOrbTier = galleryOrbTier(profile);
    const auto matchesPetal = [&](std::uint16_t i) {
        if (exactDropPetal_) return i == *exactDropPetal_;
        const auto& petal = content().petal(i);
        return !searching || lowerCase(petal.id).find(query) != std::string::npos ||
               lowerCase(petal.name).find(query) != std::string::npos ||
               std::string_view(petalNameZh(petal.id)).find(query) != std::string_view::npos ||
               std::string_view(previousPetalName(petal.id)).find(query) != std::string_view::npos ||
               lowerCase(petalSearchAliases(petal.id)).find(query) != std::string_view::npos;
    };
    std::vector<std::uint16_t> matches;
    if (searching || garbageCatalog_ || previewMode_) {
        for (std::uint16_t i = 0; i < content().petalCount(); ++i) {
            if (previewMode_ && content().petal(i).isAdminPetal) continue;
            if (matchesPetal(i)) matches.push_back(i);
        }
    }
    if (previewMode_) {
        prioritizeExactPreviewMatches(matches, query);
        renderPetalPreview(ctx, matches);
        return !(ctx.pressed() && closeRect.contains(mouse));
    }
    const WorldMaps* maps = ctx.renderer.worldMaps();
    const double controlWidth = std::min(184.0, std::max(0.0, (panel.w - 2.0 * kPad - 2.0 * kControlsGap) / 3.0));
    const Rect orderButton{panel.x + kPad, panel.y + kControlsTop, controlWidth, kControlsHeight};
    const Rect npcButton{orderButton.right() + kControlsGap, orderButton.y, controlWidth, kControlsHeight};
    const Rect bagButton{npcButton.right() + kControlsGap, orderButton.y, controlWidth, kControlsHeight};
    if (ctx.pressed() && bagButton.contains(mouse)) {
        garbageCatalog_ = !garbageCatalog_;
        exactDropPetal_.reset();
        scroll_.offset = 0.0;
    }
    // A search for a converted petal also serves as a source lookup for
    // players who do not yet have an orb of the required rarity.
    const int eternalTier = rarityIndex(Rarity::Unique);
    const bool previewEternalOrb = !profile.magicDropConversionOff && searching && !garbageCatalog_ && !matches.empty() &&
        (equippedOrbTier == kRarityCount || equippedOrbTier < eternalTier) &&
        std::all_of(matches.begin(), matches.end(), [](std::uint16_t petal) {
            return content().isMagicForm(petal);
        });
    const int orbTier = previewEternalOrb ? eternalTier : equippedOrbTier;
    if ((searching || garbageCatalog_) && indexedOrbTier_ != orbTier) buildDropIndex(orbTier);

    const bool canChangeOrder = maps && !searching && !garbageCatalog_;
    if (canChangeOrder && ctx.pressed() && orderButton.contains(mouse)) {
        groupByBiome_ = !groupByBiome_;
        scroll_.offset = 0.0;
    }
    if (!garbageCatalog_ && ctx.pressed() && npcButton.contains(mouse)) {
        hideNpcs_ = !hideNpcs_;
        scroll_.offset = 0.0;
    }
    const bool byBiome = maps && (searching || groupByBiome_);
    if (byBiome && !garbageCatalog_ && (biomeRows_.empty() || rowsByMap_ != searching))
        buildBiomeRows(*maps, searching);
    drawSlotButton(canvas, orderButton,
                   previewEternalOrb ? trEnZh("Eternal Preview", "永恒宝珠预览")
                   : searching ? trEnZh("By map", "按地图")
                                      : groupByBiome_ ? trEnZh("Default order", "恢复原顺序")
                                                      : trEnZh("Group by biome", "按群系排列"),
                   canChangeOrder ? (groupByBiome_ ? kGallerySkin.accent : kGallerySkin.fill)
                                  : std::optional<std::uint32_t>{},
                   canChangeOrder && orderButton.contains(mouse));
    drawSlotButton(canvas, npcButton, hideNpcs_ ? trEnZh("Show NPCs", "显示 NPC")
                                                : trEnZh("Hide NPCs", "隐藏 NPC"),
                   garbageCatalog_ ? std::optional<std::uint32_t>{}
                                   : (hideNpcs_ ? kGallerySkin.accent : kGallerySkin.fill),
                   !garbageCatalog_ && npcButton.contains(mouse));
    drawSlotButton(canvas, bagButton, garbageCatalog_ ? trEnZh("Back to monsters", "返回怪物")
                                                       : trEnZh("Garbage drops", "垃圾袋掉落"),
                   garbageCatalog_ ? kGallerySkin.accent : kGallerySkin.fill, bagButton.contains(mouse));

    std::vector<std::uint16_t> mobTiers(content().mobCount(), 0);
    if (searching && !garbageCatalog_) {
        const auto petalCount = content().petalCount();
        for (std::size_t mob = 0; mob < mobTiers.size(); ++mob) {
            mobTiers[mob] = directDropSearchTiers(
                content().mob(mob), dropIndex_.data() + mob * petalCount, matches);
        }
    }

    // --- layout ------------------------------------------------------------
    const double contentTop = panel.y + kContentTop;
    const Rect view{panel.x + kPad, contentTop, std::max(0.0, panel.w - kPad * 2 - kScrollbarWidth - 4.0),
                    std::max(0.0, panel.h - kContentTop - kPad)};

    const double scale = clamp(view.w / kGridWidth, 0.0, 1.0);
    const double cellSize = kCell * scale;
    const double cellStep = (kCell + kGridGap) * scale;
    const double startX = view.x + std::max(0.0, (view.w - kGridWidth * scale) * 0.5);

    struct Label {
        double y;
        const char* text;
        std::uint64_t kills=0;
        int tiers=0;
        bool heading;
    };
    std::vector<Label> labels;
    std::vector<std::uint16_t> catalogPetals;
    std::vector<Cell> cells;
    cells.reserve(content().mobCount() * kTierColumns);
    double y = kContentTop;
    const auto showMob = [&](std::uint16_t mobIndex) {
        if (mobRarity && rarityIndex(*mobRarity) >= kLadderRarityCount &&
            *mobRarity != Rarity::Ascendant) return false;
        const auto& mob = content().mob(mobIndex);
        if (hideNpcs_ && mob.npc.present) return false;
        if (!searching || mobTiers[mobIndex] != 0) return true;
        if (exactDropPetal_) return false;
        return lowerCase(mob.id).find(query) != std::string::npos ||
               lowerCase(mob.name).find(query) != std::string::npos ||
               lowerCase(mobNameZh(mob.id)).find(query) != std::string::npos ||
               lowerCase(mobNameTr(mob.id, mob.name.c_str())).find(query) != std::string::npos;
    };
    const auto leech = content().mobIndex("leech");
    const auto leechBody = content().mobIndex("leech_body");
    const auto addRow = [&](std::uint16_t mobIndex) {
        if (!showMob(mobIndex)) return;
        const auto& mob = content().mob(mobIndex);
        labels.push_back({y + kRowLabelHeight * 0.5, mobNameTr(mob.id, mob.name.c_str()), false});
        y += kRowLabelHeight;
        std::uint64_t totalKills=0;
        int discovered=0;
        for (int tier = 0; tier < kTierColumns; ++tier) {
            const Rarity rarity = tier == kLadderRarityCount ? Rarity::Ascendant : clampRarity(tier);
            if (mobRarity && rarity != *mobRarity) continue;
            Cell cell;
            cell.rect = {startX + tier * cellStep, y, cellSize, cellSize};
            cell.mobIndex = mobIndex;
            cell.rarity = rarity;
            cell.kills = profile.killCount(mobIndex, rarity);
            if (mobIndex == leechBody && leech != kInvalidIndex) {
                // Segment hits credit the whole animal. Preserve any older body tally.
                cell.kills = std::max(cell.kills, profile.killCount(leech, rarity));
            }
            totalKills+=cell.kills;
            discovered+=cell.kills>0;
            cells.push_back(cell);
        }
        labels.back().kills=totalKills;
        labels.back().tiers=discovered;
        y += cellStep;
    };
    const int catalogColumns = std::max(1, static_cast<int>(view.w / 150.0));
    if (garbageCatalog_) {
        labels.push_back({y + kGroupLabelHeight * 0.5,
                          trEnZh("Possible contents across all bag rarities", "全品质垃圾袋可能开出的花瓣"), true});
        y += kGroupLabelHeight;
        const auto garbage = content().mobIndex("garbage");
        if (garbage < content().mobCount()) {
            for (const auto petal : matches) {
                if (!dropIndex_[garbage * content().petalCount() + petal]) continue;
                catalogPetals.push_back(petal);
            }
        }
        const auto rows = (catalogPetals.size() + catalogColumns - 1) / catalogColumns;
        y += rows * kRowLabelHeight;
        if (catalogPetals.empty()) {
            labels.push_back({y + kRowLabelHeight * 0.5, trEnZh("No matching drops", "没有匹配的掉落物"), false});
            y += kRowLabelHeight;
        }
    } else if (byBiome) {
        for (const auto& group : biomeRows_) {
            if (std::none_of(group.mobs.begin(), group.mobs.end(), showMob)) continue;
            const char* name = group.id.empty() ? trEnZh("Other creatures", "其他生物")
                                                : biomeTr(group.id, group.name.c_str());
            labels.push_back({y + kGroupLabelHeight * 0.5, name, true});
            y += kGroupLabelHeight;
            for (const auto mob : group.mobs) addRow(mob);
        }
    } else {
        for (const auto mob : mobRows().order) addRow(mob);
    }
    if (searching && !garbageCatalog_ && cells.empty()) {
        labels.push_back({y + kRowLabelHeight * 0.5,
                          trEnZh("No matching mobs or drops", "没有匹配的生物或掉落物"), false});
        y += kRowLabelHeight;
    }
    // The trailing row gap counts: the reference measures from the first row's
    // top to the cursor AFTER the last row's gap, which is one gap of slack at
    // the bottom of the scroll range.
    const double contentHeight = y - kContentTop;

    scroll_.contentHeight = contentHeight;
    scroll_.viewHeight = view.h;
    const double maxScroll = scroll_.maxOffset();

    // --- input -------------------------------------------------------------
    // The close button answers the PRESS, before anything else can claim it.
    const bool closing = ctx.pressed() && closeRect.contains(mouse);

    // Narrower than the reserve the grid was centred against, and hard against
    // the right padding: the bar the reference draws is 8 wide, not 12.
    const Rect trackRect{panel.right() - kPad - kThumbWidth, view.y, kThumbWidth, view.h};
    ScrollDrag& drag = scrollDrag();
    if (!ctx.window.mouseDown(MouseButton::Left)) drag.active = false;
    if (!closing && ctx.pressed() && maxScroll > 0 && trackRect.contains(mouse)) {
        drag.active = true;
        drag.startY = mouse.y;
        drag.startOffset = scroll_.offset;
    }
    if (drag.active) {
        // Track travel maps to content travel, so grabbing anywhere in the
        // groove drags at the same rate the thumb moves.
        scroll_.offset = drag.startOffset +
                         (mouse.y - drag.startY) * (maxScroll / std::max(1.0, view.h));
    } else if (overPanel) {
        // The wheel delta the browser reports is about 100px a notch, and its
        // sign is inverted against SDL's.
        scroll_.offset -= ctx.wheel() * 100.0;
    }
    // The grid band, which already stops short of the track.
    scroll_.offset -= touchScroll(ctx.window, view, maxScroll > 0);
    scroll_.offset = clamp(scroll_.offset, 0.0, maxScroll);

    // Hit-tested over EVERY cell, not just the drawn ones, and gated on the
    // content band rather than the grid: that is what the reference does, and
    // it is why a cell in the never-drawn bottom strip can still be hovered.
    //
    // Not while a finger is dragging the grid: the cell under it rides along
    // with it, and its card would follow the whole scroll. A TAP still hovers
    // -- it is the only way a phone has to read a cell at all.
    int hovered = -1;
    if (overPanel && !drag.active && !ctx.window.touchScrolling() && mouse.y >= view.y &&
        mouse.y <= view.bottom()) {
        const Vec2 inGrid{mouse.x, mouse.y - panel.y + scroll_.offset};
        for (std::size_t i = 0; i < cells.size(); ++i) {
            if (insideInclusive(cells[i].rect, inGrid)) {
                hovered = static_cast<int>(i);
                break;
            }
        }
    }

    // --- cells -------------------------------------------------------------
    canvas.save();
    canvas.beginPath();
    canvas.rect(static_cast<float>(view.x), static_cast<float>(view.y), static_cast<float>(view.w),
                static_cast<float>(view.h));
    canvas.clip();

    const double bandTop = scroll_.offset + kContentTop;
    for (const auto& label : labels) {
        if (label.y + kRowLabelHeight < bandTop || label.y - kRowLabelHeight > bandTop + view.h)
            continue;
        TextStyle style = galleryStyle(label.heading ? 19.0 : 14.0,
                                       label.heading ? 0xFFD700u : kPaper);
        style.baseline = Baseline::Middle;
        const double baseline=panel.y+label.y-scroll_.offset;
        text(canvas, label.text, startX+3.0,baseline,style);
        if (label.kills>0) {
            style.align=Align::Right;
            style.size=11;
            style.fill=0xD1EDD8u;
            text(canvas,std::to_string(label.tiers)+trEnZh(" tiers  /  "," 种品质  /  ")+
                std::to_string(label.kills)+trEnZh(" kills"," 次击杀"),startX+cellStep*kTierColumns-5,baseline,style);
        }
    }

    const double catalogColumnWidth = view.w / catalogColumns;
    const TextStyle catalogStyle = galleryStyle(14.0, kPaper);
    for (std::size_t i = 0; i < catalogPetals.size(); ++i) {
        const double row = kContentTop + kGroupLabelHeight + (i / catalogColumns + 0.5) * kRowLabelHeight;
        if (row + kRowLabelHeight < bandTop || row - kRowLabelHeight > bandTop + view.h) continue;
        const double x = view.x + (i % catalogColumns) * catalogColumnWidth + 4.0;
        const double centreY = panel.y + row - scroll_.offset;
        constexpr double side = kRowLabelHeight - 2.0;
        constexpr double labelOffset = side + 4.0;
        const auto& petal = content().petal(catalogPetals[i]);
        ItemTile tile;
        tile.petalIndex = catalogPetals[i];
        tile.rarity = petal.minRarity;
        tile.showName = false;
        tile.timeSeconds = ctx.timeSeconds;
        drawItemTile(canvas, ctx.sprites, {x, centreY - side * 0.5, side, side}, tile);
        text(canvas, ellipsize(petalNameTr(petal.id, petal.name.c_str()), 14.0,
                               catalogColumnWidth - labelOffset - 8.0),
             x + labelOffset, centreY, catalogStyle);
    }

    for (std::size_t i = 0; i < cells.size(); ++i) {
        const Cell& cell = cells[i];
        const int tier = cell.rarity == Rarity::Ascendant ? kLadderRarityCount : rarityIndex(cell.rarity);
        const bool dropMatch = searching && (mobTiers[cell.mobIndex] & (1u << tier));
        // Culled in the CARD's space, which is the space cell.rect.y is
        // measured in: a cell is on screen when it lands inside the band the
        // content area occupies, kContentTop down from the card's top. The
        // browser build compared the same y against a band starting at zero,
        // which threw away the bottom row of every card it drew -- visible as
        // a strip of bare panel under the grid, and hoverable, since the hit
        // test never had the bug.
        if (cell.rect.bottom() <= bandTop || cell.rect.y >= bandTop + view.h) continue;
        const Rect rect{cell.rect.x, panel.y + cell.rect.y - scroll_.offset, cell.rect.w,
                        cell.rect.h};

        const bool known = cell.kills > 0;

        setFill(canvas, known || dropMatch ? rarityColor(cell.rarity) : kGallerySkin.accent);
        canvas.beginPath();
        canvas.roundRect(static_cast<float>(rect.x), static_cast<float>(rect.y),
                         static_cast<float>(rect.w), static_cast<float>(rect.h),
                         static_cast<float>(kCellRadius));
        canvas.fill();
        // An unkilled cell is a bare plate in the card's own frame colour: a
        // hole punched in the sheet rather than a tile with something in it.
        // Only a killed one gets the rim -- the rarity at the 0.8 value every
        // item plate in the game is outlined with -- so the grid reads as a
        // checklist from across the panel, before a single tally is legible.
        if (known) {
            setStroke(canvas, shade(rarityColor(cell.rarity), kItemTilePlateShade));
            canvas.setLineWidth(static_cast<float>(kCellRim));
            canvas.stroke();
        }

        if (known) {
            // Common's radius, whatever tier this cell is -- see kIconZoom.
            const double radius = content().mobStats(cell.mobIndex, Rarity::Common).radius;
            const double diameter = std::min(kIconCap, radius * 2.0 * kIconZoom) * scale;
            // Cut its detail from the mob's OWN common-tier radius, not from
            // the tile: a rock in the bestiary is the rock the garden has, at
            // picture size, rather than a boulder squeezed into 60 units.
            ctx.sprites.drawMobPicture(canvas, cell.mobIndex, cell.rarity, rect.x + rect.w * 0.5,
                                       rect.y + rect.h * 0.5, rect.w - kIconInset * scale * 2.0, diameter,
                                       ctx.timeSeconds, radius);

            // Abbreviated, unlike the drop table's own counts: five figures of
            // ant kills laid across a 60-unit plate is a smear, and a bestiary
            // tally is read for its order of magnitude.
            const std::string tally = "x" + abbreviateNumber(cell.kills);
            TextStyle count = galleryStyle(kTallySize * scale, kPaper);
            count.align = Align::Centre;
            count.baseline = Baseline::Middle;
            canvas.save();
            canvas.translate(static_cast<float>(rect.right() - kTallyInset * scale),
                             static_cast<float>(rect.y + kTallyInset * scale));
            canvas.rotate(static_cast<float>(kTallyTilt));
            text(canvas, tally, 0.0, 0.0, count);
            canvas.restore();
        }

        if (hovered == static_cast<int>(i)) {
            setStroke(canvas, kPaper);
            canvas.setLineWidth(2.0f);
            canvas.beginPath();
            canvas.roundRect(static_cast<float>(rect.x), static_cast<float>(rect.y),
                             static_cast<float>(rect.w), static_cast<float>(rect.h),
                             static_cast<float>(kCellRadius));
            canvas.stroke();
        }
    }
    canvas.restore();

    if (maxScroll > 0) {
        galleryScrollbar(canvas, trackRect, contentHeight, scroll_.offset, maxScroll);
    }

    // --- tooltip -----------------------------------------------------------
    // Ordinary browsing keeps the checklist locked until a kill. A search
    // also lets the player inspect rarities that can supply the desired petal.
    if (hovered >= 0) {
        const Cell& cell = cells[static_cast<std::size_t>(hovered)];
        const int tier = cell.rarity == Rarity::Ascendant ? kLadderRarityCount : rarityIndex(cell.rarity);
        if (cell.kills == 0 && !(searching && (mobTiers[cell.mobIndex] & (1u << tier)))) return !closing;
        const MobConfig& config = content().mob(cell.mobIndex);
        const MobStats stats = content().mobStats(cell.mobIndex, cell.rarity);

        std::vector<TooltipLine> lines;
        lines.emplace_back(mobNameTr(config.id, config.name.c_str()), 20.0, kPaper, 0.0);
        lines.emplace_back(rarityTr(cell.rarity), 14.0, rarityColor(cell.rarity), 0.0);
        const auto paintCellTip = [&](const std::vector<TooltipLine>& rows,
                                       double minWidth, double dropsHeight) {
            const Vec2 size = measureTooltip(rows, minWidth, dropsHeight);
            // A high-tier drop list can exceed the panel or the entire viewport.
            // Keep the text, grid, labels and icons in a single coordinate space.
            const double w = std::max(1.0, canvas.width() - 8.0);
            const double h = std::max(1.0, canvas.height() - 8.0);
            const double scale = std::min({1.0, w / size.x, h / size.y});
            const double width = size.x * scale;
            const double height = size.y * scale;
            double tx = cell.rect.right() + 8.0;
            if (tx + width > canvas.width() - 4.0) tx = cell.rect.x - width - 8.0;
            tx = clamp(tx, 4.0, std::max(4.0, canvas.width() - width - 4.0));
            const double bottom = std::max(4.0, canvas.height() - height - 4.0);
            const double ty = clamp(panel.y + cell.rect.y - scroll_.offset,
                                    clamp(contentTop, 4.0, bottom), bottom);
            canvas.translate(tx, ty);
            canvas.scale(scale, scale);
            return paintTooltip(canvas, 0, 0, rows, minWidth, dropsHeight);
        };
        if (cell.kills == 0) {
            lines.emplace_back(trEnZh("Drop source preview. Defeat this rarity to unlock its entry.",
                                      "掉落来源预览。击败此品质的生物后可查看完整图鉴。"),
                               12.0, kPaper, 6.0);
            lines.back().maxWidth = 245.0;
            canvas.save();
            paintCellTip(lines, 0, 0);
            canvas.restore();
            return !closing;
        }
        const char* description = mobDescTr(config.id, config.description.c_str());
        if (*description) {
            TooltipLine body{description, 12.0, kPaper, 10.0};
            body.maxWidth = 280.0;
            lines.push_back(std::move(body));
        }
        const double statGap = *description ? 4.0 : 10.0;
        const auto stat = [&](std::string body, double gapBefore,
                              std::optional<std::uint32_t> labelColor = std::nullopt) {
            TooltipLine line{std::move(body), 12.0, kPaper, gapBefore};
            line.alpha = 0.56;
            line.labelColor = labelColor;
            lines.push_back(std::move(line));
        };
        stat(std::string(tipHp()) + abbreviateNumber(stats.health), statGap, kStatHealth);
        stat(std::string(tipDamage()) + abbreviateNumber(stats.damage * mobContactScale(cell.rarity)), 0.0, kStatDamage);
        // Skipped when it is nothing, because a zero here reads as a mob with
        // a weakness rather than one whose author simply wrote no armour.
        if (stats.armor != 0.0)
            stat(std::string(tipArmor()) + abbreviateNumber(stats.armor), 0.0, kStatArmor);
        if (stats.poisonPerSecond > 0.0 && stats.poisonDurationMillis > 0.0) {
            stat(std::string(trEnZh("Base contact poison: ", "接触基础毒伤：")) +
                     abbreviateNumber(stats.poisonPerSecond) + trEnZh("/s · ", "/秒 · ") +
                     fixedDecimals(stats.poisonDurationMillis / 1000.0, 2) + "s",
                 0.0, kStatPoison);
        }
        // Only the evasive few carry one, and it is the reason the fly takes
        // ten swings to kill -- the card is the one place that can say so.
        if (stats.evasion > 0.0) {
            stat("Evasion: " + fixedDecimals(stats.evasion * 100.0, 0) + "%", 0.0);
        }
        // florr's Mob/Attribute/UndeadDuration: how long this tier stands
        // Undead when it is struck down.
        if (const double undead = mobUndeadMillis(config, cell.rarity); undead > 0.0) {
            char buffer[32];
            std::snprintf(buffer, sizeof buffer, "%g", std::round(undead / 10.0) / 100.0);
            stat("Undead: " + std::string(buffer) + "s", 0.0, kStatUndead);
        }
        // The raw config figure, not the units-per-second the simulation runs
        // on, and the AUTHORED sign with it: the tooltip reads straight off
        // mobs.json, where the moth's -0.48 is what a player sees. The unit is
        // a flower's top speed, so two places: a bee is 0.1, a fly 0.48.
        stat(std::string(trEnZh("Speed: ", "移速：")) +
                 fixedDecimals(mobRows().speed[cell.mobIndex], 2), 0.0);
        stat(std::string(trEnZh("Mass: ", "质量：")) + fixedDecimals(stats.mass, 2), 0.0);
        if (cell.mobIndex == leechBody) {
            stat(trEnZh("Shares discovery with a Leech of this rarity.",
                        "击杀同品质水蛭即可点亮身体图鉴。"), 0.0);
            stat(trEnZh("XP and drops are awarded once for the whole animal.",
                        "经验和掉落按整条水蛭结算一次。"), 0.0);
        } else {
            stat(std::string(trEnZh("Base kill XP: ", "击杀基础经验：")) +
                     withSeparators(stats.xp * mobKillXpMultiplier(cell.rarity)), 0.0);
        }

        const auto showBossDamageFloor = [&] {
            const std::string damage = fixedDecimals(std::ceil(lootDamageFloor(stats.health)), 0);
            stat(trEnZh("One personal roll per eligible kill. Daily bonuses do not multiply it.",
                        "每次达标击杀仅抽一次个人奖励，不受每日掉落加成影响。"), 0.0);
            stat(std::string(trEnZh("Personal roll: 0.5% of max HP, about ",
                                     "个人额外抽取：最大生命的 0.5%，约 ")) + damage +
                     trEnZh(" damage at the bestiary's HP.", " 点伤害（按图鉴生命值）。"), 0.0);
            lines.back().maxWidth = 280.0;
            if (cell.rarity == Rarity::Apex) {
                stat(trEnZh("Ordinary loot accepts positive damage. Below 0.5%, contribution rewards are reduced.",
                            "普通掉落按有效正伤害参与，低于 0.5% 时个人参与收益折减。"), 0.0);
            } else {
                stat(trEnZh("Ordinary loot uses the same damage threshold and still has limited slots.",
                            "普通掉落也按这条伤害门槛核定，且有获奖名额限制。"), 0.0);
            }
            lines.back().maxWidth = 280.0;
        };

        std::array<bool, kDropColumns> usedTiers{};
        if(config.id=="garbage") {
            stat(trEnZh("Drops exactly the visible petal types.","开袋掉落与外观中的花瓣种类一致。"),6.0);
            stat(trEnZh("Each visible type is guaranteed at least once.","每个可见种类至少掉落1件。"),0.0);
            stat(trEnZh("Open Garbage drops to see the full pool.", "点击「垃圾袋掉落」查看全部可能内容。"),0.0);
            stat(trEnZh("Base rarity odds per roll:", "每次抽取的基础品质概率："), 0.0);
            for (const auto& rate : ratesFor(content().garbageDropRates(), cell.rarity)) {
                if (rate.probability <= 0.0) continue;
                stat(std::string(rarityTr(rate.rarity)) + " " +
                         fixedDecimals(100.0 * rate.probability, 2) + "%", 0.0);
            }
            const auto personalRarity = personalBossRewardRarity(cell.rarity);
            if (personalRarity != Rarity::Common) {
                const std::string chance = fixedDecimals(100.0 * kApexPetalDropChance, 0) + "% ";
                stat(chance + std::string(trEnZh("personal roll for one eligible visible petal at ",
                                               "额外个人抽取一件符合条件的可见花瓣，品质：")) +
                         rarityTr(personalRarity), 0.0);
                showBossDamageFloor();
                if (cell.rarity == Rarity::Ascendant) {
                    const std::string finisher = fixedDecimals(100.0 * kApexFinisherPetalDropChance, 0) + "%";
                    stat(std::string(trEnZh("An eligible finishing blow raises the chance to ",
                                           "达标补刀提高到 ")) + finisher, 0.0);
                }
            }
            stat(trEnZh("Square always drops as Common.", "方块始终为普通品质。"), 0.0);
            stat(trEnZh("Petal minimum rarity still applies.", "花瓣仍受自身最低品质限制。"), 0.0);

            stat(std::string(trEnZh("Base independent trials: ", "基础独立掉落次数：")) +
                     std::to_string(baseLootTrialsForRarity(cell.rarity, true)), 0.0);
        }
        const std::vector<DropRow> rows = (config.id=="garbage" || cell.mobIndex == leechBody) ? std::vector<DropRow>{} : computeMobDrops(cell.mobIndex, cell.rarity, usedTiers, orbTier);
        if (previewEternalOrb) {
            stat(trEnZh("Drop preview with an Eternal Mana Orb equipped.",
                        "以下为装备永恒法力宝珠时的掉落预览。"), 6.0);
        }
        std::vector<int> columns;
        for (int i = 0; i < kDropColumns; ++i) {
            if (usedTiers[static_cast<std::size_t>(i)]) columns.push_back(i);
        }
        const bool hasDrops = !rows.empty() && !columns.empty();
        if (hasDrops) {
            const auto ordinary = cell.rarity == Rarity::Ascendant ? Rarity::Apex : cell.rarity;
            stat(std::string(trEnZh("Base rolls for ordinary drops: ", "普通掉落基础判定次数：")) +
                 std::to_string(baseLootTrialsForRarity(ordinary)), 0.0);
        }
        if (hasDrops && cell.rarity == Rarity::Unique) {
            const std::string odds = fixedDecimals(100.0 * kWildEternalSharedPetalDropChance, 2) + "%";
            stat(std::string(trEnZh("Eligible wild kill: ", "符合条件的野生击杀有 ")) + odds +
                 trEnZh(" for one shared Eternal petal, rolled once per kill.",
                        " 概率共享掉落 1 枚永恒花瓣，每次击杀只抽一次。"), 0.0);
        }
        const auto rewardRarity = personalBossRewardRarity(cell.rarity);
        if (hasDrops && rewardRarity != Rarity::Common) {
            stat(std::string(rarityTr(rewardRarity)) +
                     trEnZh(" column: chance per eligible kill", "列为每次达标击杀的概率"), 0.0);
            stat(std::string(trEnZh("Other columns show odds per roll. Base rolls per kill: ",
                                      "其余列按单次抽取显示。每次击杀基础抽取次数：")) +
                 std::to_string(baseLootTrialsForRarity(cell.rarity)), 0.0);
            lines.back().maxWidth = 280.0;
            stat(trEnZh("Daily bonuses and top damage increase ordinary rolls only.",
                        "每日加成和伤害第一只增加普通掉落的抽取次数。"), 0.0);
            lines.back().maxWidth = 280.0;
            showBossDamageFloor();
            stat(wildBossFloorNote(cell.rarity), 0.0);
            lines.back().maxWidth = 280.0;
            if (cell.rarity == Rarity::Ascendant) {
                stat(trEnZh("Finishing blow: deal the final damage that kills the boss.",
                            "补刀指造成击杀首领的最后一击。"), 0.0);
                stat(trEnZh("If eligible, a finishing blow raises the personal Apex roll from 2% to 3%.",
                            "个人伤害达标且补刀时，额外获得 Apex 的总概率由 2% 提高到 3%。"), 0.0);
            }
        }

        const double tableWidth = static_cast<double>(columns.size()) * kDropCellW;
        const double dropsHeight =
            hasDrops ? kDropsGapY + kDropsHeaderH + kColHeaderH +
                           static_cast<double>(rows.size()) * kDropRowH +
                           std::max<double>(0.0, static_cast<double>(rows.size()) - 1.0) *
                               kDropRowGapY
                     : 0.0;
        const double minWidth = hasDrops ? tableWidth : 0.0;

        canvas.save();
        const Rect box = paintCellTip(lines, minWidth, dropsHeight);

        if (hasDrops) {
            double cy = box.y + kDropsGapY;
            TextStyle heading = galleryStyle(12.0, 0xFFD700u);
            heading.baseline = Baseline::Top;
            text(canvas, rewardRarity == Rarity::Common
                ? trEnZh("Drops (per trial):", "掉落（单次基础概率）：")
                : trEnZh("Drops: per roll / personal per kill", "普通掉落按每抽，个人奖励按每次达标击杀"),
                box.x, cy, heading);
            cy += kDropsHeaderH;

            const double tableX = box.x + (box.w - tableWidth) * 0.5;
            TextStyle header = galleryStyle(10.0, kPaper);
            header.align = Align::Centre;
            for (std::size_t i = 0; i < columns.size(); ++i) {
                const Rarity rarity = dropColumnRarity(columns[i]);
                header.fill = rarityColor(rarity);
                const std::string label = rarityTr(rarity);
                const double labelWidth = measure(label, 10.0);
                header.size = labelWidth > kDropCellW - 4.0
                    ? 10.0 * (kDropCellW - 4.0) / labelWidth : 10.0;
                text(canvas, label,
                     tableX + static_cast<double>(i) * kDropCellW + kDropCellW * 0.5,
                     cy + kColHeaderH * 0.5, header);
            }
            cy += kColHeaderH;

            for (std::size_t r = 0; r < rows.size(); ++r) {
                const double rowY = cy + static_cast<double>(r) * (kDropRowH + kDropRowGapY);
                for (std::size_t i = 0; i < columns.size(); ++i) {
                    const double cellX = tableX + static_cast<double>(i) * kDropCellW;
                    // A tier this row cannot drop at is left blank, not drawn
                    // as an empty frame.
                    const DropCell& square = rows[r].cells[static_cast<std::size_t>(columns[i])];
                    if (square.drop == nullptr) continue;
                    drawDropCard(canvas, ctx.sprites, cellX, rowY, dropColumnRarity(columns[i]), square,
                                 ctx.timeSeconds);
                }
            }
        }
        canvas.restore();
    }

    return !closing;
}

} // namespace flix

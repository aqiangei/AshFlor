#include "server/systems/loot.h"
#include "server/workers.h"
#include "server/systems/spawning.h"

#include <algorithm>
#include <limits>
#include <cstdio>
#include <fstream>
#include <tuple>
#include <map>
#include <unordered_map>

#include "server/loot_eligibility.h"
#include "shared/core/json.h"
#include "shared/game/garbage_contents.h"

#include "server/orb_filter.h"

namespace flix {

// ---------------------------------------------------------------------------
// DropTables
// ---------------------------------------------------------------------------

bool DropTables::linkedTo(const ContentRegistry& content) const {
    return loaded_ && content_ == &content && contentHash_ == content.contentHash();
}

bool DropTables::load(const ContentRegistry& content, const std::string& path, std::string& errorOut) {
    Json root;
    std::string parseError;
    if (!Json::parseFile(path, root, parseError)) {
        errorOut = path + ": " + parseError;
        return false;
    }
    if (!root.isObject()) {
        errorOut = path + ": top level is not an object";
        return false;
    }

    std::vector<SourceEntry> loaded;
    std::vector<std::string> noAutoEgg;
    for (const std::string& mobId : root.keys()) {
        const Json& table = root[mobId];
        if(table.contains("autoEggDrops")&&!table["autoEggDrops"].asBool(true))noAutoEgg.push_back(mobId);
        if (!table.isObject() || !table["drops"].isArray()) {
            errorOut = path + ": table for '" + mobId + "' must contain a drops array";
            return false;
        }

        for (const Json& entry : table["drops"].items()) {
            if (!entry.isObject()) {
                errorOut = path + ": a drop for '" + mobId + "' is not an object";
                return false;
            }
            const std::string type = entry["type"].asString();
            const std::string itemId = entry["itemType"].asString();
            const std::string rarity = entry["rarity"].asString();
            if (itemId.empty() || rarity.empty() || !entry["probability"].isNumber()) {
                errorOut = path + ": a drop for '" + mobId + "' is missing itemType, rarity, or probability";
                return false;
            }

            // Ladder tiers only: nothing drops universal, so a table naming
            // it is refused like any other unknown tier.
            int rarityOffset = -1;
            for (int i = 0; i < kLadderRarityCount; ++i) {
                if (rarity == kRarityNames[static_cast<std::size_t>(i)]) {
                    rarityOffset = i;
                    break;
                }
            }
            if (rarityOffset < 0) {
                errorOut = path + ": drop '" + itemId + "' for '" + mobId + "' has an unknown rarity";
                return false;
            }

            // Mobs do not drop consumables: a `consumable` row is not part of
            // the mob's table at all.
            if (type == "consumable") continue;

            SourceEntry source;
            source.mobId = mobId;
            source.petalId = itemId;
            // Anything else is a petal, which is how the reference reads the
            // field. Every row is kept whatever its kind: the row list is what
            // the mob HAS, and above common a mob leaves one of everything it
            // has.
            source.kind = itemId == "random" ? Kind::RandomPetal : Kind::Petal;
            source.rarityOffset = rarityOffset;
            source.probability = clamp(entry["probability"].asDouble(), 0.0, 1.0);
            source.minCount = std::max(1, entry["minQuantity"].asInt(1));
            source.maxCount = std::max(source.minCount, entry["maxQuantity"].asInt(source.minCount));
            if(entry.contains("rarityChances")){
                if(content.mobIndex(mobId)==kInvalidIndex||content.petalIndex(itemId)==kInvalidIndex||
                   !parseDropRates(entry["rarityChances"],source.rates)){
                    errorOut=path+": invalid explicit drop rates for "+mobId+"/"+itemId;return false;
                }
                source.rollGroup=entry["rollGroup"].asInt(0);
                if(source.rollGroup<0||source.rollGroup>1){errorOut="invalid drop roll group";return false;}
                if(entry.contains("magicItemType")){
                    source.magicPetalId=entry["magicItemType"].asString();
                    if(content.petalIndex(source.magicPetalId)==kInvalidIndex){errorOut="invalid magic drop petal";return false;}
                }
                if(entry.contains("magicRarityChances")){
                    if(source.magicPetalId.empty()||!parseDropRates(entry["magicRarityChances"],source.magicRates)){
                        errorOut=path+": invalid conditional magic rates for "+mobId;return false;
                    }
                }
            }
            loaded.push_back(std::move(source));
        }
    }

    source_ = std::move(loaded);
    noAutoEggMobs_=std::move(noAutoEgg);
    loaded_ = true;
    content_ = nullptr;
    contentHash_ = 0;
    resolve(content);
    errorOut.clear();
    return true;
}

void DropTables::loadDefault(const ContentRegistry& content) {
    // Relative to the working directory. From a build directory the first is
    // the staged copy; from the repository root it is the source, and so are
    // the other two from cpp/ and from cpp/build.
    static constexpr const char* kCandidates[] = {
        "data/mob_drops.json",
        "../data/mob_drops.json",
        "../../data/mob_drops.json",
    };

    for (const char* candidate : kCandidates) {
        std::ifstream probe(candidate, std::ios::binary);
        if (!probe) continue;
        std::string ignored;
        if (load(content, candidate, ignored)) return;
    }

    // A standalone system test can have no data directory at all. Mark the
    // attempt so the steady-state tick does not repeatedly hit the filesystem.
    loaded_ = true;
    resolve(content);
}

void DropTables::link(const ContentRegistry& content) {
    if (!loaded_) loadDefault(content);
    if (linkedTo(content)) return;
    resolve(content);
}

void DropTables::resolve(const ContentRegistry& content) {
    content_ = &content;
    contentHash_ = content.contentHash();

    byMob_.assign(content.mobCount(), std::vector<Entry>{});
    unresolved_.clear();

    for (const SourceEntry& source : source_) {
        // Never let a future fixed or magic drop row fund another ritual,
        // even indirectly via lower-tier Blood Sacrifice crafting.
        if (source.petalId == kSacrificePetalId || source.magicPetalId == kSacrificePetalId) continue;
        const std::uint16_t mobIndex = content.mobIndex(source.mobId);
        if (mobIndex == kInvalidIndex || mobIndex >= byMob_.size()) {
            unresolved_.push_back(std::string("mob '") + source.mobId +
                                  "' has a drop table but no config");
            continue;
        }

        Entry resolved;
        // A row whose item this build cannot hand out -- an id the petal
        // registry does not know -- still belongs in the table: on
        // a common mob it is an independent roll and above one it is a
        // guaranteed drop. Only the payout is missing, and kNoPetal is already
        // what spawnDrop treats as "nothing". (The `random` sentinel keeps
        // kNoPetal here too, and is resolved per copy in awardDeaths.)
        resolved.kind = source.kind;
        resolved.petalIndex =
            source.kind == Kind::Petal ? content.petalIndex(source.petalId) : kNoPetal;
        resolved.rarityOffset = source.rarityOffset;
        resolved.probability = source.probability;
        resolved.minCount = source.minCount;
        resolved.maxCount = source.maxCount;
        resolved.rates=source.rates;
        resolved.magicRates=source.magicRates;
        resolved.magicPetal=content.petalIndex(source.magicPetalId);
        resolved.rollGroup=source.rollGroup;
        byMob_[mobIndex].push_back(resolved);
    }

    // The TypeScript registry auto-generates a guaranteed common egg row for
    // every non-pet mob that permits eggs. It is runtime content, so it is not
    // present in mob_drops.json and must be restored after linking.
    for (std::size_t i = 0; i < content.mobCount(); ++i) {
        const MobConfig& mob = content.mob(static_cast<std::uint16_t>(i));
        if(std::find(noAutoEggMobs_.begin(),noAutoEggMobs_.end(),mob.id)!=noAutoEggMobs_.end())continue;
        if (mob.noEggDrop ||
            (mob.id.size() >= 4 && mob.id.compare(mob.id.size() - 4, 4, "_pet") == 0)) continue;
        const std::uint16_t egg = content.petalIndex(mob.id + "_egg");
        if (egg == kInvalidIndex) continue;
        auto& rows = byMob_[i];
        auto existing = std::find_if(rows.begin(), rows.end(), [&](const Entry& row) {
            return row.kind == Kind::Petal && row.petalIndex == egg &&
                   row.rarityOffset == rarityIndex(Rarity::Common);
        });
        if (existing != rows.end()) {
            existing->probability = 1.0;
        } else {
            Entry row;
            row.petalIndex = egg;
            row.rarityOffset = rarityIndex(Rarity::Common);
            row.probability = 1.0;
            rows.insert(rows.begin(), row);
        }
    }

    // Above common every row pays out, so the authored habit of giving one
    // petal two lines -- a common rose beside an uncommon one -- would leave
    // two roses on the ground per kill. They are one drop TYPE, so they fold
    // into one row here, once, rather than per corpse. Built after the egg
    // pass above so a hand-authored egg row cannot come back as a second egg.
    mergedByMob_.assign(byMob_.size(), std::vector<Entry>{});
    for (std::size_t i = 0; i < byMob_.size(); ++i) {
        std::vector<Entry>& merged = mergedByMob_[i];
        for (const Entry& row : byMob_[i]) {
            // Only a NAMED petal can collide. The `random` sentinel and an
            // unknown id both resolve to kNoPetal, and folding those together
            // would merge two unrelated rows.
            Entry* into = nullptr;
            if (row.kind == Kind::Petal && row.petalIndex != kNoPetal) {
                for (Entry& candidate : merged) {
                    if(!row.rates.empty()||!candidate.rates.empty())continue;
                    if (candidate.kind == row.kind && candidate.petalIndex == row.petalIndex) {
                        into = &candidate;
                        break;
                    }
                }
            }
            if (into == nullptr) {
                merged.push_back(row);
                continue;
            }
            // The chance either authored line would have fired, which is what
            // those two lines meant together before the merge.
            into->probability = 1.0 - (1.0 - into->probability) * (1.0 - row.probability);
            into->rarityOffset = std::max(into->rarityOffset, row.rarityOffset);
            into->minCount = std::max(into->minCount, row.minCount);
            into->maxCount = std::max(into->maxCount, row.maxCount);
        }
    }

    // What a `random` row may turn into. A property of the content rather than
    // of a kill, so it is derived here once: admin petals, the two cutters and
    // the eggs of mobs that never lay one are excluded however they are
    // authored, and every other petal is equally likely.
    droppable_.clear();
    for (const std::uint16_t index : content.petalDisplayOrder()) {
        const PetalConfig& petal = content.petal(index);
        if (petal.isAdminPetal) continue;
        if (petal.id == "cutter" || petal.id == "lightning_cutter") continue;
        // Handed out by a rule of their own: the sacrifice, the crown.
        if (petalHasOwnSource(petal)) continue;
        // A magic petal is CONVERTED into, never dropped. Leaving it in the
        // pool would put an apex magic leaf in front of a flower wearing a
        // common orb, straight past the gate the orb exists to be.
        if (content.isMagicForm(index)) continue;
        if (petal.id.size() > 4 && petal.id.compare(petal.id.size() - 4, 4, "_egg") == 0) {
            const std::uint16_t layer = content.mobIndex(petal.id.substr(0, petal.id.size() - 4));
            if (layer != kInvalidIndex && content.mob(layer).noEggDrop) continue;
        }
        droppable_.push_back(index);
    }
    basicPetal_ = content.petalIndex("basic");
}

const std::vector<DropTables::Entry>& DropTables::forMob(std::uint16_t mobIndex) const {
    static const std::vector<Entry> kNothing;
    if (mobIndex >= byMob_.size()) return kNothing;
    return byMob_[mobIndex];
}

const std::vector<DropTables::Entry>& DropTables::guaranteedForMob(std::uint16_t mobIndex) const {
    static const std::vector<Entry> kNothing;
    if (mobIndex >= mergedByMob_.size()) return kNothing;
    return mergedByMob_[mobIndex];
}

std::uint16_t DropTables::randomPetal(Rng& rng, Rarity rarity) const {
    if (droppable_.empty()) return basicPetal_;
    // A handful of draws, then the basic petal: with one petal in the pool
    // held above common the first draw all but always stands.
    for (int draw = 0; draw < 8; ++draw) {
        const std::uint16_t index =
            droppable_[rng.below(static_cast<std::uint32_t>(droppable_.size()))];
        if (content_ == nullptr || petalComesAt(content_->petal(index), rarity)) return index;
    }
    return basicPetal_;
}

// ---------------------------------------------------------------------------
// Rolls
// ---------------------------------------------------------------------------

Rarity LootSystem::scaleDropRarity(Rarity authoredRarity, Rarity mobRarity, Rng& rng) {
    // Above uncommon, 90% of graded rows first become one tier below the
    // mob; common and uncommon rows keep their authored table rarity.
    if (rarityIndex(mobRarity) > rarityIndex(Rarity::Uncommon) && rng.chance(0.9)) {
        return clampRarity(rarityIndex(mobRarity) - 1);
    }
    return authoredRarity;
}

Rarity LootSystem::chaffDropRarity(Rarity mobRarity) {
    // Flat, and deliberately not run through finishDropRarity: the rarity
    // floor there exists to hold the mob's ONE graded drop up near its tier,
    // and applying it to the extra rows would undo the whole point of them
    // being chaff -- a rare mob's floor would lift every one of them back to
    // uncommon.
    return clampRarity(rarityIndex(mobRarity) - 2);
}

Rarity LootSystem::finishDropRarity(Rarity baseRarity, Rarity mobRarity, Rng& rng) {
    Rarity base = baseRarity;
    const double upgrade =
        clamp(dropUpgradeChance(base) * dropUpgradeMultiplier(mobRarity), 0.0, 1.0);
    if (rng.chance(upgrade)) {
        base = upgradeRarity(base);
    } else if (rng.chance(dropDowngradeChance(base))) {
        base = downgradeRarity(base);
    }

    // Rare mobs floor at tier-1; epic and above floor at tier-2.
    const int mobTier = rarityIndex(mobRarity);
    if (mobTier >= rarityIndex(Rarity::Rare)) {
        const int floor = mobTier >= rarityIndex(Rarity::Epic) ? mobTier - 2 : mobTier - 1;
        if (rarityIndex(base) < floor) base = clampRarity(floor);
    }
    // Apex mobs explicitly cap item rarity at unique.
    if (mobRarity == Rarity::Apex && base == Rarity::Apex) base = Rarity::Unique;
    return base;
}

Rarity LootSystem::rollDropRarity(Rarity authoredRarity, Rarity mobRarity, Rng& rng) {
    return finishDropRarity(scaleDropRarity(authoredRarity, mobRarity, rng), mobRarity, rng);
}

bool LootSystem::mayPickUp(const DropItem& drop, Entity player, net::ConnectionId owner) {
    // By the OWNER where there is one, so a player who died between the kill
    // and the walk back still collects what was reserved for them -- and
    // still cannot collect it twice by dying again. See LootClaim.
    if (claimed(drop.pickedUpBy, player, owner)) return false;
    // Gone to the first taker, even before the destroy is flushed: two
    // flowers reaching it on the same tick do not both get it.
    if (drop.singleCopy && !drop.pickedUpBy.empty()) return false;
    return drop.eligible.empty() || claimed(drop.eligible, player, owner);
}

// ---------------------------------------------------------------------------
// The magic orb's conversion
// ---------------------------------------------------------------------------

namespace {

/// The best magic orb on a flower's ACTIVE bar, or kRarityCount for none.
///
/// Active slots only, for the reason every other worn bonus reads only those:
/// a stashed orb is not a worn one. The BEST of several rather than the first,
/// because two orbs are one conversion, at the better tier.
int filteredTier(const World& world, Entity player, std::uint16_t source, int tier) {
    const auto* filter = world.tryGet<OrbFilter>(player);
    return filter && filter->keep.count(source) ? kRarityCount : tier;
}

int wornOrbTier(const World& world, const ContentRegistry& content, Entity player,
                std::uint16_t orbIndex) {
    if (orbIndex == kInvalidIndex) return kRarityCount;
    if (const auto* account = world.tryGet<PlayerAccount>(player); account && account->magicDropConversionOff)
        return kRarityCount;
    const Loadout* loadout = world.tryGet<Loadout>(player);
    if (loadout == nullptr) return kRarityCount;
    int best = kRarityCount;
    for (int i = 0; i < kLoadoutActiveSlots; ++i) {
        // Resolved: a mimic beside an orb is an orb at the mimic's tier.
        const EquippedPetal slot = equippedPetal(content, *loadout, i);
        if (slot.empty() || slot.configIndex != orbIndex) continue;
        const int tier = rarityIndex(slot.rarity);
        if (best == kRarityCount || tier > best) best = tier;
    }
    return best;
}

} // namespace

// ---------------------------------------------------------------------------
// Drops
// ---------------------------------------------------------------------------

Entity LootSystem::spawnDrop(World& world, std::uint16_t petalIndex, Rarity rarity, Vec2 position,
                             Realm realm, const std::vector<Entity>& eligible) {
    if (petalIndex == kNoPetal) return NULL_ENTITY;

    const Entity e = world.create();
    world.add<DropTag>(e);
    world.add<Transform>(e, Transform{position, 0.0, realm});
    // No Motion: a drop is furniture. The body is here only so the broadphase
    // files it and the pickup query can find it.
    world.add<Body>(e, Body{kDropBodyRadius, 1.0});

    DropItem item;
    item.configIndex = petalIndex;
    item.rarity = rarity;
    // Resolved to CLAIMS here, where the world is in hand: the ranking that
    // produced this list deals in bodies, and a body is not who a drop
    // belongs to.
    item.eligible.clear();
    item.eligible.reserve(eligible.size());
    for (const Entity claimant : eligible) {
        const PlayerAccount* account = world.tryGet<PlayerAccount>(claimant);
        item.eligible.push_back(
            LootClaim{claimant, account != nullptr ? account->connection : 0});
    }
    world.add<DropItem>(e, std::move(item));

    world.add<Lifetime>(e, Lifetime{kDropLifetimeByRarity[static_cast<std::size_t>(rarityIndex(rarity))]});
    world.add<Replicated>(e, Replicated{net::EntityKind::Drop, 0, petalIndex, rarity, 0});
    if (netIds != nullptr) world.add<NetId>(e, NetId{netIds->next()});
    return e;
}

// ---------------------------------------------------------------------------
// The tick
// ---------------------------------------------------------------------------

double lootPickupReach(const Body* body, double magnetism) {
    const double base = body != nullptr ? body->radius * 2.0 : kDropPickupRadius;
    return base + std::max(0.0, magnetism);
}

void LootSystem::bind(World& world) {
    if (boundWorld_ == &world) return;
    boundWorld_ = &world;
    collectors_.emplace(world);
    collectors_->without<Dead>();
    drops_.emplace(world);
    corpses_.emplace(world);
    // A pet dying is its owner's petal breaking, not a kill, and a corpse that
    // has already paid out must never be walked again.
    corpses_->without<LootAwarded, Pet>();
}

void LootSystem::run(World& world, const SpatialGrid& grid, const ContentRegistry& content,
                     Rng& rng, double nowMillis, double dt, CommandBuffer& commands,
                     EventQueue& events) {
    bind(world);
    tables_.link(content);
    pickups_.clear();

    maintainDrops(dt, commands);
    attractRingDrops(world, grid, dt, events);
    collectPickups(world, grid, commands, events);
    awardDeaths(world, content, rng, nowMillis);
    // Deaths pay out after the broadphase pass, but their loot is still
    // collectable this tick: the reference rolls a mob's drops inside the very
    // player step that then tests pickups, so a magnet flower standing on its
    // own kill takes the item before any snapshot could have carried it. The
    // client is not left with nothing to animate -- the pickup cue carries the
    // drop's position and look for exactly this case.
    collectFresh(world, commands, events);
}

std::size_t LootSystem::pruneGroundDrops(World& world, EventQueue& events) {
    bind(world);
    if (drops_->count() <= kMaxGroundDropsPerRealm) return 0;

    std::array<std::size_t, kMaxRealms> byRealm{};
    groundDrops_.clear();
    drops_->each([&](Entity e, DropTag&, Transform& at, Lifetime& life, DropItem& drop) {
        if (drop.singleCopy || drop.humansOnly || drop.riftPrize) return;
        ++byRealm[realmIndex(at.realm)];
        groundDrops_.push_back({e, at.realm, drop.rarity, std::max(0.0, life.remainingSeconds)});
    });
    const auto initial = groundDrops_.size();
    if (initial <= kMaxGroundDrops &&
        std::none_of(byRealm.begin(), byRealm.end(),
                     [](std::size_t count) { return count > kMaxGroundDropsPerRealm; })) return 0;

    std::sort(groundDrops_.begin(), groundDrops_.end(), [](const OverflowDrop& a, const OverflowDrop& b) {
        if (a.rarity != b.rarity) return rarityIndex(a.rarity) < rarityIndex(b.rarity);
        if (a.remaining != b.remaining) return a.remaining < b.remaining;
        return a.entity < b.entity;
    });
    // A ring normally pulls gradually. If the cap would retire a stack first,
    // settle reachable owners' copies through the ordinary pickup path.
    const auto retire = [&](Entity entity) {
        const auto& at = world.get<Transform>(entity);
        collectors_->each([&](Entity player, PlayerTag&, Transform& flower, PlayerModifiers& mods) {
            const double reach = mods.ringMagnetism;
            if (reach <= 0.0 || at.realm != flower.realm ||
                distanceSq(at.position, flower.position) > reach * reach) return;
            const auto* health = world.tryGet<Health>(player);
            if (health && !health->alive()) return;
            if (terrain && terrain->segmentBlocked(at.position, flower.position, at.realm)) return;
            claimDrop(world, player, flower.position, flower.realm, reach * reach, entity, events);
        });
        world.destroy(entity);
    };
    std::size_t retained = initial;
    for (auto& drop : groundDrops_) {
        auto& count = byRealm[realmIndex(drop.realm)];
        if (count <= kMaxGroundDropsPerRealm) continue;
        retire(drop.entity);
        drop.entity = NULL_ENTITY;
        --count;
        --retained;
    }
    for (const auto& drop : groundDrops_) {
        if (retained <= kMaxGroundDrops) break;
        if (drop.entity == NULL_ENTITY) continue;
        retire(drop.entity);
        --retained;
    }
    return initial - retained;
}

void LootSystem::maintainDrops(double dt, CommandBuffer& commands) {
    const auto expires = [&](Transform& transform, Lifetime& lifetime, DropItem& drop) {
        // Nothing resolves the +-50 spawn scatter -- the reference does not
        // either, by design -- so this push is the only way a drop that landed
        // inside a rock, a wall or water ever becomes reachable again. Pickup
        // is a plain distance test, and a tile face is far wider than its reach.
        lifetime.remainingSeconds -= dt;
        if (terrain == nullptr) return lifetime.remainingSeconds <= 0.0;
        const bool immutable = immutableWorldTerrain && isWorldRealm(transform.realm);
        const Vec2 before = transform.position;
        if (immutable && drop.terrainSettled && drop.settledRealm == transform.realm &&
            drop.settledPosition.x == before.x && drop.settledPosition.y == before.y) {
            return lifetime.remainingSeconds <= 0.0;
        }
        transform.position = terrain->resolveCircle(before, kDropWallRadius, transform.realm);
        const bool outside = terrain->outside(transform.position, transform.realm);
        // A fixed point of the static wall solver is safe to reuse. A push
        // gets checked again, including cases requiring more than one tick.
        drop.terrainSettled = immutable && !outside &&
                              transform.position.x == before.x && transform.position.y == before.y;
        if (drop.terrainSettled) {
            drop.settledPosition = before;
            drop.settledRealm = transform.realm;
        }
        return lifetime.remainingSeconds <= 0.0 || outside;
    };
    if (!workers || !workers->count() || !workerLimit || !terrain || drops_->count() < 256) {
        drops_->each([&](Entity e, DropTag&, Transform& transform, Lifetime& lifetime, DropItem& item) {
            if (expires(transform, lifetime, item)) commands.destroy(e);
        });
        return;
    }

    constexpr std::size_t batchSize = 64;
    maintenanceBatches_.clear();
    drops_->chunks([&](std::size_t size, const Entity* entities, DropTag*, Transform* transforms,
                       Lifetime* lifetimes, DropItem* items) {
        for (std::size_t i = 0; i < size; i += batchSize) {
            maintenanceBatches_.push_back({entities + i, transforms + i, lifetimes + i,
                                           items + i, std::min(batchSize, size - i)});
        }
    });
    expired_.resize(maintenanceBatches_.size() * batchSize);
    workers->run(maintenanceBatches_.size(), workerLimit, [&](std::size_t index, unsigned) {
        const auto& batch = maintenanceBatches_[index];
        Entity* results = expired_.data() + index * batchSize;
        for (std::size_t i = 0; i < batchSize; ++i) {
            results[i] = i < batch.size && expires(batch.transforms[i], batch.lifetimes[i], batch.items[i])
                ? batch.entities[i] : NULL_ENTITY;
        }
    });
    for (const Entity e : expired_) {
        if (e != NULL_ENTITY) commands.destroy(e);
    }
}

void LootSystem::attractRingDrops(World& world, const SpatialGrid& grid, double dt, EventQueue& events) {
    struct Pull { Entity player; net::ConnectionId owner; Vec2 at; double gap; double speed; };
    std::unordered_map<Entity, Pull> pulls;
    collectors_->each([&](Entity player, PlayerTag&, Transform& at, PlayerModifiers& mods) {
        const auto* hp = world.tryGet<Health>(player);
        if ((hp && !hp->alive()) || !(mods.ringMagnetism > 0.0)) return;
        const auto* account = world.tryGet<PlayerAccount>(player);
        const auto owner = account ? account->connection : 0;
        const double reach = mods.ringMagnetism;
        // A long-range ring should not take proportionally longer to reel in loot.
        const double speed = std::max(360.0, reach / 2.5);
        grid.query(at.realm, at.position, reach, candidates_);
        for (Entity candidate : candidates_) {
            const auto* drop = world.tryGet<DropItem>(candidate);
            const auto* position = world.tryGet<Transform>(candidate);
            const auto* life = world.tryGet<Lifetime>(candidate);
            if (!drop || !position || position->realm != at.realm ||
                (life && life->remainingSeconds <= 0.0) || drop->riftPrize ||
                (drop->humansOnly && owner == 0) || !mayPickUp(*drop, player, owner)) continue;
            const double gap = distanceSq(at.position, position->position);
            if (gap > reach * reach) continue;
            const auto old = pulls.find(candidate);
            if (old == pulls.end() || gap < old->second.gap ||
                (gap == old->second.gap && player < old->second.player))
                pulls[candidate] = {player, owner, at.position, gap, speed};
        }
    });
    // One bounded movement per drop, regardless of overlapping rings or players.
    const double elapsed = std::clamp(dt, 0.0, 0.1);
    for (const auto& entry : pulls) {
        const auto entity = entry.first;
        const auto& pull = entry.second;
        auto& at = world.get<Transform>(entity);
        const Vec2 delta = pull.at - at.position;
        const double distance = std::sqrt(pull.gap);
        if (distance <= 1e-9) continue;
        const double step = std::min(pull.speed * elapsed, distance);
        const Vec2 next = at.position + delta * (step / distance);
        if (terrain && terrain->segmentBlocked(at.position, next, at.realm)) continue;
        const Vec2 settled = terrain ? terrain->resolveCircle(next, kDropWallRadius, at.realm) : next;
        if (settled.x == at.position.x && settled.y == at.position.y) continue;

        auto& drop = world.get<DropItem>(entity);
        const auto caller = [&](const LootClaim& claim) { return claim.matches(pull.player, pull.owner); };
        const bool othersWaiting = !drop.singleCopy && std::any_of(drop.eligible.begin(), drop.eligible.end(),
            [&](const LootClaim& claim) {
                return !caller(claim) && !claimed(drop.pickedUpBy, claim.body, claim.owner);
            });
        if (othersWaiting) {
            // One rolled item can stand for several separate copies. Move only
            // the puller's copy and leave the other owners' position untouched.
            const auto* life = world.tryGet<Lifetime>(entity);
            if (!life) continue;
            if (drops_->count() >= kMaxGroundDrops) {
                // No slot for an individual copy. Settle only the reachable
                // claim, as on cap retirement. Other players still own theirs.
                if (!terrain || !terrain->segmentBlocked(at.position, pull.at, at.realm)) {
                    const auto& flower = world.get<Transform>(pull.player);
                    const double reach = world.get<PlayerModifiers>(pull.player).ringMagnetism;
                    claimDrop(world, pull.player, flower.position, flower.realm, reach * reach, entity, events);
                }
                continue;
            }
            const auto realm = at.realm;
            const double remaining = life->remainingSeconds;
            const auto quantity = drop.quantity;
            const bool humansOnly = drop.humansOnly;
            const auto copy = spawnDrop(world, drop.configIndex, drop.rarity, settled, realm, {pull.player});
            if (copy == NULL_ENTITY) continue;
            auto& personal = world.get<DropItem>(copy);
            // This is one existing claim, independent of the ordinary shared drop cap.
            personal.singleCopy = true;
            personal.quantity = quantity;
            personal.humansOnly = humansOnly;
            world.get<Lifetime>(copy).remainingSeconds = remaining;
            auto& eligible = world.get<DropItem>(entity).eligible;
            eligible.erase(std::remove_if(eligible.begin(), eligible.end(), caller), eligible.end());
            continue;
        }
        at.position = settled;
        drop.terrainSettled = false;
    }
}

void LootSystem::collectPickups(World& world, const SpatialGrid& grid, CommandBuffer& commands,
                                EventQueue& events) {
    collectors_->each([&](Entity player, PlayerTag&, Transform& transform, PlayerModifiers& mods) {
        const Health* health = world.tryGet<Health>(player);
        if (health != nullptr && !health->alive()) return;

        const double reach = lootPickupReach(world.tryGet<Body>(player), mods.magnetism);
        grid.query(transform.realm, transform.position, reach, candidates_);
        for (const Entity candidate : candidates_) {
            tryCollect(world, player, transform.position, transform.realm, reach * reach,
                       candidate, commands, events);
        }
    });
}

void LootSystem::collectFresh(World& world, CommandBuffer& commands, EventQueue& events) {
    if (fresh_.empty()) return;
    // Small batches are cheaper to walk directly. For a burst, index once
    // and let each player visit only the drops in their realm and reach.
    const bool indexed = fresh_.size() > 32 && collectors_->count() > 1;
    const auto key = [](const FreshPosition& drop) {
        return std::pair{drop.realm, drop.position.x};
    };
    if (indexed) {
        freshPositions_.clear();
        for (std::size_t i = 0; i < fresh_.size(); ++i) {
            const Transform& at = world.get<Transform>(fresh_[i]);
            freshPositions_.push_back({at.realm, at.position, i});
        }
        std::sort(freshPositions_.begin(), freshPositions_.end(),
                  [&](const FreshPosition& a, const FreshPosition& b) { return key(a) < key(b); });
    }
    collectors_->each([&](Entity player, PlayerTag&, Transform& transform, PlayerModifiers& mods) {
        const Health* health = world.tryGet<Health>(player);
        if (health != nullptr && !health->alive()) return;

        const double reach = lootPickupReach(world.tryGet<Body>(player), mods.magnetism);
        const auto collect = [&](Entity candidate) {
            tryCollect(world, player, transform.position, transform.realm, reach * reach,
                       candidate, commands, events);
        };
        if (!indexed) {
            for (Entity candidate : fresh_) collect(candidate);
            return;
        }
        const auto left = std::pair{transform.realm, transform.position.x - reach};
        const auto right = std::pair{transform.realm, transform.position.x + reach};
        auto first = std::lower_bound(freshPositions_.begin(), freshPositions_.end(), left,
            [&](const FreshPosition& drop, const auto& bound) { return key(drop) < bound; });
        freshMatches_.clear();
        for (; first != freshPositions_.end() && key(*first) <= right; ++first) {
            if (std::abs(first->position.y - transform.position.y) <= reach) {
                freshMatches_.push_back(first->order);
            }
        }
        // Keep the pickup and event order of the original player-first walk.
        std::sort(freshMatches_.begin(), freshMatches_.end());
        for (std::size_t i : freshMatches_) collect(fresh_[i]);
    });
}

void LootSystem::collectReservedDrops(World& world, Entity player, net::ConnectionId owner,
                                      CommandBuffer& commands, EventQueue& events) {
    const auto* at = world.tryGet<Transform>(player);
    if (at == nullptr || owner == 0) return;
    bind(world);
    drops_->each([&](Entity entity, DropTag&, Transform& dropAt, Lifetime& lifetime, DropItem& drop) {
        if (dropAt.realm != at->realm || lifetime.remainingSeconds <= 0 || drop.singleCopy ||
            drop.riftPrize || !claimed(drop.eligible, player, owner)) return;
        tryCollect(world, player, at->position, at->realm,
                   std::numeric_limits<double>::infinity(), entity, commands, events);
    });
}

void LootSystem::tryCollect(World& world, Entity player, Vec2 playerPosition, Realm playerRealm,
                            double reachSq, Entity candidate, CommandBuffer& commands,
                            EventQueue& events) {
    if (claimDrop(world, player, playerPosition, playerRealm, reachSq, candidate, events))
        commands.destroy(candidate);
}

bool LootSystem::claimDrop(World& world, Entity player, Vec2 playerPosition, Realm playerRealm,
                           double reachSq, Entity candidate, EventQueue& events) {
    DropItem* drop = world.tryGet<DropItem>(candidate);
    if (drop == nullptr) return false;
    const Transform* at = world.tryGet<Transform>(candidate);
    if (at == nullptr) return false;
    // A drop on another map is out of reach whatever the numbers say. The
    // broadphase pass only ever finds drops filed under the flower's realm,
    // but the fresh pass walks this tick's drops directly -- so without this
    // a flower standing at the same coordinates on another map, a contributor
    // who changed map on the tick of the kill, took its copy from there.
    if (at->realm != playerRealm) return false;
    if (distanceSq(at->position, playerPosition) > reachSq) return false;
    const PlayerAccount* taker = world.tryGet<PlayerAccount>(player);
    const net::ConnectionId owner = taker != nullptr ? taker->connection : 0;
    // A bot's body carries no connection; see DropItem::humansOnly.
    if (drop->humansOnly && owner == 0) return false;
    if (!mayPickUp(*drop, player, owner)) return false;
    if (drop->quantity == 0 || drop->quantity > kMaxStackCount) {
        std::fprintf(stderr, "[loot] rejected invalid ground stack: petal=%u tier=%u quantity=%u\n",
                     static_cast<unsigned>(drop->configIndex),
                     static_cast<unsigned>(rarityIndex(drop->rarity)),
                     static_cast<unsigned>(drop->quantity));
        return true;
    }

    const Pickup pickup{drop->quantity, player, drop->configIndex, drop->rarity};
    if (drop->riftPrize) {
        if (!collectRiftPrize || !collectRiftPrize(pickup)) return false;
    } else {
        pickups_.push_back(pickup);
        if (onPickup) onPickup(pickup);
    }

    const NetId* dropId = world.tryGet<NetId>(candidate);
    const NetId* playerId = world.tryGet<NetId>(player);
    if (dropId != nullptr && playerId != nullptr) {
        events.pickedUp(dropId->value, playerId->value, at->position, at->realm,
                        drop->configIndex, drop->rarity, drop->quantity, owner);
    }
    drop->pickedUpBy.push_back(LootClaim{player, owner});
    bool finished = drop->singleCopy;
    if (!finished && !drop->eligible.empty()) {
        finished = std::all_of(drop->eligible.begin(), drop->eligible.end(),
                               [&](const LootClaim& claim) {
                                   return claimed(drop->pickedUpBy, claim.body, claim.owner);
                               });
    }
    return finished;
}

void LootSystem::awardDeaths(World& world, const ContentRegistry& content, Rng& rng, double nowMillis) {
    fresh_.clear();
    corpses_->collect(corpseList_);
    if (corpseList_.empty()) return;
    // All drops from a death stay in the corpse's realm. Busy farming maps
    // should not rebuild the stack index for every other map on each kill.
    std::array<bool, kMaxRealms> deathRealms{};
    for (const Entity corpse : corpseList_) {
        if (const auto* at = world.tryGet<Transform>(corpse)) {
            deathRealms[realmIndex(at->realm)] = true;
        }
    }
    // Merge nearby unclaimed stacks only. Once anybody has collected a
    // share, the remaining players keep that exact original entitlement.
    // Search only nearby stacks of the same item and realm, instead of
    // scanning every drop in the world for every individual loot roll.
    using StackKey = std::tuple<unsigned, std::uint16_t, int, int, int>;
    struct StackEntry {
        std::size_t order;
        Entity entity;
        bool fresh;
    };
    std::map<StackKey, std::vector<StackEntry>> stackable;
    std::size_t stackOrder = 0;
    const auto indexStack = [&](Entity e, const DropItem& item, const Transform& at, bool fresh) {
        stackable[{static_cast<unsigned>(at.realm),item.configIndex,rarityIndex(item.rarity),
            static_cast<int>(std::floor(at.position.x/150.0)),
            static_cast<int>(std::floor(at.position.y/150.0))}].push_back({stackOrder++, e, fresh});
    };
    Query<DropTag, DropItem, Transform> stackQuery{world};
    stackQuery.each([&](Entity e, DropTag&, DropItem& item, Transform& at) {
        if (!deathRealms[realmIndex(at.realm)]) return;
        const auto* life = world.tryGet<Lifetime>(e);
        if (!item.singleCopy && !item.humansOnly && item.pickedUpBy.empty() &&
            life && life->remainingSeconds > 0) indexStack(e, item, at, false);
    });
    bool hyperKill=false,hyperEternalRoll=false;
    bool anyUltraOrHigher = false;
    Rarity bossFloor = Rarity::Common;
    std::vector<std::string> bossFloorPaid;
    const auto markBossFloorPaid = [&](Entity player) {
        const auto* account = world.tryGet<PlayerAccount>(player);
        if (account && !account->userId.empty() &&
            std::find(bossFloorPaid.begin(), bossFloorPaid.end(), account->userId) == bossFloorPaid.end())
            bossFloorPaid.push_back(account->userId);
    };
    std::vector<Entity> reducedClaimants;
    std::vector<Entity> filteredClaimants;
    bool waveKill = false;
    Rng waveRewardRng = rng;
    std::vector<Entity> waveClaimants;
    const auto reserveWaveCopies = [&](Rarity rarity, std::size_t requested) {
        constexpr double eternalWindowMillis = 12.0 * 60.0 * 1000.0;
        constexpr double hyperWindowMillis = 60.0 * 60.0 * 1000.0;
        const int tier = petalTier(rarity);
        if (!waveKill || requested == 0 || tier < rarityIndex(Rarity::Unique)) return requested;
        if (tier >= rarityIndex(Rarity::Apex)) {
            if (nowMillis < waveHyperCopyReady_) return std::size_t{0};
            waveHyperCopyReady_ = nowMillis + hyperWindowMillis;
            return std::size_t{1};
        }
        std::size_t granted = 0;
        for (double& ready : waveEternalCopiesReady_) {
            if (granted == requested) break;
            if (nowMillis < ready) continue;
            ready = nowMillis + eternalWindowMillis;
            ++granted;
        }
        return granted;
    };
    // Multiply stack quantities after eligibility, never the personal jackpot roll.
    int stackCopies = 1;
    std::vector<Entity> passengers, ordinaryClaims, bonusClaims;
    const auto stackDrop = [&](std::uint16_t petal, Rarity rarity, Vec2 at, Realm realm,
                               const std::vector<Entity>& claimants) {
        rarity=payoutDropRarity(rarity,hyperKill?Rarity::Apex:Rarity::Common);
        if(hyperKill&&rarity==Rarity::Unique&&!hyperEternalRoll)return;
        if (petal == kNoPetal) return;
        // Thin the weak shares after rolling. This also halves special
        // guaranteed copies, while preserving the shared loot roll.
        if (!reducedClaimants.empty()) {
            filteredClaimants.clear();
            for (Entity claimant : claimants) {
                if (std::find(reducedClaimants.begin(), reducedClaimants.end(), claimant) !=
                        reducedClaimants.end() &&
                    !rng.chance(kHyperLowRewardTenths / 10.0)) continue;
                filteredClaimants.push_back(claimant);
            }
        }
        const auto& candidates = reducedClaimants.empty() ? claimants : filteredClaimants;
        const auto granted = reserveWaveCopies(rarity, candidates.size());
        if (granted == 0) return;
        if (granted < candidates.size()) {
            waveClaimants = candidates;
            for (std::size_t i = 0; i < granted; ++i) {
                const auto chosen = i + waveRewardRng.below(waveClaimants.size() - i);
                std::swap(waveClaimants[i], waveClaimants[chosen]);
            }
            waveClaimants.resize(granted);
        }
        const auto& eligible = granted < candidates.size() ? waveClaimants : candidates;
        if (rarityIndex(rarity) >= rarityIndex(Rarity::Ultra)) anyUltraOrHigher = true;
        if (bossFloor != Rarity::Common && rarityIndex(rarity) >= rarityIndex(bossFloor))
            for (const Entity player : eligible) markBossFloorPaid(player);
        const auto emit = [&](const std::vector<Entity>& eligible, int copies) {
            StackEntry* merge = nullptr;
            std::size_t first = stackOrder;
            const int cellX=static_cast<int>(std::floor(at.x/150.0));
            const int cellY=static_cast<int>(std::floor(at.y/150.0));
            for(int dx=-1;dx<=1;++dx)for(int dy=-1;dy<=1;++dy) {
              const auto bucket=stackable.find({static_cast<unsigned>(realm),petal,rarityIndex(rarity),cellX+dx,cellY+dy});
              if(bucket==stackable.end())continue;
              for (auto& entry : bucket->second) {
                if (entry.order >= first) break;
                const Entity e = entry.entity;
                auto& item = world.get<DropItem>(e);
                const auto& position = world.get<Transform>(e);
                 if (item.configIndex != petal || item.rarity != rarity || position.realm != realm ||
                     item.quantity > static_cast<std::uint32_t>(kMaxStackCount - copies) ||
                    distanceSq(position.position, at) > 150.0 * 150.0 ||
                    item.eligible.size() != eligible.size()) continue;
                bool same = true;
                for (Entity player : eligible) {
                    const auto* account = world.tryGet<PlayerAccount>(player);
                    if (!claimed(item.eligible, player, account ? account->connection : 0)) same = false;
                }
                if (!same) continue;
                merge = &entry;
                first = entry.order;
                break;
              }
            }
            // Preserve the old first-match ordering even across cell boundaries.
            if (merge != nullptr) {
                const Entity e = merge->entity;
                auto& item=world.get<DropItem>(e);
                item.quantity += copies;
                world.get<Lifetime>(e).remainingSeconds =
                    kDropLifetimeByRarity[static_cast<std::size_t>(rarityIndex(rarity))];
                if (!merge->fresh) {
                    fresh_.push_back(e);
                    merge->fresh = true;
                }
                return;
            }
            const Entity e = spawnDrop(world, petal, rarity, at, realm, eligible);
            world.get<DropItem>(e).quantity = copies;
            fresh_.push_back(e);
            indexStack(e, world.get<DropItem>(e), world.get<Transform>(e), true);
        };
        if (passengers.empty()) return emit(eligible, stackCopies);
        // Split only after thinning. Keep the same shared roll and RNG order.
        ordinaryClaims.clear();
        bonusClaims.clear();
        for (auto player : eligible) {
            const bool carried = std::find(passengers.begin(), passengers.end(), player) != passengers.end();
            (carried ? ordinaryClaims : bonusClaims).push_back(player);
        }
        if (!ordinaryClaims.empty()) emit(ordinaryClaims, 1);
        if (!bonusClaims.empty()) emit(bonusClaims, stackCopies);
    };
    // Once for the tick, not once per corpse: the conversion below asks for it
    // on every drop of every kill.
    const auto legacyOrb = content.petalIndex("magic_orb");
    const std::uint16_t magicOrb = legacyOrb!=kInvalidIndex?legacyOrb:content.petalIndex("mana_orb");
    for (const Entity corpse : corpseList_) {
        const MobType* type = world.tryGet<MobType>(corpse);
        const Transform* transform = world.tryGet<Transform>(corpse);
        if (type == nullptr || transform == nullptr) continue;
        if (world.has<StemCellOffspring>(corpse)) {
            world.add<LootAwarded>(corpse);
            continue;
        }
        if (const auto* subdivision = world.tryGet<CancerSubdivision>(corpse);
            subdivision && subdivision->spawnedCopy) {
            world.add<LootAwarded>(corpse);
            continue;
        }
        const auto* wave = world.tryGet<WaveEnemy>(corpse);
        waveKill = wave != nullptr;
        if (!wave && isWaveRealm && isWaveRealm(transform->realm)) {
            world.add<LootAwarded>(corpse);
            continue;
        }
        const auto waveNumber = wave ? wave->round : 0;
        if (wave && !wave->canDrop) {
            world.add<LootAwarded>(corpse);
            continue;
        }
        const bool apexKill = type->rarity == Rarity::Ascendant;
        const auto* wire = apexKill ? world.tryGet<Replicated>(corpse) : nullptr;
        stackCopies = wire && wire->rarity == Rarity::Zenith ? kUniqueMobDropCopies : 1;
        const auto* finisher = apexKill ? world.tryGet<PlayerAccount>(world.get<Dead>(corpse).killer) : nullptr;
        const std::string finisherAccount = finisher ? finisher->userId : std::string{};
        hyperKill = type->rarity == Rarity::Apex || apexKill;
        reducedClaimants.clear();

        // Read the corpse out in full first. Everything below is a structural
        // change, and these pointers are into an archetype column. The realm
        // too: adding LootAwarded moves the corpse out of its row, and the
        // corpse swapped into that row may be standing on another map.
        const std::uint16_t mobIndex = type->configIndex;
        const Rarity mobRarity = apexKill ? Rarity::Apex : type->rarity;
        const int standardSlots = lootSlotsForRarity(mobRarity);
        const int lootSlots = wave && wave->lootSlots > 0 ? wave->lootSlots
                                                         : standardSlots;
        const Vec2 at = transform->position;
        const Realm realm = transform->realm;
        const bool guardedScatter = terrain && protectDropScatter && protectDropScatter(realm);
        // The ordinary resolver can push a pile into a room on the other side
        // of a pyramid partition. Keep both authored and legacy drops on the
        // corpse side of the wall while preserving the same random draws.
        const auto scatterDrop = [&](Vec2 offset) {
            return guardedScatter
                ? terrain->resolveLinkedCircle(at, offset, kDropWallRadius, realm)
                : at + offset;
        };
        const Health* health = world.tryGet<Health>(corpse);
        const double maxHealth = health != nullptr ? health->max : 0.0;
        const double damageFloor = apexKill ? lootDamageFloor(maxHealth) :
                                                    lootDamageFloor(mobRarity, maxHealth);

        // Loot slots go to the highest positive contributors, just like XP.
        ranked_.clear();
        eligible_.clear();
        if (const Bounty* bounty = world.tryGet<Bounty>(corpse)) {
            for (const Bounty::Share& share : bounty->contributors) {
                if (share.damage <= 0.0) continue;
                // Refresh the body across death / title rejoin (connection key).
                // A contributor whose session is GONE still burns one of the
                // tier's slots: nobody is promoted into the gap. Only a live
                // entity that is not a flower is refused.
                const Bounty::Share live = refreshedShare(world, share);
                if (world.isAlive(live.player) && !world.has<PlayerTag>(live.player)) continue;
                ranked_.push_back(live);
            }
            // Stable: contributors are stored in first-hit order and the
            // reference's sort is specified stable, so on an exact damage tie
            // the slot at the cut belongs to whoever landed their damage first.
            // The order matters beyond the cut too -- the credit fallback below
            // reads the top of this list.
            std::stable_sort(ranked_.begin(), ranked_.end(), [](const auto& a, const auto& b) {
                return a.damage > b.damage;
            });
            selectLootRecipients(ranked_, lootSlots, squads, eligible_,
                                 damageFloor);
        }

        const auto addInheritedClaims = [&](std::vector<Entity>& eligible) {
            if (const auto* inherited = world.tryGet<InheritedLootClaims>(corpse)) {
                for (const auto& claim : inherited->recipients) {
                    const Entity player = liveContributorBody(world, {claim.player, claim.owner, 0.0});
                    if (player != NULL_ENTITY &&
                        std::find(eligible.begin(), eligible.end(), player) == eligible.end())
                        eligible.push_back(player);
                }
            }
        };
        addInheritedClaims(eligible_);

        // A common mob rolls its authored rows one by one; everything above
        // it leaves one of every drop it has, from the merged table.
        std::vector<DropTables::Entry> garbageTable;
        const bool visibleGarbage = content.mob(mobIndex).id == "garbage" && !content.garbageDropRates().empty();
        const auto square = visibleGarbage ? content.petalIndex("square") : kInvalidIndex;
        const auto isBagSquare = [square](std::uint16_t petal) {
            return square != kInvalidIndex && petal == square;
        };
        if (visibleGarbage) {
            const auto* id = world.tryGet<NetId>(corpse);
            const auto contents = garbageContents(garbageEligiblePetals(content,mobRarity),id ? id->value : 0,at,&content);
            for (const auto& item : contents) {
                DropTables::Entry entry;entry.petalIndex=item.index;entry.probability=1;
                entry.rates=content.garbageDropRates();
                const auto minimum=content.petal(item.index).minRarity;
                for (auto& rates : entry.rates) {
                    if (isBagSquare(item.index)) {
                        // Keep the bag's odds and guaranteed payout, grading every Square as Common.
                        for (auto& rate : rates) rate.rarity = Rarity::Common;
                    }
                    rates.erase(std::remove_if(rates.begin(), rates.end(),
                        [&](const DropRate& r) { return rarityIndex(r.rarity) < rarityIndex(minimum); }), rates.end());
                }
                garbageTable.push_back(std::move(entry));
            }
        }
        std::vector<std::vector<Entity>> garbagePaid(garbageTable.size());
        const std::vector<DropTables::Entry>& table = visibleGarbage ? garbageTable : mobRarity == Rarity::Common
                                                          ? tables_.forMob(mobIndex)
                                                          : tables_.guaranteedForMob(mobIndex);

        // Marked before a single drop is rolled: a corpse with an empty table
        // must be just as finished as one that paid out.
        world.add<LootAwarded>(corpse);
        if (eligible_.empty()) continue;

        // Resolve rights from surviving eligible contributors, rather than
        // requiring the last hitter or first ledger body to still exist.
        // A stale final hitter must not erase the rewards earned by remaining
        // contributors, including a splitter whose credited half has died.
        const bool hasClaimant = std::any_of(eligible_.begin(), eligible_.end(),
            [&](Entity player) { return world.has<PlayerTag>(player); });
        if (!hasClaimant) continue;

        // A worn magic orb rewrites what this mob leaves behind: everything
        // with a magic form drops as that form instead, and nothing gets past
        // the ORB'S OWN TIER. A common orb turns every leaf this mob would
        // have dropped into a common magic leaf and nothing else -- no
        // ordinary leaf, and no magic leaf above common -- so the way to farm
        // better magic petals is to carry a better orb.
        //
        // Read off EACH eligible flower, and applied to that flower's copy
        // alone: an orb is a bonus its wearer carries, not a rule for the whole
        // kill. So a petal with a magic form splits into one drop per orb tier
        // among the eligible -- the flowers with no orb share the ordinary one
        // -- each reserved for its own group, which replication already hides
        // from everybody else. kRarityCount is "no orb worn", which is almost
        // every flower in the game, and then nothing splits.
        const auto baseEligible=eligible_;
        passengers.clear();
        if (stackCopies > 1) {
            for (auto player : baseEligible) {
                if (maxHealth <= 0 || std::none_of(ranked_.begin(), ranked_.end(),
                        [&](const Bounty::Share& share) {
                            return share.player == player && share.damage >= damageFloor;
                        })) passengers.push_back(player);
            }
        }
        // The support petal uses the same recipients and high-tier copy budget.
        if (waveNumber >= 101) {
            const auto avocado = content.petalIndex("avocado");
            if (avocado != kInvalidIndex && rng.chance(0.02))
                stackDrop(avocado, mobRarity, at, realm, baseEligible);
        }
        anyUltraOrHigher = false;
        bossFloorPaid.clear();
        bossFloor = hyperKill && !wave && !visibleGarbage &&
                    !world.has<InheritedLootClaims>(corpse) &&
                    allowsBossParticipationFloor && allowsBossParticipationFloor(realm)
            ? (apexKill ? Rarity::Unique : Rarity::Super) : Rarity::Common;
        const double personalDamageFloor = lootDamageFloor(maxHealth);
        const auto qualifiesPersonally = [&](Entity claimant, const PlayerAccount& account) {
            const auto* location = world.tryGet<Transform>(claimant);
            return account.connection != 0 && !account.userId.empty() && location &&
                location->realm == realm && std::any_of(ranked_.begin(), ranked_.end(),
                    [&](const Bounty::Share& share) {
                        return (share.owner == account.connection || share.player == claimant) &&
                               share.damage >= personalDamageFloor;
                    });
        };
        const Rarity rewardRarity = personalBossRewardRarity(apexKill ? Rarity::Ascendant : mobRarity);
        if (rewardRarity != Rarity::Common && !table.empty()) {
            std::vector<const DropTables::Entry*> rewardPool;
            for (const auto& entry : table) {
                if (entry.kind == DropTables::Kind::RandomPetal ||
                    (entry.petalIndex < content.petalCount() &&
                     !isBagSquare(entry.petalIndex) &&
                     allowsAuthoredApexReward(content.petal(entry.petalIndex)) &&
                     petalComesAt(content.petal(entry.petalIndex), rewardRarity))) {
                    rewardPool.push_back(&entry);
                }
            }
            std::vector<Entity> rewardEligible;
            if (!apexKill && !rewardPool.empty()) {
                selectLootRecipients(ranked_, lootSlots, squads, rewardEligible,
                                     personalDamageFloor);
                addInheritedClaims(rewardEligible);
            }
            std::vector<std::string> paidAccounts;
            for (const Entity claimant : (apexKill ? baseEligible : rewardEligible)) {
                if (rewardPool.empty()) break;
                const auto* account = world.tryGet<PlayerAccount>(claimant);
                if (!account || !qualifiesPersonally(claimant, *account) ||
                    std::find(paidAccounts.begin(), paidAccounts.end(), account->userId) != paidAccounts.end())
                    continue;
                paidAccounts.push_back(account->userId);
                const double chance = apexKill && account->userId == finisherAccount
                    ? kApexFinisherPetalDropChance : kApexPetalDropChance;
                if (!rng.chance(chance)) continue;
                // One personal roll per kill. Magic conversion only changes the
                // selected type, so it cannot change the odds or rarity.
                const auto* entry = rewardPool[rng.below(rewardPool.size())];
                auto petal = entry->kind == DropTables::Kind::RandomPetal
                    ? tables_.randomPetal(rng, rewardRarity) : entry->petalIndex;
                if (petal == kInvalidIndex) continue;
                const auto magic = entry->magicPetal != kNoPetal
                    ? entry->magicPetal : content.magicFormOf(petal);
                const int orbTier = filteredTier(world, claimant, petal, wornOrbTier(world, content, claimant, magicOrb));
                if (magic < content.petalCount() && orbTier != kRarityCount &&
                    orbTier >= rarityIndex(content.petal(magic).minRarity)) petal = magic;
                if (reserveWaveCopies(rewardRarity, 1) == 0) continue;
                const Entity drop = spawnDrop(world, petal, rewardRarity, at, realm, {claimant});
                if (drop != NULL_ENTITY) {
                    auto& item = world.get<DropItem>(drop);
                    item.humansOnly = true;
                    item.singleCopy = true;
                    if (bossFloor != Rarity::Common) markBossFloorPaid(claimant);
                    fresh_.push_back(drop);
                }
            }
        }
        std::vector<std::uint16_t> hyperEternalPool;
        std::vector<HyperEternalDropWeight> hyperWeights;
        if(hyperKill)for(const auto& entry:table)
            if(entry.petalIndex!=kInvalidIndex&&!isBagSquare(entry.petalIndex)&&petalComesAt(content.petal(entry.petalIndex),Rarity::Unique)&&
               std::find(hyperEternalPool.begin(),hyperEternalPool.end(),entry.petalIndex)==hyperEternalPool.end())
            {
                hyperEternalPool.push_back(entry.petalIndex);
                hyperWeights.push_back(hyperEternalDropWeight(entry.rates, content.petal(entry.petalIndex).minRarity));
            }
        struct ClaimantRolls {
            int trials;
            int orbTier;
        };
        std::vector<ClaimantRolls> claimantRolls;
        claimantRolls.reserve(baseEligible.size());
        int trials = 0;
        for(const auto claimant:baseEligible) {
            const int bonus=bonusMultiplier
                ? clamp(bonusMultiplier(claimant),1,3) : 1;
            const int orbTier = visibleGarbage ? kRarityCount : wornOrbTier(world,content,claimant,magicOrb);
            int rolls = bonusLootTrialsForRarity(mobRarity, bonus, visibleGarbage);
            if (hyperKill) {
                const auto* account = world.tryGet<PlayerAccount>(claimant);
                const int tenths = hyperRewardTenths(world.get<Bounty>(corpse), claimant,
                    account ? account->connection : 0, maxHealth,
                    account ? std::string_view(account->userId) : std::string_view{});
                if (tenths < 10) {
                    reducedClaimants.push_back(claimant);
                } else if (tenths > 10) {
                    const int scaled = rolls * tenths;
                    rolls = scaled / 10;
                    const int remainder = scaled % 10;
                    if (remainder != 0 && rng.chance(remainder / 10.0)) ++rolls;
                }
            }
            claimantRolls.push_back({rolls,orbTier});
            trials = std::max(trials, rolls);
        }
        const int baseTrials=baseLootTrialsForRarity(mobRarity);
        const auto eternalChances=hyperEternalChances(hyperWeights,
            (apexKill ? kAscendantEternalDropBudget : kHyperEternalDropBudget) / baseTrials);
        const bool grouped=std::any_of(table.begin(),table.end(),[](const auto& e){return e.rollGroup!=0;});
        const bool legacy=std::any_of(table.begin(),table.end(),[](const auto& e){return e.rates.empty();});
        // Regroup independently per original item, preserving the shared roll.
        std::vector<int> rowOrbs;
        const auto filterRow = [&](std::uint16_t source) {
            rowOrbs.resize(eligible_.size());
            for (std::size_t i = 0; i < eligible_.size(); ++i)
                rowOrbs[i] = filteredTier(world, eligible_[i], source, eligibleOrbs_[i]);
        };
        for (int trial=0;trial<trials;++trial) {
            eligible_.clear();eligibleOrbs_.clear();bool anyOrb=false;
            for(std::size_t i=0;i<baseEligible.size();++i) {
                const auto& claimant=claimantRolls[i];
                if(trial>=claimant.trials)continue;
                eligible_.push_back(baseEligible[i]);
                eligibleOrbs_.push_back(claimant.orbTier);
                anyOrb=anyOrb||claimant.orbTier!=kRarityCount;
            }
            // One shared Eternal roll across all rows in this trial.
            std::size_t eternalPick=hyperEternalPool.size();
            if(hyperKill&&!hyperEternalPool.empty()) {
                double roll=rng.unit();
                for(std::size_t i=0;i<eternalChances.size();++i)
                    if((roll-=eternalChances[i])<0){eternalPick=i;break;}
            }
            if(eternalPick<hyperEternalPool.size()){
                const auto petal=hyperEternalPool[eternalPick];
                hyperEternalRoll=true;
                auto magic=visibleGarbage?kInvalidIndex:content.magicFormOf(petal);
                if(!visibleGarbage)for(const auto& entry:table)
                    if(entry.petalIndex==petal && entry.magicPetal!=kNoPetal){magic=entry.magicPetal;break;}
                for(std::size_t i=0;i<eligible_.size();++i){
                    const int tier=filteredTier(world, eligible_[i], petal, eligibleOrbs_[i]);
                    const bool convert=magic!=kInvalidIndex&&tier!=kRarityCount&&tier>=rarityIndex(content.petal(magic).minRarity);
                    stackDrop(convert?magic:petal,convert?clampRarity(std::min(tier,rarityIndex(Rarity::Unique))):Rarity::Unique,at,realm,std::vector<Entity>{eligible_[i]});
                }
                hyperEternalRoll=false;
            }
            selected_.clear();
            rollTable(table, mobRarity, rng);
            const double groupRoll=grouped?rng.unit():0;
            double groupOffset=0;
            const bool gradeEveryRow = rarityIndex(mobRarity) <= rarityIndex(Rarity::Uncommon);
            const std::size_t featured = gradeEveryRow || !legacy ? 0 : pickFeatured(rng);
            for (std::size_t row = 0; row < selected_.size(); ++row) {
                const DropTables::Entry* entry = selected_[row];
                if(!entry->rates.empty()){
                    double sample=rng.unit();
                    if(entry->rollGroup){
                        sample=groupRoll-groupOffset;
                        for(const auto& rate:ratesFor(entry->rates,mobRarity))groupOffset+=rate.probability;
                        // A boosted group can cover more than one roll. Wrap the
                        // overflow so tail items keep their authored chance.
                        if (groupOffset > 1.0 && sample < 0.0)
                            sample -= std::floor(sample);
                    }
                    const auto ordinary=entry->petalIndex;
                    const auto magic=visibleGarbage?kInvalidIndex:entry->magicPetal!=kNoPetal?entry->magicPetal:content.magicFormOf(ordinary);
                    // Same underlying trial for every claimant. Orb groups
                    // receive their own conditional conversion and cap only.
                    filterRow(ordinary);
                    for(std::size_t first=0;first<eligible_.size();++first){
                        const int tier=rowOrbs[first];
                        if(std::find(rowOrbs.begin(),rowOrbs.begin()+static_cast<std::ptrdiff_t>(first),tier)!=
                           rowOrbs.begin()+static_cast<std::ptrdiff_t>(first))continue;
                        const bool convert=magic!=kInvalidIndex&&tier!=kRarityCount&&
                            tier>=rarityIndex(content.petal(magic).minRarity);
                        const auto& rates=convert&&!entry->magicRates.empty()?entry->magicRates:entry->rates;
                        int rolled=rollDropRates(rates,mobRarity,sample);
                        if(rolled<0)continue;
                        // A themed substitute can have a higher entry tier than the original roll.
                        // Keep the original reward until that roll actually reaches the substitute.
                        const bool eligibleMagic = convert && (content.petal(magic).magicDropSource.empty() ||
                            rolled >= rarityIndex(content.petal(magic).minRarity));
                        const auto petal = eligibleMagic ? magic : ordinary;
                        if(eligibleMagic)rolled=std::max(rarityIndex(content.petal(petal).minRarity),std::min(rolled,tier));
                        const auto rarity=clampRarity(rolled);
                        if(!petalComesAt(content.petal(petal),rarity))continue;
                        orbGroup_.clear();
                        for(std::size_t j=first;j<eligible_.size();++j)if(rowOrbs[j]==tier)orbGroup_.push_back(eligible_[j]);
                        const Vec2 scatter{rng.range(-50.0, 50.0), rng.range(-50.0, 50.0)};
                        stackDrop(petal, rarity, scatterDrop(scatter), realm, orbGroup_);
                        if(visibleGarbage) {
                            auto& paid=garbagePaid[static_cast<std::size_t>(entry-garbageTable.data())];
                            for(const auto claimant:orbGroup_)if(std::find(paid.begin(),paid.end(),claimant)==paid.end())paid.push_back(claimant);
                        }
                    }
                    continue;
                }
                const bool graded = gradeEveryRow || row == featured;
                const Rarity base = graded
                    ? scaleDropRarity(clampRarity(entry->rarityOffset), mobRarity, rng)
                    : chaffDropRarity(mobRarity);
                Rarity rarity = graded ? finishDropRarity(base, mobRarity, rng) : base;
                // Legacy custom rows have no authored CDF. Hyper must use the
                // same Ultra body / 1.5% Super tail as ordinary high-tier rows,
                // rather than making every chaff row a guaranteed Super.
                if (hyperKill) rarity = rng.chance(.015) ? Rarity::Super : Rarity::Ultra;
                // The Random sentinel resolves per COPY, not per row.
                std::uint16_t petalIndex = entry->kind == DropTables::Kind::RandomPetal
                                               ? tables_.randomPetal(rng, rarity)
                                               : entry->petalIndex;
                // A petal that does not come at the tier this copy rolled is
                // not dropped at all -- not lifted to its floor, which would
                // turn a common spider's third eye into a legendary one.
                if (!petalComesAt(content.petal(petalIndex), rarity)) continue;
                const std::uint16_t magic =
                    anyOrb ? content.magicFormOf(petalIndex) : kInvalidIndex;
                const Vec2 scatter{rng.range(-50.0, 50.0), rng.range(-50.0, 50.0)};
                const Vec2 dropAt = scatterDrop(scatter);
                if (magic == kInvalidIndex) {
                    stackDrop(petalIndex, rarity, dropAt, realm, eligible_);
                    continue;
                }
                filterRow(petalIndex);
                for (std::size_t first = 0; first < eligible_.size(); ++first) {
                    const int tier = rowOrbs[first];
                    // One drop per tier, placed when its first member comes up.
                    if (std::find(rowOrbs.begin(),
                                  rowOrbs.begin() + static_cast<std::ptrdiff_t>(first),
                                  tier) != rowOrbs.begin() +
                                               static_cast<std::ptrdiff_t>(first)) {
                        continue;
                    }
                    orbGroup_.clear();
                    for (std::size_t j = first; j < eligible_.size(); ++j) {
                        if (rowOrbs[j] == tier) orbGroup_.push_back(eligible_[j]);
                    }
                    std::uint16_t groupPetal = petalIndex;
                    Rarity groupRarity = rarity;
                    if (tier != kRarityCount) {
                        groupPetal = magic;
                        // The gate. Applied AFTER the ordinary roll rather than
                        // instead of it, so a low orb does not also flatten the
                        // odds -- it caps what those odds can produce.
                        if (rarityIndex(groupRarity) > tier) groupRarity = clampRarity(tier);
                    }
                    stackDrop(groupPetal, groupRarity, dropAt, realm, orbGroup_);
                }
            }
        }
        if (bossFloor != Rarity::Common) {
            // Use the mob's own eligible items. Random jackpot rows and
            // ordinary rows with no chance at this grade cannot supply a floor.
            std::vector<std::pair<const DropTables::Entry*, double>> floorPool;
            double total = 0.0;
            for (const auto& entry : table) {
                if (entry.kind == DropTables::Kind::RandomPetal ||
                    entry.petalIndex >= content.petalCount() ||
                    !petalComesAt(content.petal(entry.petalIndex), bossFloor)) continue;
                double weight = 0.0;
                if (apexKill) {
                    const auto found = std::find(hyperEternalPool.begin(), hyperEternalPool.end(), entry.petalIndex);
                    if (found != hyperEternalPool.end())
                        weight = eternalChances[static_cast<std::size_t>(found - hyperEternalPool.begin())];
                } else {
                    weight = entry.rates.empty() ? entry.probability : hyperSuperChance(entry.rates);
                }
                if (weight <= 0.0) continue;
                floorPool.emplace_back(&entry, weight);
                total += weight;
            }
            // The fallback must not shift the normal or jackpot RNG stream
            // for subsequent bosses, even on a tick that awards several kills.
            Rng floorRng = rng;
            for (const Entity claimant : baseEligible) {
                if (floorPool.empty()) break;
                const auto* account = world.tryGet<PlayerAccount>(claimant);
                if (!account || !qualifiesPersonally(claimant, *account) ||
                    std::find(bossFloorPaid.begin(), bossFloorPaid.end(), account->userId) != bossFloorPaid.end())
                    continue;
                double roll = floorRng.unit() * total;
                const auto* selected = floorPool.back().first;
                for (const auto& [entry, weight] : floorPool) {
                    if ((roll -= weight) < 0.0) { selected = entry; break; }
                }
                auto petal = selected->petalIndex;
                const auto magic = selected->magicPetal != kNoPetal
                    ? selected->magicPetal : content.magicFormOf(petal);
                const int orbTier = filteredTier(world, claimant, petal, wornOrbTier(world, content, claimant, magicOrb));
                if (magic < content.petalCount() && orbTier != kRarityCount &&
                    orbTier >= rarityIndex(bossFloor) && petalComesAt(content.petal(magic), bossFloor))
                    petal = magic;
                const Entity drop = spawnDrop(world, petal, bossFloor, at, realm, {claimant});
                if (drop == NULL_ENTITY) continue;
                auto& item = world.get<DropItem>(drop);
                item.humansOnly = true;
                item.singleCopy = true;
                item.quantity = stackCopies;
                markBossFloorPaid(claimant);
                fresh_.push_back(drop);
            }
        }

        // A wild Eternal kill can award one shared Eternal petal. The roll
        // belongs to the kill, so bonus trials, parties and splitting bodies
        // do not turn it into several independent chances.
        if (mobRarity == Rarity::Unique && !wave && !visibleGarbage &&
            !world.has<InheritedLootClaims>(corpse) && rng.chance(kWildEternalSharedPetalDropChance)) {
            std::vector<Entity> recipients;
            for (const Entity claimant : baseEligible) {
                const auto* account = world.tryGet<PlayerAccount>(claimant);
                if (account && qualifiesPersonally(claimant, *account)) recipients.push_back(claimant);
            }
            std::vector<std::uint16_t> pool;
            for (const auto& entry : table) {
                const auto petal = entry.petalIndex;
                if (entry.kind != DropTables::Kind::RandomPetal && petal < content.petalCount() &&
                    allowsAuthoredApexReward(content.petal(petal)) &&
                    petalComesAt(content.petal(petal), Rarity::Unique) &&
                    std::find(pool.begin(), pool.end(), petal) == pool.end()) {
                    pool.push_back(petal);
                }
            }
            if (!recipients.empty() && !pool.empty()) {
                const auto petal = pool[rng.below(pool.size())];
                const Entity drop = spawnDrop(world, petal, Rarity::Unique, at, realm, recipients);
                if (drop != NULL_ENTITY) {
                    auto& item = world.get<DropItem>(drop);
                    item.humansOnly = true;
                    item.singleCopy = true;
                    anyUltraOrHigher = true;
                    fresh_.push_back(drop);
                }
            }
        }

        // The shared Eternal reward above already establishes who may contest
        // a single item. Reuse that personal floor for this shared fallback.
        const auto& mobId = content.mob(mobIndex).id;
        const auto* ambient = world.tryGet<AmbientMob>(corpse);
        const auto* part = world.tryGet<BodySegment>(corpse);
        if (!anyUltraOrHigher && mobRarity == Rarity::Unique && !wave &&
            allowsEternalMobFallback && allowsEternalMobFallback(realm) &&
            allowsBossParticipationFloor && allowsBossParticipationFloor(realm) &&
            ambient && ambient->zone != kInvalidIndex && (!part || part->head) &&
            !world.has<Pet>(corpse) && !world.has<InheritedLootClaims>(corpse) &&
            (mobId == "void_white_hole" || mobId == "void_ufo" ||
             mobId == "arctic_ice_dragon" || mobId == "arctic_centipede")) {
            std::vector<Entity> recipients;
            for (const auto claimant : baseEligible) {
                const auto* account = world.tryGet<PlayerAccount>(claimant);
                const auto* life = world.tryGet<Health>(claimant);
                if (account && life && life->alive() && !world.has<Dead>(claimant) &&
                    qualifiesPersonally(claimant, *account)) recipients.push_back(claimant);
            }

            // Draw from a copy, so the extra 25% chance does not shift
            // the ordinary drops or the current shared Eternal lottery.
            Rng fallbackRng = rng;
            if (!recipients.empty() && fallbackRng.chance(0.25)) {
                // Take only same-species items already authored to occur at
                // Ultra from its Super form. Do not promote a random or
                // Super-only row, or create an Ultra magic form.
                std::vector<std::pair<std::uint16_t, double>> pool;
                double total = 0.0;
                for (const auto& entry : table) {
                    const auto petal = entry.petalIndex;
                    if (entry.kind == DropTables::Kind::RandomPetal || petal >= content.petalCount() ||
                        !allowsAuthoredApexReward(content.petal(petal)) ||
                        !petalComesAt(content.petal(petal), Rarity::Ultra)) continue;
                    double weight = 0.0;
                    for (const auto& rate : ratesFor(entry.rates, Rarity::Super))
                        if (rate.rarity == Rarity::Ultra) weight += rate.probability;
                    if (weight <= 0.0) continue;
                    pool.emplace_back(petal, weight);
                    total += weight;
                }
                if (!pool.empty()) {
                    double roll = fallbackRng.unit() * total;
                    auto petal = pool.back().first;
                    for (const auto& [item, weight] : pool)
                        if ((roll -= weight) < 0.0) { petal = item; break; }
                    const Entity drop = spawnDrop(world, petal, Rarity::Ultra, scatterDrop({}), realm, recipients);
                    if (drop != NULL_ENTITY) {
                        auto& item = world.get<DropItem>(drop);
                        item.humansOnly = true;
                        item.singleCopy = true;
                        fresh_.push_back(drop);
                    }
                }
            }
        }

        // Each visible type is guaranteed once for each entitled account. The
        // ordinary rarity trials, including any claimant bonus, run first. Only a type
        // that missed every trial gets one conditional, normally graded copy.
        for(std::size_t i=0;i<garbageTable.size();++i) {
            std::vector<Entity> missing;
            for(const auto claimant:baseEligible)
                if(std::find(garbagePaid[i].begin(),garbagePaid[i].end(),claimant)==garbagePaid[i].end())missing.push_back(claimant);
            if(missing.empty())continue;
            const auto& entry=garbageTable[i];double total=0;
            for(const auto& rate:ratesFor(entry.rates,mobRarity))total+=rate.probability;
            if(total<=0)continue;
            const int rolled=rollDropRates(entry.rates,mobRarity,rng.unit()*total);
            if(rolled>=0)stackDrop(entry.petalIndex,clampRarity(rolled),at+Vec2{rng.range(-50.0,50.0),rng.range(-50.0,50.0)},realm,missing);
        }
    }
}

void LootSystem::rollTable(const std::vector<DropTables::Entry>& table, Rarity mobRarity,
                           Rng& rng) {
    // Common mobs roll every row independently, so they can never beat the
    // full set a rarer mob hands out -- and a common kill can still leave
    // nothing at all.
    if (mobRarity == Rarity::Common) {
        for (const DropTables::Entry& entry : table) {
            if(!entry.rates.empty()){selected_.push_back(&entry);continue;}
            if (rng.chance(entry.probability)) selected_.push_back(&entry);
        }
        return;
    }

    // Every mob above common leaves one of every drop it has. Nothing is
    // rolled here: above unusual `probability` is spent in pickFeatured on
    // WHICH row is the graded drop, so a low-probability row is not a rare
    // drop any more, it is a reliably WEAK one. The table handed in is the
    // merged one, so two authored lines naming one petal are one drop rather
    // than two.
    for (const DropTables::Entry& entry : table) {
        // Random jackpot rows are not ordinary guaranteed item types. Their
        // authored chance must survive the non-Common merged-table path.
        if (entry.rates.empty() &&
            (mobRarity == Rarity::Apex || entry.kind == DropTables::Kind::RandomPetal) &&
            !rng.chance(entry.probability)) continue;
        selected_.push_back(&entry);
    }
}

std::size_t LootSystem::pickFeatured(Rng& rng) const {
    // Explicit CDF rows already choose their own rarity and never consume
    // the one legacy graded slot. Keep selected_ indices so the caller can
    // still process every authored row in its original order.
    double total = 0.0;
    std::size_t fallback = selected_.size();
    for (std::size_t i = 0; i < selected_.size(); ++i) {
        if (!selected_[i]->rates.empty()) continue;
        fallback = i;
        total += selected_[i]->probability;
    }
    if (total <= 0.0) return fallback;
    double roll = rng.unit() * total;
    for (std::size_t i = 0; i < selected_.size(); ++i) {
        if (!selected_[i]->rates.empty()) continue;
        roll -= selected_[i]->probability;
        if (roll <= 0.0) return i;
    }
    return fallback;
}

} // namespace flix

#include "server/systems/npcs.h"

#include <algorithm>

#include "server/systems/mob_ai.h"
#include "server/systems/movement.h"
#include "shared/net/protocol.h"
#include "shared/game/assembler.h"

namespace flix {
namespace {
std::vector<std::uint8_t> availableRecipes(const MobConfig& config,
                                          const ContentRegistry& content,Rarity rarity) {
    std::vector<std::uint8_t> result;
    for(std::size_t i=0;i<config.npc.recipes.size();++i) {
        const auto& recipe=config.npc.recipes[i];bool valid=true;
        for(const auto& input:recipe.inputs)
            valid=valid&&petalComesAt(content.petal(input.petal),rarity);
        for(const auto& output:recipe.outputs)
            valid=valid&&petalComesAt(content.petal(output.petal),recipe.outputRarity.value_or(rarity));
        if(valid)result.push_back(static_cast<std::uint8_t>(i));
    }
    return result;
}
}

void NpcSystem::bind(World& world) {
    if (boundWorld_ == &world) return;
    boundWorld_ = &world;
    npcs_.emplace(world);
}

void NpcSystem::loadSites(const WorldMaps& maps, const ContentRegistry& content,
                          std::vector<std::string>& warnings) {
    sites_.clear();
    for (std::size_t slot = 0; slot < maps.maps().size(); ++slot) {
        const MapData& map = maps.maps()[slot];
        for (const MapElement& element : map.elements()) {
            if (element.kind != MapElementKind::Npc) continue;
            const std::uint16_t mobIndex = content.mobIndex(element.npcId);
            if (mobIndex == kInvalidIndex) {
                warnings.push_back("map " + map.id() + ": npc \"" + element.npcId +
                                   "\" is not a mob in mobs.json; nothing stands there");
                continue;
            }
            // A mob with no `npc` block has never said what it is as an NPC --
            // which side it is on, what it offers -- and is almost certainly a
            // typo for the one that was meant.
            if (!content.mob(mobIndex).npc.present) {
                warnings.push_back("map " + map.id() + ": \"" + element.npcId +
                                   "\" is not an NPC (mobs.json gives it no `npc` block); "
                                   "nothing stands there");
                continue;
            }
            Site site;
            site.realm = map.realm();
            // A point object's box is the point itself; an area's NPC is put
            // down somewhere inside it when placed, and until then the box's
            // middle is as good an answer to "where" as any.
            site.roams = element.npcRoams();
            site.position = site.roams ? element.centre() : Vec2{element.bounds.x, element.bounds.y};
            site.area = element.bounds;
            site.outline = element.polygon;
            site.mobIndex = mobIndex;
            if (content.mob(mobIndex).npc.service==NpcService::Assembler) {
                const int first = element.npcEveryRarity ? 0 : rarityIndex(element.npcRarity);
                const int last = element.npcEveryRarity ? rarityIndex(Rarity::Unique) : first;
                for (int tier=first; tier<=last && tier<=rarityIndex(Rarity::Unique); ++tier) {
                    site.rarity=static_cast<Rarity>(tier);
                    if (element.npcEveryRarity)
                        site.position = Vec2{element.bounds.x + (tier%3)*420.0,
                                             element.bounds.y + (tier/3)*420.0};
                    if (std::none_of(sites_.begin(),sites_.end(),[&](const Site& old){
                        return old.realm==site.realm && old.mobIndex==mobIndex && old.rarity==site.rarity;
                    })) sites_.push_back(site);
                }
                if (element.npcEveryRarity && map.id() == "computer") {
                    site.position = Vec2{element.bounds.x, element.bounds.y + 3 * 420.0};
                    for (Rarity tier : {Rarity::Ascendant, Rarity::PermanentHyper}) {
                        site.rarity = tier;
                        sites_.push_back(site);
                        site.position.x += 420.0;
                    }
                }
                continue;
            }
            if (!element.npcEveryRarity) {
                site.rarity = element.npcRarity;
                sites_.push_back(site);
                continue;
            }
            // "all": a site per ladder tier, each holding one NPC. Universal
            // is no rung of the ladder -- nothing stands there unasked.
            for (int tier = 0; tier < kLadderRarityCount; ++tier) {
                site.rarity = static_cast<Rarity>(tier);
                sites_.push_back(site);
            }
        }
    }
}

double NpcSystem::npcRadius(const ContentRegistry& content, std::uint16_t mobIndex,
                            Rarity rarity) {
    if (mobIndex >= content.mobCount()) return kMobBaseRadius;
    const MobConfig& config = content.mob(mobIndex);
    rarity = clampRarity(std::max(rarityIndex(rarity), rarityIndex(config.minRarity)));
    const double radius = content.mobStats(mobIndex, rarity).radius;
    if (config.npc.service == NpcService::Assembler) return std::min(60.0, radius);
    // A dummy placed as an NPC shrinks with its tier exactly as one a band
    // plants does (MobConfig::fixtureSizeScale).
    return (radius > 0.0 ? radius : kMobBaseRadius) * config.fixtureSizeScale(rarity);
}

Vec2 NpcSystem::pickRoamingSpot(const Terrain& terrain, const ContentRegistry& content,
                                 const Site& site) {
    // Open, dry ground, clear of walls for the body and -- for one that
    // cruises -- a margin to wander in; then, failing that, for the body
    // alone, then any open point at all. Each pass is a fixed number of
    // draws, so a site drawn over solid rock costs a bounded search, never a
    // hang.
    const double radius = npcRadius(content, site.mobIndex, site.rarity);
    const MobConfig& config = content.mob(site.mobIndex);
    const bool cruises = !config.npc.still && config.beeFlight;
    const double margins[] = {radius + (cruises ? kNpcLeashRadius : 0.0), radius, 0.0};
    for (const double clearance : margins) {
        for (int attempt = 0; attempt < 200; ++attempt) {
            const Vec2 at{site.area.x + rng_.unit() * site.area.w,
                          site.area.y + rng_.unit() * site.area.h};
            if (!zoneContains(site.area, site.outline, at)) continue;
            if (terrain.blocked(at, site.realm) || terrain.inWater(at, site.realm)) continue;
            if (clearance > 0.0 && terrain.resolveWall(at, clearance, site.realm).collided) continue;
            return at;
        }
    }
    return site.position;
}

Entity NpcSystem::spawnNpc(World& world, const Terrain& terrain, const ContentRegistry& content,
                           std::uint16_t mobIndex, Rarity rarity, Vec2 at, Realm realm,
                           double nowMillis, std::optional<Team> side, double wallMillis) {
    bind(world);
    if (mobIndex >= content.mobCount()) return NULL_ENTITY;
    const MobConfig& config = content.mob(mobIndex);
    // The mob's own size ladder and floor, exactly as a wild one of the same
    // tier would have: an NPC and its enemy twin are the same creature. An
    // NPC alone may stand at universal -- the tier is its plate, and its stats
    // read apex (mobStats) -- because no NPC is ever rolled: one is placed.
    rarity = clampRarity(std::max(rarityIndex(rarity), rarityIndex(config.minRarity)));
    const MobStats stats = content.mobStats(mobIndex, rarity);
    const double radius = npcRadius(content, mobIndex, rarity);

    // It meets walls as a point, as its mob does, so it has to start with its
    // centre on open ground -- and one standing still is never moved again.
    const Vec2 position = terrain.resolveCircle(at, kMobWallRadius, realm);

    const Entity e = world.create();
    world.add<NpcTag>(e);
    // Facing down the screen until somebody walks up: the eye is centred on
    // nothing in particular, which reads as a creature at rest. A still one
    // faces east, its drawing's own pose, and keeps it.
    const bool still = config.npc.still;
    world.add<Transform>(e, Transform{position, still ? 0.0 : kPi * 0.5, realm});
    world.add<Body>(e, Body{radius, stats.mass});
    const Team team = side.value_or(config.npc.team);
    world.add<Faction>(e, Faction{team, false});
    // Off the players' side it is a thing to fight, and it fights back with
    // its mob's own body: the same bite, at this tier, on the mob's cadence --
    // what touching a flower costs it and what a petal striking it pays. The
    // players' own NPCs touch nobody (and canHit refuses them anyway): a mob
    // wandering through the oracle must not be bitten by it -- unless the NPC
    // wears a ring, which makes it a fighter on its side the way a flower is
    // one on the players': its body bites what its petals hit.
    const bool fighter = config.npc.wearsPetals();
    if (team != Team::Players || fighter) {
        const bool trainingDummy = config.id == "target_dummy" || config.id == "test_dummy";
        const auto contactRarity = rarity == Rarity::Ascendant ? rarity : ladderRarity(rarity);
        const double damage = trainingDummy ? stats.damage * mobContactScale(contactRarity) : stats.damage;
        world.add<ContactDamage>(e, ContactDamage{damage, kMobHitIntervalMillis});
    }
    // The ring itself is the petal system's: a loadout, one slot a petal, and
    // the ring geometry it lays them out on. Everything after that -- the fly
    // out, the orbit about this body's edge, the breaks and the reloads -- is
    // what a flower's ring does, by the same code.
    if (fighter) {
        Loadout loadout;
        for (std::size_t i = 0; i < config.npc.petals.size() && i < kLoadoutActiveSlots; ++i) {
            loadout.slots[i].configIndex = config.npc.petals[i];
            loadout.slots[i].rarity = config.npc.petalRarity;
        }
        world.add<Loadout>(e, std::move(loadout));
        world.add<PetalRing>(e);
    }
    // The mob's own pool, armour and dodge at this tier, so that an NPC on the
    // other side is hit exactly as its mob would be -- the whole point of a
    // target dummy -- and its plate reads the same pool. The pool never moves:
    // the damage path takes nothing off an NPC (CombatSystem::applyDamage).
    // Afflictions is what lets poison and a bur's strip land on one.
    world.add<Health>(e, Health{stats.health, stats.health, 0.0, 0.0});
    world.add<Armor>(e, Armor{stats.armor});
    if (stats.evasion > 0.0) world.add<Evasion>(e, Evasion{stats.evasion});
    world.add<Afflictions>(e);

    Npc npc;
    npc.configIndex = mobIndex;
    npc.rarity = rarity;
    npc.service = config.npc.service;
    npc.home = position;
    npc.serviceRadius = config.npc.service == NpcService::Assembler ? stats.radius : radius;
    npc.nextGlanceMillis = nowMillis;
    // Flies like its mob does when its mob flies like a bee, starting off on
    // a heading and a weave of its own.
    npc.still = still;
    // One recipe each, rolled here: a replaced assembler may well make
    // something else. Off the NPCs' own stream, so it moves no spawn.
    if (config.npc.hourlyRecipeSlots > 0) {
        const double epoch = assemblerClock ? assemblerClock() : assemblerEpochMillis();
        npc.recipe = assemblyRecipeAtSlot(config.npc, assemblyRotationSlot(config.npc, epoch));
        npc.nextRecipe = assemblyRecipeAtSlot(config.npc, assemblyRotationSlot(config.npc, epoch, 1));
        npc.recipeRefreshAtMillis = (wallMillis >= 0.0 ? wallMillis : nowMillis) +
            kBioAssemblerRotationMillis - std::fmod(epoch, kBioAssemblerRotationMillis);
    } else if (const auto recipes = availableRecipes(config, content, rarity); !recipes.empty()) {
        npc.recipe = recipes[rng_.below(static_cast<std::uint32_t>(recipes.size()))];
        const auto current = std::find(recipes.begin(), recipes.end(), npc.recipe);
        npc.nextRecipe = recipes[(static_cast<std::size_t>(current - recipes.begin()) + 1) % recipes.size()];
        if (npc.service == NpcService::Assembler && recipes.size() > 1) {
            // Keep the pre-expansion full rotation at 150/170 wall minutes.
            double interval = kAssemblerRecipeRefreshMillis;
            if (config.id == "assembler" || config.id == "cyber_assembler") {
                const std::size_t slots = ladderIndex(rarity) >= ladderIndex(Rarity::Ultra) ? 17 : 15;
                if (recipes.size() > slots) interval = interval * slots / recipes.size();
            }
            npc.recipeRefreshAtMillis = (wallMillis >= 0.0 ? wallMillis : nowMillis) +
                interval;
        }
    }
    npc.cruises = !still && config.beeFlight && stats.speed > 0.0;
    const BeeCruiseDrive cruise = beeCruiseDrive(stats.speed, stats.cruiseSpeed);
    npc.speed = cruise.thrust;
    npc.cruiseCeiling = cruise.ceiling;
    npc.cruise.heading = rng_.angle();
    npc.cruise.headingPickedMillis = nowMillis;
    npc.cruise.phase = rng_.angle();
    world.add<Npc>(e, npc);

    world.add<Replicated>(e, Replicated{net::EntityKind::Npc, 0, mobIndex, rarity, 0});
    if (netIds != nullptr) world.add<NetId>(e, NetId{netIds->next()});
    return e;
}

Vec2 NpcSystem::clearAssemblerPosition(const Terrain& terrain, const ContentRegistry& content,
                                       const Site& site) {
    // Its service and physical collider are deliberately different sizes.
    // Leave room for the displayed machine after the terrain moves the anchor.
    const auto visualRadius = [&](std::uint16_t index, Rarity tier) {
        const auto& config = content.mob(index);
        return content.mobStats(index, tier).radius *
               (config.visualScale > 0.0 ? config.visualScale : 1.0);
    };
    const double radius = visualRadius(site.mobIndex, site.rarity);
    const Vec2 preferred = terrain.resolveCircle(site.position, kMobWallRadius, site.realm);
    const auto clear = [&](Vec2 candidate) {
        if (terrain.resolveWall(candidate, kMobWallRadius, site.realm).collided) return false;
        bool overlaps = false;
        npcs_->each([&](Entity, NpcTag&, Npc& npc, Transform& at) {
            if (overlaps || npc.service != NpcService::Assembler || at.realm != site.realm) return;
            const double separation = radius + visualRadius(npc.configIndex, npc.rarity) + 24.0;
            overlaps = distanceSq(candidate, at.position) < separation * separation;
        });
        return !overlaps;
    };
    if (clear(preferred)) return preferred;
    for (int ring = 1; ring <= 32; ++ring) {
        for (int direction = 0; direction < 24; ++direction) {
            const Vec2 candidate = preferred + Vec2::fromAngle(kTau * direction / 24, ring * 128.0);
            if (clear(candidate)) return candidate;
        }
    }
    return preferred;
}

void NpcSystem::placeMissing(World& world, const Terrain& terrain, const ContentRegistry& content,
                             double nowMillis, double wallMillis) {
    bind(world);
    for (Site& site : sites_) {
        if (site.entity != NULL_ENTITY && world.isAlive(site.entity) && world.has<NpcTag>(site.entity)) {
            continue;
        }
        if (site.roams) site.position = pickRoamingSpot(terrain, content, site);
        if (content.mob(site.mobIndex).npc.service == NpcService::Assembler)
            site.position = clearAssemblerPosition(terrain, content, site);
        site.entity = spawnNpc(world, terrain, content, site.mobIndex, site.rarity, site.position,
                               site.realm, nowMillis, std::nullopt, wallMillis);
    }
}

void NpcSystem::run(World& world, const Terrain& terrain, const ContentRegistry& content,
                    const std::vector<RealmPoint>& players, double nowMillis, double wallMillis) {
    bind(world);
    if (wallMillis < 0.0) wallMillis = nowMillis;
    // Before the query walk, never inside it: a create relocates rows.
    placeMissing(world, terrain, content, nowMillis, wallMillis);

    // Replace the station to publish its new recipe through the existing NPC
    // spawn record. A recipe is not an update field; editing it in place would
    // leave clients displaying the old recipe until they reconnect.
    std::vector<Entity> refresh;
    npcs_->each([&](Entity entity, NpcTag&, Npc& npc, Transform&) {
        if (npc.recipeRefreshAtMillis > 0.0 && wallMillis >= npc.recipeRefreshAtMillis)
            refresh.push_back(entity);
    });
    for (const Entity old : refresh) {
        const auto npc=world.get<Npc>(old);
        const auto at=world.get<Transform>(old);
        const auto side=world.get<Faction>(old).team;
        if (content.mob(npc.configIndex).npc.hourlyRecipeSlots > 0) {
            world.destroy(old);
            const auto replacement = spawnNpc(world, terrain, content, npc.configIndex, npc.rarity,
                                              at.position, at.realm, nowMillis, side, wallMillis);
            for (auto& site : sites_)
                if (site.entity == old) site.entity = replacement;
            continue;
        }
        const auto recipes = availableRecipes(content.mob(npc.configIndex), content, npc.rarity);
        const auto announced = std::find(recipes.begin(), recipes.end(), npc.nextRecipe);
        if (announced == recipes.end() || recipes.size() < 2) {
            world.get<Npc>(old).recipeRefreshAtMillis = 0.0;
            continue;
        }
        world.destroy(old);
        const auto replacement=spawnNpc(world,terrain,content,npc.configIndex,npc.rarity,
                                         at.position,at.realm,nowMillis,side,wallMillis);
        if(replacement!=NULL_ENTITY) {
            auto& next = world.get<Npc>(replacement);
            next.recipe = *announced;
            next.nextRecipe = recipes[(static_cast<std::size_t>(announced - recipes.begin()) + 1) %
                                      recipes.size()];
        }
        for(auto& site:sites_)if(site.entity==old)site.entity=replacement;
    }

    npcs_->each([&](Entity e, NpcTag&, Npc& npc, Transform& transform) {
        // Neither moves nor turns: it stands where it was put down, facing
        // where it was put down facing.
        if (npc.still) return;
        if (npc.cruises && npc.service == NpcService::Oracle) {
            const auto* faction = world.tryGet<Faction>(e);
            if (faction && faction->team == Team::Players) {
                const double reach = kNpcServiceReach + npc.serviceRadius;
                const bool serving = std::any_of(players.begin(), players.end(),
                    [&](const RealmPoint& player) {
                        return player.realm == transform.realm &&
                               distanceSq(player.position, transform.position) <= reach * reach;
                    });
                if (serving) return;
            }
        }
        if (npc.cruises) {
            // The leash: out past it, the heading swings back toward home a
            // little each tick, and the weave the cruise lays over it goes on.
            const Vec2 fromHome = transform.position - npc.home;
            if (fromHome.lengthSq() > kNpcLeashRadius * kNpcLeashRadius) {
                npc.cruise.heading =
                    lerpAngle(npc.cruise.heading, (npc.home - transform.position).angle(),
                              kNpcLeashTurn);
            }
            // The fixed step, as the mob half of the tick is: the cruise's
            // friction is stated per tick.
            const Vec2 velocity =
                stepBeeCruise(npc.cruise, npc.speed, npc.cruiseCeiling, nowMillis,
                              net::kTickSeconds, rng_);
            // Against walls as a point, and stepped as a mob's move is, so a
            // point cannot plunge through a thin wall in one go.
            const Vec2 from = transform.position;
            stepCollide(terrain, transform.realm, transform.position, velocity, kMobWallRadius,
                        net::kTickSeconds);
            // Its eye is on where it is GOING -- the step it actually took, so
            // one sliding along a wall looks along the wall -- and nowhere
            // else, flowers or no flowers. Held on the last bearing through a
            // tick that went nowhere, rather than snapping to east.
            const Vec2 step = transform.position - from;
            if (step.lengthSq() > 1e-12) transform.angle = step.angle();
            return;
        }

        // One that stands watches the nearest flower in its own realm, measured
        // from its centre.
        // A linear walk: there are a handful of NPCs and a few dozen flowers,
        // and anything cleverer would cost more to build than this costs to do.
        const double watch = kNpcWatchRange * kNpcWatchRange;
        double bestSq = watch;
        const RealmPoint* nearest = nullptr;
        for (const RealmPoint& player : players) {
            if (player.realm != transform.realm) continue;
            const double gapSq = distanceSq(player.position, transform.position);
            if (gapSq < bestSq) {
                bestSq = gapSq;
                nearest = &player;
            }
        }
        if (nearest != nullptr) {
            // A flower standing exactly on it has no bearing to look along;
            // the last one is kept rather than snapping to east.
            const Vec2 toward = nearest->position - transform.position;
            if (toward.lengthSq() > 1e-6) transform.angle = toward.angle();
            // Held on the last bearing for one glance after the flower walks
            // out of range: it watches them go rather than looking away the
            // tick they cross the line.
            npc.nextGlanceMillis = nowMillis + kNpcGlanceMillis;
            return;
        }
        // Nobody to look at: it glances about.
        if (nowMillis < npc.nextGlanceMillis) return;
        transform.angle = rng_.angle();
        npc.nextGlanceMillis = nowMillis + kNpcGlanceMillis + rng_.unit() * kNpcGlanceSpreadMillis;
    });
}

Entity NpcSystem::findService(World& world, NpcService service, Vec2 at, Realm realm,
                              double reach, std::optional<Rarity> tier) {
    bind(world);
    Entity best = NULL_ENTITY;
    double bestGap = 0.0;
    npcs_->each([&](Entity e, NpcTag&, Npc& npc, Transform& transform) {
        if (npc.service != service || transform.realm != realm) return;
        if (tier && npc.rarity != *tier) return;
        const Body* body = world.tryGet<Body>(e);
        const double gap = distance(at, transform.position) - std::max(npc.serviceRadius, body != nullptr ? body->radius : 0.0);
        if (gap > reach) return;
        if (best != NULL_ENTITY && gap >= bestGap) return;
        best = e;
        bestGap = gap;
    });
    return best;
}

} // namespace flix

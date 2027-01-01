// The sacrifice petal: florr's "On death, summons a mob to fight again. Mob
// type depends on where the sacrifice happens. Cannot be used in low mob
// rarity areas."
//
// Two halves, both here:
//
//   * WHERE IT COMES FROM. Nothing drops it and nobody sells it. One Apex
//     Sacrifice is put down on Hel's ground at a time, on a clock dealt
//     uniformly from nothing to a day, without a word in chat. First human
//     to walk over it keeps it; bots leave it alone.
//   * WHAT IT DOES. A flower that dies with one on its active bar spends it:
//     a mob of the band it fell in comes out where it fell, at the petal's
//     tier (SpawnSystem::summonSacrifice), over florr's summoning circle
//     (net::EventKind::Summon). Ground below epic turns it away
//     (groundTakesSacrifice), and then the petal stays on the bar.

#include "server/game_server.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "server/systems/combat.h"
#include "server/systems/loot.h"
#include "server/systems/petals.h"
#include "server/systems/spawning.h"
#include "server/text.h"
#include "shared/game/config.h"
#include "shared/game/rarity.h"

namespace flix {

namespace {

/// The longest wait between two of Hel's sacrifices. Each wait is dealt
/// uniformly between zero and this.
constexpr double kSacrificeSpawnMaxGapMillis = 24.0 * 60.0 * 60.0 * 1000.0;

/// The map the sacrifice appears on, by id, and the tier it appears at.
constexpr const char* kSacrificeMapId = "hel";
constexpr Rarity kSacrificeSpawnRarity = Rarity::Ascendant;

/// How long one lies on the ground: until somebody takes it. A drop's own
/// lifetime is minutes at most, and Hel is a big place to search.
constexpr double kSacrificeDropLifetimeSeconds = 1e12;

/// The database table the clock is kept in, on the wall clock.
constexpr const char* kSacrificeTable = "sacrificeSpawn";

} // namespace

void GameServer::serviceSacrificeSpawn(double nowMillis) {
    const std::uint16_t petal = content().petalIndex(kSacrificePetalId);
    if (petal == kInvalidIndex) return;
    bool found = false;
    worldMaps_.realmOfId(kSacrificeMapId, found);
    if (!found) return;

    // The wall clock is the only one two runs share; this run's clock is
    // whatever tick() is handed.
    const double toWall = static_cast<double>(database_.nowMillis()) - nowMillis;
    if (sacrificeReadyMillis_ < 0.0) {
        const Json& stored = database_.storedTable(kSacrificeTable);
        if (stored.isObject() && stored["readyAt"].isNumber()) {
            // One elapsed while the server was down comes back due now; one
            // further out than a whole gap can only be a wall clock set back
            // since, and is pulled in.
            sacrificeReadyMillis_ = std::min(stored["readyAt"].asDouble() - toWall,
                                             nowMillis + kSacrificeSpawnMaxGapMillis);
            savedSacrificeReadyMillis_ = sacrificeReadyMillis_;
        } else {
            sacrificeReadyMillis_ = nowMillis + sacrificeRng_.unit() * kSacrificeSpawnMaxGapMillis;
        }
    }

    if (nowMillis >= sacrificeReadyMillis_) {
        // One on the ground at a time. The last one still lying there is the
        // server's sacrifice for this turn too; the clock just deals again.
        if (!sacrificeLying()) placeSacrifice();
        sacrificeReadyMillis_ = nowMillis + sacrificeRng_.unit() * kSacrificeSpawnMaxGapMillis;
    }

    if (sacrificeReadyMillis_ != savedSacrificeReadyMillis_) {
        savedSacrificeReadyMillis_ = sacrificeReadyMillis_;
        Json entry = Json::object();
        entry["readyAt"] = std::round(sacrificeReadyMillis_ + toWall);
        database_.rawTable(kSacrificeTable) = std::move(entry);
        database_.markDirty();
    }
}

bool GameServer::sacrificeLying() const {
    return sacrificeDrop_ != NULL_ENTITY && world_.isAlive(sacrificeDrop_) &&
           world_.has<DropItem>(sacrificeDrop_);
}

std::string GameServer::sacrificeMapLabel(Realm hel) const {
    const MapData* map = worldMaps_.forRealm(hel);
    return map != nullptr && !map->displayName().empty() ? map->displayName() : "Hel";
}

Entity GameServer::placeSacrifice() {
    const std::uint16_t petal = content().petalIndex(kSacrificePetalId);
    if (petal == kInvalidIndex) return NULL_ENTITY;
    bool found = false;
    const Realm hel = worldMaps_.realmOfId(kSacrificeMapId, found);
    if (!found) return NULL_ENTITY;
    Vec2 at;
    if (!spawning_->randomBandPoint(*terrain_, hel, sacrificeRng_, at)) return NULL_ENTITY;
    sacrificeDrop_ = loot_->spawnDrop(world_, petal, kSacrificeSpawnRarity, at, hel, {});
    if (sacrificeDrop_ == NULL_ENTITY) return NULL_ENTITY;

    DropItem& item = world_.get<DropItem>(sacrificeDrop_);
    item.singleCopy = true;
    item.humansOnly = true;
    world_.get<Lifetime>(sacrificeDrop_).remainingSeconds = kSacrificeDropLifetimeSeconds;

    // Laid silently: only the server log says it is there.
    std::printf("[SACRIFICE] placed in %s at (%.0f, %.0f)\n", sacrificeMapLabel(hel).c_str(),
                at.x, at.y);
    return sacrificeDrop_;
}

std::string GameServer::adminPlaceSacrifice() {
    // Hel's own placement, run now instead of when its clock says, and the
    // clock left alone. Still one on the ground at a time: a test that wants
    // a second has to pick the first one up.
    bool found = false;
    const Realm hel = worldMaps_.realmOfId(kSacrificeMapId, found);
    if (!found || content().petalIndex(kSacrificePetalId) == kInvalidIndex) {
        return "There is no Hel map or no sacrifice petal staged.";
    }
    const bool lying = sacrificeLying();
    const Entity drop = lying ? sacrificeDrop_ : placeSacrifice();
    if (drop == NULL_ENTITY) return "Found nowhere in " + sacrificeMapLabel(hel) + " to lay it.";
    const Vec2 at = world_.get<Transform>(drop).position;
    char coordinates[64];
    std::snprintf(coordinates, sizeof coordinates, "(%.0f, %.0f)", at.x, at.y);
    return std::string(lying ? "One is already lying in " : "Placed one in ") +
           sacrificeMapLabel(hel) + " at " + coordinates + ".";
}

void GameServer::offerSacrifice(Session& session, Entity corpse) {
    // The ring's run is a scratch record with its own bar, and the ring is
    // no band anyway.
    if (session.arena || session.userId.empty()) return;
    const std::uint16_t petal = content().petalIndex(kSacrificePetalId);
    if (petal == kInvalidIndex) return;
    const Loadout* loadout = world_.tryGet<Loadout>(corpse);
    const Transform* transform = world_.tryGet<Transform>(corpse);
    if (loadout == nullptr || transform == nullptr) return;

    // The best one on the ACTIVE bar, the leftmost of equals. The petal
    // itself, not a mimic copying it: a mimic is spent on nothing.
    int slot = -1;
    Rarity tier = Rarity::Common;
    for (int i = 0; i < kLoadoutActiveSlots; ++i) {
        const LoadoutSlot& at = loadout->slots[static_cast<std::size_t>(i)];
        if (at.configIndex != petal) continue;
        if (slot < 0 || rarityIndex(at.rarity) > rarityIndex(tier)) {
            slot = i;
            tier = at.rarity;
        }
    }
    if (slot < 0) return;

    // The account's bar is what is spent, so it has to agree with the body's.
    PlayerRecord& record = database_.progress(session.userId);
    const std::size_t index = static_cast<std::size_t>(slot);
    if (index >= record.loadout.size() || !record.loadout[index].has_value() ||
        record.loadout[index]->petalType != kSacrificePetalId ||
        record.loadout[index]->rarity != tier) {
        return;
    }

    const Vec2 position = transform->position;
    const Realm realm = transform->realm;
    SpawnSystem::Sacrifice plan =
        spawning_->planSacrifice(world_, content(), tier, position, realm, rng_);
    net::Connection* connection = listener_.find(session.connection);
    const std::string petalName = std::string(rarityLabel(tier)) + " " + content().petal(petal).name;
    if (plan.outcome != SpawnSystem::SacrificeOutcome::Summoned) {
        if (connection == nullptr) return;
        std::string why;
        switch (plan.outcome) {
            case SpawnSystem::SacrificeOutcome::LowGround:
                why = "Blood Sacrifice kept. The monsters in this area are too low in rarity.";
                break;
            case SpawnSystem::SacrificeOutcome::Prestige:
                why = "Blood Sacrifice kept. This Prestige map does not allow a ritual of this tier.";
                break;
            case SpawnSystem::SacrificeOutcome::Taken:
                why = "Blood Sacrifice kept. A boss or another ritual already occupies this rarity slot.";
                break;
            case SpawnSystem::SacrificeOutcome::NoBand:
                why = "Blood Sacrifice kept. There is no spawn area at the spot where you died.";
                break;
            case SpawnSystem::SacrificeOutcome::NoMob:
                why = "Blood Sacrifice kept. This area has no eligible monster for the ritual.";
                break;
            case SpawnSystem::SacrificeOutcome::Summoned:
                return;
        }
        sendNotice(*connection, net::NoticeSeverity::Warning, why);
        return;
    }

    // Q rituals reserve the global spawn slot only. A restart during the
    // animation leaves the offering intact, with no pending refund to replay.
    if (tier != Rarity::Zenith) {
        record.loadout[index].reset();
        database_.markDirty();
        applyAccountToSession(session);
        spawning_->chargeBossClock(plan.rarity, realm, clockMillis_);
    }

    // The ritual: drawn by every client in view, answered by the server once
    // the pentagram is complete (serviceSacrificeRituals).
    SacrificeRitual ritual;
    ritual.mobIndex = plan.mobIndex;
    ritual.rarity = plan.rarity;
    ritual.summonAtMillis = clockMillis_ + kSacrificeRitualMillis;
    const Rarity bodyTier = plan.rarity == Rarity::Zenith ? Rarity::Ascendant : plan.rarity;
    ritual.radius = content().mobStats(plan.mobIndex, bodyTier).radius *
                    kSacrificeRitualRadiusScale;
    ritual.ownerConnection = session.connection;
    ritual.ownerUserId = session.userId;
    ritual.offeredRarity = tier;
    ritual.offeredSlot = static_cast<std::uint8_t>(slot);
    const Entity e = world_.create();
    // Each ritual turned its own way: the star's points fall where they fall.
    world_.add<Transform>(e, Transform{position, sacrificeRng_.angle(), realm});
    world_.add<SacrificeRitual>(e, ritual);
    Replicated replicated;
    replicated.kind = net::EntityKind::Effect;
    replicated.typeIndex = static_cast<std::uint16_t>(GroundEffectKind::Sacrifice);
    replicated.rarity = plan.rarity;
    world_.add<Replicated>(e, replicated);
    world_.add<NetId>(e, NetId{netIds_.next()});

    std::printf("[SACRIFICE] %s began ritual with %s\n", session.username.c_str(), petalName.c_str());
    if (connection != nullptr) {
        sendNotice(*connection, net::NoticeSeverity::Info, "血祭已开始，仪式完成后召唤怪物。");
        sendProfile(session, *connection);
    }
}

void GameServer::announceSacrificeSummon(Entity mob, Realm realm) {
    const MobType& type = world_.get<MobType>(mob);
    if (rarityIndex(type.rarity) <= rarityIndex(Rarity::Unique)) return;
    announceMob(type.configIndex, world_.get<Replicated>(mob).rarity, realm, true);
}

void GameServer::markSacrificed(Entity mob) {
    if (Replicated* replicated = world_.tryGet<Replicated>(mob)) {
        replicated->spawnFlags |= net::SpawnSacrificed;
    }
    Query<BodySegment, Replicated> segments{world_};
    segments.each([&](Entity, BodySegment& link, Replicated& replicated) {
        if (link.chainHead == mob) replicated.spawnFlags |= net::SpawnSacrificed;
    });
    Query<MobRingPetal, Replicated> seeds{world_};
    seeds.each([&](Entity, MobRingPetal& seed, Replicated& replicated) {
        if (seed.mob == mob) replicated.spawnFlags |= net::SpawnSacrificed;
    });
}

void GameServer::serviceSacrificeRituals(double nowMillis) {
    Query<SacrificeRitual, Transform> rituals{world_};
    std::vector<Entity> list;
    rituals.collect(list);
    // The star is visual only. Summons interact with the spawned mob through combat.
    for (const Entity e : list) {
        SacrificeRitual& ritual = world_.get<SacrificeRitual>(e);
        if (ritual.mob == NULL_ENTITY) {
            if (nowMillis < ritual.summonAtMillis) continue;
            // The pentagram is complete: the mob comes out at its centre.
            const Transform at = world_.get<Transform>(e);
            SpawnSystem::Sacrifice plan;
            plan.outcome = SpawnSystem::SacrificeOutcome::Summoned;
            plan.mobIndex = ritual.mobIndex;
            plan.rarity = ritual.rarity;
            const std::uint32_t owner = ritual.ownerConnection;
            const bool deferred = ritual.rarity == Rarity::Zenith;
            const auto offering = ritual.offeredSlot;
            PlayerRecord* payer = nullptr;
            if (deferred) {
                if (!ritual.ownerUserId.empty()) payer = &database_.progress(ritual.ownerUserId);
                if (!payer || offering >= payer->loadout.size() || !payer->loadout[offering] ||
                    payer->loadout[offering]->rarity != Rarity::Zenith ||
                    payer->loadout[offering]->petalType != kSacrificePetalId) {
                    if (auto* connection = listener_.find(owner))
                        sendNotice(*connection, net::NoticeSeverity::Warning, "唯一血祭已移出原槽位，仪式取消。");
                    commands_.destroy(e);
                    continue;
                }
            }
            const Entity mob = spawning_->spawnSacrifice(world_, *terrain_, content(), plan,
                                                         at.position, at.realm, nowMillis, rng_);
            // Re-fetched: the spawn created entities, which can move this row.
            if (mob == NULL_ENTITY) {
                if (deferred) {
                    if (auto* connection = listener_.find(owner))
                        sendNotice(*connection, net::NoticeSeverity::Warning, "召唤失败，唯一血祭未消耗。");
                    commands_.destroy(e);
                    continue;
                }
                const auto failed = world_.get<SacrificeRitual>(e);
                if (!failed.ownerUserId.empty()) {
                    PlayerRecord& record = database_.progress(failed.ownerUserId);
                    const std::size_t slot = failed.offeredSlot;
                    if (slot < record.loadout.size() && !record.loadout[slot]) {
                        record.loadout[slot] = StoredItem{"petal", failed.offeredRarity, kSacrificePetalId};
                    } else {
                        record.addItem(failed.offeredRarity, std::string("petal_") + kSacrificePetalId, 1);
                    }
                    database_.markDirty();
                    for (auto& [connectionId, session] : sessions_) {
                        if (session.userId != failed.ownerUserId) continue;
                        if (session.playing()) applyAccountToSession(session);
                        if (auto* connection = listener_.find(connectionId)) {
                            sendNotice(*connection, net::NoticeSeverity::Warning,
                                       "血祭未能召唤，花瓣已退回。");
                            sendProfile(session, *connection);
                        }
                    }
                }
                commands_.destroy(e);
                continue;
            }
            if (payer) {
                const auto userId = world_.get<SacrificeRitual>(e).ownerUserId;
                payer->loadout[offering].reset();
                // A claimed Unique is normally returned on takeover. Here it
                // has been spent, so release just its slot without a refund.
                // Preserve claims (the next price) and unrelated titan rows.
                for (const char* titan : {"zenith-garden", "zenith-jungle"}) {
                    const auto key = std::string(titan) + ":" + kSacrificePetalId;
                    if (database_.storedTable("hyperForges")[key]["owner"].asString() != userId) continue;
                    auto& claim = database_.rawTable("hyperForges")[key];
                    claim["owner"] = "";
                    claim["protectedUntil"] = 0;
                    claim["abandonedBy"] = userId;
                    break;
                }
                database_.markDirty();
                for (auto& [id, session] : sessions_) {
                    if (session.userId != userId) continue;
                    if (session.playing()) applyAccountToSession(session);
                    if (auto* connection = listener_.find(id)) sendProfile(session, *connection);
                }
            }
            // The summoned animal keeps its colour under its own star: the
            // mob, every segment of its body and every seed on its ring.
            markSacrificed(mob);
            SacrificeRitual& placed = world_.get<SacrificeRitual>(e);
            placed.mob = mob;
            if (const Body* body = world_.tryGet<Body>(mob)) {
                placed.radius = body->radius * kSacrificeRitualRadiusScale;
            }
            if (placed.offeredRarity != Rarity::Super) announceSacrificeSummon(mob, at.realm);
            if (Session* session = sessionFor(owner)) {
                if (net::Connection* connection = listener_.find(session->connection)) {
                    const MobType& type = world_.get<MobType>(mob);
                    const char* label = rarityLabel(placed.rarity);
                    sendNotice(*connection, net::NoticeSeverity::Info,
                               std::string("Your sacrifice summoned ") +
                                   (std::string("AEIOU").find(label[0]) != std::string::npos
                                        ? "an "
                                        : "a ") +
                                   label + " " +
                                   content().mob(type.configIndex).name + ".");
                }
            }
            continue;
        }
        // The star and the pentagram stand until the mob they brought is dead.
        if (!world_.isAlive(ritual.mob) || world_.has<Dead>(ritual.mob)) commands_.destroy(e);
    }
}

} // namespace flix

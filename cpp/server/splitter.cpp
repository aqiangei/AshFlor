// The splitter petal: one connection, two flowers.
//
// The browser build (src/petal_actions.ts) makes this a CONSUMABLE. You press
// U with the slot's number to "use" the petal: the first use clones your
// flower, every later one hands control to the other clone. That is three
// things wrong at once -- nothing happens when you equip it, the chord is
// undiscoverable, and the reload the tooltip advertises is never paid.
//
// Here the petal is worn, not used:
//
//   * EQUIPPING IT SPLITS YOU, at once and for nothing. The service below runs
//     every tick and reconciles "is a splitter on the bar" against "does this
//     session have two bodies", so the split follows the loadout rather than a
//     message. Taking it off merges you back.
//   * CLICKING THE LOADED PETAL swaps which half you are steering, and spends
//     the slot. That is where the reload is paid, so switching is rationed and
//     wearing it is not.
//   * THE CUT IS THE PETAL'S OWN. Its artwork is a flower clipped along a
//     jagged vertical line -- the left half of a face -- so the two bodies are
//     placed on either side of that line: one left, one right, the flower
//     opened along the seam the icon draws.
//
// Two bodies on one connection is the invariant everything here protects. They
// share one account record (so there is no loadout to keep in step and no way
// to duplicate one, which is what the browser build's per-body clone did),
// they cannot hurt each other, they rank as ONE person for loot and XP, and
// they share a single squad membership.

#include "server/game_server.h"

#include <algorithm>
#include <string>

#include "server/systems/dungeons.h"
#include "server/systems/petals.h"
#include "shared/game/config.h"
#include "shared/game/constants.h"
#include "shared/game/terrain.h"

#include "split_burrow.h"

#include <cstdio>

namespace flix {

// A replacement spawns beside the survivor. Only count travel back to a
// distant lost body, with movement input accounting for most of the trip.
void RespawnGuard::loss(const std::string& id, Realm realm, Vec2 from, Vec2 to, double now) {
    if (id.empty()) return;
    if (now >= routeSweep_) {
        routeSweep_ = now + 60000;
        for (auto i = routes_.begin(); i != routes_.end(); ) {
            if (now - i->second.first > window) i = routes_.erase(i);
            else ++i;
        }
    }
    if (distance(from, to) < 800) return cancel(id);
    const auto check = trails_.find(id);
    if (check != trails_.end() && check->second.until) return;
    if (routes_.size() >= 8192 && !tracking(id)) return;
    auto& r = routes_[id];
    if (!r.matches || r.watching || now - r.first > window || realm != r.realm ||
        distance(from, r.origin) > 100 || distance(to, r.target) > 100) {
        r = {};
        r.first = now;
        r.realm = realm;
        r.origin = from;
        r.target = to;
    }
    r.watching = true;
    r.lost = now;
    r.walker = NULL_ENTITY;
    r.points = 0;
    r.walked = 0;
    r.last = from;
}

bool RespawnGuard::walk(const std::string& id, Realm realm, Entity body, Vec2 pos,
                        double strength, double angle, double now) {
    auto it = routes_.find(id);
    if (it == routes_.end() || !it->second.watching) return false;
    auto& r = it->second;
    if (realm != r.realm || now - r.lost > 90000 || now - r.first > window ||
        (r.walker != NULL_ENTITY && body != r.walker) || distance(pos, r.last) > 150) {
        routes_.erase(it);
        return false;
    }
    const Vec2 delta = pos - r.last;
    r.last = pos;
    if (strength < 0.2 || delta.lengthSq() < 0.01 ||
        delta.x * std::cos(angle) + delta.y * std::sin(angle) < delta.length() * 0.7) return false;
    if (r.walker == NULL_ENTITY) {
        if (distance(pos, r.origin) > 150) { routes_.erase(it); return false; }
        r.walker = body;
        r.started = now;
    }
    r.walked += delta.length();
    const double span = distance(r.target, r.origin);
    const double left = distance(pos, r.target);
    if (r.points < 3 && left <= span * (3 - r.points) / 4) r.samples[r.points++] = pos;
    if (left > 90) return false;
    r.watching = false;
    if (r.points != 3 || r.walked < span * 0.8) { routes_.erase(it); return false; }
    const double duration = now - r.started;
    bool same = r.matches && std::abs(duration - r.duration) <= 400;
    for (unsigned i = 0; i < 3; ++i)
        same = same && distance(r.samples[i], r.baseline[i]) <= 65;
    if (!same) {
        r.matches = 0;
        r.first = r.lost;
        r.baseline = r.samples;
        r.duration = duration;
    }
    if (++r.matches < 5) return false;
    routes_.erase(it);
    if (trails_.size() >= 8192 && !trails_.count(id)) return false;
    auto& t = trails_[id];
    if (t.until) return false;
    t = {};
    t.split = true;
    t.last = now;
    t.until = now + timeout;
    t.code = 1000 + prompts_.below(9000);
    std::fprintf(stderr, "[afk-review] repeated-split-return account=%s realm=%d duration_ms=%.0f\n",
                 id.c_str(), static_cast<int>(realm), duration);
    return true;
}


namespace {

/// How far each half is carried off the cut line, as a multiple of the body's
/// own radius.
///
/// One radius each way, so the two bodies stand edge to edge with the seam
/// between them: any less and the split is invisible under the flowers, any
/// more and they read as two flowers that happened to appear together rather
/// than as one that came apart. The cut itself is vertical because the petal's
/// artwork is, which is also why the halves are a LEFT and a RIGHT one.
constexpr double kSplitSeparationRadii = 1.0;

/// Whether this body is gone, or a corpse waiting on the reaper -- anything
/// but a standing one (isStanding), NULL_ENTITY included.
bool bodyFinished(const World& world, Entity body) { return !isStanding(world, body); }

} // namespace

std::array<Entity, 2> GameServer::bodiesOf(const Session& session) const {
    return {session.entity, session.splitOther};
}

int GameServer::splitterSlotOf(Entity body) const {
    if (body == NULL_ENTITY || !world_.isAlive(body)) return -1;
    const Loadout* loadout = world_.tryGet<Loadout>(body);
    if (loadout == nullptr) return -1;
    for (int i = 0; i < kLoadoutActiveSlots; ++i) {
        const LoadoutSlot& slot = loadout->slots[static_cast<std::size_t>(i)];
        // A slot serving its cooldown is still EQUIPPED. Reading a reloading
        // splitter as "not worn" would merge the flower back together the
        // instant it switched halves, which is the one moment it must not.
        if (!slot.empty() && content().petal(slot.configIndex).id == kSplitterPetalId) return i;
    }
    return -1;
}

bool GameServer::corruptionBlocksSplitter(Entity body) const {
    const auto* visuals = world_.tryGet<PlayerVisuals>(body);
    if (visuals && (visuals->hyperCorruptionExposed ||
                    (visuals->corrupted && visuals->activatedMagicCorruption))) return true;
    // A loadout edit and a switch request can arrive before the next fold.
    const auto* loadout = world_.tryGet<Loadout>(body);
    if (!loadout) return false;
    for (int slot = 0; slot < std::min(loadout->activeSlots, kLoadoutActiveSlots); ++slot) {
        const auto worn = equippedPetal(content(), *loadout, slot);
        if (!worn.empty() && content().petal(worn.configIndex).id == "corruption") return true;
    }
    return false;
}

void GameServer::mergeCorruptedSplitters(double nowMillis) {
    bool merged = false;
    for (auto& entry : sessions_) {
        auto& session = entry.second;
        if (!session.playing() || !session.split() || bodyFinished(world_, session.entity)) continue;
        if (!corruptionBlocksSplitter(session.entity) && !corruptionBlocksSplitter(session.splitOther)) continue;

        // The parked half can finish charging Magic Corruption first. Keep
        // that activation on the surviving body when the two merge.
        const auto* parked = world_.tryGet<PlayerVisuals>(session.splitOther);
        if (parked && parked->corrupted && parked->activatedMagicCorruption) {
            if (auto* active = world_.tryGet<PlayerVisuals>(session.entity); active && !active->pureWard) {
                active->corrupted = true;
                active->activatedMagicCorruption = true;
                if (auto* burrow = world_.tryGet<BurrowState>(session.entity)) burrow->active = false;
            }
        }
        syncSplitProgress(session);
        endSplit(session, nowMillis, false);
        merged = true;
    }
    if (merged) commands_.flush();
}

void GameServer::parkBody(Entity body, bool stopMotion) {
    if (body == NULL_ENTITY || !world_.isAlive(body)) return;
    // An empty frame rather than no frame: movement reads PlayerInput every
    // tick, and only the ACTIVE half is ever written by handleInput. Left
    // holding the heading it was abandoned with, the parked flower walks that
    // way forever -- through mobs, over teleporters and into walls.
    if (PlayerInput* input = world_.tryGet<PlayerInput>(body)) {
        const net::InputFrame previous = input->current;
        input->current = net::InputFrame{};
        input->current.sequence = previous.sequence;
        input->current.aimAngle = previous.aimAngle;
        input->current.aimDistance = previous.aimDistance;
        input->current.rotationStep = previous.rotationStep;
        input->current.flags = net::InputNoPetPointer;
        input->mirroredBubbleHeading.reset();
        input->coordinateInputSource = NULL_ENTITY;
    }
    if (stopMotion) {
        if (Motion* motion = world_.tryGet<Motion>(body)) motion->velocity = {0, 0};
    }
    if (Knockback* knockback = world_.tryGet<Knockback>(body)) *knockback = Knockback{};
}

double GameServer::armSplitterReload(const Session& session, double nowMillis, bool restartReload) {
    // Spend it wherever it can be spent -- that is what takes the petal off
    // the ring and starts the timer.
    double deadline = 0;
    for (const Entity body : bodiesOf(session)) {
        if (body == NULL_ENTITY || !world_.isAlive(body)) continue;
        const int slot = splitterSlotOf(body);
        if (slot < 0) continue;
        petals_->spendSlot(world_, content(), body, static_cast<std::uint8_t>(slot),
                           nowMillis, true, restartReload);
        const Loadout* loadout = world_.tryGet<Loadout>(body);
        if (loadout != nullptr) {
            deadline = std::max(deadline,
                                loadout->slots[static_cast<std::size_t>(slot)].reloadReadyAtMillis);
        }
    }
    if (deadline <= 0.0) return nowMillis;

    // Then hold BOTH halves to the later of the two deadlines.
    //
    // The two bodies were born a tick or two apart, so their slots come off
    // their equip cooldowns a tick or two apart -- and a spend refuses a slot
    // that is already reloading, which left the half being switched TO holding
    // a timer that lapsed on the next tick. The player could then switch
    // straight back, and the cooldown the switch is supposed to cost was a
    // single frame. The halves wear ONE logical loadout; this is the slot
    // where that has to be true on the clock as well as in the contents.
    for (const Entity body : bodiesOf(session)) {
        if (body == NULL_ENTITY || !world_.isAlive(body)) continue;
        const int slot = splitterSlotOf(body);
        if (slot < 0) continue;
        Loadout& loadout = world_.get<Loadout>(body);
        LoadoutSlot& entry = loadout.slots[static_cast<std::size_t>(slot)];
        entry.broken = true;
        entry.reloadReadyAtMillis = std::max(entry.reloadReadyAtMillis, deadline);
    }
    return deadline;
}

void GameServer::syncSplitProgress(const Session& session) {
    if (!session.split()) return;
    PlayerProgress* mine = world_.tryGet<PlayerProgress>(session.entity);
    PlayerProgress* theirs = world_.tryGet<PlayerProgress>(session.splitOther);
    if (mine == nullptr || theirs == nullptr) return;

    // XP and stars are credited to the BODY that earned them and there are two
    // of them, so without this a switch rewinds the player to whatever the
    // other half had banked and the save writes back whichever one happened to
    // be active. The higher of the two wins, and the two quantities are
    // levelled SEPARATELY: a kill can pay stars to one half and XP to the
    // other, and following one of them would drag the other backwards.
    //
    // Safe because neither figure ever falls on its own. XP only grows, and a
    // star balance only drops through the shop -- which writes the new balance
    // onto BOTH bodies itself (handleBuyPetal), so the two agree again before
    // this is next asked. A drop written to one half alone is undone here.
    const double xp = std::max(mine->totalXp, theirs->totalXp);
    const double stars = std::max(mine->stars, theirs->stars);
    if (mine->totalXp == xp && theirs->totalXp == xp && mine->stars == stars &&
        theirs->stars == stars) {
        return;
    }
    mine->stars = stars;
    theirs->stars = stars;
    PlayerProgress* behind = mine->totalXp < xp ? mine : theirs;
    if (behind->totalXp >= xp) return;
    behind->totalXp = xp;

    const int level = levelFromTotalXp(behind->totalXp).level;
    if (level == behind->level) return;
    // A level the body did not earn for itself still has to reach its stats,
    // or the parked half comes back at the old size with the old pool. The
    // same three the level-up path writes, and no heal: this body did not
    // level up, it was told what the account's level is.
    behind->level = level;
    const Entity body = behind == mine ? session.entity : session.splitOther;
    const PlayerModifiers* modifiers = world_.tryGet<PlayerModifiers>(body);
    const PlayerSkillTree* tree = world_.tryGet<PlayerSkillTree>(body);
    if (tree != nullptr) {
        if (auto* loadout = world_.tryGet<Loadout>(body))
            loadout->activeSlots = tree->skills.loadoutSlots(level);
    }
    const Transform* at = world_.tryGet<Transform>(body);
    const bool arena = at != nullptr && at->realm == Realm::Arena;
    if (Health* health = world_.tryGet<Health>(body)) {
        const double fraction = health->max > 0 ? health->current / health->max : 1.0;
        health->max = arena ? kArenaMaxHealth
                            : maxHealthForLevel(level) *
                                  (tree != nullptr ? tree->skills.statScale(SkillId::Health)
                                                   : 1.0) *
                                  (modifiers != nullptr ? modifiers->maxHealthScale : 1.0);
        health->current = clamp(health->max * clamp(fraction, 0.0, 1.0), 0.0, health->max);
    }
    if (Body* shape = world_.tryGet<Body>(body)) shape->radius = playerRadiusForLevel(level);
    if (ContactDamage* contact = world_.tryGet<ContactDamage>(body)) {
        contact->amount = bodyDamageForLevel(level) +
                          (modifiers != nullptr ? modifiers->bodyDamageBonus : 0.0);
    }
}

bool GameServer::splitSession(Session& session) {
    if (session.split() || !session.playing()) return false;
    // Never in the PVP ring. A run in there plays on a scratch account with a
    // fixed starter ring, so no splitter can be worn and this cannot fire --
    // but a run's death is settled through the session, and a half dying under
    // the transfer below would hand the ring's score and bag to nobody. Said
    // out loud rather than left to the loadout to prevent.
    if (session.arena || session.realm == Realm::Arena) return false;
    const Transform* origin = world_.tryGet<Transform>(session.entity);
    if (origin == nullptr) return false;

    // Along the petal's own cut: its icon is a flower clipped by a jagged line
    // running top to bottom, so the seam is vertical and the halves go left
    // and right of it.
    //
    // Everything the original body is asked for is COPIED OUT here, before a
    // single entity is built. Adding a component moves a row between
    // archetypes and can reallocate the column it came from, so a pointer held
    // across createPlayerBody() below is a pointer into whatever ended up in
    // that slot -- which is how the second flower came out standing somewhere
    // nobody could see.
    const Body* shape = world_.tryGet<Body>(session.entity);
    const double reach = (shape != nullptr ? shape->radius : kPlayerBaseRadius) *
                         kSplitSeparationRadii;
    const Realm realm = origin->realm;
    const Vec2 centre = origin->position;
    const double facing = origin->angle;
    const Health* wounded = world_.tryGet<Health>(session.entity);
    const double healthFraction = wounded != nullptr ? wounded->fraction() : 1.0;
    const double invulnerableUntil = wounded != nullptr ? wounded->invulnerableUntilMillis : 0.0;
    const PlayerProgress* earned = world_.tryGet<PlayerProgress>(session.entity);
    const PlayerProgress progress = earned != nullptr ? *earned : PlayerProgress{};
    Vec2 left{centre.x - reach, centre.y};
    Vec2 right{centre.x + reach, centre.y};
    // Place the entire body, not only its centre. Reject any correction
    // crossing a wall so a split cannot escape into the adjacent corridor.
    const double radius = shape != nullptr ? shape->radius : kPlayerBaseRadius;
    const auto safeHalf = [&](Vec2 proposed) {
        const Vec2 resolved = terrain_->resolveCircle(proposed, radius, realm);
        if (terrain_->segmentBlocked(centre, resolved, realm)) return centre;
        const auto* map = worldMaps_.forRealm(realm);
        return map ? map->splitLanding(centre, resolved, radius) : resolved;
    };
    left = safeHalf(left);
    right = safeHalf(right);

    BurrowState sharedBurrow;
    if (const auto* burrow = world_.tryGet<BurrowState>(session.entity);
        burrow && burrow->active && clockMillis_ < burrow->untilMillis) {
        sharedBurrow = *burrow;
        sharedBurrow.overlappingTrainingDummy = NULL_ENTITY;
    }

    // Mark revives a single flower. Its first re-split must keep the
    // return route on either body, without copying a charged portal.
    TeleporterState mark;
    if (const auto* pads = world_.tryGet<TeleporterState>(session.entity);
        pads && pads->markReturnAvailable) {
        mark.markReturnAvailable = true;
        mark.markOrigin = pads->markOrigin;
        mark.markHoldUntilMillis = pads->markHoldUntilMillis;
    }

    const Entity clone = createPlayerBody(session, realm, right);
    if (clone == NULL_ENTITY) return false;
    if (mark.markReturnAvailable) {
        auto& pads = world_.ensure<TeleporterState>(clone);
        pads.markOrigin = mark.markOrigin;
        pads.markReturnAvailable = true;
        pads.markHoldUntilMillis = mark.markHoldUntilMillis;
    }
    // Both halves inherit the same remaining time and predator rules.
    if (sharedBurrow.active) {
        world_.add<BurrowState>(clone, sharedBurrow);
        world_.ensure<SplitBurrowRenewal>(session.entity) = {clone, sharedBurrow.untilMillis};
    }
    if (world_.has<WavePlayer>(session.entity)) world_.add<WavePlayer>(clone);

    // ONE FLOWER CUT IN TWO, not a second flower issued free. The clone
    // carries the health the original was standing at, in the same proportion
    // -- splitting at a sliver gives you two slivers -- and inherits whatever
    // respawn protection was still running rather than being granted its own.
    if (Health* theirs = world_.tryGet<Health>(clone)) {
        theirs->current = clamp(theirs->max * healthFraction, 0.0, theirs->max);
        theirs->invulnerableUntilMillis = invulnerableUntil;
    }
    if (PlayerProgress* theirs = world_.tryGet<PlayerProgress>(clone)) {
        theirs->totalXp = progress.totalXp;
        theirs->level = progress.level;
        theirs->stars = progress.stars;
    }
    if (Transform* theirs = world_.tryGet<Transform>(clone)) theirs->angle = facing;

    // Re-fetched, never the pointer taken above: see the note there.
    if (Transform* moved = world_.tryGet<Transform>(session.entity)) moved->position = left;
    session.splitOther = clone;
    parkBody(clone);
    if (const auto* location = world_.tryGet<PlayerLocation>(session.entity))
        world_.get<PlayerLocation>(clone).viewport = location->viewport;
    if (const auto* input = world_.tryGet<PlayerInput>(session.entity))
        world_.get<PlayerInput>(clone).current.rotationStep = input->current.rotationStep;
    // The petal system initializes the slot later this tick.
    session.splitSwitchReadyAtMillis = -1.0;

    refreshSplitSquadRows(session);
    return true;
}

void GameServer::endSplit(Session& session, double nowMillis, bool armReload) {
    if (!session.split()) return;
    const Entity parked = session.splitOther;
    session.splitOther = NULL_ENTITY;
    if (auto* input = world_.tryGet<PlayerInput>(session.entity))
        input->coordinateInputSource = NULL_ENTITY;
    // Released attacks outlive this body. Keep their credit on the surviving
    // half before removing the old owner, or later kills have no loot claimant.
    if (world_.isAlive(session.entity) && !world_.has<Dead>(session.entity)) {
        Query<Projectile> shots{world_};
        shots.each([&](Entity, Projectile& shot) {
            if (shot.owner == parked) shot.owner = session.entity;
            if (shot.creditTo == parked) shot.creditTo = session.entity;
        });
        Query<GroundEffect> fields{world_};
        fields.each([&](Entity, GroundEffect& field) {
            if (field.owner == parked) field.owner = session.entity;
        });
    }

    if (armReload) {
        armSplitterReload(session, nowMillis);
        // And hold the split itself off for the same cooldown. The slot's own
        // flag cannot do this job: a slot serves a full reload whenever its
        // contents change, login included, so gating the split on it would
        // charge ten seconds for merely equipping the petal.
        const int slot = splitterSlotOf(session.entity);
        const Loadout* loadout = world_.tryGet<Loadout>(session.entity);
        session.splitReadyAtMillis =
            slot >= 0 && loadout != nullptr
                ? loadout->slots[static_cast<std::size_t>(slot)].reloadReadyAtMillis
                : nowMillis;
    }

    // A body still standing is taken out of the world outright; a corpse is
    // left to the reaper, which is already holding it and now finds it owned
    // by nobody -- so it takes the ring with it and announces nothing, which
    // is right for the DEATH CARD (the person is not dead, one of their halves
    // is) and wrong for the pop. Say the pop here, once, while the body is
    // still ours to name: a flower that came apart in front of you and then
    // simply stopped existing reads as a dropped frame.
    //
    // Taken out WITH ITS PETS. Each half hatches its own from its own egg
    // slots, and a body that went without them left them wandering the map
    // with no owner -- a free squad per split, kept for good once the petal
    // came off, and another one on every re-equip.
    if (world_.isAlive(parked) && !world_.has<Dead>(parked)) {
        destroyBody(parked);
    } else if (world_.isAlive(parked) && world_.has<NetId>(parked)) {
        const Transform* at = world_.tryGet<Transform>(parked);
        events_.killed(world_.get<NetId>(parked).value, at != nullptr ? at->position : Vec2{},
                       at != nullptr ? at->realm : Realm::Overworld);
    }

    refreshSplitSquadRows(session);
}

void GameServer::switchSplitHalf(Session& session, double nowMillis) {
    if (!session.split()) return;
    // Both halves display the resulting reload. Restart it even when a
    // fight has broken the petal so a switch always starts a full cooldown.
    session.splitSwitchReadyAtMillis = armSplitterReload(session, nowMillis, true);

    const auto* oldInput = world_.tryGet<PlayerInput>(session.entity);
    const net::InputFrame heldInput = oldInput ? oldInput->current : net::InputFrame{};
    parkBody(session.entity);
    std::swap(session.entity, session.splitOther);
    if (dungeons_) dungeons_->switchWaveBody(session.splitOther, session.entity);
    // The steering frame belongs to the connection, not its previous body.
    // Retain held movement/defend so a ready magic bubble works immediately.
    if (auto* input = world_.tryGet<PlayerInput>(session.entity)) {
        input->current = heldInput;
        input->mirroredBubbleHeading.reset();
        input->coordinateInputSource = NULL_ENTITY;
    }

    // The client learns which flower is its own from the SELF FLAG on a spawn
    // record, and it already holds both of these bodies -- so nothing in the
    // ordinary delta stream could ever tell it the camera moved. Resetting the
    // view restates everything in reach from first sight, with the flag on the
    // other body this time, and the arrival snaps the camera instead of gliding
    // it across the map. It is the same message a teleporter sends, for the
    // same reason.
    const Transform* arrived = world_.tryGet<Transform>(session.entity);
    session.realm = arrived != nullptr ? arrived->realm : session.realm;
    sendRealmChange(session, arrived != nullptr ? arrived->position : Vec2{});
    // An admin steering this flower steers its ACTIVE half, so the switch has
    // just moved them too -- and their client holds the old half flagged as
    // self for exactly the reason this one does.
    followControlledHalf(session);

    // The roster carries wire ids and the two halves have just swapped places
    // in it, so the party HUD would otherwise point at the body the player is
    // now standing in and call it their squadmate.
    // Switching control does not move either flower through a biome door.
    // The owning session stays in its squad while its two bodies are split.
    refreshSplitSquadRows(session);
}

bool GameServer::settleSplitDeaths(Session& session, double nowMillis) {
    if (!session.split()) return false;
    const bool activeGone = bodyFinished(world_, session.entity);
    const bool parkedGone = bodyFinished(world_, session.splitOther);
    if (activeGone != parkedGone) {
        const Entity survivor = activeGone ? session.splitOther : session.entity;
        const auto* from = world_.tryGet<Transform>(survivor);
        const auto* to = world_.tryGet<Transform>(activeGone ? session.entity : session.splitOther);
        if (from && to && from->realm == to->realm && isWorldRealm(from->realm) &&
            !session.arena && !session.inRift && !session.controlledBy && !session.controlling &&
            !config_.workshopPreview && !(dungeons_ && dungeons_->inWave(world_, survivor)))
            respawnGuard_.loss(session.userId, from->realm, from->position, to->position, wallClockMillis_);
        else respawnGuard_.cancel(session.userId);
    } else if (activeGone) respawnGuard_.cancel(session.userId);
    if (activeGone && !parkedGone) {
        // The steered half died and the other one is still standing.
        // The person is not dead -- they are the flower that is left
        // -- so control passes to it BEFORE the reaper meets the
        // corpse, which is what stops a death card being put up over a
        // body the player is no longer in. The corpse is then owned by
        // nobody and the reaper clears it away silently.
        const Entity corpse = session.entity;
        session.entity = session.splitOther;
        session.splitOther = corpse;
        if (dungeons_) dungeons_->switchWaveBody(corpse, session.entity);
        endSplit(session, nowMillis, true);
        const Transform* at = world_.tryGet<Transform>(session.entity);
        session.realm = at != nullptr ? at->realm : session.realm;
        // Around whatever this client is watching, which is somebody
        // else's flower while it is steering one: the half it lost was
        // not on its screen, and snapping the camera onto the one left
        // would only be undone by the next snapshot.
        restateView(session);
        // And an admin steering this flower is now steering the half
        // that is left, so their view moves onto it as well.
        followControlledHalf(session);
        if (Squad* squad = squads_.forMember(squadIdOf(session))) {
            broadcastSquadUpdate(*squad);
        }
        return true;
    }
    if (parkedGone) {
        // Only the spare is gone: the split simply ends, and the
        // splitter pays a reload so the spare is not replaced on the
        // next tick. Whoever killed it got a flower, not a free one.
        endSplit(session, nowMillis, true);
        return true;
    }
    return false;
}

void GameServer::serviceSplitters(double nowMillis) {
    for (auto& entry : sessions_) {
        Session& session = entry.second;
        if (!session.playing()) continue;

        if (settleSplitDeaths(session, nowMillis)) continue;

        if (bodyFinished(world_, session.entity)) continue;
        const int slot = splitterSlotOf(session.entity);

        if (respawnGuard_.tracking(session.userId)) {
            const auto* at = world_.tryGet<Transform>(session.entity);
            const auto* activeInput = world_.tryGet<PlayerInput>(session.entity);
            if (slot < 0 || !activeInput || !at || session.arena || session.inRift || session.controlledBy ||
                session.controlling || (dungeons_ && dungeons_->inWave(world_, session.entity))) {
                respawnGuard_.cancel(session.userId);
            } else if (respawnGuard_.walk(session.userId, at->realm, session.entity, at->position,
                       activeInput->current.moveStrength, activeInput->current.moveAngle, wallClockMillis_)) {
                if (auto* c = listener_.find(session.connection)) checkRespawnGuard(session, *c, false);
            }
        }

        if (session.split()) {
            // Taken off the bar: the halves come back together. The one left
            // is the one being steered, wherever the other was parked.
            if (slot < 0) {
                respawnGuard_.cancel(session.userId);
                endSplit(session, nowMillis, false);
                continue;
            }
            if (session.splitSwitchReadyAtMillis < 0.0) {
                const auto& entry = world_.get<Loadout>(session.entity).slots[static_cast<std::size_t>(slot)];
                session.splitSwitchReadyAtMillis = entry.reloadReadyAtMillis;
            }
            // The parked half receives no walk input. Let a burst already
            // in progress keep its ordinary movement and collision response.
            parkBody(session.splitOther, false);
            const auto* activeInput = world_.tryGet<PlayerInput>(session.entity);
            auto* spareInput = world_.tryGet<PlayerInput>(session.splitOther);
            if (activeInput && spareInput) {
                spareInput->current.flags = (activeInput->current.flags & (net::InputAttack | net::InputDefend))
                                          | net::InputNoPetPointer;
                spareInput->current.aimAngle = activeInput->current.aimAngle;
                spareInput->current.aimDistance = activeInput->current.aimDistance;
                spareInput->current.rotationStep = activeInput->current.rotationStep;
                spareInput->coordinateInputSource = session.entity;
                if (activeInput->current.moveStrength > 0.0)
                    spareInput->mirroredBubbleHeading = activeInput->current.moveAngle;
            }
            syncSplitProgress(session);
            continue;
        }

        if (slot < 0 || corruptionBlocksSplitter(session.entity)) continue;
        // EQUIPPING IT IS ENOUGH. Not "equipping it and then waiting out the
        // slot's reload": every slot serves one the moment its contents change
        // -- that is what stops a swapped-in spare from dodging a cooldown --
        // and honouring it here would make the petal's own advertised effect
        // cost ten seconds every time it was put on. The only thing that ever
        // holds a split off is a half having just been LOST.
        if (nowMillis < session.splitReadyAtMillis) continue;
        splitSession(session);
    }
}

void GameServer::handleUsePetal(Session& session, ByteReader& reader) {
    const std::uint8_t slot = reader.u8();
    if (!reader.ok() || !session.playing()) return;
    // Budgeted with input rather than with chat: a click on the bar is a
    // gameplay action, and a client that sends nothing else can still send
    // these as fast as it likes.
    if (!spend(session.inputAllowance)) return;
    if (slot >= kLoadoutActiveSlots) return;
    // An admin steering somebody else's flower has their own bar hidden, and
    // their own body is parked off their screen: a click from them would act
    // on a flower they cannot see. The steered player's own click still lands
    // -- a splitter switch is theirs to make, and the control follows it.
    if (session.controlling != 0) return;

    const Loadout* loadout = world_.tryGet<Loadout>(session.entity);
    if (loadout == nullptr) return;
    const LoadoutSlot& entry = loadout->slots[slot];
    if (entry.empty()) return;
    if (!petalIsClickToUse(content().petal(entry.configIndex))) return;
    if (session.splitSwitchReadyAtMillis < 0.0 || clockMillis_ < session.splitSwitchReadyAtMillis) return;

    // A splitter that has not split yet is doing its job on the tick clock --
    // the service above splits on equip -- so a click before that lands has
    // nothing to switch to and must not spend the slot for it.
    if (!session.split() || corruptionBlocksSplitter(session.entity) ||
        corruptionBlocksSplitter(session.splitOther)) return;
    switchSplitHalf(session, clockMillis_);
}

void GameServer::refreshSplitSquadRows(Session& session) {
    if (Squad* squad = squads_.forMember(squadIdOf(session))) {
        broadcastSquadUpdate(*squad);
    } else if (net::Connection* connection = listener_.find(session.connection)) {
        sendSquadUpdate(*connection, nullptr);
    }
}

} // namespace flix

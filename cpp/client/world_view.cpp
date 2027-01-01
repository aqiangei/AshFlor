#include "client/world_view.h"

#include <algorithm>
#include <cmath>
#include <iterator>

#include "client/ease.h"
#include "client/render/mob_art.h"
#include "shared/game/config.h"
#include "shared/game/player_flags.h"
#include "shared/game/terrain.h"

namespace flix {

namespace {

/// rysteria's health_ratio.step(Ui::lerp_amount): 0.2 of the gap per 60 Hz
/// frame, for the green and the white alike.
const double kHealthBarEaseSeconds = easeTimeConstant(0.2);
/// rysteria's lerp(healthbar_lag, health_ratio, amt / 3).
const double kHealthLagEaseSeconds = easeTimeConstant(0.2 / 3.0);
/// How long the red trail holds after a hit before it starts to drain.
constexpr double kHealthLagHoldMillis = 250.0;
/// The most erased petals kept for a death cue between drains.
constexpr std::size_t kMaxRemovedPetals = 1024;

/// florr's plate eases: k = 0.013389/ms for the green, the white and the
/// fade, k = 0.006322/ms for the red -- 0.2 and 0.1 of the gap per 60 Hz
/// frame.
const double kPlateLagEaseSeconds = easeTimeConstant(0.1);
/// How close above the health the green has to be before the red moves.
constexpr double kPlateLagWait = 0.001;
/// A chain bead's bar shows while a shield over this is up, at full health.
constexpr double kPlateShieldShows = 0.001;

} // namespace

BarEaseFractions::BarEaseFractions(double dtSeconds)
    : fill(easeFraction(kHealthBarEaseSeconds, dtSeconds)),
      healthTrail(easeFraction(kHealthLagEaseSeconds, dtSeconds)),
      plateTrail(easeFraction(kPlateLagEaseSeconds, dtSeconds)) {}

void MobPlateEase::snap(double targetHealth, double targetShield, bool visible) {
    health = lag = targetHealth;
    shield = targetShield;
    opacity = visible ? 1.0 : 0.0;
}

void MobPlateEase::step(double targetHealth, double targetShield, bool visible,
                        const BarEaseFractions& fractions) {
    opacity += ((visible ? 1.0 : 0.0) - opacity) * fractions.fill;
    health += (targetHealth - health) * fractions.fill;
    shield += (targetShield - shield) * fractions.fill;
    if (health - targetHealth < kPlateLagWait) {
        lag += (targetHealth - lag) * fractions.plateTrail;
    }
}

bool WorldView::plateShows(const RemoteEntity& e) const {
    if (e.healthFraction <= 0.0) return false;
    const bool labelled = content_ == nullptr || e.kind != net::EntityKind::Mob ||
                          !content_->mob(e.typeIndex).chainBody;
    return labelled || e.healthFraction < 1.0 || e.shieldFraction > kPlateShieldShows;
}

void HealthBarEase::snap(double targetHealth, double targetShield) {
    health = lag = seenHealth_ = targetHealth;
    shield = targetShield;
    hitAtMillis_ = -1e300;
    primed_ = true;
}

void HealthBarEase::step(double targetHealth, double targetShield, double nowMillis,
                         const BarEaseFractions& fractions) {
    if (!primed_) {
        snap(targetHealth, targetShield);
        return;
    }
    if (targetHealth < seenHealth_) hitAtMillis_ = nowMillis;
    seenHealth_ = targetHealth;
    health += (targetHealth - health) * fractions.fill;
    shield += (targetShield - shield) * fractions.fill;
    // Measured against the EASED green, as rysteria's is: the red is what the
    // green has slid back from, never a gap the green has yet to cross.
    if (lag < health) {
        lag = health;
    } else if (nowMillis - hitAtMillis_ > kHealthLagHoldMillis) {
        lag += (health - lag) * fractions.healthTrail;
    }
}

const WorldView::DisplayLists& WorldView::displayLists() const {
    auto& lists = displayCache_.lists;
    if (displayCache_.valid) return lists;
    lists.players.clear();
    lists.npcs.clear();
    lists.bosses.clear();
    lists.drops.clear();
    lists.shimmering.clear();
    lists.mobCount = 0;
    // Kind and rarity are spawn fields. A movement, health or appearance
    // update changes the pointed-to data without changing membership.
    for (const auto& entry : entities_) {
        const auto& e = entry.second;
        switch (e.kind) {
        case net::EntityKind::Player: lists.players.push_back(&e); break;
        case net::EntityKind::Npc: lists.npcs.push_back(&e); break;
        case net::EntityKind::Mob:
            ++lists.mobCount;
            if (e.rarity == Rarity::Apex || e.rarity == Rarity::Ascendant ||
                (e.rarity == Rarity::Zenith && !(e.spawnFlags & net::SpawnIsPet)))
                lists.bosses.push_back(&e);
            break;
        case net::EntityKind::Drop:
            lists.drops.push_back(&e);
            [[fallthrough]];
        case net::EntityKind::Petal:
            if (e.rarity >= Rarity::Ultra) lists.shimmering.push_back(&e);
            break;
        default: break;
        }
    }
    displayCache_.valid = true;
    return lists;
}

RemoteEntity& WorldView::spawnSlot(std::uint32_t id, net::EntityKind kind) {
    displayCache_.valid = false;
    auto& entity = entities_[id];
    if (entity.kind == net::EntityKind::Npc) --npcCount_;
    if (kind == net::EntityKind::Npc) ++npcCount_;
    return entity;
}

void WorldView::clear() {
    npcCount_ = 0;
    displayCache_.valid = false;
    entities_.clear();
    events_.clear();
    practiceMeters_.clear();
    bossDamage_.clear();
    removedPetals_.clear();
    self_ = SelfState{};
    realm_ = Realm::Overworld;
    tick_ = 0;
    selfDrawnPosition_ = {};
    localPreviewOffset_ = {};
    simulationPace_ = net::kTicksPerSecond;
    localCombatInput_ = 0;
    selfSnapPending_ = true;
    selfHealthBar_ = HealthBarEase{};
    suppressSelfCorpse_ = false;
    clockAnchored_ = false;
    clockOffsetMillis_ = 0;
    lastSnapshotRenderMillis_ = 0;
    playbackGapPeakMillis_ = 0;
    delayTargetMillis_ = kMobRenderDelayMillis;
    interpolationDelayMillis = kMobRenderDelayMillis;
}

void WorldView::snapAll() {
    localPreviewOffset_ = {};
    for (auto& entry : entities_) {
        entry.second.needsSnap = true;
        entry.second.samples.clear();
        entry.second.oldestSample = 0;
    }
    selfSnapPending_ = true;
}

void WorldView::clearSelfDeathVisuals() {
    suppressSelfCorpse_ = true;
    if (self_.netId == 0) return;
    const auto it = entities_.find(self_.netId);
    if (it == entities_.end()) return;
    it->second.state = static_cast<std::uint8_t>(it->second.state & ~net::StateDead);
    it->second.faceFlags =
        static_cast<std::uint8_t>(it->second.faceFlags & ~static_cast<std::uint8_t>(FaceDeadEyes));
}

Vec2 WorldView::selfDrawnPosition() const {
    // Until the first snapshot has placed this flower there is nothing to ease
    // from, and the authoritative position is the honest answer.
    return selfSnapPending_ ? self_.position : selfDrawnPosition_ + localPreviewOffset_;
}

void WorldView::setSimulationPace(int ticksPerSecond) {
    simulationPace_ = std::clamp(ticksPerSecond, 1, net::kTicksPerSecond);
}

void WorldView::previewLocalControl(const net::InputFrame& input, const Terrain& terrain,
                                    double renderMillis, double dtSeconds) {
    localCombatInput_ = input.flags & (net::InputAttack | net::InputDefend);
    const auto self = entities_.find(self_.netId);
    const double frameSeconds = std::clamp(dtSeconds, 0.0, 0.05);
    // Match the old response at 60 Hz and cover the same distance in the
    // same time on a 30 Hz or 120 Hz display.
    static const double previewEaseSeconds = easeTimeConstant(35.0 / 60.0);
    const double fraction = easeFraction(previewEaseSeconds, frameSeconds);
    Vec2 target;
    if (simulationPace_ < net::kTicksPerSecond && !selfSnapPending_ && self != entities_.end() &&
        !self->second.dead() && !(self->second.renderFlags & PlayerRenderSwallowed) &&
        !(self->second.state & net::StatePadCharging) && input.moveStrength > 0.0) {
        auto& flower = self->second;
        // Eyes report the local walk direction immediately. Only a recent
        // authoritative position may get a small, terrain-checked lead.
        flower.eyeX += (std::cos(input.moveAngle) * kFlowerEyeTravelX - flower.eyeX) * fraction;
        flower.eyeY += (std::sin(input.moveAngle) * kFlowerEyeTravelY - flower.eyeY) * fraction;
        if (lastSnapshotRenderMillis_ > 0 && renderMillis - lastSnapshotRenderMillis_ < 250.0) {
            const double reach = std::min(8.0, flower.radius * 0.35) * input.moveStrength;
            const Vec2 lead = Vec2::fromAngle(input.moveAngle, reach);
            target = lead;
        }
    }
    const Vec2 preview = localPreviewOffset_ + (target - localPreviewOffset_) * fraction;
    if (self == entities_.end() || preview.lengthSq() <= 1e-6) {
        localPreviewOffset_ = {};
        return;
    }
    const auto clear = [&](Vec2 offset) {
        const Vec2 end = selfDrawnPosition_ + offset;
        return !terrain.resolveWall(end, self->second.radius, realm_).collided &&
               !terrain.segmentBlocked(selfDrawnPosition_, end, realm_);
    };
    if (clear(preview)) {
        localPreviewOffset_ = preview;
    } else if (localPreviewOffset_.lengthSq() > 0.0 && !clear(localPreviewOffset_)) {
        // Hold the previous safe lead against a wall. Resetting it every
        // time a step is blocked makes the camera repeatedly lunge at it.
        // Recheck the lead since the authoritative flower may have moved.
        localPreviewOffset_ = {};
    }
}

double WorldView::toRenderClock(double serverMillis, double localMillis) {
    const double observed = serverMillis - localMillis;
    if (!clockAnchored_ || std::fabs(observed - clockOffsetMillis_) > 2000.0) {
        clockOffsetMillis_ = observed;
        clockAnchored_ = true;
        playbackGapPeakMillis_ = 0;
        delayTargetMillis_ = kMobRenderDelayMillis;
    } else {
        // How long the previous sample had to last before this one arrived.
        // This includes slow server ticks as well as transport jitter.
        const double gap = localMillis - lastSnapshotRenderMillis_;
        playbackGapPeakMillis_ = std::max(gap, playbackGapPeakMillis_ * kPlaybackGapMemory);
        delayTargetMillis_ = clamp(std::max(kSnapshotGapMillis, playbackGapPeakMillis_) +
                                       kPlaybackMarginMillis,
                                   kMobRenderDelayMillis, kMaxMobRenderDelayMillis);
        // Slow, because this is correcting drift between two crystals, not
        // tracking the network. A fast gain would let one late packet drag the
        // whole playback timeline and undo the de-jitter it exists for.
        clockOffsetMillis_ += (observed - clockOffsetMillis_) * 0.02;
    }
    lastSnapshotRenderMillis_ = serverMillis - clockOffsetMillis_;
    return lastSnapshotRenderMillis_;
}

namespace {

/// The entities played back from a sample history rather than eased. An NPC
/// plays back like the mob it is built from: a cruising oracle moves exactly
/// as a bee does, and wants the same smoothing.
bool isBuffered(net::EntityKind kind) {
    return kind == net::EntityKind::Mob || kind == net::EntityKind::Npc;
}

void pushSample(RemoteEntity& e, double timeMillis) {
    auto& samples = e.samples;
    // The endpoints of a motionless interval interpolate and extrapolate
    // exactly like all its interior samples. Keep the most recent endpoint so
    // a mob starting up again still moves over a single snapshot interval.
    if (samples.size() == 2 && samples[0].position == e.targetPosition &&
        samples[1].position == e.targetPosition) {
        samples.back().timeMillis = timeMillis;
        return;
    }
    if (samples.size() >= static_cast<std::size_t>(kMobSampleCapacity)) {
        auto& oldest = samples[e.oldestSample];
        // A loop can return to the same point. Keep the excursion until its
        // last moving sample leaves the playback window.
        if (oldest.position == e.targetPosition && e.latestSample().position == e.targetPosition &&
            std::all_of(samples.begin(), samples.end(), [&](const RemoteEntity::Sample& s) {
                return s.position == e.targetPosition;
            })) {
            samples.front() = oldest;
            samples.resize(2);
            samples.back() = {timeMillis, e.targetPosition};
            e.oldestSample = 0;
        } else {
            oldest = {timeMillis, e.targetPosition};
            if (++e.oldestSample == samples.size()) e.oldestSample = 0;
        }
        return;
    }
    if (samples.size() == 2) samples.reserve(kMobSampleCapacity);
    samples.push_back({timeMillis, e.targetPosition});
}

} // namespace

net::PracticeMeter WorldView::practiceMeter(std::uint32_t netId) const {
    for (const auto& meter : practiceMeters_) {
        if (meter.netId == netId) return meter;
    }
    return {};
}

bool WorldView::applyBossDamage(ByteReader& reader) {
    const auto count = reader.u8();
    if (count > net::kBossDamageTargets) return false;
    decltype(bossDamage_) update;
    for (std::uint8_t i = 0; i < count; ++i) {
        const auto id = reader.u32();
        const auto rows = reader.u8();
        if (id == 0 || rows == 0 || rows > net::kBossDamageRows || update.count(id)) return false;
        auto& rank = update[id];
        for (std::uint8_t j = 0; j < rows; ++j) {
            auto name = reader.str();
            const double damage = reader.f64();
            if (!reader.ok() || !std::isfinite(damage) || damage <= 0) return false;
            rank.rows.push_back({std::move(name), damage});
        }
        rank.ownRank = reader.varU32();
        if (rank.ownRank == net::kBossDamageOwnUnavailable) continue;
        if (rank.ownRank > rows) {
            if (rows != net::kBossDamageRows) return false;
            rank.ownDamage = reader.f64();
            if (!reader.ok() || !std::isfinite(rank.ownDamage) || rank.ownDamage <= 0)
                return false;
        } else if (rank.ownRank != 0) {
            rank.ownDamage = rank.rows[rank.ownRank - 1].damage;
        }
    }
    if (!reader.ok() || reader.remaining() != 0) return false;
    bossDamage_.swap(update);
    return true;
}

bool WorldView::applySnapshot(ByteReader& reader, double receivedMillis, bool keepTransientEffects) {
    const std::uint32_t tick = reader.u32();
    const double serverTime = reader.f64();
    const Vec2 selfPosition = reader.position();

    // The figures the server says changed (net::SelfFields); an absent group
    // keeps what the last snapshot that carried it said.
    const std::uint8_t selfMask = reader.u8();
    double health = self_.health, maxHealth = self_.maxHealth;
    double mana = self_.mana, maxMana = self_.maxMana;
    double luck = self_.luck;
    std::uint32_t splitNetId = self_.splitNetId;
    auto splitRealm = self_.splitRealm;
    auto splitHealthRatio = self_.splitHealthRatio;
    double splitMana = self_.splitMana, splitMaxMana = self_.splitMaxMana;
    double secondChanceMillis = self_.secondChanceMillis;
    double secondChanceCooldownMillis = self_.secondChanceCooldownMillis;
    double bandageMillis = self_.bandageMillis;
    auto wave = self_.wave;
    double totalXp = self_.totalXp, stars = self_.stars;
    int level = self_.level;
    if (selfMask & net::SelfHealth) {
        health = reader.f32();
        maxHealth = reader.f32();
    }
    if (selfMask & net::SelfMana) {
        mana = reader.f32();
        maxMana = reader.f32();
    }
    if (selfMask & net::SelfProgress) {
        totalXp = reader.f64();
        level = reader.u16();
        stars = reader.f64();
    }
    if (selfMask & net::SelfSplitMana) {
        splitNetId = reader.u32();
        splitMana = reader.f32();
        splitMaxMana = reader.f32();
        splitHealthRatio = reader.f32();
        splitRealm = reader.u8();
    }
    if (selfMask & net::SelfCombatTimers) {
        secondChanceMillis = reader.f32();
        secondChanceCooldownMillis = reader.f32();
        bandageMillis = reader.f32();
    }
    if (selfMask & net::SelfWave) {
        wave.round = reader.u32();
        wave.remainingMillis = reader.u32();
        wave.durationMillis = reader.u32();
        wave.theme = static_cast<net::WaveTheme>(reader.u8());
    }

    if (selfMask & net::SelfLuck) luck = reader.f64();
    const float reach = (selfMask & net::SelfPickupReach) ? reader.f32() : self_.pickupReach;

    // The viewer's own reloading and damaged slots, in wire order with the rest
    // of the self block. A slot that has reloaded or is back at full health is
    // simply absent from the list, which is what keeps a missed frame from
    // stranding the bar's wedge or its drained tile.
    std::array<double, kLoadoutActiveSlots> slotReload{};
    std::array<double, kLoadoutActiveSlots> slotHealth = fullSlotHealth();
    std::array<double, kLoadoutActiveSlots> slotCounter = noSlotCounters();
    const std::uint8_t reportCount = reader.u8();
    for (std::uint8_t i = 0; i < reportCount && i < net::kMaxReportedSlots; ++i) {
        const std::uint8_t slot = reader.u8();
        const double remaining = reader.u16();
        const double health = reader.unitByte();
        const std::uint16_t tag = reader.u16();
        const double counter = tag == net::kWideSlotCounter ? reader.f64()
                             : tag == net::kNoSlotCounter ? -1.0 : tag;
        if (slot >= kLoadoutActiveSlots) continue;
        slotReload[slot] = remaining;
        slotHealth[slot] = health;
        // The sentinel is the petal saying it has no number at all; every
        // other value, zero included, is one the bar prints.
        slotCounter[slot] = std::isfinite(counter) ? counter : -1.0;
    }

    // Snapshots are ordered by TCP, but a reconnect can replay an older tick.
    // Applying it would rewind every entity by a frame.
    if (tick_ != 0 && tick <= tick_) return true;

    const std::uint16_t spawnCount = reader.u16();
    const std::uint16_t updateCount = reader.u16();

    // Decode into scratch first so a truncated frame leaves the view untouched
    // rather than half-applied.
    struct Spawn {
        std::uint32_t netId;
        std::uint32_t dropQuantity = 1;
        net::EntityKind kind;
        std::uint16_t typeIndex;
        Rarity rarity;
        std::uint8_t flags;
        Vec2 position;
        double angle;
        double radius;
        double healthFraction;
        std::uint8_t state;
        std::uint8_t faceFlags;
        std::uint16_t equipFlags;
        std::uint32_t renderFlags;
        std::uint16_t level;
        Rarity bestRarity;
        std::uint32_t arenaScore;
        double shieldFraction;
        std::string equippedSkinId;
        std::uint32_t ownerNetId;
        std::uint8_t petalVariant = 0;
        std::uint8_t npcRecipe = 0;
        std::uint8_t npcNextRecipe = 0;
        double npcRecipeRefreshAtMillis = 0;
        std::string name;
    };
    std::vector<Spawn> spawns;
    spawns.reserve(spawnCount);
    // Ids are gaps from the previous record's in the same list; see the
    // Snapshots layout in protocol.h.
    std::uint32_t previousId = 0;
    for (std::uint16_t i = 0; i < spawnCount; ++i) {
        Spawn& s = spawns.emplace_back();
        s.netId = previousId += reader.varU32();
        s.kind = static_cast<net::EntityKind>(reader.u8());
        s.typeIndex = reader.u16();
        s.rarity = clampRarity(reader.u8());
        s.flags = reader.u8();
        s.position = reader.position();
        s.angle = reader.angle();
        s.radius = reader.f32();
        s.healthFraction = net::readHealthFraction(reader, (s.flags & net::SpawnHealthWide) != 0);
        s.state = reader.u8();
        if (s.kind == net::EntityKind::Drop) s.dropQuantity = reader.u32();
        s.level = 1;
        s.bestRarity = Rarity::Common;
        if (s.kind == net::EntityKind::Player) {
            s.faceFlags = reader.u8();
            s.equipFlags = reader.u16();
            s.renderFlags = reader.u32();
            s.level = reader.u16();
            s.bestRarity = clampRarity(reader.u8());
            s.arenaScore = reader.u32();
            s.shieldFraction = reader.u8() / 255.0;
            s.equippedSkinId = reader.str();
        }
        if (s.kind == net::EntityKind::Petal) { s.ownerNetId = reader.u32(); s.petalVariant = reader.u8(); }
        if (s.kind == net::EntityKind::Npc) {
            s.npcRecipe = reader.u8();
            s.npcNextRecipe = reader.u8();
            s.npcRecipeRefreshAtMillis = reader.f64();
        }
        if (s.flags & net::SpawnHasName) s.name = reader.str();
        if (!reader.ok()) return false;
    }

    // Movement is common to entire volleys. Only player appearance changes
    // need string storage. Keep both streams staged until the packet validates.
    struct VisualUpdate {
        std::uint8_t faceFlags;
        std::uint16_t equipFlags;
        std::uint32_t renderFlags;
        std::uint16_t level;
        Rarity bestRarity;
        std::uint32_t arenaScore;
        double shieldFraction;
        std::string equippedSkinId;
    };
    std::vector<VisualUpdate> visuals;
    struct Update {
        std::uint32_t netId;
        std::uint16_t mask;
        std::uint32_t dropQuantity;
        Vec2 position;
        /// FieldPositionDelta's raw steps, added to the entity's target
        /// position at commit, after this snapshot's spawns are in.
        std::int16_t deltaX;
        std::int16_t deltaY;
        double angle;
        double healthFraction;
        std::uint8_t state;
        double radius;
        std::uint16_t visualIndex;
        std::uint8_t petalVariant;
    };
    std::vector<Update> updates;
    updates.reserve(updateCount);
    previousId = 0;
    for (std::uint16_t i = 0; i < updateCount; ++i) {
        Update& u = updates.emplace_back();
        u.netId = previousId += reader.varU32();
        u.mask = static_cast<std::uint16_t>(reader.varU32());
        if ((u.mask & (net::FieldPosition | net::FieldPositionDelta)) ==
            net::FieldPositionDelta) {
            // The short move, widened to the full delta's steps so that the
            // commit below has one form to add.
            const int widen =
                static_cast<int>(net::kPositionDeltaScale / net::kPositionShortDeltaScale);
            u.deltaX = static_cast<std::int16_t>(reader.i8() * widen);
            u.deltaY = static_cast<std::int16_t>(reader.i8() * widen);
        } else if (u.mask & net::FieldPositionDelta) {
            u.deltaX = reader.i16();
            u.deltaY = reader.i16();
        } else if (u.mask & net::FieldPosition) {
            u.position = reader.position();
        }
        if (u.mask & net::FieldDropQuantity) u.dropQuantity = reader.u32();
        if (u.mask & net::FieldAngle) u.angle = reader.angle();
        if (u.mask & net::FieldHealth) {
            u.healthFraction =
                net::readHealthFraction(reader, (u.mask & net::FieldHealthWide) != 0);
        }
        if (u.mask & net::FieldState) u.state = reader.u8();
        if (u.mask & net::FieldSize) u.radius = reader.f32();
        if (u.mask & net::FieldPlayerVisuals) {
            u.visualIndex = static_cast<std::uint16_t>(visuals.size());
            auto& visual = visuals.emplace_back();
            visual.faceFlags = reader.u8();
            visual.equipFlags = reader.u16();
            visual.renderFlags = reader.u32();
            visual.level = reader.u16();
            visual.bestRarity = clampRarity(reader.u8());
            visual.arenaScore = reader.u32();
            visual.shieldFraction = reader.u8() / 255.0;
            visual.equippedSkinId = reader.str();
        }
        if (u.mask & net::FieldPetalVariant) u.petalVariant = reader.u8();
        if (!reader.ok()) return false;
    }

    const std::uint16_t removalCount = reader.u16();
    std::vector<std::uint32_t> removals;
    removals.reserve(removalCount);
    previousId = 0;
    for (std::uint16_t i = 0; i < removalCount; ++i) removals.push_back(previousId += reader.varU32());
    if (!reader.ok()) return false;

    const std::uint16_t eventCount = reader.u16();
    std::vector<ViewEvent> events;
    std::vector<net::PracticeMeter> practiceMeters;
    events.reserve(eventCount);
    for (std::uint16_t i = 0; i < eventCount; ++i) {
        ViewEvent e;
        const std::uint8_t head = reader.u8();
        e.kind = static_cast<net::EventKind>(head & net::kEventKindMask);
        e.netId = reader.varU32();
        if (e.kind == net::EventKind::PracticeMeter) {
            const double dps = reader.f64();
            const double total = reader.f64();
            const double lastHit = reader.f64();
            if (std::isfinite(dps) && dps >= 0 && std::isfinite(total) && total >= 0 &&
                std::isfinite(lastHit) && lastHit >= 0) {
                practiceMeters.push_back({e.netId, dps, total, lastHit});
            }
            continue;
        }
        e.otherNetId = reader.varU32();
        e.amount = reader.f32();
        // Near events place themselves by an offset from the viewer position
        // this same snapshot's header carried (net::kEventNearPosition).
        const bool nearPosition = (head & net::kEventNearPosition) != 0;
        const auto readPoint = [&]() -> Vec2 {
            if (!nearPosition) return reader.position();
            const double dx = reader.i16();
            const double dy = reader.i16();
            return {selfPosition.x + dx / net::kEventPositionScale,
                    selfPosition.y + dy / net::kEventPositionScale};
        };
        e.position = readPoint();
        if (head & net::kEventNoRadius) e.radius = 0;
        else e.radius = reader.f32();
        e.flag = reader.u8();
        if (e.kind == net::EventKind::PickedUp) {
            e.pickupQuantity = reader.u32();
            e.pickupByAccount = reader.boolean();
            // The server banks a pickup as a positive inventory count. Ignore
            // impossible cues without losing the other events in the frame.
            if (e.pickupQuantity == 0 || e.pickupQuantity > kMaxStackCount ||
                !(e.amount >= 0 && e.amount < kNoPetal) || e.amount != std::trunc(e.amount) ||
                e.flag >= kRarityCount) continue;
        }
        // Lightning carries a variable point tail; see EventKind. A frame
        // that ends inside it hands back zeroes and trips the reader's ok()
        // flag, which the check below turns into a rejected snapshot -- the
        // tail must be consumed either way, or its bytes would be read as the
        // next event's header.
        if (e.kind == net::EventKind::Lightning) {
            const std::uint8_t targets = reader.u8();
            if (keepTransientEffects) e.points.reserve(targets);
            for (std::uint8_t t = 0; t < targets; ++t) {
                const auto point = readPoint();
                if (keepTransientEffects) e.points.push_back(point);
            }
        }
        if (!keepTransientEffects &&
            (e.kind == net::EventKind::Lightning || e.kind == net::EventKind::Explosion)) continue;
        events.push_back(std::move(e));
    }
    if (!reader.ok()) return false;

    // --- commit ------------------------------------------------------------
    tick_ = tick;
    // Mob samples are stamped on the server's own timeline, mapped onto this
    // client's render clock. See toRenderClock().
    const double sampleMillis = toRenderClock(serverTime, receivedMillis);

    selfPositionEase_.observe(self_.position, selfPosition);
    self_.position = selfPosition;
    self_.health = health;
    self_.maxHealth = maxHealth;
    self_.luck = std::isfinite(luck) ? luck : 1.0;
    self_.pickupReach = std::isfinite(reach) ? std::max(0.f, reach) : 0.f;
    self_.mana = mana;
    self_.maxMana = maxMana;
    self_.splitNetId = splitNetId;
    self_.splitMana = splitMana;
    self_.splitMaxMana = splitMaxMana;
    self_.splitRealm = splitRealm;
    self_.splitHealthRatio = splitHealthRatio;
    self_.secondChanceMillis = secondChanceMillis;
    self_.secondChanceCooldownMillis = secondChanceCooldownMillis;
    self_.bandageMillis = bandageMillis;
    if (selfMask & net::SelfWave) {
        self_.wave = wave;
        self_.waveRemainingMillis = wave.remainingMillis;
    }
    self_.totalXp = totalXp;
    self_.level = level;
    self_.stars = stars;
    self_.slotReloadRemainingMillis = slotReload;
    self_.slotHealthFraction = slotHealth;
    self_.slotCounter = slotCounter;

    for (Spawn& s : spawns) {
        RemoteEntity e;
        e.netId = s.netId;
        e.kind = s.kind;
        e.typeIndex = s.typeIndex;
        e.rarity = s.rarity;
        e.spawnFlags = s.flags;
        e.name = std::move(s.name);
        // Drawn AT the spawn position, not eased toward it: a fresh entity
        // must not slide in from wherever a recycled record left the slot.
        e.targetPosition = e.position = s.position;
        e.targetAngle = e.angle = s.angle;
        e.needsSnap = true;
        if (isBuffered(s.kind)) {
            e.samples.reserve(2);
            pushSample(e, sampleMillis);
        }
        e.radius = s.radius;
        e.healthFraction = s.healthFraction;
        e.state = s.state;
        e.dropQuantity = s.dropQuantity;
        e.faceFlags = s.faceFlags;
        e.equipFlags = s.equipFlags;
        e.renderFlags = s.renderFlags;
        e.level = s.level;
        e.bestRarity = s.bestRarity;
        e.arenaScore = s.arenaScore;
        e.shieldFraction = s.shieldFraction;
        e.healthBar.snap(e.healthFraction, e.shieldFraction);
        e.equippedSkinId = std::move(s.equippedSkinId);
        e.ownerNetId = s.ownerNetId;
        e.petalVariant = s.petalVariant;
        e.npcRecipe = s.npcRecipe;
        e.npcNextRecipe = s.npcNextRecipe;
        e.npcRecipeRefreshAtMillis = s.npcRecipeRefreshAtMillis > 0
            ? sampleMillis + s.npcRecipeRefreshAtMillis - serverTime : 0;
        if (s.flags & net::SpawnIsSelf) {
            // Continue despawns the corpse and spawns a fresh body. Drop the
            // fallen one immediately so it cannot keep painting next to the
            // reborn flower for the tick the removal is still in flight.
            if (self_.netId != 0 && self_.netId != s.netId) {
                const auto old = entities_.find(self_.netId);
                if (old != entities_.end()) {
                    if (old->second.kind == net::EntityKind::Npc) --npcCount_;
                    displayCache_.valid = false;
                    entities_.erase(old);
                }
            }
            self_.netId = s.netId;
            suppressSelfCorpse_ = false;
            // A spawn record for your own flower is a join or a respawn.
            // Either way there is no continuity worth easing across.
            selfSnapPending_ = true;
        }
        if (suppressSelfCorpse_ && s.netId == self_.netId) {
            e.state = static_cast<std::uint8_t>(e.state & ~net::StateDead);
            e.faceFlags = static_cast<std::uint8_t>(
                e.faceFlags & ~static_cast<std::uint8_t>(FaceDeadEyes));
            if ((s.state & net::StateDead) == 0) suppressSelfCorpse_ = false;
        }
        if (e.kind == net::EntityKind::Player) {
            const auto guild = guildNames_.find(e.name);
            if (guild != guildNames_.end()) e.guildName = guild->second;
        }
        spawnSlot(s.netId, e.kind) = std::move(e);
    }

    for (const Update& u : updates) {
        auto it = entities_.find(u.netId);
        // An update for an entity we never saw spawn is not an error: the
        // spawn may have been dropped by a viewport edge case. Ignoring it is
        // correct -- the next tick's diff will spawn it properly.
        if (it == entities_.end()) continue;
        RemoteEntity& e = it->second;

        // An omitted field falls back to the last AUTHORITATIVE value and
        // never to the rendered one: `position` and `angle` are mutated every
        // frame by interpolate(), so feeding them back in would have the
        // client chase its own lagging output and wobble.
        const Vec2 previousTarget = e.targetPosition;
        if (u.mask & net::FieldPositionDelta) {
            e.targetPosition.x += u.deltaX / net::kPositionDeltaScale;
            e.targetPosition.y += u.deltaY / net::kPositionDeltaScale;
        } else if (u.mask & net::FieldPosition) {
            e.targetPosition = u.position;
        }
        if (e.kind == net::EntityKind::Player) {
            e.flowerPositionEase.observe(previousTarget, e.targetPosition);
        }
        if (u.mask & net::FieldAngle) e.targetAngle = u.angle;
        if (isBuffered(e.kind)) pushSample(e, sampleMillis);
        if (u.mask & net::FieldDropQuantity) e.dropQuantity = u.dropQuantity;
        if (u.mask & net::FieldHealth) e.healthFraction = u.healthFraction;
        if (u.mask & net::FieldState) e.state = u.state;
        if (u.mask & net::FieldSize) e.radius = u.radius;
        if (u.mask & net::FieldPlayerVisuals) {
            const auto& visual = visuals[u.visualIndex];
            e.faceFlags = visual.faceFlags;
            e.equipFlags = visual.equipFlags;
            e.renderFlags = visual.renderFlags;
            e.level = visual.level;
            e.bestRarity = visual.bestRarity;
            e.arenaScore = visual.arenaScore;
            e.shieldFraction = visual.shieldFraction;
            e.equippedSkinId = visual.equippedSkinId;
        }
        // Revived can beat the snapshot that drops StateDead / FaceDeadEyes.
        // Keep the corpse pose off the viewer's flower until living state
        // arrives, otherwise a same-tick update paints X-eyes again.
        if (u.mask & net::FieldPetalVariant) {
            e.petalVariant = u.petalVariant;
            e.petalAgeSeconds = 0.0;
        }
        if (suppressSelfCorpse_ && u.netId == self_.netId) {
            const bool stillDead = (e.state & net::StateDead) != 0;
            e.state = static_cast<std::uint8_t>(e.state & ~net::StateDead);
            e.faceFlags = static_cast<std::uint8_t>(
                e.faceFlags & ~static_cast<std::uint8_t>(FaceDeadEyes));
            if (!stillDead) suppressSelfCorpse_ = false;
        }
    }

    for (const std::uint32_t netId : removals) {
        const auto it = entities_.find(netId);
        if (it == entities_.end()) continue;
        // Most of these simply left view and are never asked for. A flower
        // that teleports drops its whole screen at once, so the pile is
        // bounded in case nothing drains it.
        const bool petal = it->second.kind == net::EntityKind::Petal ||
                           it->second.kind == net::EntityKind::Projectile;
        if (petal && removedPetals_.size() < kMaxRemovedPetals) {
            removedPetals_.push_back(std::move(it->second));
        }
        if (it->second.kind == net::EntityKind::Npc) --npcCount_;
        displayCache_.valid = false;
        entities_.erase(it);
    }

    // One sample per snapshot for every buffered entity, the ones this
    // snapshot did not mention included. The server leaves out anything that
    // has not moved past its tolerance, so a standing mob is simply absent --
    // and without a sample its timeline stops at the last move it made.
    // Playback then runs off the end of the history: the mob is extrapolated a
    // whole step past where it stopped and held there, and when it moves again
    // the first new sample pairs with one seconds old, so most of that step is
    // drawn in a single frame. Absent means "where you last had it", which is
    // exactly what the server's diff believes the client holds.
    //
    // The far band (Replicator::farSnapshotStride) is absent three snapshots
    // in four too, and is held the same way, so it is drawn stepping. That
    // band starts a quarter screen past the drawn edge, measured from the
    // body's edge, so a mob crossing into the near box is at full rate long
    // before any of it is seen.
    for (auto& entry : entities_) {
        RemoteEntity& e = entry.second;
        if (!isBuffered(e.kind)) continue;
        if (e.samples.empty() || e.latestSample().timeMillis < sampleMillis) {
            pushSample(e, sampleMillis);
        }
    }

    events_.insert(events_.end(), std::make_move_iterator(events.begin()),
                   std::make_move_iterator(events.end()));
    practiceMeters_ = std::move(practiceMeters);
    return true;
}

namespace {

/// Plays a mob back from its sample history at `renderMillis`.
///
/// Returns false when there is not enough history to bracket that instant, in
/// which case the caller falls back to the plain ease -- freezing on the
/// newest sample instead would stall every mob for the first playback delay
/// after it comes into view.
bool playBack(const RemoteEntity& e, double renderMillis, Vec2& out) {
    const auto& samples = e.samples;
    if (samples.size() < 2) return false;

    // Walk back from the newest pair to the one bracketing renderMillis.
    const auto previous = [&](std::size_t i) { return i == 0 ? samples.size() - 1 : i - 1; };
    std::size_t b = previous(e.oldestSample);
    std::size_t a = previous(b);
    while (a != e.oldestSample && samples[a].timeMillis > renderMillis) {
        b = a;
        a = previous(a);
    }
    const RemoteEntity::Sample& before = samples[a];
    const RemoteEntity::Sample& after = samples[b];
    if (samples.size() == 2 && before.position == after.position) {
        out = after.position;
        return true;
    }
    const double span = after.timeMillis - before.timeMillis;
    if (!(span > 0.0)) {
        out = after.position;
        return true;
    }

    if (after.timeMillis <= renderMillis) {
        // The stream has not caught up with the render clock. Extrapolate at
        // most one sample forward, which rides out a single late packet;
        // beyond that the mob holds, because guessing further sends it
        // through walls and then snaps it back.
        const double overshoot = std::min((renderMillis - after.timeMillis) / span, 1.0);
        out = after.position + (after.position - before.position) * overshoot;
        return true;
    }

    // Clamped: renderMillis can predate the oldest pair just after the buffer
    // seeds, and a negative alpha extrapolates backwards.
    const double f = std::max(0.0, (renderMillis - before.timeMillis) / span);
    out = before.position + (after.position - before.position) * f;
    return true;
}

} // namespace

void FlowerPositionEase::observe(Vec2 previousTarget, Vec2 target) {
    // Check the hop between authoritative positions. A fast flower can outrun
    // its rendered position by this much without ever making a teleport.
    cutPending |= distanceSq(previousTarget, target) >
                  kTeleportSnapDistance * kTeleportSnapDistance;
}

void FlowerPositionEase::step(Vec2& position, Vec2 target, double fraction, double carry) {
    const Vec2 gap = target - position;
    const Vec2 guideGap = gap - guideOffset;
    if (cutPending ||
        (std::fabs(gap.x) < kSettleEpsilon && std::fabs(gap.y) < kSettleEpsilon &&
         std::fabs(guideGap.x) < kSettleEpsilon && std::fabs(guideGap.y) < kSettleEpsilon)) {
        position = target;
        *this = {};
        return;
    }

    // Exact update of two cascaded exponential eases. A new target changes
    // the guide's speed first, so the drawn speed is continuous at receipt.
    const Vec2 movement = gap * fraction - guideGap * carry;
    guideOffset += guideGap * fraction - movement;
    position += movement;
}

void WorldView::interpolate(double nowMillis, double dtSeconds) {
    const double t = easeFraction(easeTimeConstantSeconds, dtSeconds);
    // Split the time constant to keep the same steady-motion lag.
    const double flowerStep = 2.0 * clamp(dtSeconds, 0.0, kMaxEaseStepSeconds) /
                              easeTimeConstantSeconds;
    const double flowerFraction = -std::expm1(-flowerStep);
    const double flowerCarry = flowerStep * std::exp(-flowerStep);
    const double eyeT = easeFraction(kEyeEaseSeconds, dtSeconds);
    const BarEaseFractions barFractions(dtSeconds);

    // Slewed rather than set: the delay is where on the timeline playback is
    // reading, so a jump in it is a jump in every mob at once.
    {
        const double frameMillis = clamp(dtSeconds, 0.0, 0.1) * 1000.0;
        const double gap = delayTargetMillis_ - interpolationDelayMillis;
        const double reach = frameMillis * (gap > 0 ? kDelayGrowRate : kDelayShrinkRate);
        interpolationDelayMillis += clamp(gap, -reach, reach);
    }
    const double renderMillis = nowMillis - interpolationDelayMillis;

    // Reload runs on the frame clock between snapshots. Twenty corrections a
    // second are enough to keep it honest and nowhere near enough to sweep a
    // wedge that turns through five revolutions smoothly.
    const double simulationDelta = dtSeconds * simulationPace_ / net::kTicksPerSecond;
    self_.secondChanceMillis = std::max(0.0, self_.secondChanceMillis - simulationDelta * 1000.0);
    self_.secondChanceCooldownMillis =
        std::max(0.0, self_.secondChanceCooldownMillis - simulationDelta * 1000.0);
    self_.bandageMillis = std::max(0.0, self_.bandageMillis - simulationDelta * 1000.0);
    self_.waveRemainingMillis = std::max(0.0, self_.waveRemainingMillis - dtSeconds * 1000.0);
    for (double& remaining : self_.slotReloadRemainingMillis) {
        remaining = std::max(0.0, remaining - simulationDelta * 1000.0);
    }

    // Reapplied per frame rather than once when the command runs: the server
    // resends the real flags with every snapshot, and an override written once
    // would last until the next one and no longer.
    if (localFlags.overridesFace || localFlags.overridesEquip || localFlags.overridesRender) {
        const auto mine = entities_.find(self_.netId);
        if (mine != entities_.end()) {
            if (localFlags.overridesFace) mine->second.faceFlags = localFlags.faceFlags;
            if (localFlags.overridesEquip) mine->second.equipFlags = localFlags.equipFlags;
            if (localFlags.overridesRender) mine->second.renderFlags = localFlags.renderFlags;
        }
    }

    // --- the viewer's own flower ------------------------------------------
    //
    // First, because the camera, the cursor control law and this flower's own
    // petal ring are all anchored to it. Eased at exactly the same rate as
    // every other flower. Tracked separately from its entity record because
    // that record does not exist until its spawn arrives, and the camera needs
    // an answer before then.
    //
    // A join or a respawn has nothing to ease from, the HUD's bar included.
    const bool selfJoined = selfSnapPending_;
    if (selfSnapPending_) {
        selfDrawnPosition_ = self_.position;
        selfPositionEase_ = {};
        selfSnapPending_ = false;
    } else {
        selfPositionEase_.step(selfDrawnPosition_, self_.position, flowerFraction, flowerCarry);
    }

    // Resolve each petal's owner once. Loose petals and orphans move in
    // world space, so they can advance alongside the other bodies. Attached
    // petals wait for the owner and any moon to finish moving.
    framePetals_.clear();
    ringAnchors_.clear();
    for (auto& entry : entities_) {
        RemoteEntity& e = entry.second;
        if (e.kind == net::EntityKind::Petal) {
            e.petalAgeSeconds += simulationDelta;
            if (!e.isLoosePetal()) {
                const auto owner = entities_.find(e.ownerNetId);
                if (owner != entities_.end()) {
                    framePetals_.push_back({&e, &owner->second});
                    continue;
                }
            } else if (content_ && !e.dead() && petalAnchorsRing(content_->petal(e.typeIndex))) {
                ringAnchors_[e.ownerNetId] = &e;
            }

            if (e.needsSnap) {
                e.position = e.targetPosition;
                e.needsSnap = false;
            } else {
                e.position += (e.targetPosition - e.position) * t;
            }
            e.angle = e.targetAngle;
            continue;
        }
        const bool isFlower = e.kind == net::EntityKind::Player;
        if (e.kind == net::EntityKind::Effect) e.effectAgeSeconds += dtSeconds;

        if (e.needsSnap) {
            e.position = e.targetPosition;
            e.angle = e.targetAngle;
            e.flowerPositionEase = {};
            e.needsSnap = false;
        } else if (isFlower) {
            e.flowerPositionEase.step(e.position, e.targetPosition, flowerFraction, flowerCarry);
        } else if (isBuffered(e.kind) && playBack(e, renderMillis, e.position)) {
            // Position came from the sample history; facing is handled below.
        } else {
            e.position += (e.targetPosition - e.position) * t;
        }

        // Facing. A flower's comes straight off the wire because it drives the
        // eyes, and easing it makes the pupils swim behind the cursor. A mob's
        // is eased instead of played back: passive AI turns up to 180 degrees
        // in one server step, and replaying that inside a single sample
        // interval reads as a snap. An NPC's is eased for the same reason: an
        // idle one glances somewhere new in a single step, and its facing is
        // what its eye follows.
        if (e.kind == net::EntityKind::Mob || e.kind == net::EntityKind::Npc) {
            e.angle = lerpAngle(e.angle, e.targetAngle, t);
        } else {
            e.angle = e.targetAngle;
        }

        if (isFlower) {
            e.eyeX += (std::cos(e.angle) * kFlowerEyeTravelX - e.eyeX) * eyeT;
            e.eyeY += (std::sin(e.angle) * kFlowerEyeTravelY - e.eyeY) * eyeT;
        }

        // A flower charging a pad turns at the reference's 0.008 rad/ms for as
        // long as it stands there, and starts from upright on the next one.
        if (isFlower && (e.state & net::StatePadCharging) != 0) {
            e.padSpin += kPadSpinRadiansPerSecond * dtSeconds;
        } else {
            e.padSpin = 0.0;
        }

        e.healthBar.step(e.healthFraction, e.shieldFraction, nowMillis, barFractions);
        if (e.kind == net::EntityKind::Mob || e.kind == net::EntityKind::Npc) {
            e.plate.step(e.healthFraction, e.shieldFraction, plateShows(e), barFractions);
        }
    }

    // The viewer's flower reads the same position the camera and its ring use,
    // so nothing can disagree with it by even a fraction of a pixel.
    const auto self = entities_.find(self_.netId);
    if (self != entities_.end() && self->second.isSelf()) {
        self->second.position = selfDrawnPosition_;
    }

    // The HUD's bar reads SelfState's exact figures rather than the body's
    // quantised fraction; only the shield is the body's, as it is nowhere else.
    {
        const double health = self_.maxHealth > 0
                                  ? clamp(std::max(0.0, self_.health) / self_.maxHealth, 0.0, 1.0)
                                  : 0.0;
        const double shield =
            self != entities_.end() ? clamp(self->second.shieldFraction, 0.0, 1.0) : 0.0;
        if (selfJoined) {
            selfHealthBar_.snap(health, shield);
        } else {
            selfHealthBar_.step(health, shield, nowMillis, barFractions);
        }
    }

    for (const auto& member : framePetals_) {
        RemoteEntity& e = *member.petal;
        const RemoteEntity* frame = member.owner;
        // Worn and fixed-direction petals never transfer to a moon.
        if (!ringAnchors_.empty()) {
            const auto anchor = ringAnchors_.find(e.ownerNetId);
            if (anchor != ringAnchors_.end()) {
                const PetalConfig& config = content_->petal(e.typeIndex);
                if (!config.noPhysics && !config.hasFixedDirection) frame = anchor->second;
            }
        }
        // The ring changed hands since last frame. Rebased from where the
        // petal is DRAWN, so it carries on from there toward its place in the
        // new frame instead of jumping by the distance between the two.
        if (e.frameNetId != frame->netId) {
            if (e.frameNetId != 0 && !e.needsSnap) e.ownerOffset = e.position - frame->position;
            e.frameNetId = frame->netId;
        }

        // Smooth where the petal sits IN THE FRAME, then put it back on the
        // frame's drawn position. See RemoteEntity::ownerOffset.
        //
        // The facing is eased at the same rate as the offset. A clump grain
        // drawn pointing at its clump's centre turns with the ring, and taken
        // straight off the wire it would hold still for a snapshot and then
        // jump, while the grain it is painted on glides.
        const Vec2 targetOffset = e.targetPosition - frame->targetPosition;
        if (e.needsSnap) {
            e.ownerOffset = targetOffset;
            e.angle = e.targetAngle;
            e.needsSnap = false;
        } else {
            e.ownerOffset += (targetOffset - e.ownerOffset) * t;
            e.angle = lerpAngle(e.angle, e.targetAngle, t);
        }
        e.position = frame->position + e.ownerOffset;
    }
}

} // namespace flix

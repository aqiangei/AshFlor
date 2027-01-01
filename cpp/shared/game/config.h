#pragma once
// Mob and petal content: the JSON tables, loaded once, addressed by index.
//
// Two things shape this file.
//
//  * The index is what crosses the wire. It is assigned in sorted-key order so
//    that a server and a client reading the same files necessarily agree on
//    what entry 17 is; contentHash() catches the case where they are not
//    reading the same files at all.
//
//  * Everything the simulation reads per tick is a plain field on a struct in
//    a contiguous vector. No map lookups and no string comparisons survive
//    past load: ids are resolved to indices in a link pass, `ai_type` becomes
//    an AiKind, and `#rrggbb` becomes a packed integer.
//
// The shipped data is dirty -- nulls, a negative damage, an angle in the wrong
// unit, an offset of -1e100. Load sanitises every one of those, records a
// human-readable line in warnings(), and guarantees that nothing non-finite
// reaches the simulation.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <optional>
#include <unordered_map>
#include <vector>

#include "shared/core/types.h"
#include "shared/game/components.h"
#include "shared/game/rarity.h"
#include "shared/game/drop_rates.h"

namespace flix {
inline constexpr int baseLootTrialsForRarity(Rarity rarity, bool garbageBag = false) {
    if (garbageBag) return 16;
    if (rarity == Rarity::Unique) return 38;
    return rarity == Rarity::Super ? 20 : kLootFeelCopies *
        (rarityIndex(rarity) >= rarityIndex(Rarity::Super) ? kLootFeelSuperMultiplier : 1);
}

/// Daily bonus tier: 1 inactive, 2 ordinary day, 3 fourth consecutive day.
/// Extra independent rolls belong only to the claimant with that bonus.
inline constexpr int bonusLootTrialsForRarity(Rarity rarity, int bonus, bool garbageBag = false) {
    const int base = baseLootTrialsForRarity(rarity, garbageBag);
    if (bonus <= 1) return base;
    const bool fourthDay = bonus >= 3;
    if (rarityIndex(rarity) >= rarityIndex(Rarity::Apex)) return base * (fourthDay ? 18 : 14) / 10;
    if (rarity == Rarity::Unique) return base * (fourthDay ? 22 : 16) / 10;
    if (rarity == Rarity::Super) return base * (fourthDay ? 20 : 15) / 10;
    return base * (fourthDay ? 3 : 2);
}

/// What mobIndex()/petalIndex() answer for an id the content does not define.
/// Deliberately the same sentinel as an empty loadout slot: "no petal" and
/// "a petal nobody has heard of" mean the same thing to everything downstream.
inline constexpr std::uint16_t kInvalidIndex = kNoPetal;

// ---------------------------------------------------------------------------
// Shared sub-structures
// ---------------------------------------------------------------------------

/// A packed 0xRRGGBBAA colour. Alpha is carried because the `bubble` petal
/// ships a fully transparent `rgba(...)` fill and means it.
using Rgba = std::uint32_t;

inline constexpr Rgba kOpaqueWhite = 0xFFFFFFFFu;

/// Gap between the shots of a burst for a config that names a `burstCount` and
/// no interval, at the common tier. Three server ticks, so the shots leave as a
/// readable string of separate projectiles rather than as one clump.
inline constexpr double kDefaultBurstIntervalMillis = 100.0;

/// One thing an assembler makes: `inputs` for `outputs`, every petal at the
/// assembler's own tier, never a roll. From the `npc.recipes` list of an
/// assembler's mobs.json entry -- `{ "from": ["mimic", "ram"], "to":
/// "sawblade" }`, or with counts, florr's `{ "from": [{ "petal": "honey",
/// "count": 3 }], "to": "wax" }` -- each in the order the window seats them.
struct AssemblyRecipe {
    struct Stack {
        std::uint16_t petal = kNoPetal;
        std::int64_t count = 1;
        std::string previewName;
        std::string previewNameZh;
    };
    std::vector<Stack> inputs;
    std::vector<Stack> outputs;
    std::optional<Rarity> outputRarity;
    int rotationSlot = -1;
    bool previewOnly = false;

    /// How many of `petalIndex` one run of the recipe takes.
    std::int64_t takes(std::uint16_t petalIndex) const {
        std::int64_t n = 0;
        for (const Stack& input : inputs) n += input.petal == petalIndex ? input.count : 0;
        return n;
    }
};

/// What a mob is when a map (or `spawn_npc`) puts it down as an NPC, from its
/// `npc` block. `present` is what makes the mob one at all; see
/// shared/game/npc.h for what an NPC is.
struct NpcSpec {
    bool present = false;
    /// What it does for a flower that walks up to it. None is legal: a target
    /// dummy offers nothing but something to hit.
    NpcService service = NpcService::None;
    /// Whose side it stands on. The players' own NPCs cannot be hit at all; an
    /// NPC on any other side takes every hit and loses nothing from any of them.
    Team team = Team::Players;
    /// The petals it wears, one loadout slot each, in a ring that orbits it
    /// exactly as a flower's does -- spawned, placed, broken and reloaded by
    /// the petal system, at `petalRarity`. Empty for an NPC that wears none,
    /// which is every NPC but the titan. One that wears any FIGHTS like a
    /// flower: its ring and its body hit whatever its side may hit.
    std::vector<std::uint16_t> petals;
    Rarity petalRarity = Rarity::Universal;
    /// An assembler's recipes, in the order its window pages through them.
    /// Empty for every other NPC.
    std::vector<AssemblyRecipe> recipes;
    int hourlyRecipeSlots = 0;
    /// Completely still: it never cruises, whatever its mob's `bee_ai`, and
    /// never turns to watch a flower -- it faces east, its drawing's own pose,
    /// from the moment it is put down. A machine, not a creature.
    bool still = false;

    bool wearsPetals() const { return !petals.empty(); }
};

/// A volley. `present` is what distinguishes "fires nothing" from "fires a
/// projectile whose fields all happen to be zero".
struct ProjectileSpec {
    bool present = false;
    int count = 1;
    double distance = 0;      ///< units travelled before it expires
    /// Units per second, AT EVERY CALIBRE. Nothing scales it: a shot twice the
    /// size flies at this number too, so a grown flower's pea is a stock pea
    /// drawn bigger rather than a different weapon, and this file is the only
    /// place anything says how fast a shot travels. The cost is that a big
    /// shot leaves less clear air behind it than a stock one does at the same
    /// `burstIntervalMillis` or `spreadAngle` -- tune those, here, where the
    /// change is visible.
    double speed = 0;
    /// Angular STEP between adjacent projectiles, RADIANS -- not the total fan
    /// width, and not degrees however large it looks. `flower` ships 72, which
    /// is 72 radians: the five shots wrap to a lopsided pattern rather than the
    /// clean 72-degree star the number suggests, and the reference fires it
    /// that way. Reinterpreting it as degrees is a different weapon.
    double spreadAngle = 0.2;
    double seekRange = 0;     ///< 0 for a projectile that does not home
    /// Half-angle around the FIRING bearing that a seeking shot will re-aim
    /// within, radians. Applied once, at launch: the shot then flies straight,
    /// which is what keeps the client's dead reckoning exact.
    double seekCone = kPi * 0.25;

    /// Shots in a BURST -- volleys fired one after another off a single
    /// cooldown, which is a different thing from `count` (the shots that leave
    /// together, fanned by `spreadAngle`). A mantis fires three peas in a row
    /// down one bearing, so it is `count` 1 and `burstCount` 3, not the other
    /// way round: three at once would be a shotgun.
    ///
    /// 1 -- the default -- is a mob with no burst at all, and every existing
    /// shooter keeps the cadence it had.
    int burstCount = 1;
    /// Gap between the shots WITHIN a burst, milliseconds. It fires exactly as
    /// written -- not scaled by tier, not capped against the cadence; see
    /// fireVolley, which is also where the reason lives. Since `speed` does not
    /// grow with the calibre either, a burst does tighten as the shots get
    /// bigger: widen the gap here if an apex shooter's burst reads as a blob.
    ///
    /// The full cooldown then runs from the LAST shot of a burst, so a burst
    /// costs `(burstCount - 1)` gaps on top of the mob's stated cadence rather
    /// than being squeezed inside it.
    double burstIntervalMillis = 0;

    /// A mob fires a named petal as ammunition; a petal fires itself and
    /// leaves this empty.
    /// Optional damage per shot at common tier for a mob firing borrowed art.
    std::optional<double> mobBaseDamage;
    std::string ammoPetalId;
    std::uint16_t ammoPetalIndex = kInvalidIndex;

    /// A shot that SUMMONS where it lands on a mob -- the spaceship's glitch
    /// flowers. Each landing hatches one more of the owner's pets there while
    /// fewer than `summonMax` are out, counted across the whole flower; at the
    /// cap it moves the one placed longest ago there instead
    /// (PetalSystem::landShots). Petals only: a mob's shot summons nothing.
    std::string summonMobId;
    std::uint16_t summonMobIndex = kInvalidIndex;
    int summonMax = 0;
};

/// A mob that throws lightning.
///
/// Two triggers, because the two mobs that have one are nothing alike: a
/// jellyfish shocks anything that comes inside `strikeRange` without having to
/// reach it, and a firefly shocks on the tick its body touches a flower. A mob
/// may declare either, or both.
///
/// Nothing here fires when the MOB is hit. That is deliberate and is the
/// difference between a firefly and a thorn: swatting one with a petal ring is
/// exactly the case that must not discharge, or a ranged loadout would take
/// the strike it kept its distance to avoid.
struct LightningSpec {
    bool present = false;

    /// How far the shock travels PAST THE MOB'S OWN BODY. Every flower inside
    /// that reach takes `damage` and has an arm drawn to it.
    ///
    /// Past the body, not from the centre, because a mob's body is the one
    /// length here that already scales with rarity -- 1.5x a common's at
    /// common, 43x at apex. Measured from the centre, a flat radius is eaten by
    /// the mob that threw it: an ultra jellyfish's 300 units sit entirely
    /// inside its own 315-unit body and reach nobody at all, and a flower
    /// standing ON an ultra firefly is 277 units from its centre and so outside
    /// a 250-unit disc. Stated against the skin, a strike always reaches
    /// whatever is touching the mob, at every tier, and grows with it.
    double radius = 0;

    /// What one strike takes off. 0 means the mob's own `damage` stat for its
    /// tier, which is what makes a mythic jellyfish's shock worth more than a
    /// common one's without a second ladder in the JSON.
    double damage = 0;

    /// How close a flower has to come before the mob strikes at it, measured
    /// from the body's edge like `radius`. 0 means the mob never strikes at
    /// range and `onContact` is its only trigger.
    ///
    /// Separate from `radius` because they answer different questions -- when
    /// to throw, and what the throw covers -- though a mob that states only
    /// `radius` gets them equal, which is the shape a shock wants. A mob that
    /// names `onContact` and no `range` gets zero instead: it has already said
    /// what its trigger is.
    double strikeRange = 0;

    /// Strike when this mob's body collides with a flower.
    bool onContact = false;

    /// Gap between two strikes from the same mob. 0 means the mob's own
    /// `cooldown`, and a mob with neither waits kDefaultLightningCooldownMillis
    /// -- a firefly ships `cooldown: 0`, and an unpaced strike would fire on
    /// all thirty ticks a flower spends walking through one.
    double cooldownMillis = 0;
};

/// A mob that leaves webs behind it, as gardn's spider does (Ai.cc: an
/// `alloc_web` every second of the mob's life, whatever it is doing).
///
/// Each web is a ground field on the spot the mob was standing on: it holds
/// still, lasts `lifetimeMillis`, and slows whatever of the OTHER side stands
/// in it -- flowers included, which is the one way a mob's web differs from a
/// Web petal's. See GroundEffect::slowsFlowers.
struct WebSpec {
    bool present = false;
    double intervalMillis = 0;
    double lifetimeMillis = 0;
    /// The web's radius as a multiple of the mob's OWN body radius, the way a
    /// petal ring's `orbitScale` is stated. gardn's spider is 15 across and
    /// lays a 25-unit web; stating that as a ratio keeps the web the same size
    /// against the spider at every tier, and a mythic spider leaves a mythic
    /// web (~/gardn's `25 * mob_radius_mult(rarity)`).
    double radiusScale = 0;
    /// What the web leaves of a victim's speed. gardn's speed_ratio of 0.5.
    double slowFactor = 1.0;
    /// The lowest tier that lays any. A spider below it is an ordinary chaser.
    Rarity minRarity = Rarity::Common;
};

/// A petal a mob DROPS behind it on a clock (`dropProjectile`): a real
/// projectile, built like any volley's shot and graded at the dropper's tier,
/// that is born at a standstill and lies where it fell until `lifetimeMs` runs
/// out or something breaks it. The bumble bee's pollen trail.
///
/// Not a `projectile` block with no speed: that block is an aimed WEAPON --
/// the standoff, the stinger wind-up and the pets' prey hunt all key off it --
/// and a trail is laid whether or not anything is there to aim at.
struct DropProjectileSpec {
    bool present = false;
    std::string petalId;
    std::uint16_t petalIndex = kInvalidIndex;
    double intervalMillis = 0;
    double lifetimeMillis = 0;
};

/// A mob that mends itself when it is low (`recover`): the starfish's. Once
/// its health falls below `belowFraction` of its max it heals back to full,
/// and runs from what it was fighting until it is there.
///
/// The rate is fixed on the tick it starts -- the missing health over
/// `durationMillis` -- so a starfish nobody touches is whole again in exactly
/// that long, and a hit taken on the way costs it time rather than being
/// quietly healed along with the rest. Every heal passes the heal gate, so a
/// dandelion's lockout stops it for as long as the lockout runs.
struct RecoverSpec {
    bool present = false;
    double belowFraction = 0;
    double durationMillis = 0;
};

/// A mob that fights in jumps (`jump`): the shell's. Off a target it holds
/// perfectly still -- no hop, no turn. On one it jumps `distance` units
/// straight at it, lands, sits `pauseMillis` facing it, and jumps again.
///
/// A jumper publishes its own velocity rather than riding gardn's integrator
/// (MobStats::gardnMotion), which would smear the jump into a glide. See
/// MobAiSystem's jump notes.
struct JumpSpec {
    bool present = false;
    double distance = 0;
    double pauseMillis = 0;
};

/// A ring of petals a mob carries, as a flower does.
struct PetalRingSpec {
    bool present = false;
    std::string petalId;
    std::uint16_t petalIndex = kInvalidIndex;
    int count = 0;
    /// Where the ring sits, as a multiple of the mob's own radius. The glitch
    /// flower's 2.4 is the default because it was the only ring in the game
    /// when this became a knob; a dandelion wears its seeds much closer in.
    double orbitScale = kMobPetalRingOrbitScale;
    /// DECORATIVE rings only: a petal's drawn size, as a multiple of the mob's
    /// own radius -- the BOX the artwork is fitted into. An AMMUNITION ring
    /// ignores this, because its seeds are entities and are drawn from the
    /// radius the server gave them, which is `hitScale` below.
    double petalScale = kMobPetalRingPetalScale;
    /// AMMUNITION rings only: one seed's RADIUS, as a multiple of the mob's
    /// own. It is the seed's whole size -- what it collides at, what it is
    /// drawn at, and what it keeps when it is shot off -- so there is one
    /// number rather than a drawn one and a hit one that can disagree.
    double hitScale = kMobPetalRingHitScale;
    /// The ring turns. A decorative ring spins like a flower's; a ring that is
    /// part of the body -- a dandelion's seed head -- is ATTACHED and holds
    /// still, so its petals stay on the mob rather than sweeping past it.
    ///
    /// An AMMUNITION ring must declare `"spin": false`. Its seats are where
    /// the server places real bodies and where a shed seed leaves from, and
    /// neither is knowable for a ring whose phase is a viewer's own clock.
    /// The loader refuses the combination rather than leaving it to be found.
    bool spins = true;
    /// DECORATIVE rings only: each petal is turned to face OUTWARD along its
    /// own radius, which is gardn's kFollowRot (Server/Process/Petal.cc: a
    /// petal's angle is the bearing from its owner to itself). False leaves
    /// the artwork upright, which is what the glitch flower's squares want.
    ///
    /// An AMMUNITION ring has no say: its seeds are entities, and an entity
    /// sitting on a body faces out of it. There is nothing to configure.
    bool followRotation = false;
    /// Draw the body as a flower FACE rather than as the mob's own artwork.
    ///
    /// Stated rather than inferred from "has no artwork": the glitch flower
    /// ships an SVG it deliberately does not use, so a rule that preferred the
    /// artwork whenever one existed would change the one mob this branch was
    /// written for.
    bool flowerFace = false;

    /// The ring is AMMUNITION: a hit knocks one petal off and fires it at
    /// whoever landed the hit. A ring without this is pure decoration, which
    /// is what the glitch flower's is (see MobPetalRing in components.h).
    ///
    /// A shed petal never comes back. The ring is what the mob was BUILT with,
    /// so stripping one bare is progress a fight keeps rather than something
    /// that heals back between attempts -- the same reason its health does not
    /// regenerate.
    bool shootOnHit = false;
    /// Units per second, at every tier -- nothing scales it, as with
    /// `ProjectileSpec::speed`. 0 falls back to the default.
    double shotSpeed = 0;
    double shotDistance = 0;   ///< reach in world units, before the tier scale
};

/// A nest that keeps producing escorts.
struct PeriodicSpawnSpec {
    bool present = false;
    std::string mobId;
    std::uint16_t mobIndex = kInvalidIndex;
    double intervalMillis = 0;
    double lifetimeMillis = 0;   ///< 0 = the escort never expires on its own
    int maxAlive = 0;
    /// Tiers relative to the parent, so a rare queen fields uncommon soldiers.
    int rarityOffset = 0;
};

/// One rung of a nest's brood table: `count` of `mobIndex`, at the nest's own
/// tier. veil writes spawnOnHurt and spawnOnDeath with one entry per mob
/// rarity, Common first; a table shorter than the ladder repeats its last rung.
struct NestBroodRung {
    std::uint16_t mobIndex = kInvalidIndex;
    int count = 0;
};

/// The rung a nest of ladder index `tier` uses, or nullptr for an empty table.
inline const NestBroodRung* broodRungForTier(const std::vector<NestBroodRung>& table, int tier) {
    if (table.empty()) return nullptr;
    const int last = static_cast<int>(table.size()) - 1;
    return &table[static_cast<std::size_t>(tier < 0 ? 0 : tier > last ? last : tier)];
}

/// What a mob may let out when it dies (`death_spawn`): `count` of `mobId`
/// at the dead mob's tier, with probability `chance`. The tomb's mummy.
/// With `byRarity` the brood is the dead mob's rung of that table instead --
/// the igloo's two snowmen at Common and an ice dragon from Rare up.
struct DeathSpawnSpec {
    bool present = false;
    std::string mobId;
    std::uint16_t mobIndex = kInvalidIndex;
    double chance = 0;
    int count = 0;
    std::vector<NestBroodRung> byRarity;
};

/// A nest a flower walks INTO (`dungeon`): touching it carries the flower into
/// a private copy of the map `mapId` (a manifest entry with `copies`), filled
/// with `brood` -- and the nest falls, paying out like any kill, on the tick
/// the last thing in there dies. The termite mound.
struct DungeonSpec {
    bool present = false;
    /// The map's file stem; every realm loaded from it is one instance.
    std::string mapId;
    struct Entry {
        std::string mobId;
        std::uint16_t mobIndex = kInvalidIndex;
        int count = 0;
        /// The map door (player spawn) the entry is put down in. Empty means
        /// the map's own front door.
        std::string door;
    };
    std::vector<Entry> brood;
};

/// A nest that keeps its whole brood underground until a flower comes right up
/// to it, then sends every one of them out at once (`ambush`). The fire ant
/// hole. Nothing is spawned with the nest and nothing follows the first burst:
/// the brood IS the fight, and the nest falls with the last of it (see
/// AmbushNest).
struct AmbushSpec {
    bool present = false;
    std::string mobId;
    std::uint16_t mobIndex = kInvalidIndex;
    int count = 0;
    /// How close a flower has to come to spring it, EDGE to edge, in the
    /// nest's own body radii: the gap between the flower's hitbox and the
    /// nest's body is this many times the nest's radius. Measured from the
    /// edge so a big hole doesn't go off the moment a flower is a body-width
    /// from its centre; scaled by the radius so the gap grows with the hole,
    /// and a super hole springs from as far off, for its size, as a common.
    double triggerRadiusScale = 0;
};

/// A lingering damage field (uranium).
enum class SpillKind { None, Acid, Lava, Oil, Blood, Elixir, Latrine, Nitrogen, PacifyingNitrogen };

struct SpillSpec {
    SpillKind kind = SpillKind::None;
    bool onHit = false;
    double radius = 0.0;
    double durationMillis = 0.0;
    double chargeMillis = 0.0;
    double strength = 0.0;
    double lingerMillis = 0.0;
    double frostFactor = 1.0;
    double health = 0;
    double spreadPerSecond = 0.0;
    double spreadPerTier = 0.0;
    double spreadPerTierSquared = 0.0;
    double spreadAboveSuper = 0.0;

    double growthPerSecond(Rarity rarity) const {
        const int tier = ladderIndex(rarity);
        return spreadPerSecond + tier * spreadPerTier + tier * tier * spreadPerTierSquared +
            std::max(0, tier - rarityIndex(Rarity::Super)) * spreadAboveSuper;
    }
};

struct RadiationSpec {
    double poisonDamage = 0;
    double burnDamage = 0;
    bool present = false;
    double radius = 0;
    double intervalMillis = 0;
    /// Above zero, the pulse lands as POISON of this length on whatever stands
    /// in the cloud rather than as a drip, so it lingers after the victim
    /// walks out. Zero keeps the drip.
    double poisonDurationMillis = 0;
    /// The wearer is poisoned too, at this multiple of the rate the cloud
    /// poisons mobs at and for the same length, anywhere in the cloud's realm
    /// -- not only inside it. Needs a
    /// poisonDurationMillis to have anything to last.
    double selfPoisonScale = 0;
    double poisonPerSecond = 0;
    double pulseDamage = 0;
    int lightningBounces = 0;
};

/// Passive bonuses a petal grants its holder, exactly as the JSON writes them.
///
/// Some of these are multipliers around a neutral 1.0 and some are additive
/// amounts in world units. They are kept apart here rather than normalised
/// because rarity scales the two kinds differently -- see petalStats().
inline constexpr double kAdditionalBulbAggroScale = 0.20;
inline constexpr double kAdditionalBulbAggroCap = 0.30;

/// Convert a share of the working Bulbs' existing notice bonus into pet reach.
inline double bulbSummonTargetRangeScale(double bulbBonus, bool hasApexBulb = false) {
    return 1.0 + std::clamp(0.08 * bulbBonus, 0.0, hasApexBulb ? 0.25 : 0.20);
}

struct PetalModifiers {
    // Multiplicative, neutral at 1.0.
    double maxHealth = 1.0;
    double speed = 1.0;
    double rotationSpeed = 1.0;  ///< ring spin; negative reverses it
    double playerRadius = 1.0;
    double damage = 1.0;
    /// Multiplies how far a mob notices the holder from: below 1 it shrinks
    /// (poo), above 1 it grows (bulb), and a neutral mob notices a holder it
    /// grows. Compounds per tier -- see petalAggroRangeScale.
    double aggroRange = 1.0;

    // Additive, neutral at 0.
    /// How much further out the ring is thrown while ATTACKING, in world units
    /// on top of gardn's `+ 100` -- gardn's third eye `extra_range`. Never
    /// moves the resting or defending ring, and does not stack: the best one
    /// on the bar counts, as gardn sets the figure rather than adding to it.
    /// Authored at the petal's lowest tier (`minRarity`) and stepped up from
    /// there -- see petalAttackRange.
    double attackRange = 0.0;
    double luck = 0.0;
    double magnetism = 0.0;              ///< extra pickup radius, units
    double aggroRadius = 0.0;            ///< extra mob notice range, units
    double petalAttractionRadius = 0.0;  ///< pulls loose petals in, units
    double poisonArmor = 0.0;            ///< poison damage absorbed per second
    /// Chance, 0..1, that a direct hit on the holder misses. Grows by the
    /// authored figure every tier -- see petalEvasionScale.
    double evasion = 0.0;
    /// Fraction, 0..1, of what a direct hit takes off the holder that is dealt
    /// back to whoever is behind it, when the attacker is the SALT'S OWN
    /// rarity. Flat across the tiers: what rarity buys is the ladder
    /// reflectionScale() puts under it at the moment of the hit, since that
    /// depends on the attacker as much as on the salt.
    double damageReflection = 0.0;
};

// ---------------------------------------------------------------------------
// MobConfig
// ---------------------------------------------------------------------------

/// One mob's place in one group: which group, and how heavily it is weighted
/// inside it. Read from either side -- a MobConfig lists the groups it is in,
/// and a MobGroup lists the mobs in it -- because a spawn rolls over a group
/// and a tool asks about a mob.
struct MobGroupMember {
    std::uint16_t group = 0;   ///< index into ContentRegistry::mobGroups()
    std::uint16_t mob = 0;     ///< index into ContentRegistry::mob()
    double weight = 1.0;
};

/// One entry of mobs.json, at its base (common) tier. Rarity is applied by
/// mobStats(); nothing here is pre-scaled.
struct MobConfig {
    std::string id;             ///< the JSON key, e.g. "soldier_ant"
    std::string name;
    std::string description;
    std::string color;          ///< as written, for tooling and tooltips
    Rgba colorRgba = kOpaqueWhite;
    /// Inline SVG source; or `$name`, a painter in mob_art.h; or
    /// `$petal:<id>`, which draws the mob as petal <id> is drawn at the mob's
    /// tier, repaints and all -- the square, which is its petal's picture.
    std::string image;

    double damage = 0;
    double health = 1;
    /// Flat damage subtracted from every direct hit, at the COMMON tier;
    /// mobStats() applies kMobArmorScale on top. One is the default rather
    /// than zero -- every mob in the game is armoured, and mobs.json states
    /// only the exceptions (leafbug's 10).
    double armor = 1.0;
    double massMultiplier = 1.0; ///< Body inertia independent of collision radius.
    /// Chance, 0..1, that a direct hit on this mob misses. Flat across the
    /// tiers: the fly's 0.9 dodges nine hits in ten at common and at apex.
    double evasion = 0.0;
    double size = 1;            ///< body diameter in "size units"; see mobStats()
    double speed = 0;           ///< config units; mobStats() converts to units/s
    double cooldownMillis = 0;  ///< gap between attacks
    double range = 0;           ///< aggro range, world units
    double visualScale = 1.0;   ///< art only; never touches the hitbox
    /// Slides the artwork off the body centre, art only like visualScale.
    /// Measured in the art's own frame (+X is the way the drawing faces) and
    /// in multiples of the DRAWN radius -- unlike a petal's, which is in world
    /// units -- so the same point of the drawing stays on the hitbox whatever
    /// the tier, the visual_scale or the death pop makes the sprite's size.
    double visualOffsetX = 0;
    double visualOffsetY = 0;

    AiKind ai = AiKind::Neutral;

    /// The groups this mob belongs to, and how heavily it is weighted inside
    /// each one.
    ///
    /// A group is whatever mobs.json says it is -- `garden`, `desert`,
    /// `sewers`, `boss_rush`, anything an author types. There is no fixed list
    /// and no fixed count: the groups ARE the union of the names the mobs use,
    /// which is what lets a map's spawn band name one without a second file
    /// having to agree that it exists.
    ///
    /// The weight is per group on purpose. A hornet that is common in the
    /// garden and rare in the jungle is one mob with two weights, and a single
    /// `spawn_weight` could only say one of those.
    std::vector<MobGroupMember> groups;

    /// The weight a group membership takes when it does not state one of its
    /// own, from `spawn_weight`. Also what the maze pool weights by.
    double spawnWeight = 1.0;

    /// The mob does not exist below this tier: mobStats() reports it as
    /// non-ambient for anything lower, which is the single place every spawner
    /// already looks.
    Rarity minRarity = Rarity::Common;

    /// The chance, per tier, that a spawn band's roll comes out as THIS mob
    /// instead of whatever it rolled (`replace_chance`) -- gardn's square, one
    /// in 100,000 of every mob and one in 10,000 from super up. Written like
    /// rarityFills, `{"common": 0.00001, "super": 0.0001}`: the highest entry
    /// at or below the rolled tier wins, and a tier below every entry is never
    /// replaced. Resolved to one figure per rung at load; zero for a mob that
    /// replaces nothing, which is every mob but the square. It is the ONLY way
    /// such a mob reaches a band, so one of these usually names no `groups`.
    std::array<double, kLadderRarityCount> replaceChance{};
    bool replacesMobs() const {
        return std::any_of(replaceChance.begin(), replaceChance.end(),
                           [](double chance) { return chance > 0.0; });
    }

    bool hideRotation = false;   ///< draw upright regardless of heading
    bool noEggDrop = false;
    bool reversed = false;       ///< art is mirrored horizontally
    bool noMobCollision = false;
    /// A hole in the ground (`hole`): drawn beneath every other mob, so what
    /// comes out of it stands on top of it rather than vanishing under it.
    /// gardn's `attributes.hole`, and a matter of draw order only (the client
    /// also lays any nest with `spawn_waves` down in that same first pass).
    bool hole = false;
    /// Nothing in the world touches this mob (`intangible`): no petal, shot,
    /// body, aura or strike lands on it, it deals no contact damage, it pushes
    /// nothing and nothing pushes it. It cannot be hurt, so it can only die
    /// some other way -- the fire ant hole falls with its brood. Implies
    /// noMobCollision.
    bool intangible = false;

    /// The mob shoots over its TAIL: it keeps its rear on whatever it is
    /// aiming at and holds the volley until it has come round, rather than
    /// firing out of its face the instant the cooldown is up.
    ///
    /// The two mobs that have one -- hornet and wasp -- draw their stinger at
    /// the back of the sprite, so a shot leaving the front is a shot leaving
    /// the wrong end of the animal.
    bool stingerShooter = false;

    /// Off a target the mob cruises on the bee's weaving line rather than
    /// hopping like something that walks. From `bee_ai`, either value.
    bool beeFlight = false;

    /// ...and keeps weaving while it chases, swaying across its bearing at
    /// full closing speed instead of a straight line. `bee_ai: "always"`;
    /// `"idle"` is the stingers, which cruise like bees but close straight.
    bool beeChaseWeave = false;

    /// How fast the bee cruise flies, in the same flower-top-speed units as
    /// `speed` (`cruiseSpeed`). Zero -- unstated, and every mob but the bumble
    /// bee -- is the flat kBeeCruiseSpeed every cruiser shares, pulse and all.
    /// A stated one sets the cruise's thrust as well as its ceiling, and flies
    /// steadily at that speed with no pulse; see beeCruiseDrive().
    double cruiseSpeed = 0;

    /// How fast the mob PURSUES, in the same flower-top-speed units as
    /// `speed` (`chase_speed`). gardn's chase factor for the mobs it has --
    /// 0.975 for every neutral, 0.95 for most hostiles, 1.2 for a scorpion.
    /// Zero -- unstated -- chases at `speed`.
    double chaseSpeed = 0;

    /// Fights the way gardn's crab does (`crab_ai`): sidesteps round its
    /// target, holding a ring, then charges it in a straight line on a locked
    /// heading. See MobAiSystem::steerCrab.
    bool crabStrafe = false;

    /// Crawls the way gardn's centipedes do (`centipede_ai`): off a target the
    /// chain head never stops, walking on a heading that bends a little one
    /// way and then the other, and turns off the walls it meets. Only a chain
    /// head reads it. See MobAiSystem::crawl.
    bool centipedeCrawl = false;

    /// Fights the way gardn's digger does (`digger_ai`): off a target it roams
    /// on one heading for five seconds at a time instead of hopping, and at a
    /// tenth of its health or less it runs from what it is fighting rather
    /// than closing on it. A pet keeps the run and hops near its owner. See
    /// MobAiSystem::roam.
    bool diggerAi = false;
    double blinkMillis = 0.0;
    double gravityForce = 0.0;
    double gravityRadius = 0.0;
    double deathBlastRadius = 0.0;
    double deathBlastDamage = 0.0;

    /// Circles its target while it holds its standoff, the way gardn's hornet
    /// does (`hornet_ai`), instead of hanging still in the air. Only a mob
    /// with a projectile has a standoff to circle on. See
    /// MobAiSystem::pursueTarget.
    bool hornetStrafe = false;

    /// Moves the way gardn's walkers do (`gardn_ai`): one velocity carried
    /// between ticks under gardn's per-tick friction, so a pursuit accelerates
    /// into its speed and swings wide on a turn instead of snapping to it; an
    /// idle hop of gardn's fixed stride rather than one scaled by `speed`; and
    /// a recoil off every flower it touches. See MobAiSystem's gardn notes.
    bool gardnMotion = false;

    /// The mob never appears in a GROUP roll -- a band or a region naming a
    /// group never produces it. `target_dummy` declares no
    /// spawn_weight and would otherwise inherit the default 1.0 and take its
    /// share of every group it belongs to; it only reaches the world through
    /// a band that names it outright, which is how the dummy plots work.
    bool neverAmbient = false;

    /// Touching this mob -- body, ring or shot -- leaves the flower glitched
    /// until it next logs in. A property of the family rather than of the
    /// contact path, so every path infects at once.
    bool glitchInfecting = false;

    /// A chain head -- a centipede or a leech: `segmentCount` body mobs of type
    /// `segmentBodyIndex` trail it. Both are derived from the id at load,
    /// because the reference expresses the head->body link as a naming rule
    /// rather than a JSON field and every spawn path would otherwise have to
    /// repeat it.
    std::uint16_t segmentBodyIndex = kInvalidIndex;
    int segmentCount = 0;

    /// The chain is ONE animal rather than a string of them: every segment
    /// reads the same health pool, a hit anywhere takes it off that pool, and
    /// emptying it kills the whole body at once. A leech; a centipede is the
    /// other kind, where each bead is its own mob and cutting one in half
    /// leaves two live halves.
    ///
    /// Derived from the id beside the chain link above, for the same reason
    /// that is: which family a mob belongs to is a naming rule here, not a
    /// JSON field, and a spawner reading it per tick wants a bool rather than
    /// a string compare.
    bool sharedSegmentHealth = false;

    /// One of a COLONY (`colony`): a hit on one colony mob is split evenly
    /// over every colony mob connected to it -- within 100 units of it at
    /// common, growing with rarity like a body does, and never through a
    /// neighbour (combat.cpp, kColonyLinkRange). Each share is the attacker's
    /// own hit on that mob: credited to them, and it provokes a neutral one. Termites, anywhere: in a mound's
    /// dungeon or out in the jungle alike. Spawned mobs carry ColonyMember.
    bool colony = false;

    /// A TRAILING body of a shared chain, rather than the head that tows it:
    /// it shares a pool but leads no chain of its own. The renderer asks this
    /// to decide who wears the animal's name plate -- one plate on the head,
    /// not ten identical ones a radius apart -- and it lives here beside the
    /// two fields it reads so the rule cannot be spelled two ways.
    bool sharedChainBody() const { return sharedSegmentHealth && segmentCount == 0; }

    /// A centipede's chain -- the head and its beads, of all three kinds --
    /// collides the way gardn's does (Collision.cc, Segment.cc). Each bead is
    /// an ordinary body: it sits exactly touching the one ahead of it
    /// (kGardnSegmentGap), it collides with every bead of its own animal but
    /// the two it is joined to, and a flower that walks into it pushes it by
    /// its share of the overlap. The chain pass then pulls it back to its
    /// spacing, so a push swings the body about its joints rather than
    /// stretching it. A leech keeps its overlapping tube.
    ///
    /// Derived from the id beside the chain link, for the reason that is.
    bool gardnChain = false;

    /// How far a segment of `radius` holds behind a leader of `leaderRadius`
    /// in one of this mob's chains: touching for a gardn chain, the drawn
    /// tube's kSegmentSpacingPerRadius for any other.
    double segmentSpacing(double leaderRadius, double radius) const {
        return gardnChain ? leaderRadius + radius + kGardnSegmentGap
                          : radius * kSegmentSpacingPerRadius;
    }

    /// Some chain head's body type -- a centipede's bead or a leech's trailing
    /// tube, of either family. Set from the head's link once every mob is
    /// loaded, since the body cannot see its own name in anyone's link. The
    /// animal is announced by its head: a boss's screen-top bar and the
    /// "has been defeated" line in chat both skip these, or a super centipede
    /// would fill the top of the screen with eleven bars and chat with eleven
    /// deaths.
    bool chainBody = false;

    /// What this mob is as an NPC, from its `npc` block: absent for every
    /// ordinary mob. Having one changes nothing about the mob itself -- an
    /// admin's `spawn` still puts a hostile one in the world with the stats
    /// above. See shared/game/npc.h.
    NpcSpec npc;

    /// Applied when this mob is SUMMONED rather than spawned wild. Only the
    /// digger is nerfed, and only as a pet: a wild digger keeps its full stats.
    double petHealthScale = 1.0;
    double petDamageScale = 1.0;

    /// Multiplies `speed` and `chase_speed` for a WILD spawn only
    /// (`wild_speed_scale`); the summoned one keeps its full pace, so an egg
    /// its owner already holds is unchanged. Zero roots the wild mob to the
    /// spot: it is spawned with AiKind::Stationary.
    double wildSpeedScale = 1.0;

    /// Per-spawn size jitter, multiplying `size`. Equal bounds means none.
    double randomSizeMin = 1.0;
    double randomSizeMax = 1.0;

    /// One spawn's `random_size` roll, as a multiplier on the nominal size.
    ///
    /// The JSON range is an ABSOLUTE size rather than a factor, so the
    /// reference divides it by the config's own `size`: a cactus (size 1.5,
    /// random_size [1, 2]) comes out between 0.667x and 1.333x, not between 1x
    /// and 2x. Wild mobs and pets both roll it (src/mobs.ts getEnemySizeScale).
    double rollRandomSize(Rng& rng) const {
        if (!(randomSizeMax > randomSizeMin) || !(size > 0.0)) return randomSizeMin;
        return rng.range(randomSizeMin, randomSizeMax) / size;
    }
    /// How much smaller a permanent fixture is than the wild mob of its tier.
    ///
    /// A common dummy matches a common mob exactly; by unique it is pulled
    /// down to three quarters of a wild unique, so the practice target does
    /// not become an enormous wall at the top rarities (src/mobs.ts
    /// DUMMY_SIZE_SCALE_AT_UNIQUE). Applies however the dummy got there: a
    /// band's fixture and a map's NPC both read it.
    double fixtureSizeScale(Rarity rarity) const {
        if (!neverAmbient) return 1.0;
        constexpr double kScaleAtUnique = 0.75;
        return mobSizeRamp(rarity, kScaleAtUnique);
    }
    /// The largest factor rollRandomSize() can return: what anything that has
    /// to stay clear of a body it has not rolled yet must allow for.
    double maxRandomSize() const {
        if (!(randomSizeMax > randomSizeMin) || !(size > 0.0)) return randomSizeMin;
        return randomSizeMax / size;
    }

    /// Escorts placed the moment the nest spawns, and the waves it sends
    /// afterwards. Both are already resolved to mob indices.
    std::vector<std::uint16_t> initialSpawns;
    std::vector<std::vector<std::uint16_t>> spawnWaves;
    /// veil's spawnOnHurt (`hurt_spawn`): what the nest lets out as it is hurt,
    /// by tier, one rung for each of `hurtSpawnBands` equal bands of its health
    /// -- answered as a hole's waves are, never on a clock.
    std::vector<NestBroodRung> hurtSpawn;
    int hurtSpawnBands = 0;

    ProjectileSpec projectile;
    PetalRingSpec petalRing;
    PeriodicSpawnSpec periodicSpawn;
    DeathSpawnSpec deathSpawn;
    /// veil's Spawn Ally (`ally_spawn`): the digger a nest may leave behind
    /// when it falls, on top of its brood -- the same one-in-ten the
    /// gravestone's and the UFO's diggers were ported with.
    DeathSpawnSpec allySpawn;
    /// How long what is left of this mob lies where it died (`remains_ms`):
    /// florr's opened tomb. Zero for every mob that just goes.
    double remainsMillis = 0;
    /// How long a SUPER of this mob stands Undead when struck down before it
    /// dies (`undead_ms`): the mummy beetle's. Every other tier scales on a
    /// line through it -- see mobUndeadMillis. Zero for a mob that just dies.
    double undeadMillis = 0;
    /// How long a COMMON one does (`undead_common_ms`), the line's other
    /// point. Absent, an eighth of `undead_ms`: the line then meets zero one
    /// tier below Common.
    double undeadCommonMillis = 0;
    AmbushSpec ambush;
    DungeonSpec dungeon;
    LightningSpec lightning;
    WebSpec web;
    DropProjectileSpec dropProjectile;
    RecoverSpec recover;
    JumpSpec jump;

    /// Poison the mob's touch applies. Stored per second, converted from the
    /// per-millisecond figure the JSON uses.
    double poisonPerSecond = 0;
    double poisonDurationMillis = 0;

    bool emissive = false;
    std::string lightColor;
    Rgba lightColorRgba = kOpaqueWhite;
    double lightRadius = 0;

    /// XP awarded per tier, from the mob's mandatory `xp` table in mobs.json.
    /// Common through unique are written there; apex is derived as 3x unique.
    /// One per ladder rung: no mob is universal.
    std::array<double, kLadderRarityCount> xp{};
};

// ---------------------------------------------------------------------------
// PetalConfig
// ---------------------------------------------------------------------------

/// One entry of petals.json, at its base (common) tier.
struct PetalRarityOverrides {
    std::optional<double> damage;
    std::optional<double> health;
    std::optional<double> reloadMillis;
    std::optional<double> heal;
    std::optional<double> passiveHealPerSecond;
    std::optional<double> conditionalHealPerSecond;
    std::optional<double> shield;
    std::optional<double> poisonPerSecond;
    std::optional<double> poisonDurationMillis;
    std::optional<double> bodyDamage;
    std::optional<double> armorReduction;
    std::optional<double> armorPerStack;
    std::optional<double> petalArmor;
    std::optional<double> lifesteal;
    std::optional<double> maxMana;
    std::optional<double> mana;
    std::optional<double> passiveManaPerSecond;
    std::optional<double> petManaCost;
    std::optional<double> totemHealPerSecond;
    std::optional<double> lightningDamagePerHit;
    std::optional<double> flowerHealthBonus;
    std::optional<double> flowerRadiusBonus;
    std::optional<double> undeadMillis;
    std::optional<double> undeadBodyDamageCut;
    std::optional<double> collisionResist;
    std::optional<double> knockback;
    std::optional<double> luck, magnetism, count;
    std::optional<int> petCount;
    std::optional<double> overhealShield, healBonus;
};

struct PetalConfig {
    // Four unique pieces per Canopy biome. Zero for all other equipment.
    std::uint32_t canopyBit = 0;
    std::uint32_t grovePass = 0;
    std::array<PetalRarityOverrides, kLadderRarityCount> rarityOverrides;

    std::string id;
    std::string name;
    std::string description;
    std::string color;
    Rgba colorRgba = kOpaqueWhite;
    std::string image;
    std::string magicDropSource; ///< Ordinary artwork/source for a mob-specific orb conversion.

    /// The artwork repainted from a tier up: every fill in `image` becomes
    /// `fill`, and every stroke the outline the client derives from it, so
    /// petals.json names one colour rather than a second drawing. Written
    /// `"rarityFills": {"super": "#8AFF69"}`; the highest entry at or below
    /// a petal's tier wins, and a tier below every entry keeps `image` as it
    /// is. Sorted ascending by `from` at load. Art only -- the server never
    /// reads it.
    struct RarityFill {
        Rarity from = Rarity::Common;
        std::string fill;
        Rgba fillRgba = kOpaqueWhite;
    };
    std::vector<RarityFill> rarityFills;

    double damage = 0;
    double health = 0;
    double size = 1;            ///< diameter in "size units"; see petalStats()
    /// Art only, exactly as MobConfig::visualScale is: it multiplies the drawn
    /// petal everywhere the world paints one, and never the `size` the
    /// simulation reaches, hits and orbits with.
    double visualScale = 1.0;
    double cooldownMillis = kDefaultPetalReloadMillis;   ///< reload after breaking
    int count = 1;              ///< petals spawned per equipped slot

    /// Stars for one at the COMMON tier -- shopPrice() in shop.h runs the
    /// rarity ladder up from here. Mandatory in petals.json; a generated
    /// `<mob>_egg`, which no file names, derives it from the mob's XP.
    double price = 0;

    bool isAdminPetal = false;
    /// The lowest tier this petal comes at: nothing drops it, and the shop
    /// does not sell it, below this. One already held below it is still an
    /// item -- it crafts up like any other -- but its tier gives it nothing to
    /// do (the third eye's reach starts here; see petalAttackRange).
    Rarity minRarity = Rarity::Common;
    /// Whether a trader NPC takes this petal for a coin. On unless petals.json
    /// says `"tradable": false` -- the basic petal, and the coin itself, which
    /// would otherwise trade for itself.
    bool tradable = true;

    PetalModifiers modifiers;

    /// Mirrors the web game's default: petals without an explicit knockback
    /// field still push for 5.  Zero is reserved for petals that opt out.
    double knockback = 5;
    ProjectileSpec projectile;
    double range = 0;           ///< reach for the petals that have one
    /// Armour this petal STRIPS from what it touches, before rarity. Only bur
    /// has one. Stated at the common tier like every other petal stat.
    double armorReduction = 0;
    /// Armour one of root's stacks absorbs, before rarity. A petal that
    /// states this is a root: the flower wearing it collects a stack every
    /// kArmorStackIntervalMillis and spends one to blunt each direct hit.
    ///
    /// Stated at the common tier and scaled on the DAMAGE ladder, for the
    /// reason Armor in components.h gives: both it and mob damage triple per
    /// tier, so one figure holds the same proportion at every matched tier
    /// instead of quietly becoming immunity or dead weight at the ends.
    double armorPerStack = 0;
    /// Armour this petal WEARS, before rarity: a flat amount off every hit the
    /// petal itself takes, exactly as a mob's `armor` comes off every hit the
    /// mob takes. Bone's "Sturdy". Stated at the common tier and scaled on
    /// kMobArmorScale, the ladder a mob's armour climbs.
    double petalArmor = 0;
    double petalEvasion = 0;     ///< The petal's own flat dodge chance, never the flower's.
    bool petalPoisonImmune = false;
    /// What a claw adds to its swing while the victim is still above
    /// kClawCritHealthFraction of its health, before rarity. A flat figure
    /// on the petal damage ladder, added to `damage` rather than replacing it.
    double clawCritDamage = 0;
    /// The fraction of the damage this petal actually deals that comes back
    /// to its flower as health. Fang's. Flat across the ladder: the damage it
    /// is a fraction OF already climbs it.
    double lifesteal = 0;
    double burrowDurationMillis=0,burrowChargeMillis=0;
    double lightningRepeatChance=0;
    /// What a worn cutter adds to the flower's BODY damage, before rarity.
    /// Scaled on the damage ladder, so it is stated at the common tier like
    /// every other damage figure. Not `damage` itself: nothing about this
    /// petal touches a mob, and putting it there would make every tooltip and
    /// drop call it a weapon.
    double bodyDamage = 0;
    std::uint16_t equipFlags = EquipNone;

    double poisonPerSecond = 0;
    double poisonDurationMillis = 0;

    /// How long a hit from this petal stops the victim healing. gardn's
    /// dandelion, and nothing else: `dandy_ticks` is a flat ten seconds at
    /// every tier over there, so this is NOT on the rarity ladder -- an apex
    /// dandelion locks healing for exactly as long as a common one.
    double noHealDurationMillis = 0;

    double speed = 0;           ///< orbit speed for the petals that override it
    bool noPhysics = false;     ///< no body, no collision: a pure modifier
    bool defendOnly = false;    ///< only acts while the ring is pulled in
    /// Nothing a mob does touches this petal -- its body, a seat on its ring,
    /// its shots, its fields -- and the petal touches none of them (basil's,
    /// user's rule). Flowers are not mobs: its PvP is untouched.
    bool ignoresMobs = false;
    bool clumped = false;       ///< a count > 1 spawns as one cluster
    /// A clump's grains are drawn pointing at the clump's centre rather than
    /// spinning in step with the rest of the ring. Only means anything for a
    /// clumped petal at a count above 1; the stinger's triangles are the case.
    bool clumpFacesInward = false;
    /// How far out from its clump's centre each grain sits in the world, as a
    /// multiple of the petal's own radius. World only: the item tile lays out
    /// its icon by its own rules. Oranges spread theirs well past the default
    /// because their artwork is drawn half again bigger than their body.
    double clumpSpacing = 1.0;
    /// The clump hangs off the ring instead of straddling it: its centre sits
    /// one clumpSpacing outside the orbit, so one grain rides the orbit itself
    /// and the rest fan out beyond it. World only, like clumpSpacing.
    bool clumpOutsideRing = false;
    bool independentHealth = false;  ///< each petal of a cluster breaks alone
    bool wallCollide = false;
    bool emissive = false;

    double burstHeal = 0;
    double burstHealChargeMillis = 0;
    double passiveHeal = 0;     ///< per second, before rarity
    /// The passive heal counts only while the flower is actually blocking:
    /// defend held and attack not. Yucca's rule. Unlike `defendOnly` it moves
    /// nothing on the ring -- the petal still lunges with the rest of it.
    bool passiveHealDefendOnly = false;
    double burstShield = 0;
    bool biomeDropOnly = false;
    SpillSpec spill;
    double burnPerSecond = 0.0;
    double burnMillis = 0.0;
    double armorDamageFraction = 0.0;
    double passivePetHeal = 0.0;
    double passivePetalHeal = 0.0;

    // --- mana ---------------------------------------------------------------
    //
    // The magic petals' own resource. A flower has no mana at all until
    // something it is wearing grants a pool, which is why every figure here
    // defaults to zero rather than to a base the game would have to subtract
    // back out: a bar with no orb and no magic flower on it is not a flower
    // with an empty pool, it is a flower with no pool.

    /// Mana this petal adds to the wearer's POOL while it is equipped, before
    /// rarity. Summed over the bar: two magic flowers are two pools' worth.
    double baseMaxMana = 0;
    /// Mana returned in one delivery, on the same charge-and-home path a rose
    /// heals on. Before rarity.
    double burstMana = 0;
    double burstManaChargeMillis = 0;
    /// Mana per second while equipped, before rarity. Summed over the bar.
    double passiveMana = 0;
    /// What bringing one of this petal onto the ring costs, before rarity.
    /// Paid on SPAWN -- the equip reload and every reload after a break alike
    /// -- never on use: a magic missile fires, and a magic bubble pops, for
    /// free once it is out. A petal whose reload has run out and cannot be
    /// paid for stays off the ring until the pool can cover it, then returns
    /// at once. Charged per grain, so a clump of four is four payments.
    double requiredMana = 0;
    /// Every hit this petal lands -- its body and its shots alike -- is
    /// lightning damage (DamageKind::Lightning), with no strike attached: the
    /// one victim touched, nothing chained. Blueberries.
    bool lightningDamage = false;
    bool armorPiercing = false;
    bool stackable = true;

    /// Held at a fixed angle instead of orbiting. `has` distinguishes the
    /// petals pinned to 0 radians from the ones that simply orbit.
    bool hasFixedDirection = false;
    double fixedDirection = 0;

    /// Draw offset in the petal's own rotated frame. Both axes, because the
    /// reference translates by both after the rotation and a petal that
    /// declares only an X offset would otherwise be drawn on the ring centre.
    double visualOffsetX = 0;
    double visualOffsetY = 0;
    /// The petal is not drawn at all. Three entries express this in the JSON
    /// with a visualOffsetY of -1e100, which is a way of shoving the sprite
    /// off the world rather than a number anything should compute with.
    bool hidden = false;

    /// The `damageCooldown` key, or kPetalHitIntervalMillis when the
    /// petal declares none. Non-zero therefore means exactly what truthiness
    /// means in the reference: this petal is throttled, and per INSTANCE
    /// rather than per victim. Three petals are: glass, glasss and infinity.
    double damageIntervalMillis = kPetalHitIntervalMillis;

    double cameraZoom = 1.0;    ///< < 1 zooms out
    double lightRadius = 0;
    std::string lightColor;
    Rgba lightColorRgba = kOpaqueWhite;

    /// A summoned mob. `petCount` is how many one petal keeps alive.
    std::string petMobId;
    std::uint16_t petMobIndex = kInvalidIndex;
    /// Parsed, and an unknown name warned about, but read by nothing: a pet
    /// takes the EQUIPPED petal's tier (PetalSystem::maintainPets), and no
    /// spawn path in the reference read this either.
    Rarity petMobRarity = Rarity::Common;
    int petCount = 1;
    // Authored hatchling tier for each egg tier. Empty keeps the standard summon rules.
    std::optional<std::array<Rarity, kLadderRarityCount>> petSummonTiers;
    /// A TIMED summon: non-zero, each action hatches `petCount` fresh pets that
    /// last this long, on top of any still out, instead of keeping one squad
    /// topped up. Uncounted against the squad cap a plain egg has -- what
    /// limits them is `petManaCost` and the reload. The magic stick.
    double petLifetimeMillis = 0;
    double petSummonIntervalMillis = 0;
    /// Mana one timed summon costs, before rarity: on the same doubling ladder
    /// as requiredMana. A summon that cannot be paid for is skipped until the
    /// next action; the petal itself still goes on the ring for free.
    double petManaCost = 0;

    double slowFactor = 1.0;    ///< multiplies the victim's speed; 1 = none
    double slowDurationMillis = 0;

    double spongeDamageDurationMillis = 0;
    double attractionForce = 0;
    double webRadius = 0;
    RadiationSpec radiation;
    double contactSelfDamage = 0;
    double blastDamage = 0;
    double blastRadiusPerTier = 0;
    double blastChance = 1;

    /// A shot of this petal WEAVES instead of flying straight: it is carried
    /// sideways about the bearing it was launched on, `waveFrequency` times a
    /// second, by `waveAmplitude` multiplied by the shot's OWN RADIUS. Zero
    /// amplitude is a straight shot, which is every petal but the wasp's
    /// missile.
    ///
    /// Stated against the shot's radius rather than in world units so that one
    /// number holds across the rarity ladder: an apex wasp's missile is four
    /// times the calibre of a common one and weaves four times as wide, which
    /// is the same picture at a different size. A figure in world units would
    /// read as a twitch at the top of the ladder.
    ///
    /// `waveFrequency` is the rate at the petal's STOCK calibre. A wavelength is
    /// speed over frequency, and the shape wants one proportional to the
    /// calibre: left to itself the frequency would hold the crossings where a
    /// common missile puts them while the amplitude grew past them, and the
    /// four-times-wider apex missile would buzz rather than draw the same curve
    /// larger. `ProjectileSpec::speed` is the same at every calibre, so the
    /// firing site divides this rate by the calibre to supply that growth.
    double waveAmplitude = 0;
    double waveFrequency = 0;

    /// False when the JSON gave no health pool at all. Such a petal is a pure
    /// modifier or an emitter and can never be broken; it is NOT a petal with
    /// zero health, which would break on the first tick.
    bool breakable = true;
};

// ---------------------------------------------------------------------------
// Derived per-rarity stats
// ---------------------------------------------------------------------------

/// A mob at one tier. Computed on demand: the whole table is a few multiplies,
/// and a precomputed mobs x tiers grid would only be a cache the loader has
/// to keep coherent.
struct MobStats {
    double health = 1;
    double damage = 0;
    /// Flat reduction applied to every direct hit this mob takes. Negative is
    /// legal and means the opposite -- see Armor in components.h.
    double armor = 0;
    double evasion = 0;         ///< dodge chance, 0..1; see Evasion in components.h
    double radius = 0;          ///< world units
    double mass = 1;            ///< gardn's 1 + radius / 25; see bodyMassForRadius
    double speed = 0;           ///< world units per second
    /// Speed used ONLY while pursuing a target: MobConfig::chaseSpeed, or
    /// `speed` when the config states none. The mob still WANDERS at its
    /// authored speed -- folding the chase into `speed` makes an idle bee cross
    /// the screen. A slow scales `speed`, so a chase that bypasses it has to
    /// re-derive the same ratio.
    double chaseSpeed = 0;
    /// The stated bee cruise, world units per second; zero when the config
    /// states none. See MobConfig::cruiseSpeed.
    double cruiseSpeed = 0;
    double xp = 1;
    double aggroRange = 0;
    double attackCooldownMillis = 0;
    double poisonPerSecond = 0;
    double poisonDurationMillis = 0;
    double visualScale = 1.0;
    double spawnWeight = 1.0;
    /// Some mob behaviours change by rarity (for example rare bees become
    /// neutral/retaliatory). This is derived alongside the numeric stats.
    AiKind ai = AiKind::Neutral;

    /// Moves on gardn's inertial integrator at THIS tier: the config's
    /// `gardn_ai`, or any neutral or hostile mob that walks. gardn runs every
    /// mob it has (tick_default_neutral, tick_default_aggro and the shooters)
    /// on that integrator, and a mob published raw goes from its drift to full
    /// chase speed in one tick and pivots on the spot. Derived per tier because
    /// the AI kind is: a rare bee is neutral and a common one passive. Chains
    /// are left out -- the head tows the body and keeps its own walk -- and so
    /// is a jumper (JumpSpec), whose jump is a fixed distance of its own.
    bool gardnMotion = false;

    /// True when an ambient group roll may produce this mob AT THIS TIER.
    ///
    /// False below `min_rarity`, which is how that rule is enforced everywhere
    /// at once: a spawner asks this and never has to know the rule exists.
    bool ambient = false;

    bool spawnable() const { return ambient; }
};

/// A petal at one tier.
struct PetalStats {
    double damage = 0;
    double health = 0;
    /// Body damage granted to the wearer, scaled for this tier.
    double bodyDamage = 0;
    /// Armour stripped from the victim per hit, scaled for this tier.
    double armorReduction = 0;
    /// What one of this petal's armour stacks absorbs, scaled for this tier.
    /// Zero for every petal but root, and what marks a slot as one that
    /// prints a stack count on the loadout bar.
    double armorPerStack = 0;
    /// Armour the petal itself wears, scaled for this tier on kMobArmorScale.
    double petalArmor = 0;
    double petalEvasion = 0;
    bool petalPoisonImmune = false;
    /// A claw's bonus against a victim above kClawCritHealthFraction, scaled
    /// for this tier.
    double critDamage = 0;
    /// Fraction of dealt damage healed back to the flower; flat by tier.
    double lifesteal = 0;
    double reloadMillis = kDefaultPetalReloadMillis;
    double poisonPerSecond = 0;
    double poisonDurationMillis = 0;
    /// Flat across the ladder; see PetalConfig::noHealDurationMillis.
    double noHealDurationMillis = 0;
    double heal = 0;                    ///< burst heal per charge
    double healChargeMillis = 0;
    double passiveHealPerSecond = 0;
    double conditionalHealPerSecond = 0; // Starfish, below 75% flower health
    /// Mana added to the wearer's pool while this petal is worn, this tier.
    double totemHealPerSecond = 0;
    double lightningDamagePerHit = 0;
    double wildLightningScale = 1.0;
    double wildContactDamageScale = 1.0;
    double wildRecoilScale = 1.0;
    int lightningBounces = 0;
    double lightningRange = 240.0;
    int batteryCharges = 0;
    double flowerHealthBonus = 0;
    double flowerRadiusBonus = 0;
    double maxMana = 0;
    double mana = 0;                    ///< burst mana per charge
    double manaChargeMillis = 0;
    double passiveManaPerSecond = 0;
    /// What one spawn of this petal costs, this tier. See PetalConfig.
    double requiredMana = 0;
    double summonRangeBonus = 0;
    double passiveManaDrain = 0;
    /// What one timed summon costs, this tier. See PetalConfig::petManaCost.
    double petManaCost = 0;
    double knockback = 0;
    /// What this petal adds to the knockback its FLOWER takes, as a fraction:
    /// rubber's +0.3 a tier. Zero for every other petal.
    double flowerKnockback = 0;
    /// The share of every heal past its flower's max health that this petal
    /// turns into shield: amulet's +5% a tier. Zero for every other petal.
    double overhealShield = 0;
    /// What this petal adds to every heal its flower receives, as a share of
    /// the heal: basil's +20% at common and 5% more a tier. Zero for every
    /// other petal.
    double healBonus = 0;
    /// The share a golden leaf takes off the reload of every petal on its
    /// bar, itself included: 2.5% a tier. Zero for every other petal. See
    /// barReloadCut.
    double reloadCut = 0;
    double lightningRepeatChance=0;
    int maxLightningRepeats=0;
    /// The share a disc takes off every body collision its flower suffers:
    /// florr's 1 - 0.91^(tier+1), 9% at common. Zero for every other petal.
    double collisionResist = 0;
    /// A bandage's Undead: how long a killing blow leaves its flower standing
    /// before it dies after all -- florr's 1.5 s x 1.4^tier, 8.07 s at mythic
    /// -- and how long it then cannot be revived (florr's flat 30 s), and the
    /// share its body damage loses meanwhile (florr's flat 75%). Zero for
    /// every other petal.
    double undeadMillis = 0;
    double unrevivableMillis = 0;
    double undeadBodyDamageCut = 0;
    double shield = 0;
    double slowFactor = 1.0;
    double slowDurationMillis = 0;
    double webRadius = 0;               ///< rarity-scaled field radius
    double spongeDamageDurationMillis = 0;
    double attractionForce = 0;
    double radius = 0;                  ///< world units
    /// The petal's `size` stat as authored. Several derived reaches are stated
    /// against it rather than against `radius` -- a projectile is half the
    /// firing petal's radius, a pollen puff is 6 x size, a wall resolve uses
    /// 20 x size -- and deriving them by dividing `radius` back out is how the
    /// two halved by the wrong scale went unnoticed.
    double size = 1;
    double visualScale = 1.0;           ///< art only; flat across rarities
    double damageIntervalMillis = kPetalHitIntervalMillis;
    int count = 1;
    bool breakable = true;
    double cameraZoom = 1.0;
    PetalModifiers modifiers;           ///< already scaled for this tier
};

/// The petal that splits its wearer in two, by id.
///
/// Named once here because three layers have to agree about it: the server's
/// splitter service, the client's loadout bar (which turns a click on the
/// slot into a UsePetal), and the tooltip that says so. The reference
/// identifies its special petals by id too -- see behaviourOf() in
/// server/systems/petals.cpp -- rather than by a flag in the JSON, because the
/// mechanic lives in code and a flag would only be a second place to forget.
inline constexpr const char* kSplitterPetalId = "splitter";

// Horn progresses one step per playable grade beyond Hyper. Permanent
// Hyper shares Hyper's bonus, and unrelated enum values add no steps.
inline constexpr double voidHornBonusPercent(Rarity rarity) {
    const int extra = rarity == Rarity::Zenith ? 2 : rarity == Rarity::Ascendant ? 1 : 0;
    return 4.0 + 1.2 * (ladderIndex(rarity) + extra);
}

inline double arcticOrbitSeparation(Rarity rarity) {
    return 30.0 + 500.0 * std::pow((ladderIndex(rarity) + 1) / 9.0, 5);
}

inline double petalContactDamage(const PetalConfig& config, const PetalStats& stats, Rarity rarity) {
    const double damage = config.lightningDamage && stats.lightningDamagePerHit > 0.0
        ? stats.lightningDamagePerHit : stats.damage;
    return config.id == "magic_peas" && ladderIndex(rarity) >= rarityIndex(Rarity::Unique)
        ? damage * 0.75 : damage;
}

inline constexpr double kRadiationDamageScale = 1.25;
inline constexpr double kPyriteWildBurnMultiplier = 1.5;
inline constexpr double kFluidRadiusScale = 1.20;
inline constexpr double kRadiationRadiusScale = 1.20;
inline constexpr double kFluidDamageScale = 2.1875;
inline constexpr double kOffensiveSpillRadiusScale = 1.375;
inline constexpr int kFluidPoolLimit = 24;

inline double spillLifetimeMillis(const SpillSpec& spill) {
    return spill.durationMillis * 1.5;
}

inline bool isOffensiveSpill(SpillKind kind) {
    return kind == SpillKind::Acid || kind == SpillKind::Lava ||
           kind == SpillKind::Oil || kind == SpillKind::Latrine;
}

inline double fluidDamageScale(SpillKind kind) {
    return isOffensiveSpill(kind) ? kFluidDamageScale : 1.0;
}

inline bool isFireBomb(const PetalConfig& config) {
    return config.id == "fire_bomb" || config.id == "void_fire_bomb" || config.id == "magic_void_fire_bomb";
}

inline constexpr int kFireBombBurnLayers = 3;
inline constexpr double kFireBombBurnMillis = 3000.0;

inline double fireBombBaseBurnRate(const PetalConfig& config) {
    return config.blastRadiusPerTier > 0.0 ? 7.5 : 8.75;
}

// Continuous petal effects can grow one step past Hyper. Keep ladderIndex
// for bounded lookup tables, activation costs, and the other rarity ladders.
inline constexpr int petalEffectTier(Rarity rarity) {
    return ladderIndex(rarity) + (petalGameplayRarity(rarity) == Rarity::Ascendant ? 1 : 0);
}

inline double fireBombRadius(const PetalConfig& config, Rarity rarity) {
    const auto tier = ladderIndex(rarity);
    return config.blastRadiusPerTier > 0.0 ? config.blastRadiusPerTier * (1 + tier)
                                         : 50.0 + 30.0 * tier;
}

inline double baseRadiationRadius(const PetalConfig& config, Rarity rarity) {
    const double highTierStep = config.id == "pyrite" ? 140.0 :
                                config.id == "arctic_plutonium" ? 200.0 :
                                (config.id == "arctic_corium" || config.id=="void_corium") ? 150.0 :
                                config.id == "void_lithium" ? 250.0 : 0.0;
    const int tier = ladderIndex(rarity);
    const double stardustGrowth = config.id == "void_stardust" ? 12.5 * tier : 0.0;
    const double apexRadiusScale = petalGameplayRarity(rarity) == Rarity::Ascendant ? 1.20 : 1.0;
    return kRadiationRadiusScale * apexRadiusScale *
           (config.radiation.radius + stardustGrowth + highTierStep * std::max(0, tier - 7));
}

inline constexpr double voidElementalDamageBonus(Rarity rarity) {
    const int tier = ladderIndex(rarity);
    return (tier + std::max(0, tier - rarityIndex(Rarity::Super)) * 6) / 100.0;
}
inline double voidElementalShieldPerSecond(Rarity rarity) {
    return 2.5 * petalHealScale(rarity);
}
// Original boostUpwards / passiveBoost curves, expressed in native movement
// units. These are directional additions, never multipliers of walking speed.


inline constexpr double voidElementalSpeedBonus(Rarity rarity) {
    const int tier = ladderIndex(rarity);
    const int beyondSuper = std::max(0, tier - rarityIndex(Rarity::Super));
    return (40.0 + tier * 7.5 + beyondSuper * 22.5) / kPlayerMaxSpeed;
}
inline constexpr double voidAntimatterBlastRadius(Rarity rarity) {
    return 150.0 + 15.0 * petalEffectTier(rarity);
}
inline constexpr double kVoidAntimatterBaseBlastDamage = 1200.0;
inline constexpr double kMagicAntimatterBlastRadius = 85.0;
inline constexpr double magicAntimatterBlastDamage(Rarity rarity) {
    return 12.0 * petalDamageScale(rarity);
}
inline constexpr double kVoidLandmineBaseDamage = 300.0;
inline constexpr double voidLandmineBaseImpulse(Rarity rarity) {
    return (1.05 + .02 * ladderIndex(rarity)) * 100.0;
}
inline constexpr double voidLandmineBlastRadius(Rarity rarity) {
    return 36.0 + 24.0 * petalEffectTier(rarity);
}
inline constexpr double cryoBombFreezeMillis(Rarity rarity, bool magic) {
    const int tier = petalEffectTier(rarity);
    return magic ? 150.0 + tier * 75.0 : 75.0 + tier * 32.0;
}
inline constexpr int voidDarkMatterEmptySlots(Rarity rarity) {
    const int tier = ladderIndex(rarity);
    return 3 + tier + (2 * tier * tier) / 5;
}
inline constexpr double voidRelativityMaxReloadScale(Rarity rarity) {
    const int tier = petalEffectTier(rarity);
    return 1.08 + .05 * tier + .1 * std::max(0, tier - 7);
}
inline constexpr double arcticEarsAttackReach(Rarity rarity) {
    const int tier = petalEffectTier(rarity);
    return 100.0 + 50.0 * tier + 100.0 * std::max(0, tier - 7);
}
inline constexpr double magicGunpowderBlastScale(Rarity rarity) {
    return 1.05 + .025 * petalEffectTier(rarity);
}
inline constexpr double magicRubberKnockbackReduction(Rarity rarity) {
    return .08 * (1 + ladderIndex(rarity));
}
inline constexpr double kMagicNeurotoxinMaxBendRadians = .7;
inline constexpr double kMagicNeurotoxinMillis = 5000.0;
inline constexpr double kMagicBloodScytheMillis = 2000.0;
inline constexpr double kMagicBloodScytheRawBurn = 2.0;
inline constexpr double kMagicBloodScytheRawPoison = 2.5;
inline constexpr double kMagicBloodScytheMaxHealthFraction = .025;
inline constexpr double kPlayerWebMoveFactor = 0.5;
inline constexpr double kMagicScytheBaseManaDamageCap = 85.0;
inline constexpr double kVoidKittyBaseDirectHitChance = 0.125;
inline constexpr double kMagicIceRoseReturnFrostMs = 500.0;
inline constexpr double kIceRoseSelfFrostFactor = .75;
inline constexpr double kIceRoseSelfFrostMs = 500.0;

inline constexpr double featherMoveSpeedBonus(Rarity rarity) {
    return .05 + .007 * petalEffectTier(rarity);
}
inline constexpr double featherHealthCostPerSecond(Rarity rarity) {
    return .006 + .001 * ladderIndex(rarity);
}
inline constexpr int electronMissileChainBounces(std::string_view id, Rarity rarity) {
    const int base = id == "void_plasma" ? 3 : id == "magic_electron_missile" ? 2 : 5;
    return base + ladderIndex(rarity) / 2;
}

inline constexpr double kMagicTridentSpeedForMaxDamage = 20.0 * kPlayerMaxSpeed;

inline constexpr double bugattiSpeedBonus(Rarity rarity) {
    const int tier = ladderIndex(rarity);
    return 30.0 + tier * 60.0 + 69.0 * std::max(0, tier - 7);
}
inline constexpr double magicPearlSlideDamageMultiplier(double speed) {
    return 1.0 + std::clamp(speed / kPearlLaunchSpeed, 0.0, 1.0);
}
inline constexpr double magicTridentSpeedDamageMultiplier(double speed) {
    return 1.0 + 4.0 * std::clamp(speed / kMagicTridentSpeedForMaxDamage, 0.0, 1.0);
}
inline constexpr double magicBloomTravelFraction(Rarity rarity) {
    return .10 + .06 * petalEffectTier(rarity);
}
inline constexpr double magicPetalAndFlowerSizeReduction(Rarity rarity) {
    return .025 * (1 + ladderIndex(rarity));
}
inline constexpr double voidZodiacReloadSpeedFactor(Rarity rarity) {
    return 1.0 - (.05 + .018 * ladderIndex(rarity));
}
inline constexpr unsigned magicNazarBlockedHits(Rarity rarity) {
    return 2u + ladderIndex(rarity) / 3;
}
inline constexpr double amberDamageReduction(Rarity rarity) {
    return .025 + .008 * petalEffectTier(rarity);
}
inline constexpr double scalesContactDamageReduction(Rarity rarity) {
    return .04 + .009 * petalEffectTier(rarity);
}

inline double balloonDriftSpeed(Rarity rarity) {
    const int t=ladderIndex(rarity);
    return (4.0+4.0*t+14.0*std::max(0,t-7))*kPlayerMaxSpeed/100.0;
}
inline double nitroDriftSpeed(Rarity rarity) {
    const int t=ladderIndex(rarity);
    // Keep Common's former 10% native speed budget, now directional.
    return (10.0+3.0*t+9.0*std::max(0,t-7))*kPlayerMaxSpeed/100.0;
}
inline double nitroUseMillis(Rarity rarity) {
    return std::max(0.5,5.5-.5*ladderIndex(rarity))*1000.0;
}

// Imported active effects follow the confirmed H offense curve too. Keep
// health, healing, control, range and self-harm on their existing curves.
inline double referenceOffenseScale(const PetalConfig& config,Rarity rarity) {
    const bool imported=config.biomeDropOnly || config.id.rfind("void_",0)==0 ||
        config.id.rfind("arctic_",0)==0 || config.id.rfind("bio_",0)==0 || config.id.rfind("jurassic_",0)==0;
    if(imported && isHyperPetal(rarity))
        return petalStrengthScale(Rarity::Unique) * 3.0 *
               (rarity == Rarity::Zenith ? kAscendantPetalDamageScale * kZenithCombatScale :
                rarity == Rarity::Ascendant ? kAscendantPetalDamageScale : 1.0);
    return petalDamageScale(rarity);
}

inline constexpr double hellHoneyBurnPerSecond(Rarity rarity) {
    return 35.0 * petalDamageScale(rarity);
}
inline constexpr double poisonHoneyDamagePerSecond(Rarity rarity) {
    return 40.0 * petalDamageScale(rarity);
}

inline double helLightningBaseBurnRate(const PetalConfig& config, Rarity rarity) {
    return 2.0 * referenceOffenseScale(config, rarity);
}

inline constexpr double kGasBombPoisonDurationMillis = 3000.0;

inline double gasBombBaseRadius(const PetalConfig& config, Rarity rarity) {
    const double base = config.blastRadiusPerTier > 0.0 ? config.blastRadiusPerTier : 50.0;
    return base * (ladderIndex(rarity) + 1);
}

inline double gasBombBaseBlastDamage(const PetalConfig& config, Rarity rarity) {
    return std::max(1.0, config.blastDamage) * referenceOffenseScale(config, rarity);
}

inline double gasBombBasePoisonPerSecond(const PetalConfig& config, Rarity rarity) {
    return 10.0 * referenceOffenseScale(config, rarity);
}

inline double fractalBaseLightningDamage(const PetalConfig& config, Rarity rarity) {
    return 70.0 * referenceOffenseScale(config, rarity);
}

inline bool isReferenceJet(std::string_view id) {
    return id=="gas" || id=="void_fire" || id=="arctic_nitro" ||
        id=="wind" || id=="void_attractor" || id=="arctic_frost" ||
        id=="arctic_lightsaber" || id=="arctic_visaber" ||
        id=="void_cyanide" || id=="oxygen";
}
inline bool uprightVoidWeapon(std::string_view id) {
    if (id.substr(0, 6) == "magic_") id.remove_prefix(6);
    return id == "void_scythe" || id == "void_blood_scythe" || id == "void_trident";
}

inline bool uprightWeaponTouches(Vec2 offset, double lengthRadius, double halfWidth, double targetRadius) {
    const double spine = std::max(0.0, lengthRadius - halfWidth);
    offset.y -= std::clamp(offset.y, -spine, spine);
    return offset.lengthSq() <= (halfWidth + targetRadius) * (halfWidth + targetRadius);
}

inline double referencePetalHalfWidth(std::string_view id,Rarity rarity) {
    if(uprightVoidWeapon(id))return 10.0;
    if(id=="void_gamma_ray")return 2.5*(1+.2*ladderIndex(rarity));
    if(isReferenceJet(id)) {
        const bool blade=id=="arctic_lightsaber" || id=="arctic_visaber";
        return 5.0*(blade?1.0:1.0+.2*ladderIndex(rarity));
    }
    return 0.0;
}
inline double referencePetalLengthRadius(std::string_view id,Rarity rarity) {
    if(uprightVoidWeapon(id))return id.find("blood") == std::string_view::npos ? 100.0 : 85.0;
    if(id=="void_gamma_ray")return 40.0;
    if(isReferenceJet(id)) {
        const double base=(id=="arctic_lightsaber" || id=="arctic_visaber")?40.0:20.0;
        return base+20.0*ladderIndex(rarity);
    }
    return 0.0;
}

// The original /orbit presets match Gielis' (m,n1,n2,n3) superformula.
// Quantum's authored tuples are retained verbatim. The parameter interpretation
// is reconstructed from those presets; the original server is not public.
inline double quantumOrbitRadiusScale(Rarity rarity,double angle) {
    constexpr double shapes[][4]={{10,-3,1,1},{8,-2,1,1},{6,-1.5,1,1},{5,-1.25,1,1},
        {4,-1.5,.5,.5},{3,-1.25,.5,.5},{10,-.75,.4,2},{16,-1,.1,2},
        {32,-.1,5,1},{64,-.1,5,1},{128,-.075,5,1}};
    const auto& p=shapes[std::clamp(ladderIndex(rarity),0,10)];
    const double phase=p[0]*angle/4.0;
    const double sum=std::pow(std::abs(std::cos(phase)),p[2])+std::pow(std::abs(std::sin(phase)),p[3]);
    return std::pow(sum,-1.0/p[1]);
}

inline double bloodPoolRadius(Rarity rarity) {
    return (32.0 + 7.0 * ladderIndex(rarity)) * 1.15 * kFluidRadiusScale;
}

/// Whether this petal DOES something when its slot is clicked on the bar.
///
/// The TypeScript build reached the same action with a U+slot chord; this
/// client puts it on the tile itself, so the question "is this slot
/// clickable" has to be answerable on both ends of the wire -- the bar to know
/// whether a click is a use or the start of a drag, and the server to refuse a
/// UsePetal that names a slot holding an ordinary petal.
inline bool petalIsClickToUse(const PetalConfig& config) {
    return config.id == kSplitterPetalId;
}

/// The petal that is put down on the ground instead of carried, by id.
inline constexpr const char* kWaxPetalId = "wax";

/// The petal the rest of the ring orbits instead of the flower, by id.
inline constexpr const char* kMoonPetalId = "moon";

/// Whether this petal is a LOOSE BODY rather than a place on the ring.
///
/// A loose petal is spawned beside its flower and left there: it takes no
/// place on the ring, and is never sprung toward an orbit point or bent toward
/// a mob. Wax swings at nothing; the moon, which has damage, hits the mobs
/// pressed against it as a ring petal would (never flowers). It is a BODY -- flowers, mobs, NPCs and other
/// loose petals cannot pass through it. Wax separates from players and
/// ordinary solid mobs on contact; other loose bodies ease back out.
/// It gives way to whatever pushes it, by mass (kLoosePetalMass for wax,
/// moonMassForRadius for the moon, which hardly gives at all). Mobs
/// that touch it bite it, which is the only thing that wears its health down.
///
/// By id for the reason petalIsClickToUse is: the server, the wire and the
/// client's renderer all have to agree about it, and petals.json was shared
/// verbatim with the TypeScript build when this was written.
///
/// Wax and the moon are the two. Both grow 30 units a tier
/// (kLoosePetalRadiusPerTier).
// Sawblade stays close while attacking, but is still an offensive petal.
// Its defendOnly orbit must not suppress Lentil attraction like utility petals.
inline bool petalCanBeAttracted(const PetalConfig& config) {
    return !config.noPhysics && !config.hasFixedDirection && !config.ignoresMobs &&
           (!config.defendOnly || config.id == "sawblade");
}

inline bool contactPoisonStacksByPetal(const std::string& id) {
    return id == "stinger" || id == "magic_stinger" || id == "void_elemental" ||
           id == "magic_gas" || id == "magic_microplastics";
}

inline constexpr double kMarblePreparationMillis = 350.0;
inline constexpr double kMagicMarblePreparationMillis = 200.0;

/// Laser: continuous outward lightning beam plus ordinary contact damage.
inline int spikeballNeedleCount(const PetalConfig& config) { return config.id == "arctic_pinecone" ? 8 : 9; }
inline bool petalIsLaser(const PetalConfig& config) { return config.id == "laser"; }

/// Wiki ratio held against AshFlor's contact ladder: beam DPS = 10 × damage.
inline double laserBeamDamagePerSecond(const PetalStats& stats) {
    return stats.damage * kLaserBeamDpsFactor;
}


inline bool petalIsLooseBody(const PetalConfig& config) {
    return config.id == kWaxPetalId || config.id == kMoonPetalId || config.id == "moon_rock";
}

/// Whether this petal is the body its flower's RING orbits -- the moon.
///
/// A loose body (above) that the rest of the ring is laid out around in place
/// of the flower: every carried petal orbits it at the distance it would
/// orbit a flower that size, and a bubble popped on that ring throws it
/// rather than the flower. Worn petals (`noPhysics`) stay on the flower, and
/// a petal flying home to deliver a heal flies to the flower.
///
/// It does not stack: one flower has one moon however many are on the bar.
/// The highest tier among them is the one that comes out (the leftmost of
/// equals) and the others hold nothing (liveMoonSlotOf in
/// server/systems/petals.cpp).
inline bool petalAnchorsRing(const PetalConfig& config) { return config.id == kMoonPetalId || config.id == "moon_rock"; }

/// The petal that becomes whatever is equipped to its left, by id.
inline constexpr const char* kMimicPetalId = "mimic";

/// Whether this petal copies the slot to its left rather than being itself.
/// By id for the reason petalIsClickToUse is.
inline bool petalMimicsLeft(const PetalConfig& config) { return config.id == kMimicPetalId; }

/// RAM's secret use: a mimic copying it comes out as a sawblade.
inline constexpr const char* kRamPetalId = "ram";
inline constexpr const char* kSawbladePetalId = "sawblade";

// The termite petals. Each one's rule lives in code, asked by id for the
// reason petalIsClickToUse is; the figures are florr's own, read out of its
// client (the tooltip builder and the petal classes' vtables).

/// What a plank's hit is multiplied by against a shot or another petal --
/// "Does 20x damage vs projectiles and petals".
inline constexpr double kPlankShotDamageScale = 20.0;

inline bool petalShredsShots(const PetalConfig& config) { return config.id == "plank"; }

/// A carrot is a missile whose shot bounces off walls instead of flying over
/// them.
inline bool petalShotBounces(const PetalConfig& config) { return config.id == "carrot" || config.id == "marble" || config.id == "magic_marble"; }

/// A tomato's hit grows the longer it has been out: florr's tooltip states it
/// as a range, 5 ~ 70 at common (14x), and the class carries a one-second
/// secondary period, which is the step it grows by here -- one more base hit
/// a second, so it is full grown 13 s after it spawned.
inline constexpr double kTomatoGrowthStepMillis = 1000.0;
inline constexpr double kTomatoMaxGrowth = 14.0;
inline constexpr double kMagicTomatoGrowth = 10.0;
inline double magicTomatoRipeningMana(Rarity rarity) {
    return 8.75 * petalManaScale(rarity);
}

inline bool petalGrowsOverTime(const PetalConfig& config) { return config.id == "tomato"; }

/// What a tomato `ageMillis` old hits for, as a multiple of its base damage.
inline double tomatoGrowth(double ageMillis) {
    if (!(ageMillis > 0.0)) return 1.0;
    const double steps = std::floor(ageMillis / kTomatoGrowthStepMillis);
    return steps + 1.0 < kTomatoMaxGrowth ? steps + 1.0 : kTomatoMaxGrowth;
}

/// Rubber soaks the lightning aimed at its flower, as cotton soaks every hit.
inline bool petalSoaksLightning(const PetalConfig& config) { return config.id == "rubber" || config.id == "magic_void_copper_rod"; }

/// A relic's wearer shares the damage it takes with the other wearers in its
/// squad.
inline bool petalSharesFlowerDamage(const PetalConfig& config) {
    return config.id == "mysterious_relic" || config.id == "relic";
}

/// An amulet turns part of its flower's overheal into shield.
inline bool petalConvertsOverheal(const PetalConfig& config) { return config.id == "amulet"; }

/// A basil makes every heal its flower receives land bigger -- florr's
/// "Increases all healing received".
inline bool petalBoostsHealing(const PetalConfig& config) { return config.id == "basil"; }

/// A golden leaf shortens the reload of every petal on its bar -- florr's
/// "seems to allow you to use your other petals even more", and its tooltip's
/// "Reload: -X%". Its own and other golden leaves' too (user's rule).
inline constexpr double kMagicGoldenLeafReloadShare = 0.65;
inline constexpr double kSeaSaltRadius = 170.0;
inline constexpr double kSeaSaltSpongeScale = 0.1;

inline double magicCandlestickSuccessChance(Rarity rarity) {
    constexpr std::array<double, kLadderRarityCount> chance{
        .01, .02, .05, .12, .21, .34, .51, .71, .96, .99};
    return chance[ladderIndex(rarity)];
}

inline bool petalCutsReload(const PetalConfig& config) { return config.id == "golden_leaf" || config.id == "magic_golden_leaf"; }

inline double magicBurArmorShredShare(Rarity rarity) { return 0.02 + 0.035 * ladderIndex(rarity); }
inline double magicBurArmorShredCap(Rarity rarity) { return 12.0 * petalStrengthScale(rarity); }

/// A disc blunts the collisions its flower takes -- florr's "Reduces damage
/// taken from collisions with mobs and flowers". Worn, never out: florr gives
/// it no body on the ring, as it gives the relic none.
inline bool petalResistsCollisions(const PetalConfig& config) { return config.id == "disc"; }

/// How long a `rarity` mob of `config` stands Undead when struck down: a
/// straight line through `undead_common_ms` at Common and `undead_ms` at
/// Super, carried on past Super (user, 2026-10-22, the mummy beetle: "1
/// second at common and 30 seconds at super. The scaling is linear"; its
/// Super figure cut to 8 seconds 2026-10-23). Zero for a mob that names no
/// `undead_ms`.
double mobUndeadMillis(const MobConfig& config, Rarity rarity);

/// A bandage turns its flower Undead on a killing blow instead of letting it
/// die -- florr's "Delays death until expiration". Worn, never out: florr
/// gives it no body on the ring.
inline bool petalDelaysDeath(const PetalConfig& config) { return config.id == "bandage"; }

/// A compass's needle points at something interesting.
inline constexpr double kIodineHealIntervalMillis = 1000.0;
inline double iodineHealRadius(Rarity rarity) {
    const int tier = std::min(petalTier(rarity), rarityIndex(Rarity::Apex));
    return 300.0 + 35.0 * tier + 60.0 * std::max(0, tier - 7);
}
inline double iodineHealAmount(Rarity rarity) { return 0.6 * petalHealScale(rarity); }

// Spades, hearts, clubs and diamonds preserve the average base stats.
inline constexpr double cardDamageScale(std::uint8_t suit) {
    constexpr double factors[]{1.0, 1.4, 0.6, 1.15, 0.85};
    return suit < std::size(factors) ? factors[suit] : 1.0;
}
inline constexpr double cardHealthScale(std::uint8_t suit) {
    constexpr double factors[]{1.0, 0.6, 1.4, 0.85, 1.15};
    return suit < std::size(factors) ? factors[suit] : 1.0;
}

inline constexpr double kPassivePetHealIntervalMillis = 1000.0;
inline double passivePetHealAmount(const PetalConfig& config, Rarity rarity) {
    return config.passivePetHeal * petalHealScale(rarity);
}

inline double chloroplastShieldBonus(Rarity rarity) {
    const int tier = std::min(petalTier(rarity), rarityIndex(Rarity::Apex));
    return (5.0 + 15.0 * tier + 50.0 * std::max(0, tier - 7)) / 100.0;
}
inline double stemCellHealChance(Rarity rarity) {
    const int tier = petalTier(rarity);
    return (2.0 + tier * tier / 4.0) / 100.0;
}
inline constexpr double kStemCellHealChanceCap = .25;
inline constexpr double kFallbackBombBlastDamage = 30.0;

inline constexpr double kDnaChancePerSource = .01;
inline double dnaMutationChance(int eligibleSources, double totalLuck) {
    return std::clamp(kDnaChancePerSource * std::max(0, eligibleSources) *
                      std::max(1.0, totalLuck), 0.0, 1.0);
}
inline constexpr double kApexDnaStrengthPerSource = .05;
inline constexpr int kApexDnaStrengthMaxSources = 4;
inline constexpr double kAfflictionExtensionCapMillis = 6000.0;
inline double oxygenBurnExtensionMillis(Rarity rarity) { return 100.0 * (1 + petalEffectTier(rarity)); }
inline double cyanidePoisonExtensionMillis(Rarity rarity) { return 150.0 * (1 + petalEffectTier(rarity)); }

inline constexpr double kSupportShieldDurationMillis = 1500.0;
inline constexpr double kCrystalLeafShieldCap = .15;
inline constexpr double kChromosomeShieldCap = .20;

inline double crystalLeafShieldAmount(Rarity rarity) { return 4.0 * petalHealScale(rarity); }
inline double crystalLeafShieldMana(Rarity rarity) { return petalManaScale(rarity); }
inline double chromosomeShieldAmount(Rarity rarity) {
    return 2.2 * petalHealScale(rarity) * (petalGameplayRarity(rarity) == Rarity::Ascendant ? 2.0 : 1.0);
}
inline double chromosomeShieldMana(Rarity rarity) { return .75 * petalManaScale(rarity); }

// Self-hits and radiation keep their original cost even when offense increases.
inline constexpr double selfDamageRatio(Rarity rarity) {
    return rarity == Rarity::Zenith ? 1.25 / kZenithCombatScale : 1.0;
}

inline double petalContactSelfDamage(const PetalConfig& config, Rarity rarity) {
    return config.contactSelfDamage * petalStrengthScale(rarity) * selfDamageRatio(rarity);
}

/// Base duration of armor shred after a qualifying hit.
inline constexpr double kArmorShredMillis = 5000.0;

inline double petalBaseBurnRate(const PetalConfig& config, Rarity rarity) {
    return config.burnPerSecond * referenceOffenseScale(config, rarity);
}

/// Additive movement bonus for each equipped RNA, as a fraction of pet speed.
inline double rnaPetSpeedBonus(Rarity rarity) {
    // Apex RNA has an extra petal tier beyond the natural mob ladder's Hyper.
    const int tier = petalGameplayRarity(rarity) == Rarity::Ascendant ? ladderIndex(rarity) + 1 : ladderIndex(rarity);
    return .04 + .0052 * tier * tier;
}

inline constexpr double kPalmLeafShieldCapFraction = 0.30;
inline double palmLeafShieldPerSecond(Rarity rarity) { return 1.25 * petalHealScale(rarity); }

inline bool petalIsCompass(const PetalConfig& config) { return config.id == "compass"; }

/// petPointer resolves each control item's rank and input rules.
inline bool petalControlsPets(const PetalConfig& config) { return config.id == "cursor" || config.id == "coordinate"; }
// Shared by summoned bodies and the loadout stat preview.
// Was 5.0 pre-1119; halved to 2.5 on 11-19. Partial restore toward player
// feedback (#3920 / summon HP) without returning to the old ceiling.
inline constexpr double kSummonedMobHealthScale = 2.5;

inline bool petalIsEgg(const PetalConfig& config) {
    const auto& id = config.id;
    return id == "egg" || (id.size() >= 4 && id.compare(id.size() - 4, 4, "_egg") == 0);
}

// Compact liquid pools gain reach with quality. Wide fields such as Pyrite
// already cover this distance, so their base radius is preserved.
inline double spillBaseRadius(const SpillSpec& spill, Rarity rarity) {
    const double offenseRadius = isOffensiveSpill(spill.kind) ? kOffensiveSpillRadiusScale : 1.0;
    return kFluidRadiusScale * offenseRadius *
           std::min(spill.radius + 5.0 * ladderIndex(rarity), std::max(spill.radius, 100.0));
}

// Local maximum coverage per equipped Soap, shared with the inventory panel.
inline double soapCoverageBonus(Rarity rarity) {
    const double base = petalGameplayRarity(rarity) == Rarity::Ascendant ? 0.80 : (20 + 6 * ladderIndex(rarity)) / 100.0;
    return 1.5 * base;
}

// Count copies from strongest to weakest, so swapping slots cannot affect reach.
inline double soapCoverageWeight(int strongerCopies) {
    return strongerCopies < 2 ? 1.0 : 1.0 / strongerCopies;
}

inline double soapSpillRateBonus(Rarity rarity) {
    const int tier = ladderIndex(rarity);
    return (10.0 + 1.2 * tier * tier) / 100.0;
}

inline constexpr double opalGrantedCritMultiplier(Rarity rarity) {
    const int tier = std::min(petalTier(rarity), rarityIndex(Rarity::Apex));
    return 1.5 + tier * (1.5 / 8.0);
}

inline double opalGrantedCritChance(Rarity rarity) {
    const int tier = std::min(petalTier(rarity), rarityIndex(Rarity::Apex));
    return 1.0 / (12.0 - tier);
}

inline constexpr double kLightningPoisonDurationMillis = 1500.0;
inline constexpr double kLightningBurnDurationMillis = 3000.0;

inline double magicBlueberryLightningBurnRate(const PetalConfig& config, Rarity rarity) {
    return 2.0 * referenceOffenseScale(config, rarity);
}

inline constexpr double magicHemoglobinManaRegenScale(Rarity rarity) {
    return 1.05 + .07 * petalEffectTier(rarity);
}

inline double arcticIceBurnReductionPerSecond(Rarity rarity) {
    return 15.0 * petalStrengthScale(rarity);
}

inline double voidCopperLightningReduction(Rarity rarity) {
    return 15.0 * petalStrengthScale(rarity);
}

inline constexpr double magicQuartzSkipChance(Rarity rarity) {
    return .1 + .025 * std::max(0, petalEffectTier(rarity) - 5);
}

inline constexpr double magicHemoglobinHealBonus(Rarity rarity) {
    return .025 + .025 * petalEffectTier(rarity);
}

inline constexpr double voidDizzyDamageBonus(Rarity rarity) {
    if (rarity == Rarity::Ascendant) return .30;
    constexpr std::array<double, kLadderRarityCount> bonuses{
        .04, .05, .06, .07, .09, .12, .15, .18, .22, .25
    };
    return bonuses[ladderIndex(rarity)];
}

inline constexpr double woundDirectDamageBonus(Rarity rarity) {
    if (rarity == Rarity::Ascendant) return .25;
    constexpr std::array<double, kLadderRarityCount> bonuses{
        .03, .04, .05, .06, .08, .10, .13, .16, .20, .22
    };
    return bonuses[ladderIndex(rarity)];
}

inline double bloodSpillRate(Rarity rarity) {
    return 10.0 + 3.75 * ladderIndex(rarity);
}

/// Summons eligible for the Duplicator talent's extra copies.
inline bool summonUsesDuplicator(const PetalConfig& config) {
    return config.id == "egg" || config.id == "beetle_egg" || config.id == "void_momy_egg" ||
           config.id == "bio_cancer_egg" ||
           config.id == "void_zatan_egg" || config.id == "jurassic_ankylosaurus_egg" ||
           config.id == "arctic_ice_dragon_egg" || config.id == "jurassic_raptor_egg";
}

inline int summonSquadSize(int count, Rarity rarity) {
    return std::max(0, count) * (ladderRarity(rarity) == Rarity::Apex ? 3 : 1);
}

/// Nominal brood size before local placement or the global pet cap.
inline int configuredSummonCount(const PetalConfig& config, Rarity rarity,
                                 const SkillSet* skills, int slot) {
    const auto overrideCount = config.rarityOverrides[ladderIndex(rarity)].petCount;
    if (config.petLifetimeMillis > 0.0)
        return overrideCount.value_or(summonSquadSize(config.petCount, rarity));
    const int brood = overrideCount.value_or(config.petCount);
    const int copies = summonUsesDuplicator(config)
        ? petalCopies(brood, skills, slot, petalTier(rarity), config.stackable)
        : brood;
    return config.petSummonTiers ? copies : summonSquadSize(copies, rarity);
}

inline bool apexEggHatchesHyper(const PetalConfig& config, Rarity rarity) {
    return petalGameplayRarity(rarity) == Rarity::Ascendant &&
           (config.id == "arctic_nuke_egg" || config.id == "arctic_spider_cave_egg");
}

// Native stat tables stay on the original hatch tier. The source petal
// applies its Unique combat multiplier exactly once, after those tables.
inline Rarity configuredSummonStatsRarity(const PetalConfig& config, Rarity rarity) {
    if (config.id == "magic_blood_sacrifice")
        return petalGameplayRarity(rarity) == Rarity::Ascendant ? Rarity::Ascendant : ladderRarity(petalGameplayRarity(rarity));
    if (config.petMobIndex != kInvalidIndex && config.petLifetimeMillis > 0.0) return rarity;
    if (apexEggHatchesHyper(config, rarity)) return Rarity::Apex;
    if (config.id == "arctic_ice_dragon_egg" || !config.petSummonTiers)
        return petalGameplayRarity(rarity);
    return (*config.petSummonTiers)[ladderIndex(rarity)];
}

inline Rarity configuredSummonRarity(const PetalConfig& config, Rarity rarity) {
    return rarity == Rarity::Zenith ? rarity : configuredSummonStatsRarity(config, rarity);
}

/// The shell itself is a one-hit body with no contact damage; the summons are
/// the egg's worth, so every egg's hatchlings get the bigger pool below.
inline double eggSummonHealthScale(const PetalConfig& config) {
    // Restore one fifth of current hatchling health, retaining the
    // lower base multiplier for Zatan and the common scale for non-eggs.
    if (config.id == "void_zatan_egg") return 1.32;
    return (petalIsEgg(config) || config.id == "magic_blood_sacrifice") ? 3.0 : 1.0;
}
/// And both halves of the summons' combat worth, pool and bite, climb together:
/// the shell's own stat block carries neither of them.
inline double eggSummonCombatScale(const PetalConfig& config) {
    return (petalIsEgg(config) || config.id == "magic_blood_sacrifice") ? 2.0 : 1.0;
}

inline bool isPermanentSandstormStick(const PetalConfig& config) {
    return config.id == "mysterious_stick" || config.id == "arctic_stick";
}

inline double hatchContactBase(const PetalConfig& egg, const MobConfig& mob) {
    if (egg.id == "jurassic_fossil_egg" && mob.id == "jurassic_fossil") return 8.0;
    if (egg.id == "jurassic_fern_egg" && mob.id == "jurassic_fern") return 10.0;
    if (egg.id == "void_ghost_egg" && mob.id == "void_ghost") return 14.0;
    return mob.damage;
}

inline double summonDamageScale(const PetalConfig& config, Rarity rarity) {
    if (config.id == "void_alien_digger_egg") return 0.55;
    if (config.id == "void_troll_egg") return 0.70;
    if (config.id == "void_momy_egg") return 0.80;
    if (isPermanentSandstormStick(config))
        return ladderIndex(rarity) >= rarityIndex(Rarity::Unique) ? 0.40 : 0.55;
    if (config.id == "arctic_snow_stick") return 0.80;
    if (config.id == "water_stick") return 1.25;
    return config.id == "magic_stick" ? 1.25 : 1.0;
}

/// Hyper boosts individual summons without adding entities or attack events.
inline double hyperSummonScale(const PetalConfig& config, Rarity rarity) {
    if (ladderRarity(rarity) != Rarity::Apex) return 1.0;
    return config.id == "magic_stick" || isPermanentSandstormStick(config) ? 1.5 : 1.25;
}

// Promoting previously Eternal-capped escorts to actual Hyper bodies should
// not also apply the full rarity stat jump. Existing Hyper eggs keep theirs.
inline double hyperSummonPromotionScale(const PetalConfig& config, Rarity rarity) {
    if (ladderRarity(rarity) != Rarity::Apex || config.id == "egg" || config.id == "beetle_egg") return 1.0;
    return 1.1 / 1.5;
}

// Split the local per-slot health and damage budget across the reference brood.
inline double configuredSummonStrength(const PetalConfig& config, Rarity rarity,
                                       const SkillSet* skills, int slot) {
    const double strength = strengthBoost(rarity) * hyperSummonScale(config, rarity);
    if (config.id == "void_momy_egg") {
        const int localCount = summonSquadSize(petalCopies(1, skills, slot, petalTier(rarity), config.stackable), rarity);
        const int brood = configuredSummonCount(config, rarity, skills, slot);
        const Rarity hatch = configuredSummonStatsRarity(config, rarity);
        const double slotBudget = localCount * petalStatScale(rarity) * hyperSummonPromotionScale(config, rarity);
        const double highTierBonus = ladderRarity(rarity) == Rarity::Apex ? 2.0 : 1.0;
        return highTierBonus * strength * slotBudget / (brood * petalStatScale(hatch) * hyperSummonPromotionScale(config, hatch));
    }
    return apexEggHatchesHyper(config, rarity) ? strength / 1.1 : strength;
}

/// Apex's petals are Permanent Hyper's with +25% damage and +30% health
/// (buildPetalStats). Its summons take the same step over Permanent Hyper's,
/// which the Hyper rung of petalStatScale would otherwise flatten away.
inline double ascendantSummonHealthScale(Rarity petalRarity) {
    if (petalRarity == Rarity::Zenith) return kAscendantPetalHealthScale * kZenithCombatScale;
    return petalRarity == Rarity::Ascendant ? kAscendantPetalHealthScale : 1.0;
}
inline double ascendantSummonDamageScale(Rarity petalRarity) {
    if (petalRarity == Rarity::Zenith) return kAscendantPetalDamageScale * kZenithCombatScale;
    return petalRarity == Rarity::Ascendant ? kAscendantPetalDamageScale : 1.0;
}

inline double configuredSummonDamageScale(const PetalConfig& config, Rarity rarity) {
    const double base = ascendantSummonDamageScale(rarity);
    return petalGameplayRarity(rarity) == Rarity::Ascendant && config.id == "arctic_centipede_egg"
        ? base * 1.5 : base;
}

/// The sacrifice: florr's "On death, summons a mob to fight again". Worn on
/// the active bar, it is spent when its flower dies on ground rough enough to
/// answer it, and a mob of that ground is summoned where the flower fell, at
/// the petal's tier (GameServer::offerSacrifice, SpawnSystem::summonSacrifice).
///
/// It comes from nowhere but the ground of Hel, one Apex at a time
/// (GameServer::serviceSacrificeSpawn): no mob drops it, a `random` drop row
/// never names it and the shop never sells it, because a sacrifice at a tier
/// the market deals in would be a super boss for a handful of stars.
inline constexpr const char* kSacrificePetalId = "blood_sacrifice";
inline bool petalIsSacrifice(const PetalConfig& config) {
    return config.id == kSacrificePetalId || config.id == "sacrifice";
}

/// The Champion's Crown: florr's "Gives flowers around you a Super Basic. You
/// receive credit for damage dealt using it." Worn on the head (EquipCrown),
/// it takes no place on its wearer's ring and lends Basics to its wearer and
/// nearby flowers within kCrownLendRadius, up to
/// kCrownMaxLoans in all, on that flower's own ring, for as long as it stays
/// in reach (PetalSystem::serveLentPetal). Whatever the lent petal takes off a
/// mob is entered in the mob's ledger under the crown's wearer -- the loot,
/// the XP and the mob's grudge are the wearer's -- while the fight itself, its
/// side and its floating numbers stay with the flower carrying it. The crown's
/// slot counts the lent Basics that are out.
///
/// florr keeps it in a battle royale castle, one per match. It is the
/// sacrifice's kind of petal here: no mob drops it, a `random` drop row never
/// names it and the shop never sells it (petalHasOwnSource).
inline constexpr const char* kChampionCrownPetalId = "champion_crown";
inline constexpr double kMagicScarRecruitChance = 0.15;
inline constexpr std::size_t kMaxPollenCloudsPerBody = 18;

inline bool petalLendsBasic(const PetalConfig& config) {
    return config.id == kChampionCrownPetalId;
}

inline constexpr const char* kCrownLentPetalId = "basic";
inline constexpr Rarity crownBasicRarity(Rarity crown) {
    return crown == Rarity::Zenith ? crown : upgradeRarity(petalGameplayRarity(crown));
}
inline constexpr int crownBasicCount(Rarity crown) {
    return isHyperPetal(crown) ? 2 : 1;
}

/// How far a flower may stand from the crown's wearer, centre to centre, and
/// still be lent one. florr's figure is not in its client; this is a guess --
/// about half a screen, so "the flowers around you" are the ones in view.
inline constexpr double kCrownLendRadius = 600.0;

/// How many Basics one crown has out on loan at once, its wearer's own
/// included (the user's rule, 2026-10-13). A splitter's two halves are one
/// person and share the one allowance.
inline constexpr int kCrownMaxLoans = 25;

/// Tree Sea rewards use their habitat drops. Other special sources have separate rules.
inline bool petalIsCanopyReward(const PetalConfig& p) {
    return p.canopyBit != 0 || p.id.rfind("grove_", 0) == 0 ||
           (p.id.size() > 7 && p.id.compare(0, 5, "realm") == 0 &&
            p.id[5] >= '2' && p.id[5] <= '6' && p.id[6] == '_');
}

/// A petal the world hands out by a rule of its own, which every catalogue a
/// player could otherwise reach it through has to leave out: the shop, the
/// `random` drop rows, and the gallery's mirror of them.
inline bool petalHasOwnSource(const PetalConfig& config) {
    return config.id == "pure_ward" || petalIsCanopyReward(config) || config.biomeDropOnly || config.id.rfind("void_", 0) == 0 || petalIsSacrifice(config) || petalLendsBasic(config) || config.id == "timed_mjolnir" || config.id == "splitter" || config.id == "fission";
}

/// For a mob's explicitly authored Apex reward row. Map-specific items are excluded
/// from the global random catalogue, but belong to their source mob's pool.
inline bool allowsAuthoredApexReward(const PetalConfig& petal) {
    return petal.id != "pure_ward" && !petal.isAdminPetal && !petalIsSacrifice(petal) && !petalLendsBasic(petal) &&
           petal.id != "mjolnir" && petal.id != "timed_mjolnir" &&
           petal.id != "splitter" && petal.id != "fission";
}

/// Whether the world hands this petal out at this tier: at or above its
/// `minRarity`. What a drop, a `random` row, the shop and the gallery's
/// mirror of the drops all ask before they put one in front of a player.
inline bool petalComesAt(const PetalConfig& config, Rarity rarity) {
    if (config.id == "pure_ward") return false; // Redeemed directly, never generated.
    if (petalGameplayRarity(rarity) == Rarity::Ascendant && config.id == "mjolnir") return false;
    return petalTier(rarity) >= rarityIndex(config.minRarity);
}

/// Whether every copy of this petal but the best one on the bar
/// (bestCopySlot) does nothing at all, and is drawn there as not loaded.
///
/// The moon, which would come out but is held back, and the worn petals whose
/// every effect is the best one's alone: a disc's cut, a bandage's Undead, a
/// crown's loans, a cutter's slam and a lightning cutter's strike, an
/// observer's zoom. A petal that does not stack but still comes out -- salt,
/// amulet, cursor, lotus, root -- is on the ring blocking and reloading all
/// the same, and is not one; nor is a worn petal with a share that stacks
/// (antennae's magnetism, a relic's health), nor the sacrifice, whose second
/// copy is the next death's.
///
/// By id for the reason petalIsClickToUse is.
inline bool petalOnlyBestCopyCounts(const PetalConfig& config) {
    return petalAnchorsRing(config) || petalResistsCollisions(config) ||
           petalDelaysDeath(config) || petalLendsBasic(config) || config.id == "cutter" ||
           config.id == "lightning_cutter" || config.id == "observer";
}

// ---------------------------------------------------------------------------
// ContentRegistry
// ---------------------------------------------------------------------------

/// One mob group, as the mobs themselves define it.
///
/// Built by the loader out of every `groups` entry in mobs.json: the groups
/// are the union of the names used, in first-mention order, and a group's
/// members are the mobs that named it with the weight each gave.
struct MobGroup {
    std::string id;
    std::vector<MobGroupMember> members;
};

class ContentRegistry {
public:
    /// Loads `mobs.json` and `petals.json` from one directory, and folds the
    /// directory's `mob_drops.json` and its maps -- `maps.json` and every map
    /// it names -- into contentHash(), so a client whose staged drop table or
    /// maps differ from the server's (a re-weighted drop, a moved pad, a
    /// renamed door) is refused at the handshake rather than showing what the
    /// server does not have. A directory with no drop table or no manifest
    /// folds nothing for it.
    ///
    /// On failure `errorOut` says what went wrong and the registry keeps
    /// whatever it already held -- a bad hot reload must not leave a running
    /// server with no content.
    bool load(const std::string& dataDir, std::string& errorOut);

    /// The same, with both paths given explicitly and no maps folded in.
    ///
    /// Fails, rather than filling in a default, when an entry omits something
    /// mandatory: a mob's `xp` table or a petal's `price`. Both used to live
    /// outside these files -- XP in cpp/data/mob_xp.json, prices in a table in
    /// shop.h -- where an entry could simply be missing, and the fallback that
    /// covered for it (1 XP a tier, 10 stars) was indistinguishable from a
    /// number somebody chose.
    bool loadFiles(const std::string& mobsPath, const std::string& petalsPath,
                   std::string& errorOut);

    /// An out-of-range index yields a shared placeholder rather than undefined
    /// behaviour: these indices arrive from the wire, and a corrupt one must
    /// cost a wrong-looking mob, not the process.
    const MobConfig& mob(std::uint16_t index) const;
    const PetalConfig& petal(std::uint16_t index) const;

    std::uint16_t mobIndex(const std::string& id) const;
    std::uint16_t petalIndex(const std::string& id) const;

    std::size_t mobCount() const { return mobs_.size(); }
    std::size_t petalCount() const { return petals_.size(); }

    /// Every petal index in CATALOGUE order: petals.json's own key order, then
    /// the generated eggs in mobs.json's order. This is what the browser's
    /// `Object.keys(PETAL_CONFIG)` yields, and what any surface that lists
    /// petals must walk -- the indices themselves are sorted so that the wire
    /// stays stable, which is a different order and the wrong one to paint.
    const std::vector<std::uint16_t>& petalDisplayOrder() const { return petalOrder_; }

    /// FNV-1a folded over the raw bytes of every content file both sides
    /// read, in a fixed order: mobs.json, petals.json, then (from load())
    /// mob_drops.json and the maps. Compared in the connect handshake.
    std::uint32_t contentHash() const { return hash_; }
    /// The normal rarity CDF used by visible garbage-chest contents.
    const DropRates& garbageDropRates() const { return garbageDropRates_; }

    /// Everything the loader had to repair, one line each. Empty on clean
    /// data; the shipped data is not clean.
    const std::vector<std::string>& warnings() const { return warnings_; }

    bool loaded() const { return !mobs_.empty(); }

    MobStats mobStats(std::uint16_t index, Rarity r) const;
    /// Read out of a table worked out once at load: what a petal fields at a
    /// tier is a page of ladders, pow()s and id compares, and the server asks
    /// it a few thousand times a tick -- each worn slot twice over just to
    /// fold the flower's modifiers.
    const PetalStats& petalStats(std::uint16_t index, Rarity r) const;

    /// The mob groups, in first-mention order. A map's spawn band names one of
    /// these, or a mob id; the group is looked up first, so a group and a mob
    /// sharing a name resolves to the group.
    const std::vector<MobGroup>& mobGroups() const { return mobGroups_; }
    std::size_t mobGroupCount() const { return mobGroups_.size(); }

    /// What this petal becomes in the hands of a flower wearing a magic orb,
    /// or kInvalidIndex for a petal with no magic form.
    ///
    /// Derived from the ids at load rather than authored anywhere: a petal
    /// called `magic_X` is the magic form of `X`. The one pairing the ids
    /// cannot state is the orb itself, which is what a ROSE becomes -- the two
    /// are the same petal on two different resources, a burst that charges in
    /// orbit and flies home, healing in one case and refilling the pool in the
    /// other. Adding a `magic_X` to petals.json is therefore all it takes to
    /// make X convert.
    std::uint16_t magicFormOf(std::uint16_t index) const {
        return index < magicForm_.size() ? magicForm_[index] : kInvalidIndex;
    }

    /// Mimic also recognizes a source with one unambiguous mob-specific form.
    std::uint16_t magicMimicFormOf(std::uint16_t index) const {
        const auto standard = magicFormOf(index);
        if (standard != kInvalidIndex || index >= mimicMagicForm_.size()) return standard;
        return mimicMagicForm_[index];
    }

    /// Whether this petal is some other petal's magic form -- a petal that is
    /// only ever OBTAINED by converting one, never dropped on its own.
    bool isMagicForm(std::uint16_t index) const {
        return index < magicSource_.size() && magicSource_[index] != kInvalidIndex;
    }

    /// The ordinary petal this one is the magic form OF, or kInvalidIndex.
    /// The inverse of magicFormOf(), and what lets a surface that has measured
    /// the ordinary petal reuse the measurement: a magic petal is the same
    /// picture in another colour, down to the viewBox.
    std::uint16_t magicSourceOf(std::uint16_t index) const {
        return index < magicSource_.size() ? magicSource_[index] : kInvalidIndex;
    }

    /// Every mob with a `replace_chance` (MobConfig::replaceChance), in index
    /// order: what a band's roll may come out as instead of what it rolled.
    /// Listed once here so the spawner never walks the whole roster per spawn.
    const std::vector<std::uint16_t>& standInMobs() const { return standIns_; }

    /// The group `id` names, or kInvalidIndex.
    std::uint16_t mobGroupIndex(const std::string& id) const;

    /// An out-of-range index yields a shared empty group, for the same reason
    /// mob() yields a placeholder: these indices come out of map files.
    const MobGroup& mobGroup(std::uint16_t index) const;

private:
    std::vector<MobConfig> mobs_;
    std::vector<MobGroup> mobGroups_;
    std::unordered_map<std::string, std::uint16_t> mobGroupIds_;
    std::vector<PetalConfig> petals_;
    std::unordered_map<std::string, std::uint16_t> mobIds_;
    std::unordered_map<std::string, std::uint16_t> petalIds_;
    std::vector<std::uint16_t> petalOrder_;
    /// Petal index -> its magic form, or kInvalidIndex. See magicFormOf().
    std::vector<std::uint16_t> magicForm_;
    /// The reverse: a magic petal -> the ordinary one it is the form of.
    std::vector<std::uint16_t> magicSource_;
    std::vector<std::uint16_t> mimicMagicForm_;
    /// See standInMobs().
    std::vector<std::uint16_t> standIns_;
    /// Petal index -> petalStats() at every tier. See there.
    std::vector<std::array<PetalStats, kRarityCount>> petalStats_;
    std::vector<std::string> warnings_;
    std::uint32_t hash_ = 0;
    DropRates garbageDropRates_;

    /// The maps half of load(): see there.
    void foldMapsIntoHash(const std::string& dataDir);
};

/// Permanent Hyper petals can upgrade at either crafting entry point, including
/// items with biome-specific sources. Both hammer forms use their forge rules.
inline bool petalCraftsToApex(const ContentRegistry& registry, std::uint16_t petalIndex) {
    if (petalIndex >= registry.petalCount()) return false;
    const auto& id = registry.petal(petalIndex).id;
    return id != "pure_ward" && id != "mjolnir" && id != "timed_mjolnir";
}

// A paid Apex can enter the Unique contest without entering any Apex reward pool.
inline bool petalForgesToZenith(const ContentRegistry& registry, std::uint16_t index) {
    if (index >= registry.petalCount()) return false;
    const auto& p = registry.petal(index);
    return !p.isAdminPetal && p.id != "fragment" &&
           (p.id == "pure_ward" || petalCraftsToApex(registry, index));
}

/// The Apex draw accepts owned Apex Basic as input. The coin-exchange
/// eligibility and the random reward pool use their existing rules.
bool traderAcceptsApexDrawIngredient(const ContentRegistry& registry, std::uint16_t petalIndex);

/// The camera multiplier one worn petal asks for at `rarity`: below 1 pulls
/// the camera out, 1 leaves it alone. Ordinary zoom petals keep the browser's
/// 0.3 floor, so no tier can take the figure through zero and invert the
/// camera; antennae's explicit vision-range table reaches 11x and is
/// exempt from it.
///
/// Shared because both sides have to agree about it. The client draws the
/// world this far out, and the server lets the client claim a viewport this
/// much bigger than the default one -- and streams, and wakes the spawn bands
/// for, exactly that much world. If the server has a different idea from the
/// client, it culls mobs the client is drawing.
double petalCameraZoom(const ContentRegistry& registry, std::uint16_t petalIndex, Rarity rarity);

inline double importedManaRecoveryApexScale(std::string_view id, Rarity rarity) {
    if (petalGameplayRarity(rarity) != Rarity::Ascendant) return 1.0;
    return (id == "magic_dahlia" || id == "magic_arctic_banana" ||
            id == "magic_arctic_ice_rose" || id == "magic_fries" ||
            id == "magic_sunflower" || id == "magic_starfish" ||
            id == "magic_lily_pad" || id == "magic_vampire_fang") ? 1.40 : 1.0;
}

inline constexpr double kMagicDnaArcaneHatchChance = 0.05;
inline double magicVampireFangBodyHitMana(Rarity rarity) {
    return 2.25 * petalManaScale(rarity) * importedManaRecoveryApexScale("magic_vampire_fang", rarity);
}

inline constexpr double magicZodiacManaSurcharge(Rarity rarity) {
    return .04 + .025 * ladderIndex(rarity);
}

inline double magicLilyPadFirstAllyMana(Rarity rarity) {
    return 5.0 * petalManaScale(rarity) * importedManaRecoveryApexScale("magic_lily_pad", rarity);
}

inline double magicSunflowerPlantedMana(Rarity rarity) {
    return 2.0 * petalManaScale(rarity) * importedManaRecoveryApexScale("magic_sunflower", rarity);
}

inline double magicTopazSummonArmor(Rarity rarity) {
    return 2.5 * petalStrengthScale(rarity);
}

inline double magicStarfishHealPerSecond(Rarity rarity) {
    return 1.25 * petalHealScale(rarity);
}

inline double magicStarfishManaPerSecond(Rarity rarity) {
    return 6.0 * petalManaScale(rarity) * importedManaRecoveryApexScale("magic_starfish", rarity);
}

inline double uraniumRadiationDps(const ContentRegistry& registry, Rarity rarity) {
    const auto plutonium = registry.petalIndex("arctic_plutonium");
    if (plutonium == kInvalidIndex) return (196.0 * 2.0 / 3.0) * petalDamageScale(rarity);
    const auto& config = registry.petal(plutonium);
    // The pure poison benchmark is the sustained pure-fire rate after ignition.
    return config.radiation.burnDamage * (2000.0 / kFireBombBurnMillis) *
           referenceOffenseScale(config, rarity);
}

/// What one bar slot actually equips: the petal it puts on the field, the tier
/// it is that petal at, and the tier whose reload it pays.
///
/// For every petal but the mimic this is the slot itself, all three straight
/// off it. A mimic is the petal to its LEFT at the mimic's own tier, reloading
/// on the left slot's reload -- so a legendary mimic beside a common rose is a
/// legendary rose that comes back as often as the common one does. A mimic
/// with nothing to its left (the row's first slot, or an empty neighbour) is
/// just a mimic.
struct EquippedPetal {
    std::uint16_t configIndex = kNoPetal;
    Rarity rarity = Rarity::Common;
    Rarity reloadRarity = Rarity::Common;

    bool empty() const { return configIndex == kNoPetal; }
};

/// A Hyper Mimic can copy the Eternal antennae view from a lower tier.
inline double equippedCameraZoom(const ContentRegistry& registry, const EquippedPetal& slot) {
    const auto tier = isHyperPetal(slot.rarity) && !isHyperPetal(slot.reloadRarity) &&
                      registry.petal(slot.configIndex).id == "antennae"
        ? Rarity::Unique : slot.rarity;
    return petalCameraZoom(registry, slot.configIndex, tier);
}

/// Resolves slot `slot` of a bar. `slotAt(i)` returns slot i AS STORED -- its
/// petal index (kNoPetal for empty) and rarity, `reloadRarity` ignored -- or an
/// empty one for an index the bar does not have.
///
/// A template over the accessor because the server's Loadout and the client's
/// Profile hold the bar in two different shapes, and the rule must be one rule
/// on both: the server spawns and reloads by it, the client sweeps the slot's
/// reload wedge by it.
///
/// A run of mimics copies through: each is the first non-mimic to its left, at
/// its own tier, on that petal's reload. An empty slot stops the search. The row wraps from its first slot to its last unlocked slot;
/// at most one circuit is searched, so an all-mimic row terminates safely.
///
/// A mimic copying RAM is a sawblade instead, still at the mimic's tier and
/// reloading at RAM's -- the sawblade's reload at that tier, as a mimic pays
/// the reload of what it fields. Content with no sawblade leaves it a RAM.
template <class SlotAt>
EquippedPetal resolveEquippedPetal(const ContentRegistry& registry, int slot, SlotAt&& slotAt,
                                  int activeSlots = kLoadoutActiveSlots) {
    EquippedPetal self = slotAt(slot);
    self.reloadRarity = self.rarity;
    if (!self.empty() && registry.petal(self.configIndex).id == "magic_mimic" && activeSlots > 1) {
        const int position = slot % kLoadoutActiveSlots;
        if (position >= activeSlots) return self;
        const EquippedPetal left = slotAt(slot - position + (position + activeSlots - 1) % activeSlots);
        if (left.empty()) return self;
        const auto magic = registry.isMagicForm(left.configIndex)
            ? left.configIndex : registry.magicMimicFormOf(left.configIndex);
        if (magic != kInvalidIndex && registry.petal(magic).id != "magic_mimic" &&
            petalComesAt(registry.petal(magic), self.rarity)) return {magic, self.rarity, left.rarity};
        if (magic == kInvalidIndex) {
            const auto& normal = registry.petal(left.configIndex);
            const bool canFallback = !normal.isAdminPetal && !petalMimicsLeft(normal) &&
                normal.id != "magic_mimic" && normal.id != "mjolnir" && normal.id != "timed_mjolnir" &&
                normal.id != "splitter" && !petalIsSacrifice(normal) && !petalLendsBasic(normal);
            if (canFallback && petalComesAt(normal, self.rarity))
                return {left.configIndex, self.rarity, left.rarity};
        }
        return self;
    }
    if (self.empty() || !petalMimicsLeft(registry.petal(self.configIndex))) return self;
    const int rowStart = slot - slot % kLoadoutActiveSlots;
    if (slot - rowStart >= activeSlots) return self;
    EquippedPetal source = self;
    for (int step = 1; step < activeSlots; ++step) {
        const int i = rowStart + (slot - rowStart - step + activeSlots) % activeSlots;
        const EquippedPetal left = slotAt(i);
        if (left.empty()) break;
        source = left;
        if (!petalMimicsLeft(registry.petal(left.configIndex))) break;
    }
    std::uint16_t copied = source.configIndex;
    if (registry.petal(copied).id == kRamPetalId) {
        const std::uint16_t sawblade = registry.petalIndex(kSawbladePetalId);
        if (sawblade != kInvalidIndex) copied = sawblade;
    }
    return EquippedPetal{copied, self.rarity, source.rarity};
}

inline bool fissionCanAffect(const ContentRegistry& registry, const EquippedPetal& modifier,
                            const EquippedPetal& equipped, const PetalStats& stats) {
    if (equipped.empty() || petalRank(equipped.rarity) > petalRank(modifier.rarity) ||
        !petalComesAt(registry.petal(modifier.configIndex), modifier.rarity)) return false;
    const auto& target = registry.petal(equipped.configIndex);
    if (target.id == "magic_blood_sacrifice") return true;
    if (!target.stackable || target.noPhysics || petalIsLooseBody(target) ||
        petalIsEgg(target) || petalSoaksLightning(target)) return false;

    const bool damagingContact = stats.damage > 0.0 || stats.critDamage > 0.0 ||
        stats.poisonPerSecond > 0.0 || target.burnPerSecond > 0.0 ||
        ((target.lightningDamage || target.id == "lightning" || target.id == "magic_lightning" ||
          target.id == "magic_hel_lightning" || target.id == "magic_usain_bolt") &&
         stats.lightningDamagePerHit > 0.0);
    const bool damagingOrHealingSpill = target.spill.strength > 0.0 &&
        (isOffensiveSpill(target.spill.kind) || target.spill.kind == SpillKind::Elixir);
    const auto& id = target.id;
    const bool damagingCollisionEffect =
        id == "bomb" || id == "explosive" || id == "void_pipe_bomb" ||
        id == "magic_bomb" || id == "magic_void_pipe_bomb" || id == "fractal" ||
        id == "gas_bomb" || id == "magic_gas_bomb" || id == "arctic_cryo_bomb" ||
        id == "void_cryo_bomb" || id == "magic_void_cryo_bomb" || id == "arctic_nuke" ||
        id == "fire_bomb" || id == "void_fire_bomb" || id == "magic_void_fire_bomb";
    return damagingContact || stats.heal > 0.0 || target.projectile.present ||
           damagingOrHealingSpill || damagingCollisionEffect;
}

inline constexpr double bubbleBombBaseRadius(Rarity rarity, bool magic) {
    const int tier = ladderIndex(rarity);
    return magic ? 150.0 * (1 + tier) : 50.0 + 75.0 * tier;
}

inline constexpr double bubbleBombKnockbackScale(Rarity rarity, bool magic = false) {
    if (magic) return 1.05 + 0.2 * ladderIndex(rarity);
    return 1.0 + 0.12 * ladderIndex(rarity);
}

// Veil skips 3^8. The last two rows correspond to Eternal and Hyper here.
// Permanent Hyper shares Hyper's row and Apex uses the local top-tier bonus.
inline double bubbleBombBaseDamage(Rarity rarity) {
    constexpr std::array<double, kLadderRarityCount> damage{
        1, 3, 9, 27, 81, 243, 729, 2187, 19683, 59049
    };
    if (rarity == Rarity::Zenith) return damage.back() * kAscendantPetalDamageScale * kZenithCombatScale;
    if (rarity == Rarity::Ascendant) return damage.back() * kAscendantPetalDamageScale;
    return damage[ladderIndex(rarity)] * strengthBoost(rarity);
}

inline double magicBubbleBombBaseDamage(Rarity rarity) {
    return 35.0 * bubbleBombBaseDamage(rarity);
}

inline constexpr int magicFissionFragmentBudget(Rarity rarity) {
    constexpr std::array<int, kLadderRarityCount> budgets{4, 4, 4, 4, 4, 4, 4, 5, 6, 8};
    return budgets[ladderIndex(rarity)];
}

inline bool magicFissionCanAffect(const ContentRegistry& registry,
                                  const EquippedPetal& modifier, const EquippedPetal& target) {
    if (target.empty() || petalRank(target.rarity) > petalRank(modifier.rarity)) return false;
    const auto& config = registry.petal(target.configIndex);
    return config.petMobIndex == kInvalidIndex && config.id != "magic_arctic_fission";
}

inline bool arcticCombinationCanAffect(const ContentRegistry& registry,
                                       const EquippedPetal& modifier, const EquippedPetal& target) {
    if (target.empty() || petalRank(target.rarity) > petalRank(modifier.rarity)) return false;
    const auto& config = registry.petal(target.configIndex);
    return !config.noPhysics && !config.hasFixedDirection && config.stackable &&
           !petalAnchorsRing(config) && !petalLendsBasic(config) &&
           config.petMobIndex == kInvalidIndex && !petalIsLooseBody(config);
}

inline bool arcticFusionMatches(const EquippedPetal& target, const EquippedPetal& candidate) {
    return candidate.configIndex == target.configIndex && samePetalTier(candidate.rarity, target.rarity);
}

struct ArcticCombination {
    int copies = 1;
    double strength = 1.0;
};

template<class EquippedAt>
auto arcticCombinations(const ContentRegistry& registry, int activeSlots, const EquippedAt& equippedAt) {
    std::array<ArcticCombination, kLoadoutActiveSlots> combinations{};
    for (int slot = 0; slot + 1 < activeSlots; ++slot) {
        const EquippedPetal modifier = equippedAt(slot);
        if (modifier.empty()) continue;
        const auto& id = registry.petal(modifier.configIndex).id;
        if (id != "arctic_fission" && id != "arctic_fusion") continue;
        const EquippedPetal target = equippedAt(slot + 1);
        if (!arcticCombinationCanAffect(registry, modifier, target)) continue;
        const int tier = ladderIndex(modifier.rarity);
        auto& result = combinations[slot + 1];
        if (id == "arctic_fission") {
            result.copies = tier < 8 ? 3 : tier == 8 ? 4 : 6;
            result.strength = 1.0 / result.copies;
        } else {
            const int limit = tier < 8 ? 3 : tier == 8 ? 6 : activeSlots;
            for (int next = slot + 2; next < activeSlots && result.strength < limit; ++next) {
                const EquippedPetal candidate = equippedAt(next);
                if (!arcticFusionMatches(target, candidate)) break;
                combinations[next].copies = 0;
                ++result.strength;
            }
        }
    }
    return combinations;
}


/// Slot `slot` of a flower's `loadout` as it is actually equipped. Every gameplay
/// read of the bar goes through this, so a mimic is the petal it copies to the
/// ring, the modifiers, the auras and the camera alike.
inline EquippedPetal equippedPetal(const ContentRegistry& registry, const Loadout& loadout,
                                   int slot) {
    return resolveEquippedPetal(registry, slot, [&](int i) {
        if (i < 0 || i >= kLoadoutSlots) return EquippedPetal{};
        const LoadoutSlot& at = loadout.slots[static_cast<std::size_t>(i)];
        return EquippedPetal{at.configIndex, at.rarity, at.rarity};
    }, loadout.activeSlots);
}

/// The stats a resolved slot fields: the petal's at its tier, with the reload
/// taken from the tier it pays (resolveEquippedPetal).
inline PetalStats equippedPetalStats(const ContentRegistry& registry, const EquippedPetal& petal) {
    PetalStats stats = registry.petalStats(petal.configIndex, petal.rarity);
    if (petal.reloadRarity != petal.rarity) {
        stats.reloadMillis = registry.petalStats(petal.configIndex, petal.reloadRarity).reloadMillis;
    }
    return stats;
}

/// Only the strongest worn Void Gunpowder contributes this percentage.
inline constexpr int voidGunpowderMissileSpeedBonus(Rarity rarity) {
    constexpr std::array<int, kLadderRarityCount> percent{5, 10, 15, 20, 25, 30, 35, 40, 55, 70};
    return percent[ladderIndex(rarity)];
}

/// Lightning dealt per mana spent by a worn Magic Eye. The mana pool already
/// scales with rarity, so Hyper's conversion rises by a third over Eternal.
inline constexpr double kMagicEyeManaFraction = 0.25;
inline constexpr double kChainSearchRange = 240.0;
inline constexpr double magicEyeDamagePerMana(Rarity rarity) {
    if (rarity == Rarity::Zenith) return 135.0 * kZenithCombatScale;
    // Raised with the eye's quarter-pool spend so a cast still bites while
    // leaving mana for missile / stinger / palm leaf reloads.
    constexpr std::array<double, kLadderRarityCount> conversion{
        4.0, 6.0, 9.0, 13.5, 20.0, 30.0, 45.0, 68.0, 100.0, 135.0};
    return conversion[static_cast<std::size_t>(ladderIndex(rarity))];
}

/// The share the golden leaves on a bar take off every reload on it, 0 when
/// it wears none. `equippedAt(i)` is active slot i as equipped (equippedPetal), so a
/// mimic beside a golden leaf is one too, at the mimic's tier.
///
/// They stack, each taking its share off what the others left -- 1 -
/// (1-a)(1-b), as talismans' evasion does -- so a bar of them closes on an
/// instant reload without ever reaching one. Worn rather than out, like the
/// amulet -- a broken leaf still cuts, so the bar's reloads do not change
/// under it as it breaks.
///
using TriangleCounts = std::array<std::uint8_t, kRarityCount>;

inline constexpr double kTriangleCopyDamageBonus = 0.8;

inline double triangleBonusDamage(double baseDamage, Rarity rarity, const TriangleCounts& counts) {
    const int extraCopies = std::max(0, counts[petalTier(rarity)] - 1);
    return baseDamage * kTriangleCopyDamageBonus * extraCopies;
}

/// A template over the accessor for the reason resolveEquippedPetal is one:
/// the server sizes every reload by it and the client sweeps the bar's wedge
/// by it.
template <class EquippedAt>
double barReloadCut(const ContentRegistry& registry, EquippedAt&& equippedAt,
                    const SkillSet* skills = nullptr, bool magicMana = false) {
    double cut = 0.0;
    bool adminLeaf = false;
    for (int i = 0; i < kLoadoutActiveSlots; ++i) {
        const EquippedPetal petal = equippedAt(i);
        if (petal.empty() || !petalCutsReload(registry.petal(petal.configIndex))) continue;
        const auto& config = registry.petal(petal.configIndex);
        if (magicMana && config.id != "magic_golden_leaf") continue;
        adminLeaf = adminLeaf || petal.rarity == Rarity::Admin;
        const int copies = petalCopies(1, skills, i, petalTier(petal.rarity), config.stackable);
        double singleCut = registry.petalStats(petal.configIndex, petal.rarity).reloadCut;
        if (magicMana) singleCut /= kMagicGoldenLeafReloadShare;
        cut = 1.0 - (1.0 - cut) * std::pow(1.0 - singleCut, copies);
    }
    // Admin petals already reload twice as fast. Their leaves share a
    // ceiling so stacking them cannot erase the remaining cooldown.
    return adminLeaf ? std::min(cut, 0.5) : cut;
}

template <class EquippedAt>
double barManaCostScale(const ContentRegistry& registry, EquippedAt&& equippedAt,
                        int activeSlots, const SkillSet* skills) {
    double zodiac = 1.0;
    for (int slot = 0; slot < std::min(activeSlots, kLoadoutActiveSlots); ++slot) {
        const auto equipped = equippedAt(slot);
        if (!equipped.empty() && registry.petal(equipped.configIndex).id == "magic_void_zodiac")
            zodiac += magicZodiacManaSurcharge(equipped.rarity);
    }
    return zodiac * (1.0 - barReloadCut(registry, equippedAt, skills, true));
}

/// The slot holding the best copy of petal `configIndex` on the active row, or
/// -1 for a row with none. `equippedAt(i)` is active slot i as equipped
/// (equippedPetal), so a mimic copying the petal is a copy at the mimic's tier
/// and competes like any other.
///
/// The highest tier wins and the leftmost of equals breaks the tie, so the
/// answer depends on the bar alone -- not on which happened to reload first --
/// and does not move while the bar does not. For a petal that does not stack
/// (petalOnlyBestCopyCounts) it is the one copy that counts.
///
/// A template over the accessor for the reason barReloadCut is one: the server
/// lets only this moon out (liveMoonSlotOf), and the client draws every other
/// copy of such a petal as not loaded.
template <class EquippedAt>
int bestCopySlot(std::uint16_t configIndex, EquippedAt&& equippedAt) {
    int best = -1;
    Rarity held = Rarity::Common;
    for (int i = 0; i < kLoadoutActiveSlots; ++i) {
        const EquippedPetal petal = equippedAt(i);
        if (petal.empty() || petal.configIndex != configIndex) continue;
        // Strictly higher, so the leftmost of equal tiers keeps it.
        if (best < 0 || petalRank(petal.rarity) > petalRank(held)) {
            best = i;
            held = petal.rarity;
        }
    }
    return best;
}

// ---------------------------------------------------------------------------
// Process-wide content
// ---------------------------------------------------------------------------

/// The loaded content. Reachable from anywhere so that a system does not have
/// to thread a registry reference through every call it makes; content is
/// immutable after load, so there is nothing to synchronise.
const ContentRegistry& content();

/// Loads (or reloads) the process-wide registry. False leaves the previous
/// content in place and fills `errorOut`.
bool loadContent(const std::string& dataDir, std::string& errorOut);

// Physical body contact ignores decorative legs, wings and antennae.
inline double mobBodyContactScale(const std::string& id) {
    if (id.find("centipede") != std::string::npos) return 1.0;
    return id.find("spider")!=std::string::npos ? 0.55 : 0.80;
}

// Allow a flower to interact just outside the solid nest, including snapshot rounding.
inline double dungeonEntryReach(const MobConfig& nest, double radius, double flowerRadius) {
    return radius * mobBodyContactScale(nest.id) + flowerRadius + 24.0;
}

} // namespace flix

#pragma once
// The broadphase: a uniform bucket grid per realm, rebuilt from scratch every
// tick.
//
// Everything that asks "what is near me" -- contact damage, petal hits,
// projectile tests, mob aggro, drop pickup -- asks it here first. Rebuilding
// beats maintaining: in a world where nearly every entity moves every tick, an
// incremental structure spends more time on removals and re-insertions than a
// full rebuild costs, and it can go wrong. This cannot.
//
// Results are CANDIDATES. A query returns every entity whose inserted
// footprint shares a cell with the queried region, which is a superset of the
// entities that actually overlap it; the caller does the exact test, because
// the caller is the one that knows whether it wants circles, capsules or a
// cone. What the grid guarantees is that the superset is complete and that
// nothing appears in it twice.
//
// One LAYER per realm (see realm.h). The overworld, the arena and the maze
// are separate coordinate spaces whose positions overlap numerically, so an
// entity is filed under its realm and a query names the realm it is asking
// about. A candidate list therefore never crosses realms, and no caller has
// to remember to check -- a maze mob at (3000, 3000) is simply not in the
// grid an overworld flower at (3000, 3000) queries.

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "shared/core/entity.h"
#include "shared/core/types.h"
#include "shared/game/constants.h"
#include "shared/game/realm.h"

namespace flix {

class Terrain;

class SpatialGrid {
public:
    /// A petal ring is about 200 units across and a mob's aggro range 400 to
    /// 800, so at 600 the common query touches four cells and the widest one
    /// nine. Smaller cells shrink the candidate list but multiply the bucket
    /// count, and the whole grid is walked on wrap-around.
    static constexpr double kDefaultCellSize = 600.0;

    /// Each realm's layer covers that realm's square from (0, 0). A position
    /// outside it is clamped into the border cells rather than dropped, so
    /// nothing is ever lost to the grid; it is only found by more queries than
    /// it needs to be.
    ///
    /// Every layer is born the default world's size, because the maps are not
    /// loaded yet when a World is built. sizeToRealms() below is what fits
    /// them to the maps that were actually staged; skipping it costs a query
    /// on a small map some empty cells, never a missed candidate.
    explicit SpatialGrid(double cellSize = kDefaultCellSize);

    /// Re-sizes every layer to the realm it holds, once the maps are loaded.
    ///
    /// Cheap and idempotent: a layer whose cell count did not change keeps its
    /// cell indices, and with them the capacity that makes the steady-state
    /// rebuild allocation-free.
    void sizeToRealms(const Terrain& terrain);

    /// Fit an empty layer before its first insert of the tick. This lets a
    /// scratch grid allocate map-sized storage only for realms it actually uses.
    void fitEmptyRealm(Realm realm, double span);

    /// Retires every bucket in O(1) by bumping an epoch. The bucket pages
    /// keep their capacity, which is what makes the steady-state rebuild
    /// allocation-free.
    void clear();

    /// Begins a rebuild in which the caller inserts each entity at most once.
    /// One bucket can then be returned directly. A query spanning multiple
    /// buckets still deduplicates entities whose footprints cross cell edges.
    void clearForDistinctEntities();

    /// Files `e` under every cell its bounding circle touches, in its realm.
    ///
    /// Fat insertion, deliberately: filing a boss only under its centre cell
    /// makes it invisible to a query that overlaps nothing but its edge, and
    /// that bug looks like "the big mob has no hitbox on its left side".
    void insert(Entity e, Realm realm, Vec2 position, double radius = 0.0);

    /// Candidates within `radius` of `center`, in one realm. `out` is cleared
    /// and refilled; hand back the same vector every tick and the query never
    /// allocates.
    void query(Realm realm, Vec2 center, double radius, std::vector<Entity>& out) const;

    // A frozen grid can serve concurrent queries with one scratch per reader.
    struct QueryScratch {
        std::vector<std::uint32_t> stamp;
        std::uint32_t epoch = 0;
    };
    void query(Realm realm, Vec2 center, double radius, std::vector<Entity>& out,
               QueryScratch& scratch) const;

    void queryRect(Realm realm, Vec2 min, Vec2 max, std::vector<Entity>& out) const;
    void queryRect(Realm realm, const Rect& area, std::vector<Entity>& out) const;

    /// For grids populated only with point inserts (radius zero). Each entry
    /// has one bucket, so concurrent readers need no shared deduplication.
    void queryPointBuckets(Realm realm, Vec2 min, Vec2 max, std::vector<Entity>& out) const;

    /// Entities inserted since the last clear, across every realm. An entity
    /// spanning several cells counts once.
    std::size_t size() const { return inserted_; }
    bool empty() const { return inserted_ == 0; }

    int cols(Realm realm) const { return layer(realm).cols; }
    int rows(Realm realm) const { return layer(realm).rows; }
    double cellSize() const { return cellSize_; }

    /// Total slots reserved across every bucket of every layer. Only tests
    /// care: it is how they assert that a steady-state rebuild stopped
    /// allocating.
    std::size_t reservedEntries() const;

    /// Cell coordinates for a point in a realm, clamped into that layer.
    int cellX(Realm realm, double x) const { return cellIndex(x, invCellSize_, layer(realm).cols); }
    int cellY(Realm realm, double y) const { return cellIndex(y, invCellSize_, layer(realm).rows); }

private:
    void queryRect(Realm realm, Vec2 min, Vec2 max, std::vector<Entity>& out,
                   QueryScratch& scratch) const;

    /// Hard cap per axis. A caller asking for a one-unit cell over the whole
    /// world would otherwise ask for 3.6 billion buckets.
    static constexpr int kMaxAxisCells = 512;

    static int cellIndex(double offset, double invCellSize, int axisCells);
    void queryBuckets(Realm realm, Vec2 min, Vec2 max, std::vector<Entity>& out,
                      QueryScratch* scratch) const;

    // A grid can span hundreds of thousands of cells across maps. Only
    // touched cells need storage for entities. The index survives page
    // vector growth, and readers follow each chain in insertion order.
    struct Cell {
        std::uint32_t epoch = 0;
        std::uint32_t first = 0;
    };
    static constexpr unsigned kPageSize = 6;
    struct Page {
        Entity entries[kPageSize];
        std::uint32_t count;
        std::uint32_t last; // Used on the first page only, for constant-time append.
        std::uint32_t next; // Zero terminates a chain. A successor always has a larger index.
    };
    std::uint32_t startPage(Entity first);

    struct Layer {
        int cols = 1;
        int rows = 1;
        std::uint32_t epoch = 0;
        std::vector<Cell> cells;

        void fit(double span, double invCellSize, int maxAxisCells);
        std::size_t bucketAt(int cx, int cy) const {
            return static_cast<std::size_t>(cy) * static_cast<std::size_t>(cols) +
                   static_cast<std::size_t>(cx);
        }
    };

    Layer& layer(Realm realm) { return layers_[realmIndex(realm)]; }
    const Layer& layer(Realm realm) const { return layers_[realmIndex(realm)]; }

    double cellSize_ = kDefaultCellSize;
    double invCellSize_ = 1.0 / kDefaultCellSize;
    std::array<Layer, kMaxRealms> layers_;
    std::vector<Page> pages_;
    std::uint32_t usedPages_ = 0;
    std::uint32_t epoch_ = 1;
    bool distinctEntities_ = false;
    std::size_t inserted_ = 0;

    /// Per-entity-index stamp, so a query can drop the duplicates that fat
    /// insertion creates without allocating a set. Keyed by entity INDEX
    /// rather than by handle: an index names at most one live entity, and the
    /// grid only ever holds live ones. Shared by every layer -- a query only
    /// ever walks one.
    ///
    mutable QueryScratch defaultScratch_;
};

} // namespace flix

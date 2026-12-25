#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "core/NavGrid.hpp"

namespace Supersonic {

// A uniform grid over points with a radius, asked "who is near" (card HS1).
//
// WHY IT EXISTS. Every gameplay query (PhysicsSystem::OverlapSphere, Raycast) walks every collider, so
// two thousand units each asking who is near them is about four million shape tests a tick before any
// avoidance, targeting or vision runs. Units, projectiles and pickups are points with a radius and not
// rigid bodies, and a grid answers about their neighbourhood.
//
// NO WORLD, NO REGISTRY, like NavGrid. It is a value: entries in, answers out. core/SpatialIndex is the
// adapter that gathers them from a registry and gives S3's vocabulary.
//
// DERIVED, SO NOT HASHED. A Build replaces everything, there is no incremental state to get wrong, and
// what is built is a function of the entries. A game that derives its entries from hashed state (every
// tick) needs no StateHash contributor.
//
// DETERMINISTIC. Every answer is ordered by a total order over its own fields, never by insertion order,
// cell order or a container's; the arithmetic is + - * / sqrt floor in double on float inputs.
//
// PLANAR. Distances, shapes and rays are measured on the grid's plane (NavBounds::Plane: XZ, the 3D lane,
// or XY, the 2D lane, where the second cell axis runs DOWN as NavBounds' does). The third coordinate is
// kept in the entry and ignored.
//
// NOTHING IS OUTSIDE. An entry beyond the bounds is filed in the nearest edge cell, and a query's cell
// range is clamped the same way, so none is ever missed. The bounds decide the cost, never the answer.
class SpatialGrid {
public:
    // NavGrid's cap. The cell table is four bytes a cell and Build walks it.
    static constexpr size_t kMaxCells = 1u << 20;

    // Every mask bit, which is CollisionLayer::kAll and QueryFilter's default (SpatialIndex.cpp holds
    // the two equal with a static_assert).
    static constexpr uint32_t kAllMasks = 0xFFFFFFFFu;

    // Where the grid sits. bounds.origin is the OUTER CORNER of cell (0, 0), as NavBounds says, so a
    // NavGrid's bounds can be handed to both.
    struct Config {
        NavBounds bounds;
        uint32_t width{0};
        uint32_t height{0};
    };

    struct Entry {
        // The stable identity the answers are ordered by (an EntityIds::Id, or anything the caller
        // chooses). 0 means nothing special.
        uint64_t id{0};
        glm::vec3 position{0.0f};
        float radius{0.0f};
        uint32_t mask{kAllMasks};
        // Handed back with every answer and never read otherwise (the adapter puts the entity here).
        uint32_t handle{0};
    };

    // No handle: the value that ignores nobody.
    static constexpr uint32_t kNoHandle = 0xFFFFFFFFu;

    // What a query is allowed to see: QueryFilter's layerMask, ignore and hitFromInside.
    struct Filter {
        // An entry is seen when (layerMask & entry.mask) != 0.
        uint32_t layerMask{kAllMasks};

        // Entries with this id are never seen. 0 ignores nobody, so an entry with id 0 is never ignored.
        uint64_t ignore{0};

        // Entries with this handle are never seen; kNoHandle ignores nobody.
        uint32_t ignoreHandle{kNoHandle};

        // Rays only: true (the default) reports a disc that holds the origin at distance 0, false skips it.
        bool hitFromInside{true};
    };

    // An answer to OverlapSphere, OverlapBox and NearestN.
    struct Found {
        uint64_t id{0};
        uint32_t handle{0};
        // Planar, between the query's centre and the entry's centre, squared.
        double distanceSquared{0.0};
    };

    // An answer to RaycastAll.
    struct Hit {
        uint64_t id{0};
        uint32_t handle{0};
        // Along the planar ray to the first touch of the disc; 0 when the ray starts inside it.
        double distance{0.0};
        bool startsInside{false};
        // The entry's position as it was built, for a caller that wants a normal.
        glm::vec3 centre{0.0f};
    };

    // What a query did: added to, never reset.
    struct Stats {
        uint32_t cellsVisited{0};
        uint32_t candidatesTested{0};
    };

    struct BuildReport {
        size_t inserted{0};
        // A non-finite position, or a radius that is negative or not finite.
        size_t refused{0};
    };

    // Sets the placement and size and drops every entry. False, leaving the grid as it was, for a zero
    // side, more than kMaxCells cells, a non-finite origin, or a cell size that is not finite and positive.
    bool Configure(const Config& config);

    // Replaces the contents with `entries`. A grid that is not configured takes nothing (everything is
    // counted as refused).
    BuildReport Build(const std::vector<Entry>& entries);

    const Config& Configuration() const { return m_config; }
    size_t Size() const { return m_entries.size(); }

    // What was built, in CELL order: not the order it was given, and nothing may depend on it. For a caller that walks every
    // entry and orders its own answer (core/SelectionPick: a pick is a 3D ray or a projection, which the planar queries are not).
    const std::vector<Entry>& Entries() const { return m_entries; }

    // ---- Queries. All are const and touch no member, so threads may share one built grid. -----------
    //
    // Each APPENDS to `out` (and sorts only what it appended), as PhysicsSystem's queries do.

    // Every entry whose disc touches the disc of `radius` about `centre`, ascending by (id, handle).
    // A radius of 0, a negative or NaN one finds nothing; +infinity everything. (S3's OverlapSphere.)
    void OverlapSphere(const glm::vec3& centre, float radius, const Filter& filter,
                       std::vector<Found>& out, Stats* stats = nullptr) const;

    // Every entry whose disc touches the axis-aligned rectangle of `halfExtent` (its planar parts) about
    // `centre`, ascending by (id, handle). A negative or NaN half extent finds nothing.
    void OverlapBox(const glm::vec3& centre, const glm::vec3& halfExtent, const Filter& filter,
                    std::vector<Found>& out, Stats* stats = nullptr) const;

    // The first `k` of OverlapSphere(centre, maxRadius) by (distanceSquared, id, handle).
    void NearestN(const glm::vec3& centre, size_t k, float maxRadius, const Filter& filter,
                  std::vector<Found>& out, Stats* stats = nullptr) const;

    // Every entry whose disc the planar ray meets within `maxDistance` (+infinity is unbounded), by
    // (distance, id, handle), cut to the nearest `maxHits` when that is not 0. A zero planar direction, a
    // non-finite origin or direction and a non-positive or NaN range find nothing.
    void RaycastAll(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, const Filter& filter,
                    std::vector<Hit>& out, size_t maxHits = 0, Stats* stats = nullptr) const;

    // The grid cells the segment from `from` to `to` passes through, in order from `from`, clipped to the
    // grid. A crossing through a corner takes both side cells (the side of the first cell axis first) and
    // then the diagonal one, as NavGrid::LineOfSight does; a crossing within the float rounding of the two
    // points of a corner counts as through it (two cell middles of a grid whose cell size is 0.1 are not
    // exactly on the lattice), so at large coordinates a near miss takes the side cells too. A segment along
    // a grid line is in the cells on the far side of it (floor). Replaces `out`.
    void CellWalk(const glm::vec3& from, const glm::vec3& to, std::vector<NavGrid::Cell>& out) const;

private:
    // Planar coordinates relative to the origin, in cell-axis order.
    struct Planar {
        double u{0.0};
        double v{0.0};
    };
    Planar planar(const glm::vec3& world) const;
    uint32_t column(double u) const;
    uint32_t row(double v) const;
    bool configured() const { return m_config.width != 0; }

    // Calls visit(entry) for every entry filed in the cells that the planar rectangle [minU, maxU] x
    // [minV, maxV] reaches (clamped to the occupied cells), in row-major order.
    template <typename Visit>
    void visitRectangle(double minU, double maxU, double minV, double maxV, Stats* stats, Visit&& visit) const;

    void gatherDisc(const Planar& centre, double radius, const Filter& filter, std::vector<Found>& out,
                    Stats* stats) const;

    // How far from `from` the farthest corner of the entries' bounds is, widened by the largest radius: a
    // distance past which no entry can be met.
    double reachFrom(const Planar& from) const;

    Config m_config;
    std::vector<Entry> m_entries;       // grouped by cell
    std::vector<uint32_t> m_cellStart;  // width * height + 1
    std::vector<Entry> m_staging;       // Build's scratch, kept for its capacity

    // Over the entries, for the queries' ranges.
    double m_maxRadius{0.0};
    double m_minU{0.0}, m_maxU{0.0}, m_minV{0.0}, m_maxV{0.0};
    uint32_t m_firstColumn{0}, m_lastColumn{0}, m_firstRow{0}, m_lastRow{0};
};

} // namespace Supersonic

#pragma once

// A uniform grid over axis-aligned boxes (HS2): which of a set of boxes can a query box or a ray meet, without looking at every one. Pure: no registry, no
// EnTT, no engine state.
//
// The grid lies on the two axes along which the boxes spread widest, so a world on XZ, a side view on XY and a corridor along Z each get one without being told.
// A box in more than kMaxCellsPerItem cells, or far outside the body of the world, is kept in a list that every query looks through. A box that is not a box (a
// number that is not finite, or a corner past its opposite) and a box marked `always` is a candidate of every query.
//
// The answers are those of the two predicates below and nothing else: the indices (into what Build was given), ascending and once each, of the `always` items
// and of the items whose box the predicate accepts. The grid only decides which items the predicate is asked about, so a brute force over the items holds it to
// equality (tests/test_queryindex.cpp).

#include <cstddef>
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

namespace Supersonic {

class BoundsGrid {
public:
    struct Item {
        glm::vec3 lo{0.0f};
        glm::vec3 hi{0.0f};
        bool always{false};   // a candidate of every query
    };

    // What the last query looked at, for a test that the grid does prune.
    struct Stats {
        std::size_t cellsVisited{0};
        std::size_t itemsTested{0};
    };

    static constexpr int kMaxCellsPerSide = 256;
    static constexpr int kMaxCellsPerItem = 64;

    // Closed boxes overlap: a touch counts. A NaN anywhere in the comparison is no overlap.
    static bool Overlaps(const glm::vec3& itemLo, const glm::vec3& itemHi, const glm::vec3& lo, const glm::vec3& hi);
    // Whether the ray from `origin` along the unit `direction` is in the box somewhere in [0, length] (the slab test the physics queries reject on: a direction
    // component under 1e-8 is parallel, and a NaN rejects nothing).
    static bool RayEnters(const glm::vec3& lo, const glm::vec3& hi, const glm::vec3& origin, const glm::vec3& direction, float length);

    void Build(std::vector<Item> items);

    // Appends nothing to what `out` holds: it is cleared first.
    void Overlapping(const glm::vec3& lo, const glm::vec3& hi, std::vector<uint32_t>& out, Stats* stats = nullptr) const;
    void AlongRay(const glm::vec3& origin, const glm::vec3& direction, float length, std::vector<uint32_t>& out, Stats* stats = nullptr) const;

    std::size_t Count() const { return m_items.size(); }
    // The items every query looks through: the large and the far ones.
    std::size_t LargeCount() const { return m_large.size(); }
    int AxisU() const { return m_axisU; }
    int AxisV() const { return m_axisV; }
    int CellsU() const { return m_cellsU; }
    int CellsV() const { return m_cellsV; }

private:
    int CellU(double x) const;
    int CellV(double x) const;

    std::vector<Item> m_items;
    std::vector<uint32_t> m_always;
    std::vector<uint32_t> m_large;
    // Cell (u, v) holds m_cellItems[m_cellStart[v * m_cellsU + u] .. m_cellStart[v * m_cellsU + u + 1]).
    std::vector<uint32_t> m_cellStart;
    std::vector<uint32_t> m_cellItems;
    int m_axisU{0};
    int m_axisV{2};
    int m_cellsU{0};
    int m_cellsV{0};
    double m_originU{0.0};
    double m_originV{0.0};
    double m_cell{1.0};
    double m_magnitude{0.0};   // the largest absolute coordinate the cells hold, which the ray walk's margin scales with
};

} // namespace Supersonic

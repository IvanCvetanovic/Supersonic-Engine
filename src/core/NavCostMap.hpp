#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace Supersonic {

// A cell of a navigation grid: x to the right, y the row (NavBounds says where that is in the world).
struct NavCell {
    uint32_t x{0};
    uint32_t y{0};

    bool operator==(const NavCell& other) const { return x == other.x && y == other.y; }
};

// A block of cells, what a building covers: (x, y) is the corner with the smallest column and row, and both sides are cells (HS4).
struct NavFootprint {
    uint32_t x{0};
    uint32_t y{0};
    uint32_t width{1};
    uint32_t height{1};

    bool operator==(const NavFootprint& other) const {
        return x == other.x && y == other.y && width == other.width && height == other.height;
    }
};

// The costs of a navigation grid, and nothing that was searched over them.
//
// WHY APART FROM THE SEARCH (HS3). A field is an answer to one question ("which way to these goals") about one set of costs, and a
// game with a dozen move orders asks a dozen questions about ONE map. With the costs inside the field, as NavGrid had them, that was
// a dozen copies of the map and every one of them to be written when a wall went up. NavGrid still holds one of each and is what a
// game with one question uses.
//
// The units are NavGrid's: a cost is what is paid to LEAVE a cell, ten per straight step and fourteen per diagonal, and zero is a
// wall (NavGrid.hpp says why). Integers, so a search over it reproduces on every machine.
class NavCostMap {
public:
    using Cost = uint16_t;

    static constexpr Cost kBlocked = 0;
    static constexpr Cost kNormal = 1;
    static constexpr uint32_t kStraightStep = 10;
    static constexpr uint32_t kDiagonalStep = 14;
    static constexpr uint32_t kUnreachable = 0xFFFFFFFFu;
    static constexpr uint32_t kMaxDistance = kUnreachable - 1;
    static constexpr size_t kMaxCells = 1u << 20;

    // Sizes the map and sets every cell to ordinary ground. Refuses a map past kMaxCells or with a zero side, leaving it as it was.
    bool Resize(uint32_t width, uint32_t height);

    uint32_t Width() const { return m_width; }
    uint32_t Height() const { return m_height; }
    size_t CellCount() const { return static_cast<size_t>(m_width) * m_height; }
    bool Contains(uint32_t x, uint32_t y) const { return x < m_width && y < m_height; }

    // Blocked for anything outside the map.
    Cost CostAt(uint32_t x, uint32_t y) const;
    bool Blocked(uint32_t x, uint32_t y) const { return CostAt(x, y) == kBlocked; }

    // False for a cell outside the map.
    bool SetCost(uint32_t x, uint32_t y, Cost cost);
    void Fill(Cost cost);

    // Row-major, y first: the cell (x, y) is at y * Width() + x. What a search reads.
    const std::vector<Cost>& Costs() const { return m_costs; }

    // Counts changes: a Resize that was accepted, and a write that changed a value (writing the value already there is not one).
    uint64_t Version() const { return m_version; }

    // A 64-bit number for the costs: the sum over the cells of a mix of (where, what), kept up to date as cells are written, so
    // that asking costs nothing. Two maps of one size with equal costs have equal digests however they got there; a difference of
    // one cell changes it (a collision is one in 2^64).
    uint64_t Digest() const { return m_digest; }

    // Same width, height and costs (by the digest). What a flow field's freshness is judged by.
    bool SameContent(const NavCostMap& other) const {
        return m_width == other.m_width && m_height == other.m_height && m_digest == other.m_digest;
    }

    // For StateHash: size, costs (the digest) and the version, which a game may have read.
    uint64_t Hash() const;

private:
    uint32_t m_width{0};
    uint32_t m_height{0};
    std::vector<Cost> m_costs;
    uint64_t m_version{0};
    uint64_t m_digest{0};
};

} // namespace Supersonic

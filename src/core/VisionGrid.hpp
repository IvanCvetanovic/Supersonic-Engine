#pragma once

// VISION ON A GRID (HS12): which cells each team sees, in whole numbers. Pure: no registry and no Vulkan, so a suite or a tool drives it. A game that wants fog only as a
// picture can use this alone; VisionSystem.hpp is what ties it to entities and makes it part of the simulation. Cells are in the grid's own coordinates (x the column,
// y the row); where they are in the world is NavBounds, which the store in VisionSystem.hpp holds.
//
// HEIGHTS are whole millimetres. `ground` is the height of the land at a cell's middle; `solid` is how far what STANDS in the cell rises above it (a wall, a building).
// `eyeMm` is how high a watcher's eyes are above the ground of its own cell.
//
// LINE OF SIGHT from a source cell to a target cell. The eye is ground(source) + eyeMm. The aim is the target's top (its ground plus its solid) plus the same eyeMm, so a
// watcher sees a cell when a watcher of its own height standing on it could see back. Both tests are exact integers, and something hides only when it rises STRICTLY above
// the sight line:
//   * the GROUND is sampled where the line crosses each column (or row, along the longer axis), interpolated between the two cells it passes between, so a plane slope
//     never hides itself;
//   * every SOLID cell the segment touches (a corner touches all four, as NavGrid::LineOfSight) is measured at the line's height nearest its middle.
// The cells of the watcher's own footprint are plain ground to it, so a building looks out of itself.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Supersonic {

// Inclusive cells; empty when a minimum is over its maximum, which the default is.
struct VisionRect {
    int32_t minX{1}, minY{1}, maxX{0}, maxY{0};
    bool Empty() const { return minX > maxX || minY > maxY; }
    bool Contains(int32_t x, int32_t y) const { return x >= minX && x <= maxX && y >= minY && y <= maxY; }
};

class VisionGrid {
public:
    static constexpr uint32_t kMaxRadius = 64;              // cells
    static constexpr uint32_t kMaxTeams = 32;
    static constexpr uint32_t kMaxCells = 1u << 20;         // NavCostMap::kMaxCells
    static constexpr int32_t kMaxSightCells = 2048;         // LineOfSight answers false for a target further than this along an axis
    static constexpr int32_t kMaxHeightMm = 100'000'000;    // 100 km, either way

    using Rect = VisionRect;

    // Every height and counter zero, nothing explored. False, leaving the grid empty, when a side is 0, the area is over kMaxCells, or teams is 0 or over kMaxTeams.
    bool Reset(uint32_t width, uint32_t height, uint32_t teams);
    uint32_t Width() const { return m_width; }
    uint32_t Height() const { return m_height; }
    uint32_t Teams() const { return m_teams; }
    size_t CellCount() const { return static_cast<size_t>(m_width) * m_height; }
    bool Contains(int32_t x, int32_t y) const {
        return x >= 0 && y >= 0 && static_cast<uint32_t>(x) < m_width && static_cast<uint32_t>(y) < m_height;
    }

    // Clamped to +-kMaxHeightMm (solid to 0..kMaxHeightMm). A cell off the grid is ignored, and reads as 0.
    void SetGround(int32_t x, int32_t y, int32_t mm);
    void SetSolid(int32_t x, int32_t y, int32_t mm);
    int32_t GroundAt(int32_t x, int32_t y) const;
    int32_t SolidAt(int32_t x, int32_t y) const;

    // True when the two are the same cell. False for a cell off the grid or a target more than kMaxSightCells away.
    bool LineOfSight(int32_t fromX, int32_t fromY, int32_t toX, int32_t toY, int32_t eyeMm, const Rect& own = Rect{}) const;

    // THE DISC of a radius: every offset with dx*dx + dy*dy <= r*r + r, in row order (dy, then dx). A radius over kMaxRadius is kMaxRadius.
    static int32_t DiscHalfWidth(uint32_t radius, int32_t dy);
    static uint32_t DiscSize(uint32_t radius);

    // What a watcher at (x, y) with these eyes sees in its disc: bit i of `bits` for the i-th offset of the disc. Its own cell is always seen; a cell off the grid never is.
    void Look(int32_t x, int32_t y, uint32_t radius, int32_t eyeMm, const Rect& own, std::vector<uint64_t>& bits) const;

    // Counts what a Look saw into a team's counters (and marks it explored), or takes it back. Remove must be handed the same x, y, radius and bits as its Add.
    // A team the grid does not have is ignored.
    void Add(uint32_t team, int32_t x, int32_t y, uint32_t radius, const std::vector<uint64_t>& bits);
    void Remove(uint32_t team, int32_t x, int32_t y, uint32_t radius, const std::vector<uint64_t>& bits);

    uint32_t Count(uint32_t team, int32_t x, int32_t y) const;
    bool Visible(uint32_t team, int32_t x, int32_t y) const { return Count(team, x, y) > 0; }
    bool Explored(uint32_t team, int32_t x, int32_t y) const;
    void SetExplored(uint32_t team, int32_t x, int32_t y);

    // Digests of the layers, kept as they change, so reading one costs nothing: equal layers give equal values.
    uint64_t GroundDigest() const { return m_groundDigest; }
    uint64_t SolidDigest() const { return m_solidDigest; }
    uint64_t ExploredDigest(uint32_t team) const { return team < m_exploredDigest.size() ? m_exploredDigest[team] : 0; }

    // The ground, the solid layer and the explored bits, for a checkpoint (the counters are rebuilt by adding again). Read refuses bytes of another size or that run short,
    // leaving the grid as it was.
    void Write(std::string& out) const;
    bool Read(const std::string& bytes, size_t& at);

private:
    size_t index(int32_t x, int32_t y) const { return static_cast<size_t>(y) * m_width + static_cast<size_t>(x); }
    void change(uint32_t team, int32_t x, int32_t y, uint32_t radius, const std::vector<uint64_t>& bits, int delta);

    uint32_t m_width{0};
    uint32_t m_height{0};
    uint32_t m_teams{0};
    std::vector<int32_t> m_ground;
    std::vector<int32_t> m_solid;
    std::vector<uint16_t> m_counts;                 // team by team
    std::vector<uint64_t> m_explored;               // team by team, a bit a cell
    size_t m_exploredWords{0};                      // words a team
    int64_t m_solidCells{0};                        // cells with something standing in them
    uint64_t m_groundDigest{0};
    uint64_t m_solidDigest{0};
    std::vector<uint64_t> m_exploredDigest;
};

} // namespace Supersonic

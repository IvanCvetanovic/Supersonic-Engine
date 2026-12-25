#include "core/NavClearance.hpp"

#include <algorithm>

namespace Supersonic {

std::vector<uint32_t> NavWallDistances(const NavCostMap& map) {
    const int64_t width = map.Width();
    const int64_t height = map.Height();
    // Larger than any distance on a map at the cap (a cell is never more than half a million steps from the edge).
    constexpr uint32_t kFar = 0x7FFFFFFFu;
    std::vector<uint32_t> distances(map.CellCount(), kFar);

    // The outside of the map is wall: a neighbour past the edge reads zero.
    const auto at = [&](int64_t x, int64_t y) -> uint32_t {
        if (x < 0 || y < 0 || x >= width || y >= height) return 0;
        return distances[static_cast<size_t>(y * width + x)];
    };
    const auto relax = [&](uint32_t& best, int64_t x, int64_t y, uint32_t step) { best = std::min(best, at(x, y) + step); };

    // TWO PASSES ARE EXACT for the ten-and-fourteen distance: every shortest walk to the nearest wall is a run of straight and
    // diagonal steps that can be taken in either order, so one raster pass finds it from the four neighbours already visited and
    // the reverse pass from the other four.
    for (int64_t y = 0; y < height; ++y) {
        for (int64_t x = 0; x < width; ++x) {
            uint32_t& cell = distances[static_cast<size_t>(y * width + x)];
            if (map.Costs()[static_cast<size_t>(y * width + x)] == NavCostMap::kBlocked) {
                cell = 0;
                continue;
            }
            relax(cell, x - 1, y, NavCostMap::kStraightStep);
            relax(cell, x, y - 1, NavCostMap::kStraightStep);
            relax(cell, x - 1, y - 1, NavCostMap::kDiagonalStep);
            relax(cell, x + 1, y - 1, NavCostMap::kDiagonalStep);
        }
    }
    for (int64_t y = height - 1; y >= 0; --y) {
        for (int64_t x = width - 1; x >= 0; --x) {
            uint32_t& cell = distances[static_cast<size_t>(y * width + x)];
            relax(cell, x + 1, y, NavCostMap::kStraightStep);
            relax(cell, x, y + 1, NavCostMap::kStraightStep);
            relax(cell, x + 1, y + 1, NavCostMap::kDiagonalStep);
            relax(cell, x - 1, y + 1, NavCostMap::kDiagonalStep);
        }
    }
    return distances;
}

const NavCostMap& NavClearance::Map(const NavCostMap& base, uint32_t radius) {
    if (radius == 0) return base;

    if (m_transforms == 0 || base.Width() != m_width || base.Height() != m_height || base.Digest() != m_digest) {
        m_distances = NavWallDistances(base);
        m_width = base.Width();
        m_height = base.Height();
        m_digest = base.Digest();
        ++m_transforms;
    }

    Eroded& eroded = m_maps[radius];
    if (eroded.transform != m_transforms) {
        // A map of the same size keeps its storage and takes only the cells that differ; an unsized base has no class map.
        if (base.CellCount() == 0) {
            eroded.map = NavCostMap{};
        } else if (eroded.map.Width() != base.Width() || eroded.map.Height() != base.Height()) {
            eroded.map.Resize(base.Width(), base.Height());
        }
        const uint64_t needed = NavClearanceNeeded(radius);
        for (uint32_t y = 0; y < base.Height(); ++y) {
            for (uint32_t x = 0; x < base.Width(); ++x) {
                const size_t index = static_cast<size_t>(y) * base.Width() + x;
                const bool fits = m_distances[index] > needed;
                eroded.map.SetCost(x, y, fits ? base.Costs()[index] : NavCostMap::kBlocked);
            }
        }
        eroded.transform = m_transforms;
        ++m_erosions;
    }
    return eroded.map;
}

void NavClearance::Clear() {
    m_distances.clear();
    m_maps.clear();
    m_width = 0;
    m_height = 0;
    m_digest = 0;
    m_transforms = 0;
    m_erosions = 0;
}

} // namespace Supersonic

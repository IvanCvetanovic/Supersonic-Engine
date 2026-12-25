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

bool NavCanPlace(const NavCostMap& map, const NavFootprint& footprint) {
    if (footprint.width == 0 || footprint.height == 0) return false;
    if (static_cast<uint64_t>(footprint.x) + footprint.width > map.Width() ||
        static_cast<uint64_t>(footprint.y) + footprint.height > map.Height()) {
        return false;
    }
    for (uint32_t y = footprint.y; y < footprint.y + footprint.height; ++y) {
        for (uint32_t x = footprint.x; x < footprint.x + footprint.width; ++x) {
            if (map.Blocked(x, y)) return false;
        }
    }
    return true;
}

bool NavNearestFree(const NavCostMap& map, const NavCell& from, NavCell& out, uint32_t maxRing, uint64_t* looked) {
    return NavNearestFree(map, from, out, maxRing, looked, {});
}

bool NavNearestFree(const NavCostMap& map, const NavCell& from, NavCell& out, uint32_t maxRing, uint64_t* looked,
                    const std::function<bool(const NavCell&)>& accept) {
    uint64_t unwatched = 0;
    uint64_t& count = looked ? *looked : unwatched;
    count = 0;
    if (!map.Contains(from.x, from.y)) return false;
    const int64_t width = map.Width();
    const int64_t height = map.Height();
    const int64_t fromX = from.x;
    const int64_t fromY = from.y;
    // How far the map goes from `from` along each axis. No cell is farther than the larger, so a walk with no limit ends.
    const int64_t acrossMost = std::max(fromX, width - 1 - fromX);
    const int64_t downMost = std::max(fromY, height - 1 - fromY);
    const int64_t farthest = std::max(acrossMost, downMost);
    const int64_t rings = std::min(static_cast<int64_t>(maxRing), farthest);

    const auto take = [&](int64_t dx, int64_t dy) {
        ++count;
        const int64_t x = fromX + dx;
        const int64_t y = fromY + dy;
        if (x < 0 || y < 0 || x >= width || y >= height) return false;
        if (map.Blocked(static_cast<uint32_t>(x), static_cast<uint32_t>(y))) return false;
        const NavCell cell{ static_cast<uint32_t>(x), static_cast<uint32_t>(y) };
        if (accept && !accept(cell)) return false;
        out = cell;
        return true;
    };
    // The one or two cells at (-a, dy) and (a, dy), left first.
    const auto row = [&](int64_t a, int64_t dy) { return take(-a, dy) || (a != 0 && take(a, dy)); };

    if (take(0, 0)) return true;
    for (int64_t ring = 1; ring <= rings; ++ring) {
        // Within a ring, by how far off the middle of a side, then top to bottom: the four rows that hold such cells.
        // No farther off than the map goes beside a side that is still on it: past that every cell of the ring is outside, and on a
        // long thin map walking them would cost the square of its length.
        const int64_t endsMost = ring <= downMost ? std::min(ring, acrossMost) : 0;   // the top and bottom rows of the ring
        const int64_t sidesMost = ring <= acrossMost ? std::min(ring, downMost) : 0;  // its left and right columns
        for (int64_t off = 0; off <= std::max(endsMost, sidesMost); ++off) {
            if (row(off, -ring)) return true;
            if (off != ring) {
                if (row(ring, -off)) return true;
                if (off != 0 && row(ring, off)) return true;
            }
            if (row(off, ring)) return true;
        }
    }
    return false;
}

bool NavClearance::CanPlace(const NavCostMap& base, const NavFootprint& footprint, uint32_t radius) {
    return NavCanPlace(Map(base, radius), footprint);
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

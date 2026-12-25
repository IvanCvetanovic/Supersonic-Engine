#include "core/NavObstacles.hpp"

#include "core/NavGrid.hpp"

namespace Supersonic {

namespace {

bool fits(uint32_t width, uint32_t height, const NavFootprint& footprint) {
    return footprint.width != 0 && footprint.height != 0 && static_cast<uint64_t>(footprint.x) + footprint.width <= width &&
           static_cast<uint64_t>(footprint.y) + footprint.height <= height;
}

} // namespace

template <typename Grid>
bool NavObstacles::stampOn(Grid& grid, const NavFootprint& footprint, std::vector<NavCell>* changed) {
    if (changed) changed->clear();
    if (!fits(grid.Width(), grid.Height(), footprint)) return false;
    if (m_total != 0 && (grid.Width() != m_width || grid.Height() != m_height)) return false;
    m_width = grid.Width();
    m_height = grid.Height();

    for (uint32_t y = footprint.y; y < footprint.y + footprint.height; ++y) {
        for (uint32_t x = footprint.x; x < footprint.x + footprint.width; ++x) {
            const NavCostMap::Cost now = grid.CostAt(x, y);
            Covered& cell = m_cells[static_cast<uint64_t>(y) * m_width + x];
            if (cell.count == 0) cell.under = now;
            ++cell.count;
            if (now != NavCostMap::kBlocked) {
                grid.SetCost(x, y, NavCostMap::kBlocked);
                if (changed) changed->push_back(NavCell{ x, y });
            }
        }
    }
    ++m_stamps[Shape{ footprint.x, footprint.y, footprint.width, footprint.height }];
    ++m_total;
    return true;
}

template <typename Grid>
bool NavObstacles::unstampFrom(Grid& grid, const NavFootprint& footprint, std::vector<NavCell>* changed) {
    if (changed) changed->clear();
    const auto standing = m_stamps.find(Shape{ footprint.x, footprint.y, footprint.width, footprint.height });
    if (standing == m_stamps.end() || grid.Width() != m_width || grid.Height() != m_height) return false;

    for (uint32_t y = footprint.y; y < footprint.y + footprint.height; ++y) {
        for (uint32_t x = footprint.x; x < footprint.x + footprint.width; ++x) {
            const auto found = m_cells.find(static_cast<uint64_t>(y) * m_width + x);
            if (--found->second.count != 0) continue;
            const NavCostMap::Cost under = found->second.under;
            m_cells.erase(found);
            if (grid.CostAt(x, y) != under) {
                grid.SetCost(x, y, under);
                if (changed) changed->push_back(NavCell{ x, y });
            }
        }
    }
    if (--standing->second == 0) m_stamps.erase(standing);
    --m_total;
    return true;
}

bool NavObstacles::Stamp(NavGrid& grid, const NavFootprint& footprint, std::vector<NavCell>* changed) {
    return stampOn(grid, footprint, changed);
}

bool NavObstacles::Stamp(NavCostMap& map, const NavFootprint& footprint, std::vector<NavCell>* changed) {
    return stampOn(map, footprint, changed);
}

bool NavObstacles::Unstamp(NavGrid& grid, const NavFootprint& footprint, std::vector<NavCell>* changed) {
    return unstampFrom(grid, footprint, changed);
}

bool NavObstacles::Unstamp(NavCostMap& map, const NavFootprint& footprint, std::vector<NavCell>* changed) {
    return unstampFrom(map, footprint, changed);
}

uint32_t NavObstacles::CountAt(uint32_t x, uint32_t y) const {
    if (x >= m_width || y >= m_height) return 0;
    const auto found = m_cells.find(static_cast<uint64_t>(y) * m_width + x);
    return found == m_cells.end() ? 0 : found->second.count;
}

void NavObstacles::Clear() {
    m_cells.clear();
    m_stamps.clear();
    m_total = 0;
    m_width = 0;
    m_height = 0;
}

uint64_t NavObstacles::Hash() const {
    uint64_t hash = 14695981039346656037ull;
    const auto mix = [&hash](uint64_t value) {
        for (int i = 0; i < 8; ++i) {
            hash ^= (value >> (8 * i)) & 0xffu;
            hash *= 1099511628211ull;
        }
    };
    // With nothing standing the size is nothing anyone reads, so it is not folded.
    mix(m_total);
    if (m_total != 0) {
        mix(m_width);
        mix(m_height);
    }
    mix(m_stamps.size());
    for (const auto& [shape, count] : m_stamps) {
        const auto& [x, y, width, height] = shape;
        mix(x);
        mix(y);
        mix(width);
        mix(height);
        mix(count);
    }
    for (const auto& [index, cell] : m_cells) {
        mix(index);
        mix(cell.count);
        mix(cell.under);
    }
    return hash == 0 ? 1ull : hash;
}

} // namespace Supersonic

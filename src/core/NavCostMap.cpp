#include "core/NavCostMap.hpp"

namespace Supersonic {

namespace {

// SplitMix64's finaliser over (where, what): every cell's contribution is its own, and the sum over the cells is the digest.
uint64_t mixCell(size_t index, NavCostMap::Cost cost) {
    uint64_t z = ((static_cast<uint64_t>(index) << 16) | cost) + 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

} // namespace

bool NavCostMap::Resize(uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) return false;
    // A 64-bit product: on a 32-bit build a size_t one wraps past the cap (65,536 x 65,536 is zero there).
    if (static_cast<uint64_t>(width) * height > kMaxCells) return false;

    m_width = width;
    m_height = height;
    m_costs.assign(CellCount(), kNormal);
    m_digest = 0;
    for (size_t i = 0; i < m_costs.size(); ++i) m_digest += mixCell(i, kNormal);
    ++m_version;
    return true;
}

NavCostMap::Cost NavCostMap::CostAt(uint32_t x, uint32_t y) const {
    if (!Contains(x, y)) return kBlocked;
    return m_costs[static_cast<size_t>(y) * m_width + x];
}

bool NavCostMap::SetCost(uint32_t x, uint32_t y, Cost cost) {
    if (!Contains(x, y)) return false;
    const size_t index = static_cast<size_t>(y) * m_width + x;
    const Cost was = m_costs[index];
    if (was != cost) {
        m_costs[index] = cost;
        m_digest += mixCell(index, cost) - mixCell(index, was);
        ++m_version;
    }
    return true;
}

void NavCostMap::Fill(Cost cost) {
    bool changed = false;
    m_digest = 0;
    for (size_t i = 0; i < m_costs.size(); ++i) {
        changed = changed || m_costs[i] != cost;
        m_costs[i] = cost;
        m_digest += mixCell(i, cost);
    }
    if (changed) ++m_version;
}

uint64_t NavCostMap::Hash() const {
    uint64_t hash = 14695981039346656037ull;
    const auto mix = [&hash](uint64_t value) {
        for (int i = 0; i < 8; ++i) {
            hash ^= (value >> (8 * i)) & 0xffu;
            hash *= 1099511628211ull;
        }
    };
    mix(m_width);
    mix(m_height);
    mix(m_digest);
    mix(m_version);
    return hash == 0 ? 1ull : hash;
}

} // namespace Supersonic

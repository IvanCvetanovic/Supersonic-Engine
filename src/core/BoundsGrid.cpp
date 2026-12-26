#include "core/BoundsGrid.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Supersonic {

namespace {

bool isBox(const glm::vec3& lo, const glm::vec3& hi) {
    for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(lo[axis]) || !std::isfinite(hi[axis]) || lo[axis] > hi[axis]) return false;
    }
    return true;
}

// Which cell a coordinate falls in, clamped to the grid; a NaN is the first. Monotonic in x, which is what makes "the boxes overlap, so they share a cell" true.
int cellOf(double x, double origin, double cell, int count) {
    const double t = (x - origin) / cell;
    if (!(t > 0.0)) return 0;
    if (t >= static_cast<double>(count - 1)) return count - 1;
    return static_cast<int>(t);
}

// The k-th smallest and the k-th largest of `values` (which is reordered).
void trimmed(std::vector<double>& values, double& low, double& high) {
    const std::size_t k = values.size() / 64;
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(k), values.end());
    low = values[k];
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(values.size() - 1 - k), values.end());
    high = values[values.size() - 1 - k];
}

} // namespace

bool BoundsGrid::Overlaps(const glm::vec3& itemLo, const glm::vec3& itemHi, const glm::vec3& lo, const glm::vec3& hi) {
    return hi.x >= itemLo.x && itemHi.x >= lo.x && hi.y >= itemLo.y && itemHi.y >= lo.y && hi.z >= itemLo.z && itemHi.z >= lo.z;
}

bool BoundsGrid::RayEnters(const glm::vec3& lo, const glm::vec3& hi, const glm::vec3& origin, const glm::vec3& direction, float length) {
    float tEnter = 0.0f;
    float tExit = length;
    for (int axis = 0; axis < 3; ++axis) {
        if (std::fabs(direction[axis]) < 1e-8f) {
            if (origin[axis] < lo[axis] || origin[axis] > hi[axis]) return false;
            continue;
        }
        const float inverse = 1.0f / direction[axis];
        float tNear = (lo[axis] - origin[axis]) * inverse;
        float tFar = (hi[axis] - origin[axis]) * inverse;
        if (tNear > tFar) std::swap(tNear, tFar);
        if (tNear > tEnter) tEnter = tNear;
        if (tFar < tExit) tExit = tFar;
        if (tEnter > tExit) return false;
    }
    return true;
}

int BoundsGrid::CellU(double x) const { return cellOf(x, m_originU, m_cell, m_cellsU); }
int BoundsGrid::CellV(double x) const { return cellOf(x, m_originV, m_cell, m_cellsV); }

void BoundsGrid::Build(std::vector<Item> items) {
    m_items = std::move(items);
    m_always.clear();
    m_large.clear();
    m_cellStart.clear();
    m_cellItems.clear();
    m_axisU = 0;
    m_axisV = 2;
    m_cellsU = m_cellsV = 0;
    m_originU = m_originV = 0.0;
    m_cell = 1.0;
    m_magnitude = 0.0;

    std::vector<uint32_t> boxes;
    for (uint32_t i = 0; i < m_items.size(); ++i) {
        if (m_items[i].always || !isBox(m_items[i].lo, m_items[i].hi)) m_always.push_back(i);
        else boxes.push_back(i);
    }
    if (boxes.empty()) return;

    // Where the body of the world is, on each axis (the outer 64th of the centres at each end trimmed, so that one box a long way off does not stretch the grid).
    double low[3], high[3];
    std::vector<double> scratch;
    scratch.reserve(boxes.size());
    for (int axis = 0; axis < 3; ++axis) {
        scratch.clear();
        for (const uint32_t i : boxes) scratch.push_back(0.5 * (static_cast<double>(m_items[i].lo[axis]) + static_cast<double>(m_items[i].hi[axis])));
        trimmed(scratch, low[axis], high[axis]);
    }
    // The two widest; a tie keeps X before Z before Y, so a world on the ground is on X and Z.
    int order[3] = {0, 2, 1};
    std::stable_sort(order, order + 3, [&](int a, int b) { return high[a] - low[a] > high[b] - low[b]; });
    m_axisU = order[0];
    m_axisV = order[1];
    if (m_axisU > m_axisV) std::swap(m_axisU, m_axisV);

    // The usual box: the median of the larger of its two sides on the grid's axes.
    scratch.clear();
    for (const uint32_t i : boxes) {
        const Item& item = m_items[i];
        scratch.push_back(std::max(static_cast<double>(item.hi[m_axisU]) - item.lo[m_axisU], static_cast<double>(item.hi[m_axisV]) - item.lo[m_axisV]));
    }
    std::nth_element(scratch.begin(), scratch.begin() + static_cast<std::ptrdiff_t>(scratch.size() / 2), scratch.end());
    const double usual = scratch[scratch.size() / 2];

    // A box lies in the grid if it is within one body-width of the body of the world on both axes; the grid then covers exactly the boxes that do.
    const double widthU = high[m_axisU] - low[m_axisU] + usual + 1.0;
    const double widthV = high[m_axisV] - low[m_axisV] + usual + 1.0;
    double minU = std::numeric_limits<double>::max(), maxU = -std::numeric_limits<double>::max();
    double minV = minU, maxV = maxU;
    std::vector<uint32_t> inGrid;
    inGrid.reserve(boxes.size());
    for (const uint32_t i : boxes) {
        const Item& item = m_items[i];
        const bool inside = item.lo[m_axisU] >= low[m_axisU] - widthU && item.hi[m_axisU] <= high[m_axisU] + widthU &&
                            item.lo[m_axisV] >= low[m_axisV] - widthV && item.hi[m_axisV] <= high[m_axisV] + widthV;
        if (!inside) {
            m_large.push_back(i);
            continue;
        }
        inGrid.push_back(i);
        minU = std::min(minU, static_cast<double>(item.lo[m_axisU]));
        maxU = std::max(maxU, static_cast<double>(item.hi[m_axisU]));
        minV = std::min(minV, static_cast<double>(item.lo[m_axisV]));
        maxV = std::max(maxV, static_cast<double>(item.hi[m_axisV]));
    }
    if (inGrid.empty()) return;

    // A cell for about one box, never under twice the usual box, at most kMaxCellsPerSide a side.
    const double extentU = maxU - minU;
    const double extentV = maxV - minV;
    double cell = std::sqrt(extentU * extentV / static_cast<double>(inGrid.size()));
    cell = std::max({cell, 2.0 * usual, extentU / kMaxCellsPerSide, extentV / kMaxCellsPerSide, 1.0e-3});
    m_cell = cell;
    m_originU = minU;
    m_originV = minV;
    m_cellsU = std::clamp(static_cast<int>(std::ceil(extentU / cell)), 1, kMaxCellsPerSide);
    m_cellsV = std::clamp(static_cast<int>(std::ceil(extentV / cell)), 1, kMaxCellsPerSide);
    m_magnitude = std::max({std::fabs(minU), std::fabs(maxU), std::fabs(minV), std::fabs(maxV)});

    struct Range { int u0, u1, v0, v1; };
    std::vector<Range> ranges;
    std::vector<uint32_t> held;
    m_cellStart.assign(static_cast<std::size_t>(m_cellsU) * static_cast<std::size_t>(m_cellsV) + 1, 0);
    for (const uint32_t i : inGrid) {
        const Item& item = m_items[i];
        const Range r{CellU(item.lo[m_axisU]), CellU(item.hi[m_axisU]), CellV(item.lo[m_axisV]), CellV(item.hi[m_axisV])};
        if ((r.u1 - r.u0 + 1) * (r.v1 - r.v0 + 1) > kMaxCellsPerItem) {
            m_large.push_back(i);
            continue;
        }
        held.push_back(i);
        ranges.push_back(r);
        for (int v = r.v0; v <= r.v1; ++v) {
            for (int u = r.u0; u <= r.u1; ++u) ++m_cellStart[static_cast<std::size_t>(v * m_cellsU + u) + 1];
        }
    }
    for (std::size_t c = 1; c < m_cellStart.size(); ++c) m_cellStart[c] += m_cellStart[c - 1];
    m_cellItems.resize(m_cellStart.back());
    std::vector<uint32_t> fill(m_cellStart.begin(), m_cellStart.end() - 1);
    for (std::size_t k = 0; k < held.size(); ++k) {
        const Range& r = ranges[k];
        for (int v = r.v0; v <= r.v1; ++v) {
            for (int u = r.u0; u <= r.u1; ++u) m_cellItems[fill[static_cast<std::size_t>(v * m_cellsU + u)]++] = held[k];
        }
    }
}

void BoundsGrid::Overlapping(const glm::vec3& lo, const glm::vec3& hi, std::vector<uint32_t>& out, Stats* stats) const {
    out.assign(m_always.begin(), m_always.end());
    Stats counted;
    const auto test = [&](uint32_t i) {
        ++counted.itemsTested;
        if (Overlaps(m_items[i].lo, m_items[i].hi, lo, hi)) out.push_back(i);
    };
    for (const uint32_t i : m_large) test(i);
    if (m_cellsU > 0) {
        // Either order of the two corners, so that an inverted query is asked of the same cells the predicate can accept.
        const int a = CellU(lo[m_axisU]), b = CellU(hi[m_axisU]);
        const int c = CellV(lo[m_axisV]), d = CellV(hi[m_axisV]);
        for (int v = std::min(c, d); v <= std::max(c, d); ++v) {
            for (int u = std::min(a, b); u <= std::max(a, b); ++u) {
                ++counted.cellsVisited;
                const std::size_t cell = static_cast<std::size_t>(v * m_cellsU + u);
                for (uint32_t k = m_cellStart[cell]; k < m_cellStart[cell + 1]; ++k) test(m_cellItems[k]);
            }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    if (stats) *stats = counted;
}

void BoundsGrid::AlongRay(const glm::vec3& origin, const glm::vec3& direction, float length, std::vector<uint32_t>& out, Stats* stats) const {
    out.assign(m_always.begin(), m_always.end());
    Stats counted;
    const auto test = [&](uint32_t i) {
        ++counted.itemsTested;
        if (RayEnters(m_items[i].lo, m_items[i].hi, origin, direction, length)) out.push_back(i);
    };
    for (const uint32_t i : m_large) test(i);

    bool numbers = length == length;
    for (int axis = 0; axis < 3; ++axis) numbers = numbers && std::isfinite(origin[axis]) && std::isfinite(direction[axis]);
    if (m_cellsU > 0 && !numbers) {
        // Nothing to walk by: every item the cells hold is asked.
        for (const uint32_t i : m_cellItems) test(i);
    } else if (m_cellsU > 0) {
        // The predicate calls a component under 1e-8 parallel, so the walk does too.
        const double du = std::fabs(direction[m_axisU]) < 1e-8f ? 0.0 : static_cast<double>(direction[m_axisU]);
        const double dv = std::fabs(direction[m_axisV]) < 1e-8f ? 0.0 : static_cast<double>(direction[m_axisV]);
        const double ou = origin[m_axisU];
        const double ov = origin[m_axisV];
        const double range = std::max(static_cast<double>(length), 0.0);
        // The margin covers the rounding of the slab test, which is a few units in the last place of the coordinates it subtracts.
        const double pad = 1.0e-3 + 1.0e-5 * std::max({m_magnitude, std::fabs(ou), std::fabs(ov)});
        const double endU = ou + range * du;
        const int first = CellU(std::min(ou, endU) - pad);
        const int last = CellU(std::max(ou, endU) + pad);
        for (int u = first; u <= last; ++u) {
            double t0 = 0.0, t1 = range;
            if (du != 0.0) {
                double a = (m_originU + u * m_cell - pad - ou) / du;
                double b = (m_originU + (u + 1) * m_cell + pad - ou) / du;
                if (a > b) std::swap(a, b);
                t0 = std::max(t0, a);
                t1 = std::min(t1, b);
                if (t0 > t1) continue;
            }
            const double qa = ov + t0 * dv;
            const double qb = ov + t1 * dv;
            const int v0 = CellV(std::min(qa, qb) - pad);
            const int v1 = CellV(std::max(qa, qb) + pad);
            for (int v = v0; v <= v1; ++v) {
                ++counted.cellsVisited;
                const std::size_t cell = static_cast<std::size_t>(v * m_cellsU + u);
                for (uint32_t k = m_cellStart[cell]; k < m_cellStart[cell + 1]; ++k) test(m_cellItems[k]);
            }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    if (stats) *stats = counted;
}

} // namespace Supersonic

#include "core/FlowField.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

#include "core/NavNeighbours.hpp"

namespace Supersonic {

namespace {

// Bucket 0 holds keys equal to the last one taken; bucket i holds keys whose highest bit that differs from it is bit i - 1.
size_t radixBucket(uint32_t key, uint32_t last) {
    return static_cast<size_t>(32 - std::countl_zero(key ^ last));
}

} // namespace

void FlowSearch::Begin(const NavCostMap::Cost* costs, uint32_t width, uint32_t height, const std::vector<NavCell>& goals,
                       std::vector<uint32_t>& distances, std::vector<NavCell>* accepted) {
    Release();
    m_width = width;
    m_height = height;
    m_reached = 0;
    m_settled = 0;
    distances.assign(static_cast<size_t>(width) * height, NavCostMap::kUnreachable);

    for (const NavCell& goal : goals) {
        if (goal.x >= width || goal.y >= height) continue;
        const size_t index = static_cast<size_t>(goal.y) * width + goal.x;

        // A WALL IS NOT A DESTINATION. Seeding one would flood a field out of
        // a cell nothing can stand in, and every unit in the level would walk
        // confidently into it.
        if (costs[index] == NavCostMap::kBlocked) continue;
        if (distances[index] == 0) continue;   // named twice

        distances[index] = 0;
        ++m_reached;
        Push(0, static_cast<uint32_t>(index));
        if (accepted) accepted->push_back(goal);
    }
}

uint32_t FlowSearch::Step(const NavCostMap::Cost* costs, std::vector<uint32_t>& distances, uint32_t maxCells) {
    uint32_t done = 0;

    // Every reached cell that is not settled has its current entry in the queue, so while there is one there is a live
    // entry; stale ones (a cell found again by a shorter route was pushed again) are skipped and cost no budget.
    while (done < maxCells && m_settled < m_reached) {
        const Entry entry = Pop();
        const size_t index = entry.index;
        if (distances[index] != entry.key) continue;
        ++m_settled;
        ++done;

        const uint32_t x = static_cast<uint32_t>(index % m_width);
        const uint32_t y = static_cast<uint32_t>(index / m_width);

        for (const NavNeighbour& neighbour : kNavNeighbours) {
            const int64_t nx = static_cast<int64_t>(x) + neighbour.dx;
            const int64_t ny = static_cast<int64_t>(y) + neighbour.dy;
            if (nx < 0 || ny < 0 || nx >= m_width || ny >= m_height) continue;

            const size_t neighbourIndex = static_cast<size_t>(ny) * m_width + static_cast<size_t>(nx);
            const NavCostMap::Cost cost = costs[neighbourIndex];
            if (cost == NavCostMap::kBlocked) continue;

            // NO CUTTING A CORNER. A diagonal step between two walls
            // passes through the seam where they meet, which is not a gap
            // - a unit taking it walks through the join of two buildings.
            // Refused when EITHER orthogonal neighbour is blocked rather
            // than only when both are, because a unit has width and the
            // one that squeezes past a single wall's corner clips it.
            if (neighbour.dx != 0 && neighbour.dy != 0) {
                if (costs[static_cast<size_t>(y) * m_width + static_cast<size_t>(nx)] == NavCostMap::kBlocked) continue;
                if (costs[static_cast<size_t>(ny) * m_width + x] == NavCostMap::kBlocked) continue;
            }

            // Fourteen times the dearest cell is 917,490, which fits;
            // the RUNNING TOTAL is what does not. A path may cross a
            // million cells, so a distance can reach nine hundred billion
            // - and an unsigned sum that wraps produces a small number,
            // which then passes the "is this shorter" test below, gets
            // stored, and breaks the queue's rule that keys never
            // decrease. Both silently.
            //
            // Refused rather than saturated: a cell whose true distance
            // does not fit is unreachable in every sense a game cares
            // about, and clamping it to the largest representable value
            // would make a wall of a place and then route through it.
            const uint32_t stepCost = neighbour.step * cost;
            if (entry.key > NavCostMap::kMaxDistance - stepCost) continue;
            const uint32_t candidate = entry.key + stepCost;

            if (candidate >= distances[neighbourIndex]) continue;

            if (distances[neighbourIndex] == NavCostMap::kUnreachable) ++m_reached;
            distances[neighbourIndex] = candidate;
            Push(candidate, static_cast<uint32_t>(neighbourIndex));
        }
    }

    return done;
}

void FlowSearch::Release() {
    for (std::vector<Entry>& bucket : m_buckets) std::vector<Entry>().swap(bucket);
    m_last = 0;
    m_head = 0;
    m_queued = 0;
}

void FlowSearch::Push(uint32_t key, uint32_t index) {
    m_buckets[radixBucket(key, m_last)].push_back(Entry{ key, index });
    ++m_queued;
}

FlowSearch::Entry FlowSearch::Pop() {
    if (m_head == m_buckets[0].size()) {
        m_buckets[0].clear();
        m_head = 0;
        size_t lowest = 1;
        while (m_buckets[lowest].empty()) ++lowest;

        uint32_t smallest = m_buckets[lowest].front().key;
        for (const Entry& entry : m_buckets[lowest]) smallest = std::min(smallest, entry.key);
        m_last = smallest;

        // Spread in order into the buckets below, so equal keys keep the order they were pushed in. Every one of them
        // lands lower than it was, since they share the bit that set this bucket with the new key.
        for (const Entry& entry : m_buckets[lowest]) m_buckets[radixBucket(entry.key, m_last)].push_back(entry);
        m_buckets[lowest].clear();
    }
    --m_queued;
    return m_buckets[0][m_head++];
}

void FlowField::Begin(std::shared_ptr<const NavCostMap> costs, std::vector<NavCell> goals) {
    m_costs = std::move(costs);
    m_goals = std::move(goals);
    m_complete = false;
    if (m_costs) {
        m_search.Begin(m_costs->Costs().data(), m_costs->Width(), m_costs->Height(), m_goals, m_distances);
    } else {
        m_search.Begin(nullptr, 0, 0, {}, m_distances);
    }
}

uint32_t FlowField::Step(uint32_t maxCells) {
    if (m_complete) return 0;
    const NavCostMap::Cost* costs = m_costs ? m_costs->Costs().data() : nullptr;
    const uint32_t done = m_search.Step(costs, m_distances, maxCells);
    if (m_search.Done()) {
        m_complete = true;
        m_search.Release();
    }
    return done;
}

uint32_t FlowField::DistanceAt(uint32_t x, uint32_t y) const {
    if (!m_complete || x >= Width() || y >= Height()) return NavCostMap::kUnreachable;
    return m_distances[static_cast<size_t>(y) * Width() + x];
}

glm::ivec2 FlowField::FlowAt(uint32_t x, uint32_t y) const {
    if (!m_complete || !m_costs) return glm::ivec2(0, 0);
    return FlowStepAt(m_costs->Costs().data(), m_distances.data(), Width(), Height(), x, y);
}

glm::ivec2 FlowStepAt(const NavCostMap::Cost* costs, const uint32_t* distances, uint32_t width, uint32_t height, uint32_t x,
                      uint32_t y) {
    if (x >= width || y >= height) return glm::ivec2(0, 0);
    const uint32_t here = distances[static_cast<size_t>(y) * width + x];
    if (here == NavCostMap::kUnreachable || here == 0) return glm::ivec2(0, 0);

    const auto blocked = [&](int64_t cx, int64_t cy) {
        if (cx < 0 || cy < 0 || cx >= width || cy >= height) return true;
        return costs[static_cast<size_t>(cy) * width + static_cast<size_t>(cx)] == NavCostMap::kBlocked;
    };

    glm::ivec2 best(0, 0);
    uint32_t bestDistance = here;

    for (const NavNeighbour& neighbour : kNavNeighbours) {
        const int64_t nx = static_cast<int64_t>(x) + neighbour.dx;
        const int64_t ny = static_cast<int64_t>(y) + neighbour.dy;
        if (blocked(nx, ny)) continue;

        // The same corner rule the search used. Without it here the field
        // would route around a corner and the flow would send a unit through
        // it - the two would be answering different questions about the same
        // grid, which is the shape of bug that only shows up as a unit
        // occasionally walking into a building.
        if (neighbour.dx != 0 && neighbour.dy != 0) {
            if (blocked(nx, y)) continue;
            if (blocked(x, ny)) continue;
        }

        const uint32_t there = distances[static_cast<size_t>(ny) * width + static_cast<size_t>(nx)];
        if (there == NavCostMap::kUnreachable) continue;

        // STRICTLY closer, so a tie leaves the earlier neighbour in place and
        // the fixed order decides. Equal-or-closer would let the last
        // neighbour win every tie, which is the diagonal - and a field of
        // diagonal steps across open ground is a unit walking a staircase to
        // a point straight ahead of it.
        if (there < bestDistance) {
            bestDistance = there;
            best = glm::ivec2(neighbour.dx, neighbour.dy);
        }
    }

    return best;
}

glm::vec2 FlowField::FlowDirection(uint32_t x, uint32_t y) const {
    if (!m_complete || !m_costs) return glm::vec2(0.0f);
    return FlowDirectionAt(m_costs->Costs().data(), m_distances.data(), Width(), Height(), x, y);
}

glm::vec2 FlowDirectionAt(const NavCostMap::Cost* costs, const uint32_t* distances, uint32_t width, uint32_t height, uint32_t x,
                          uint32_t y) {
    if (x >= width || y >= height) return glm::vec2(0.0f);
    const uint32_t here = distances[static_cast<size_t>(y) * width + x];
    if (here == NavCostMap::kUnreachable || here == 0) return glm::vec2(0.0f);

    const auto open = [&](int dx, int dy) {
        const int64_t cx = static_cast<int64_t>(x) + dx;
        const int64_t cy = static_cast<int64_t>(y) + dy;
        if (cx < 0 || cy < 0 || cx >= width || cy >= height) return false;
        return costs[static_cast<size_t>(cy) * width + static_cast<size_t>(cx)] != NavCostMap::kBlocked;
    };
    // Whether a unit at (x, y) may step there: open, reached, and for a diagonal not past a wall's corner.
    const auto enterable = [&](int dx, int dy) {
        if (!open(dx, dy)) return false;
        if (dx != 0 && dy != 0 && (!open(dx, 0) || !open(0, dy))) return false;
        return distances[static_cast<size_t>(static_cast<int64_t>(y) + dy) * width +
                         static_cast<size_t>(static_cast<int64_t>(x) + dx)] != NavCostMap::kUnreachable;
    };
    // A neighbour that cannot be entered counts as this cell, so it pulls neither way.
    const auto value = [&](int dx, int dy) -> int64_t {
        if (!enterable(dx, dy)) return here;
        return distances[static_cast<size_t>(static_cast<int64_t>(y) + dy) * width +
                         static_cast<size_t>(static_cast<int64_t>(x) + dx)];
    };

    // Positive is downhill to the right and to the next row.
    int64_t gx = (value(-1, -1) - value(1, -1)) + 2 * (value(-1, 0) - value(1, 0)) + (value(-1, 1) - value(1, 1));
    int64_t gy = (value(-1, -1) - value(-1, 1)) + 2 * (value(0, -1) - value(0, 1)) + (value(1, -1) - value(1, 1));

    // Slide along a wall, not into it.
    if (gx != 0 && !enterable(gx > 0 ? 1 : -1, 0)) gx = 0;
    if (gy != 0 && !enterable(0, gy > 0 ? 1 : -1)) gy = 0;

    // The first cell a walk from the middle enters is across the side of the longer component, or the corner when they are
    // equal. It has to be open and closer, or the angle is thrown away for the eight-way step.
    const int64_t ax = gx < 0 ? -gx : gx;
    const int64_t ay = gy < 0 ? -gy : gy;
    const int ex = ax >= ay ? (gx > 0) - (gx < 0) : 0;
    const int ey = ay >= ax ? (gy > 0) - (gy < 0) : 0;
    if ((ex == 0 && ey == 0) || !enterable(ex, ey) || value(ex, ey) >= here) {
        const glm::ivec2 step = FlowStepAt(costs, distances, width, height, x, y);
        gx = step.x;
        gy = step.y;
        if (gx == 0 && gy == 0) return glm::vec2(0.0f);
    }

    const double fx = static_cast<double>(gx);
    const double fy = static_cast<double>(gy);
    const double length = std::sqrt(fx * fx + fy * fy);
    return glm::vec2(static_cast<float>(fx / length), static_cast<float>(fy / length));
}

} // namespace Supersonic

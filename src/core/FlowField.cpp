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

int signOf(int64_t v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); }

// What FlowDirectionAt asks of the arrays, about any cell and any step from it.
struct FlowView {
    const NavCostMap::Cost* costs;
    const uint32_t* distances;
    uint32_t width;
    uint32_t height;

    uint32_t distance(int64_t x, int64_t y) const { return distances[static_cast<size_t>(y) * width + static_cast<size_t>(x)]; }

    bool open(int64_t x, int64_t y) const {
        if (x < 0 || y < 0 || x >= width || y >= height) return false;
        return costs[static_cast<size_t>(y) * width + static_cast<size_t>(x)] != NavCostMap::kBlocked;
    }

    // Whether a unit at (x, y) may step by (dx, dy): open, reached, and for a diagonal not past a wall's corner.
    bool enterable(int64_t x, int64_t y, int dx, int dy) const {
        if (!open(x + dx, y + dy)) return false;
        if (dx != 0 && dy != 0 && (!open(x + dx, y) || !open(x, y + dy))) return false;
        return distance(x + dx, y + dy) != NavCostMap::kUnreachable;
    }

    // The straight step to the closest straight neighbour that is closer than (x, y) is, in the fixed order; (0, 0) for none.
    // A cell with none and a way down has only a diagonal, which takes mud on both sides of it: with equal costs a side cell of
    // a diagonal is always closer than the cell the diagonal leaves.
    glm::ivec2 closerStraight(int64_t x, int64_t y) const {
        glm::ivec2 best(0, 0);
        uint32_t bestDistance = distance(x, y);
        for (const NavNeighbour& neighbour : kNavNeighbours) {
            if (neighbour.dx != 0 && neighbour.dy != 0) continue;
            if (!enterable(x, y, neighbour.dx, neighbour.dy)) continue;
            const uint32_t there = distance(x + neighbour.dx, y + neighbour.dy);
            if (there < bestDistance) {
                bestDistance = there;
                best = glm::ivec2(neighbour.dx, neighbour.dy);
            }
        }
        return best;
    }

    // Whether (x, y) is one of the two cells a unit at the reached cell (cx, cy) passes between on a diagonal step it has to take
    // because no straight neighbour of it is closer.
    bool besideTheOnlyWayDownOf(int64_t x, int64_t y, int64_t cx, int64_t cy) const {
        const uint32_t mine = distance(cx, cy);
        for (const NavNeighbour& neighbour : kNavNeighbours) {   // almost always the first or second look finds one
            if (neighbour.dx != 0 && neighbour.dy != 0) continue;
            const int64_t nx = cx + neighbour.dx;
            const int64_t ny = cy + neighbour.dy;
            if (open(nx, ny) && distance(nx, ny) < mine) return false;
        }
        const glm::ivec2 step = FlowStepAt(costs, distances, width, height, static_cast<uint32_t>(cx), static_cast<uint32_t>(cy));
        return (cx + step.x == x && cy == y) || (cx == x && cy + step.y == y);
    }
};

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
    const FlowView view{ costs, distances, width, height };
    const uint32_t here = view.distance(x, y);
    if (here == NavCostMap::kUnreachable || here == 0) return glm::vec2(0.0f);

    // A neighbour that cannot be entered counts as this cell, so it pulls neither way.
    const auto value = [&](int dx, int dy) -> int64_t {
        return view.enterable(x, y, dx, dy) ? view.distance(static_cast<int64_t>(x) + dx, static_cast<int64_t>(y) + dy) : here;
    };

    // Positive is downhill to the right and to the next row.
    int64_t gx = (value(-1, -1) - value(1, -1)) + 2 * (value(-1, 0) - value(1, 0)) + (value(-1, 1) - value(1, 1));
    int64_t gy = (value(-1, -1) - value(-1, 1)) + 2 * (value(0, -1) - value(0, 1)) + (value(1, -1) - value(1, 1));

    // Slide along a wall, not into it.
    if (gx != 0 && !view.enterable(x, y, signOf(gx), 0)) gx = 0;
    if (gy != 0 && !view.enterable(x, y, 0, signOf(gy))) gy = 0;

    // WHETHER A STEP TOWARD (sx, sy) LEADS DOWN FROM ANYWHERE IN THE CELL, which is what a unit that is not at the middle needs:
    // it can cross into any cell ahead (the two side ones and the diagonal one), so each must be enterable and closer than this
    // one. One thing more: a straight neighbour with no closer straight neighbour steps diagonally, past two side cells, and if
    // this cell is one of them a unit can be here having come from it; then what is ahead must be closer than THAT neighbour, or
    // the unit could be sent back to it, or past it and round, for ever.
    const auto safe = [&](int sx, int sy) {
        uint32_t farthest = 0;
        const auto ahead = [&](int dx, int dy) {
            if (!view.enterable(x, y, dx, dy)) return false;
            const uint32_t there = view.distance(static_cast<int64_t>(x) + dx, static_cast<int64_t>(y) + dy);
            farthest = std::max(farthest, there);
            return there < here;
        };
        if (sx != 0 && !ahead(sx, 0)) return false;
        if (sy != 0 && !ahead(0, sy)) return false;
        if (sx != 0 && sy != 0 && !ahead(sx, sy)) return false;
        for (const NavNeighbour& neighbour : kNavNeighbours) {
            if (neighbour.dx != 0 && neighbour.dy != 0) continue;
            const int64_t cx = static_cast<int64_t>(x) + neighbour.dx;
            const int64_t cy = static_cast<int64_t>(y) + neighbour.dy;
            if (!view.open(cx, cy) || view.distance(cx, cy) > farthest) continue;
            if (view.besideTheOnlyWayDownOf(x, y, cx, cy)) return false;
        }
        return true;
    };

    if ((gx == 0 && gy == 0) || !safe(signOf(gx), signOf(gy))) {
        // The angle is thrown away: the eight-way step if it is safe, else the closest straight neighbour. A cell with neither has
        // only a diagonal down, and its two side cells are the ones held to its distance above.
        glm::ivec2 step = FlowStepAt(costs, distances, width, height, x, y);
        if (step == glm::ivec2(0, 0)) return glm::vec2(0.0f);
        if (!safe(step.x, step.y)) {
            const glm::ivec2 straight = view.closerStraight(x, y);
            if (straight != glm::ivec2(0, 0)) step = straight;
        }
        gx = step.x;
        gy = step.y;
    }

    const double fx = static_cast<double>(gx);
    const double fy = static_cast<double>(gy);
    const double length = std::sqrt(fx * fx + fy * fy);
    return glm::vec2(static_cast<float>(fx / length), static_cast<float>(fy / length));
}

} // namespace Supersonic

#include "core/NavGrid.hpp"

#include <algorithm>
#include <map>
#include <utility>

#include "core/FlowField.hpp"
#include "core/NavNeighbours.hpp"

namespace Supersonic {

bool NavGrid::Resize(uint32_t width, uint32_t height) {
    if (!m_map.Resize(width, height)) return false;

    m_distances.assign(CellCount(), kUnreachable);
    m_goals.clear();
    m_fieldBuilt = false;
    return true;
}

NavGrid::Cost NavGrid::CostAt(uint32_t x, uint32_t y) const {
    return m_map.CostAt(x, y);
}

bool NavGrid::SetCost(uint32_t x, uint32_t y, Cost cost) {
    if (!m_map.SetCost(x, y, cost)) return false;

    // THE FIELD IS NOW STALE, and saying so is what stops it being read as
    // current. The alternative - rebuilding here - would rebuild once per
    // stamped wall while a level loaded, which is the search run a thousand
    // times to answer a question nobody had asked yet.
    m_fieldBuilt = false;
    return true;
}

void NavGrid::Fill(Cost cost) {
    m_map.Fill(cost);
    m_fieldBuilt = false;
}

uint32_t NavGrid::Build(const std::vector<Cell>& goals) {
    m_goals.clear();
    m_fieldBuilt = true;

    // The search is FlowSearch's (core/FlowField.hpp), run to the end in one go over the live costs: multi-source, the
    // same rules and the same refusals, and distances that are a function of the costs and the goals alone.
    FlowSearch search;
    search.Begin(m_map.Costs().data(), Width(), Height(), goals, m_distances, &m_goals);
    search.Step(m_map.Costs().data(), m_distances, 0xFFFFFFFFu);
    return search.Reached();
}

uint32_t NavGrid::DistanceAt(uint32_t x, uint32_t y) const {
    if (!Contains(x, y)) return kUnreachable;
    return m_distances[static_cast<size_t>(y) * Width() + x];
}

glm::ivec2 NavGrid::FlowAt(uint32_t x, uint32_t y) const {
    // Derived from the distances over the costs as they are NOW: a neighbour walled since the search is not stepped onto.
    return FlowStepAt(m_map.Costs().data(), m_distances.data(), Width(), Height(), x, y);
}

uint64_t NavGrid::Hash() const {
    uint64_t hash = 14695981039346656037ull;
    const auto mix = [&hash](const void* data, size_t bytes) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < bytes; ++i) {
            hash ^= p[i];
            hash *= 1099511628211ull;
        }
    };

    const uint32_t width = Width();
    const uint32_t height = Height();
    mix(&width, sizeof(width));
    mix(&height, sizeof(height));
    const std::vector<Cost>& costs = m_map.Costs();
    if (!costs.empty()) mix(costs.data(), costs.size() * sizeof(Cost));

    // The goals, in the order they were accepted. Two fields over one grid
    // with the goals named in a different order are the same field, but they
    // are not the same STATE: a game that stores its rally points in a
    // different order on two machines has already diverged somewhere else,
    // and an oracle that hid it would be hiding the cause.
    const auto goalCount = static_cast<uint32_t>(m_goals.size());
    mix(&goalCount, sizeof(goalCount));
    for (const Cell& goal : m_goals) {
        mix(&goal.x, sizeof(goal.x));
        mix(&goal.y, sizeof(goal.y));
    }

    // AND WHETHER THE FIELD IS CURRENT, which is not bookkeeping here. Two
    // grids with the same costs and the same goals answer FlowAt differently
    // when one of them has had a wall built since its last search: a wall
    // built and then searched routes around it, and a wall built after the
    // search does not. Without this the oracle would call those two worlds
    // identical while the units in them walked different ways.
    const unsigned char current = m_fieldBuilt ? 1u : 0u;
    mix(&current, 1);

    return hash == 0 ? 1ull : hash;
}

// ---------------------------------------------------------------------------
// One path: A*.

NavGrid::Path NavGrid::FindPath(const Cell& start, const Cell& goal) const {
    PathBuffers buffers;
    return FindPath(start, goal, buffers);
}

NavGrid::Path NavGrid::FindPath(const Cell& start, const Cell& goal, PathBuffers& buffers) const {
    Path result;

    // NOTHING TO SEARCH FOR: an end outside the grid or on a wall. Answered before a byte of scratch is touched,
    // so a refused search costs nothing and a caller's buffer is as it was.
    if (!Contains(start.x, start.y) || !Contains(goal.x, goal.y)) return result;
    if (Blocked(start.x, start.y) || Blocked(goal.x, goal.y)) return result;

    const size_t count = CellCount();
    const size_t startIndex = static_cast<size_t>(start.y) * Width() + start.x;
    const size_t goalIndex = static_cast<size_t>(goal.y) * Width() + goal.x;

    // THE SCRATCH FORGETS BY STAMPING. A cell's entries are valid for this search only if its stamp is this
    // search's number, so nothing is cleared between searches and a search over a million cells that touches a
    // thousand pays for a thousand. A buffer made for a grid of another size is rebuilt; the number wrapping
    // (four billion searches through one buffer) clears the stamps, since a stamp left from the last lap would
    // read as this search's.
    if (buffers.m_stamp.size() != count) {
        buffers.m_stamp.assign(count, 0);
        buffers.m_g.assign(count, 0);
        buffers.m_parent.assign(count, 0);
        buffers.m_search = 0;
    }
    if (++buffers.m_search == 0) {
        std::fill(buffers.m_stamp.begin(), buffers.m_stamp.end(), 0u);
        buffers.m_search = 1;
    }
    const uint32_t search = buffers.m_search;

    // THE OCTILE DISTANCE: as many diagonals as the shorter side allows, the rest straight. Exact on open ground
    // and never more than the real cost anywhere (a cell costs at least one, so no step is cheaper than its base),
    // and consistent, which is what lets a cell be expanded once, at the price it will keep.
    const auto heuristic = [goal](uint32_t x, uint32_t y) {
        const uint32_t dx = x > goal.x ? x - goal.x : goal.x - x;
        const uint32_t dy = y > goal.y ? y - goal.y : goal.y - y;
        const uint32_t shorter = dx < dy ? dx : dy;
        const uint32_t longer = dx < dy ? dy : dx;
        return kDiagonalStep * shorter + kStraightStep * (longer - shorter);
    };

    // THE OPEN LIST IS AN ORDERED MAP OF FIRST-IN FIRST-OUT BUCKETS, keyed by (f, h) and for the same reason the field
    // search's queue is first-in first-out: the order cells are expanded in is a function of the grid and the two cells, never of how
    // a heap happened to sift. Smallest f first; among equal f the cell nearer the goal (which is what makes a
    // search on open ground walk to the goal and not fan out over every route of the same length); among equal both,
    // the one pushed first. A std::priority_queue says nothing about equal elements, and on a uniform grid they are
    // the ordinary case.
    //
    // ONE ENTRY IS TAKEN AT A TIME, not a whole bucket: expanding a cell can push into a bucket that sorts BEFORE
    // the one being drained (the same f and a smaller h), and that entry is next.
    struct Entry {
        uint32_t index;
        uint32_t g;
    };
    struct Bucket {
        std::vector<Entry> entries;
        size_t head{0};
    };
    std::map<std::pair<uint64_t, uint32_t>, Bucket> open;

    const auto push = [&](uint32_t index, uint32_t g, uint32_t h) {
        open[{ static_cast<uint64_t>(g) + h, h }].entries.push_back(Entry{ index, g });
        ++result.generated;
    };

    buffers.m_stamp[startIndex] = search;
    buffers.m_g[startIndex] = 0;
    buffers.m_parent[startIndex] = static_cast<uint32_t>(startIndex);
    push(static_cast<uint32_t>(startIndex), 0, heuristic(start.x, start.y));

    while (!open.empty()) {
        const auto top = open.begin();
        Bucket& bucket = top->second;
        const Entry entry = bucket.entries[bucket.head++];
        if (bucket.head == bucket.entries.size()) open.erase(top);

        // STALE ENTRY: the cell was found again by a cheaper route after this one was pushed. The cheaper one is
        // in the list and is expanded (or was); this one is skipped, exactly as the field search skips an entry whose
        // distance no longer agrees with the field.
        if (entry.g != buffers.m_g[entry.index]) continue;

        ++result.expanded;

        if (entry.index == goalIndex) {
            result.found = true;
            result.cost = entry.g;
            for (uint32_t at = entry.index;; at = buffers.m_parent[at]) {
                result.cells.push_back(Cell{ static_cast<uint32_t>(at % Width()), static_cast<uint32_t>(at / Width()) });
                if (at == startIndex) break;
            }
            std::reverse(result.cells.begin(), result.cells.end());
            return result;
        }

        const uint32_t x = static_cast<uint32_t>(entry.index % Width());
        const uint32_t y = static_cast<uint32_t>(entry.index / Width());
        const Cost leaving = CostAt(x, y);

        for (const NavNeighbour& neighbour : kNavNeighbours) {
            const int64_t nx = static_cast<int64_t>(x) + neighbour.dx;
            const int64_t ny = static_cast<int64_t>(y) + neighbour.dy;
            if (nx < 0 || ny < 0) continue;

            const auto ux = static_cast<uint32_t>(nx);
            const auto uy = static_cast<uint32_t>(ny);
            if (Blocked(ux, uy)) continue;   // outside the grid reads as blocked

            // THE CORNER RULE, written out again (Build has its own copy, and the two are compared on every pair of
            // the oracle grids): a diagonal is refused when EITHER of the two cells it passes between is a wall.
            if (neighbour.dx != 0 && neighbour.dy != 0) {
                if (Blocked(ux, y) || Blocked(x, uy)) continue;
            }

            // THE PRICE OF A STEP IS THE CELL IT LEAVES (see Cost). The total is checked before it is added, as
            // Build checks: a sum that wrapped would be a small number, and the search would call a long way home
            // a short one.
            const uint32_t stepCost = neighbour.step * leaving;
            if (entry.g > kMaxDistance - stepCost) continue;
            const uint32_t candidate = entry.g + stepCost;

            const size_t neighbourIndex = static_cast<size_t>(uy) * Width() + ux;
            if (buffers.m_stamp[neighbourIndex] == search && candidate >= buffers.m_g[neighbourIndex]) continue;

            buffers.m_stamp[neighbourIndex] = search;
            buffers.m_g[neighbourIndex] = candidate;
            buffers.m_parent[neighbourIndex] = entry.index;
            push(static_cast<uint32_t>(neighbourIndex), candidate, heuristic(ux, uy));
        }
    }

    return result;   // the open list ran dry: nothing the start can reach is the goal
}

// ---------------------------------------------------------------------------
// Line of sight and smoothing.

namespace {

// What walking the DIGITAL LINE between two cells costs, priced as a path is: ten or fourteen a step times the cost of
// the cell left. The line has one cell per step along the longer axis (the column, or the row when it is steeper) and,
// on the other axis, the whole number nearest the true line, a half rounded UP: for step i of n,
//     offset = (2 * i * shorter + n) / (2 * n)
// in whole-number division, which is floor(i * shorter / n + 1/2) and needs no float. Two adjacent cells are one step,
// so a path's steps add up to its cost; a line from a to b and the line from b to a are not the same cells when a
// half rounds (the rounding is up, in the direction walked), and they price what they price.
uint64_t DigitalLinePrice(const NavGrid& grid, const NavGrid::Cell& a, const NavGrid::Cell& b) {
    const int64_t dx = static_cast<int64_t>(b.x) - a.x;
    const int64_t dy = static_cast<int64_t>(b.y) - a.y;
    const int64_t across = dx < 0 ? -dx : dx;
    const int64_t down = dy < 0 ? -dy : dy;
    const int64_t steps = across > down ? across : down;
    const int64_t sx = dx < 0 ? -1 : 1;
    const int64_t sy = dy < 0 ? -1 : 1;

    uint64_t total = 0;
    int64_t x = a.x;
    int64_t y = a.y;
    for (int64_t i = 1; i <= steps; ++i) {
        const int64_t nextX = static_cast<int64_t>(a.x) + sx * ((2 * i * across + steps) / (2 * steps));
        const int64_t nextY = static_cast<int64_t>(a.y) + sy * ((2 * i * down + steps) / (2 * steps));
        const bool diagonal = nextX != x && nextY != y;
        total += static_cast<uint64_t>(diagonal ? NavGrid::kDiagonalStep : NavGrid::kStraightStep) *
                 grid.CostAt(static_cast<uint32_t>(x), static_cast<uint32_t>(y));
        x = nextX;
        y = nextY;
    }
    return total;
}

} // namespace

bool NavLineOfSight(const NavCostMap& map, const NavCell& a, const NavCell& b) {
    if (!map.Contains(a.x, a.y) || !map.Contains(b.x, b.y)) return false;
    if (map.Blocked(a.x, a.y) || map.Blocked(b.x, b.y)) return false;

    // THE CELLS THE SEGMENT TOUCHES, in whole numbers. Between the middles of two cells the line leaves the cell it is
    // in across a vertical edge after `2 * ix + 1` half-steps of the `2 * across` it makes in x, and across a
    // horizontal one after `2 * iy + 1` of the `2 * down` it makes in y; which comes first is a comparison of two
    // products, (2 ix + 1) * down against (2 iy + 1) * across, exact in 64 bits and the same on every machine. Equal is
    // the line passing through the lattice corner where four cells meet: all four are touched, so both side cells are
    // looked at as well as the one stepped into. (A line that only grazes a wall's corner is therefore refused, as the
    // corner rule refuses the diagonal step there.)
    const int64_t dx = static_cast<int64_t>(b.x) - a.x;
    const int64_t dy = static_cast<int64_t>(b.y) - a.y;
    const int64_t across = dx < 0 ? -dx : dx;
    const int64_t down = dy < 0 ? -dy : dy;
    const int64_t sx = dx < 0 ? -1 : 1;
    const int64_t sy = dy < 0 ? -1 : 1;

    int64_t x = a.x;
    int64_t y = a.y;
    int64_t ix = 0;
    int64_t iy = 0;
    while (ix < across || iy < down) {
        const int64_t viaX = (2 * ix + 1) * down;
        const int64_t viaY = (2 * iy + 1) * across;
        if (viaX == viaY) {
            if (map.Blocked(static_cast<uint32_t>(x + sx), static_cast<uint32_t>(y))) return false;
            if (map.Blocked(static_cast<uint32_t>(x), static_cast<uint32_t>(y + sy))) return false;
            x += sx;
            y += sy;
            ++ix;
            ++iy;
        } else if (viaX < viaY) {
            x += sx;
            ++ix;
        } else {
            y += sy;
            ++iy;
        }
        if (map.Blocked(static_cast<uint32_t>(x), static_cast<uint32_t>(y))) return false;
    }
    return true;
}

bool NavGrid::LineOfSight(const Cell& a, const Cell& b, uint64_t* price) const {
    if (price) *price = 0;
    if (!NavLineOfSight(m_map, a, b)) return false;
    if (price) *price = DigitalLinePrice(*this, a, b);
    return true;
}

std::vector<NavGrid::Cell> NavGrid::Smooth(const std::vector<Cell>& cells) const {
    // Two cells or fewer have nothing to drop; a list that is not made of open cells of this grid is not read.
    if (cells.size() <= 2) return cells;
    for (const Cell& cell : cells) {
        if (!Contains(cell.x, cell.y) || Blocked(cell.x, cell.y)) return cells;
    }

    // What the list costs up to each of its cells, priced as a hop is priced: for neighbours exactly the step, so for
    // a path this is its running cost, and a shortcut is compared with the route it replaces on the same ruler.
    std::vector<uint64_t> along(cells.size(), 0);
    for (size_t i = 0; i + 1 < cells.size(); ++i) {
        along[i + 1] = along[i] + DigitalLinePrice(*this, cells[i], cells[i + 1]);
    }

    // From each cell kept, the FARTHEST later cell it can see and reach for no more than the route it has. Scanned from
    // the end, so the first that qualifies is the farthest, and the choice is a function of the list and the grid. The
    // next cell of the list is always acceptable (that hop is the list's own, at its own price), which also makes the
    // scan terminate.
    std::vector<Cell> kept;
    kept.push_back(cells.front());
    size_t at = 0;
    while (at + 1 < cells.size()) {
        size_t next = at + 1;
        for (size_t j = cells.size() - 1; j > at + 1; --j) {
            uint64_t price = 0;
            if (LineOfSight(cells[at], cells[j], &price) && price <= along[j] - along[at]) {
                next = j;
                break;
            }
        }
        kept.push_back(cells[next]);
        at = next;
    }
    return kept;
}

// ---------------------------------------------------------------------------

glm::vec3 NavBounds::CellCenter(uint32_t x, uint32_t y) const {
    const float across = (static_cast<float>(x) + 0.5f) * cellSize;
    const float along = (static_cast<float>(y) + 0.5f) * cellSize;

    if (plane == Plane::XY) {
        // ROW ZERO AT THE TOP, counting DOWN, exactly as a tilemap does - the
        // 2D lane is authored that way throughout and a nav grid that
        // disagreed would be upside down against the map it navigates.
        return origin + glm::vec3(across, -along, 0.0f);
    }
    return origin + glm::vec3(across, 0.0f, along);
}

glm::vec3 NavBounds::Direction(const glm::vec2& cellDirection) const {
    // The same mapping CellCenter uses, without the origin and the scale: in the XY plane a row down is -y.
    if (plane == Plane::XY) return glm::vec3(cellDirection.x, -cellDirection.y, 0.0f);
    return glm::vec3(cellDirection.x, 0.0f, cellDirection.y);
}

std::vector<glm::vec3> NavBounds::CellCenters(const std::vector<NavGrid::Cell>& cells) const {
    std::vector<glm::vec3> centers;
    centers.reserve(cells.size());
    for (const NavGrid::Cell& cell : cells) centers.push_back(CellCenter(cell.x, cell.y));
    return centers;
}

bool NavBounds::CellAt(const glm::vec3& world, uint32_t width, uint32_t height,
                       uint32_t& outX, uint32_t& outY) const {
    if (cellSize <= 0.0f) return false;

    const glm::vec3 local = world - origin;
    const float across = local.x;
    const float along = plane == Plane::XY ? -local.y : local.z;

    // Written against the extent rather than against a floored index: floor of
    // a slightly negative number is -1, and a cast of that to unsigned is a
    // very large column that passes every bounds check there is.
    if (!(across >= 0.0f) || !(along >= 0.0f)) return false;

    const float cellX = across / cellSize;
    const float cellY = along / cellSize;
    if (cellX >= static_cast<float>(width) || cellY >= static_cast<float>(height)) return false;

    outX = static_cast<uint32_t>(cellX);
    outY = static_cast<uint32_t>(cellY);
    return true;
}

void NavBounds::WorldBounds(uint32_t width, uint32_t height, glm::vec3& outMin,
                            glm::vec3& outMax) const {
    const float w = static_cast<float>(width) * cellSize;
    const float h = static_cast<float>(height) * cellSize;

    if (plane == Plane::XY) {
        outMin = origin + glm::vec3(0.0f, -h, 0.0f);
        outMax = origin + glm::vec3(w, 0.0f, 0.0f);
        return;
    }
    outMin = origin;
    outMax = origin + glm::vec3(w, 0.0f, h);
}

} // namespace Supersonic

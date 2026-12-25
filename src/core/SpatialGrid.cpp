#include "core/SpatialGrid.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <tuple>

// Everything here is + - * / sqrt floor on doubles made from float inputs, and every answer is sorted by its own fields before it
// leaves. SupersonicCore compiles with FP contraction off, so the doubles are the same on every machine.

namespace Supersonic {

namespace {

constexpr double kInfinity = std::numeric_limits<double>::infinity();

bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// Both Found's orders are total over every field, so nothing about the input order can be seen in an answer.
bool foundById(const SpatialGrid::Found& a, const SpatialGrid::Found& b) {
    if (a.id != b.id) return a.id < b.id;
    if (a.handle != b.handle) return a.handle < b.handle;
    return a.distanceSquared < b.distanceSquared;
}

bool foundByDistance(const SpatialGrid::Found& a, const SpatialGrid::Found& b) {
    if (a.distanceSquared != b.distanceSquared) return a.distanceSquared < b.distanceSquared;
    if (a.id != b.id) return a.id < b.id;
    return a.handle < b.handle;
}

bool hitByDistance(const SpatialGrid::Hit& a, const SpatialGrid::Hit& b) {
    if (a.distance != b.distance) return a.distance < b.distance;
    if (a.id != b.id) return a.id < b.id;
    if (a.handle != b.handle) return a.handle < b.handle;
    if (a.startsInside != b.startsInside) return a.startsInside;
    return std::tie(a.centre.x, a.centre.y, a.centre.z) < std::tie(b.centre.x, b.centre.y, b.centre.z);
}

bool sees(const SpatialGrid::Filter& filter, const SpatialGrid::Entry& entry) {
    if ((filter.layerMask & entry.mask) == 0u) return false;
    if (filter.ignoreHandle != SpatialGrid::kNoHandle && entry.handle == filter.ignoreHandle) return false;
    return filter.ignore == 0u || entry.id != filter.ignore;
}

// The index of the cell `cells` wide that a coordinate measured in cells is in, clamped to the grid: monotonic, so a range of
// coordinates maps to a range of cells that holds every entry filed by the same function. A NaN is the first cell.
uint32_t cellIndex(double inCells, uint32_t cells) {
    if (!(inCells >= 1.0)) return 0u;
    if (inCells >= static_cast<double>(cells)) return cells - 1u;
    return static_cast<uint32_t>(inCells);
}

// The slack a range of cells is widened by, so that the rounding of a subtraction can never leave out a cell that holds an entry
// an exact distance test would accept. Far smaller than any cell, far larger than a double's rounding.
double slackFor(double a, double b) { return 1e-9 * (std::fabs(a) + std::fabs(b) + 1.0); }

} // namespace

bool SpatialGrid::Configure(const Config& config) {
    if (config.width == 0 || config.height == 0) return false;
    // A 64-bit product: on a 32-bit build a size_t one wraps past the cap (65,536 x 65,536 is zero there).
    if (static_cast<uint64_t>(config.width) * config.height > kMaxCells) return false;
    if (!finite(config.bounds.origin)) return false;
    if (!(config.bounds.cellSize > 0.0f) || !std::isfinite(config.bounds.cellSize)) return false;

    m_config = config;
    m_entries.clear();
    m_cellStart.assign(static_cast<size_t>(config.width) * config.height + 1, 0u);
    m_maxRadius = 0.0;
    return true;
}

SpatialGrid::Planar SpatialGrid::planar(const glm::vec3& world) const {
    const glm::vec3& origin = m_config.bounds.origin;
    Planar at;
    at.u = static_cast<double>(world.x) - static_cast<double>(origin.x);
    // NavBounds' cell axes: +z down the XZ grid, and DOWN (-y) the XY one.
    at.v = m_config.bounds.plane == NavBounds::Plane::XY ? static_cast<double>(origin.y) - static_cast<double>(world.y)
                                                         : static_cast<double>(world.z) - static_cast<double>(origin.z);
    return at;
}

uint32_t SpatialGrid::column(double u) const {
    return cellIndex(u / static_cast<double>(m_config.bounds.cellSize), m_config.width);
}

uint32_t SpatialGrid::row(double v) const {
    return cellIndex(v / static_cast<double>(m_config.bounds.cellSize), m_config.height);
}

SpatialGrid::BuildReport SpatialGrid::Build(const std::vector<Entry>& entries) {
    BuildReport report;
    m_entries.clear();
    if (!configured()) {
        report.refused = entries.size();
        return report;
    }

    m_staging.clear();
    m_staging.reserve(entries.size());
    for (const Entry& entry : entries) {
        if (!finite(entry.position) || !(entry.radius >= 0.0f) || !std::isfinite(entry.radius)) {
            ++report.refused;
            continue;
        }
        m_staging.push_back(entry);
    }
    // No sort by id: a cell's order is never visible, because every query sorts its answer by a total order of its own.

    std::fill(m_cellStart.begin(), m_cellStart.end(), 0u);
    m_maxRadius = 0.0;
    m_minU = m_minV = kInfinity;
    m_maxU = m_maxV = -kInfinity;
    m_firstColumn = m_config.width - 1u;
    m_firstRow = m_config.height - 1u;
    m_lastColumn = m_lastRow = 0u;

    const size_t width = m_config.width;
    for (const Entry& entry : m_staging) {
        const Planar at = planar(entry.position);
        const uint32_t x = column(at.u);
        const uint32_t y = row(at.v);
        ++m_cellStart[y * width + x + 1];
        m_maxRadius = std::max(m_maxRadius, static_cast<double>(entry.radius));
        m_minU = std::min(m_minU, at.u);
        m_maxU = std::max(m_maxU, at.u);
        m_minV = std::min(m_minV, at.v);
        m_maxV = std::max(m_maxV, at.v);
        m_firstColumn = std::min(m_firstColumn, x);
        m_lastColumn = std::max(m_lastColumn, x);
        m_firstRow = std::min(m_firstRow, y);
        m_lastRow = std::max(m_lastRow, y);
    }
    for (size_t cell = 1; cell < m_cellStart.size(); ++cell) m_cellStart[cell] += m_cellStart[cell - 1];

    m_entries.resize(m_staging.size());
    // Filled from the front of each cell: m_cellStart[c] walks to the start of c + 1, then is shifted back.
    for (const Entry& entry : m_staging) {
        const Planar at = planar(entry.position);
        const size_t cell = row(at.v) * width + column(at.u);
        m_entries[m_cellStart[cell]++] = entry;
    }
    for (size_t cell = m_cellStart.size() - 1; cell > 0; --cell) m_cellStart[cell] = m_cellStart[cell - 1];
    m_cellStart[0] = 0u;

    report.inserted = m_entries.size();
    return report;
}

template <typename Visit>
void SpatialGrid::visitRectangle(double minU, double maxU, double minV, double maxV, Stats* stats, Visit&& visit) const {
    if (m_entries.empty()) return;
    const uint32_t x0 = std::max(column(minU), m_firstColumn);
    const uint32_t x1 = std::min(column(maxU), m_lastColumn);
    const uint32_t y0 = std::max(row(minV), m_firstRow);
    const uint32_t y1 = std::min(row(maxV), m_lastRow);
    for (uint32_t y = y0; y <= y1; ++y) {
        for (uint32_t x = x0; x <= x1; ++x) {
            const size_t cell = static_cast<size_t>(y) * m_config.width + x;
            if (stats != nullptr) ++stats->cellsVisited;
            for (uint32_t i = m_cellStart[cell]; i < m_cellStart[cell + 1]; ++i) {
                if (stats != nullptr) ++stats->candidatesTested;
                visit(m_entries[i]);
            }
        }
    }
}

void SpatialGrid::gatherDisc(const Planar& centre, double radius, const Filter& filter, std::vector<Found>& out,
                             Stats* stats) const {
    const double reach = radius + m_maxRadius;
    const double slackU = slackFor(centre.u, reach);
    const double slackV = slackFor(centre.v, reach);
    visitRectangle(centre.u - reach - slackU, centre.u + reach + slackU, centre.v - reach - slackV, centre.v + reach + slackV, stats,
                   [&](const Entry& entry) {
                       if (!sees(filter, entry)) return;
                       const Planar at = planar(entry.position);
                       const double du = at.u - centre.u;
                       const double dv = at.v - centre.v;
                       const double d2 = du * du + dv * dv;
                       const double sum = radius + static_cast<double>(entry.radius);
                       if (d2 <= sum * sum) out.push_back(Found{entry.id, entry.handle, d2});
                   });
}

void SpatialGrid::OverlapSphere(const glm::vec3& centre, float radius, const Filter& filter, std::vector<Found>& out,
                                Stats* stats) const {
    if (!(radius > 0.0f) || !finite(centre)) return;
    const size_t first = out.size();
    gatherDisc(planar(centre), static_cast<double>(radius), filter, out, stats);
    std::sort(out.begin() + static_cast<std::ptrdiff_t>(first), out.end(), foundById);
}

void SpatialGrid::OverlapBox(const glm::vec3& centre, const glm::vec3& halfExtent, const Filter& filter, std::vector<Found>& out,
                             Stats* stats) const {
    if (!finite(centre)) return;
    const double halfU = static_cast<double>(halfExtent.x);
    const double halfV =
        static_cast<double>(m_config.bounds.plane == NavBounds::Plane::XY ? halfExtent.y : halfExtent.z);
    if (!(halfU >= 0.0) || !(halfV >= 0.0)) return;

    const Planar c = planar(centre);
    const double reachU = halfU + m_maxRadius;
    const double reachV = halfV + m_maxRadius;
    const double slackU = slackFor(c.u, reachU);
    const double slackV = slackFor(c.v, reachV);
    const size_t first = out.size();
    visitRectangle(c.u - reachU - slackU, c.u + reachU + slackU, c.v - reachV - slackV, c.v + reachV + slackV, stats,
                   [&](const Entry& entry) {
                       if (!sees(filter, entry)) return;
                       const Planar at = planar(entry.position);
                       // To the nearest point of the rectangle.
                       const double outU = std::max(std::fabs(at.u - c.u) - halfU, 0.0);
                       const double outV = std::max(std::fabs(at.v - c.v) - halfV, 0.0);
                       const double radius = static_cast<double>(entry.radius);
                       if (outU * outU + outV * outV > radius * radius) return;
                       const double du = at.u - c.u;
                       const double dv = at.v - c.v;
                       out.push_back(Found{entry.id, entry.handle, du * du + dv * dv});
                   });
    std::sort(out.begin() + static_cast<std::ptrdiff_t>(first), out.end(), foundById);
}

double SpatialGrid::reachFrom(const Planar& from) const {
    const double du = std::max(std::fabs(m_minU - from.u), std::fabs(m_maxU - from.u));
    const double dv = std::max(std::fabs(m_minV - from.v), std::fabs(m_maxV - from.v));
    return std::sqrt(du * du + dv * dv) + m_maxRadius;
}

void SpatialGrid::NearestN(const glm::vec3& centre, size_t k, float maxRadius, const Filter& filter, std::vector<Found>& out,
                           Stats* stats) const {
    if (k == 0 || !(maxRadius > 0.0f) || !finite(centre) || m_entries.empty()) return;
    const Planar c = planar(centre);
    const double limit = static_cast<double>(maxRadius);
    const double reach = reachFrom(c);
    const size_t first = out.size();

    // A disc that doubles until it holds k centres. An entry it did not gather is farther than the disc's radius (it does not even
    // touch it), so the k nearest of those inside are the k nearest of all. Once the disc is past maxRadius, or past everything,
    // it is the whole query's.
    double radius = std::min(static_cast<double>(m_config.bounds.cellSize), limit);
    for (;;) {
        const bool last = radius >= limit || radius >= reach;
        if (last) radius = limit;
        out.resize(first);
        gatherDisc(c, radius, filter, out, stats);
        if (last) break;
        const double squared = radius * radius;
        const auto begin = out.begin() + static_cast<std::ptrdiff_t>(first);
        const auto inside = std::partition(begin, out.end(), [squared](const Found& f) { return f.distanceSquared <= squared; });
        if (static_cast<size_t>(inside - begin) >= k) {
            out.erase(inside, out.end());
            break;
        }
        radius *= 2.0;
    }
    // Only the k that are kept need ordering: a disc far from a crowd can hold thousands of entries for a handful kept.
    const auto begin = out.begin() + static_cast<std::ptrdiff_t>(first);
    const size_t kept = std::min(k, out.size() - first);
    std::partial_sort(begin, begin + static_cast<std::ptrdiff_t>(kept), out.end(), foundByDistance);
    out.resize(first + kept);
}

void SpatialGrid::RaycastAll(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, const Filter& filter,
                             std::vector<Hit>& out, size_t maxHits, Stats* stats) const {
    if (!finite(origin) || !finite(direction) || !(maxDistance > 0.0f) || m_entries.empty()) return;
    const bool xy = m_config.bounds.plane == NavBounds::Plane::XY;
    double du = static_cast<double>(direction.x);
    double dv = static_cast<double>(xy ? -direction.y : direction.z);
    const double length = std::sqrt(du * du + dv * dv);
    if (!(length > 0.0)) return;
    du /= length;
    dv /= length;

    const Planar o = planar(origin);
    const double range = static_cast<double>(maxDistance);
    const double cell = static_cast<double>(m_config.bounds.cellSize);
    // Nothing is farther than reach, so the sweep stops there however long the ray is.
    const double reach = reachFrom(o);
    const double end = std::min(range, reach + slackFor(reach, 0.0));
    const double grow = m_maxRadius + slackFor(std::fabs(o.u) + std::fabs(o.v), end + m_maxRadius);

    // Column by column: the part of the segment within a radius of the column says which rows can matter there. An entry outside
    // the grid is filed in an edge cell, so the edge columns and rows reach to infinity.
    const uint32_t x0 = std::max(column(std::min(o.u, o.u + du * end) - grow), m_firstColumn);
    const uint32_t x1 = std::min(column(std::max(o.u, o.u + du * end) + grow), m_lastColumn);
    const size_t first = out.size();
    for (uint32_t x = x0; x <= x1; ++x) {
        const double low = x == 0u ? -kInfinity : static_cast<double>(x) * cell - grow;
        const double high = x == m_config.width - 1u ? kInfinity : static_cast<double>(x + 1u) * cell + grow;
        double t0 = 0.0;
        double t1 = end;
        if (du != 0.0) {
            const double a = (low - o.u) / du;
            const double b = (high - o.u) / du;
            t0 = std::max(t0, std::min(a, b));
            t1 = std::min(t1, std::max(a, b));
        } else if (o.u < low || o.u > high) {
            continue;
        }
        if (!(t0 <= t1)) continue;
        const double va = o.v + dv * t0;
        const double vb = o.v + dv * t1;
        const uint32_t y0 = std::max(row(std::min(va, vb) - grow), m_firstRow);
        const uint32_t y1 = std::min(row(std::max(va, vb) + grow), m_lastRow);
        for (uint32_t y = y0; y <= y1; ++y) {
            const size_t index = static_cast<size_t>(y) * m_config.width + x;
            if (stats != nullptr) ++stats->cellsVisited;
            for (uint32_t i = m_cellStart[index]; i < m_cellStart[index + 1]; ++i) {
                if (stats != nullptr) ++stats->candidatesTested;
                const Entry& entry = m_entries[i];
                if (!sees(filter, entry)) continue;
                const Planar at = planar(entry.position);
                const double mu = o.u - at.u;
                const double mv = o.v - at.v;
                const double radius = static_cast<double>(entry.radius);
                const double outside = mu * mu + mv * mv - radius * radius;
                if (outside <= 0.0) {
                    if (filter.hitFromInside) out.push_back(Hit{entry.id, entry.handle, 0.0, true, entry.position});
                    continue;
                }
                const double towards = mu * du + mv * dv;
                if (towards >= 0.0) continue;
                double discriminant = towards * towards - outside;
                if (discriminant < 0.0) {
                    // Zero for a disc the ray only touches (a point on it), and rounding puts that below as often as above, since a
                    // diagonal direction is not exactly a unit. The distance from the line subtracts no two near equal squares, so
                    // it decides: within a rounding of the radius is a touch.
                    const double across = mu * dv - mv * du;
                    const double rounding = 8.0 * std::numeric_limits<double>::epsilon() * (std::fabs(mu) + std::fabs(mv));
                    if (std::fabs(across) > radius + rounding) continue;
                    discriminant = 0.0;
                }
                // The stable form of -towards - sqrt(discriminant): no subtraction of near equal numbers.
                const double distance = outside / (-towards + std::sqrt(discriminant));
                if (distance <= range) out.push_back(Hit{entry.id, entry.handle, distance, false, entry.position});
            }
        }
    }
    std::sort(out.begin() + static_cast<std::ptrdiff_t>(first), out.end(), hitByDistance);
    if (maxHits != 0 && out.size() - first > maxHits) out.resize(first + maxHits);
}

void SpatialGrid::CellWalk(const glm::vec3& from, const glm::vec3& to, std::vector<NavGrid::Cell>& out) const {
    out.clear();
    if (!configured() || !finite(from) || !finite(to)) return;
    const double cell = static_cast<double>(m_config.bounds.cellSize);
    const Planar pa = planar(from);
    const Planar pb = planar(to);
    // In cells.
    const Planar a{pa.u / cell, pa.v / cell};
    const double du = pb.u / cell - a.u;
    const double dv = pb.v / cell - a.v;
    const double length = std::sqrt(du * du + dv * dv);

    // The points came in as floats, so the middle of a cell is a last bit off the lattice whenever the cell size or the origin is
    // not a binary fraction, and a segment meant to pass through a corner passes a hair beside it. How far that can be, in cells.
    const bool xy = m_config.bounds.plane == NavBounds::Plane::XY;
    const glm::vec3& origin = m_config.bounds.origin;
    const float largest = std::max({std::fabs(from.x), std::fabs(to.x), std::fabs(origin.x), std::fabs(xy ? from.y : from.z),
                                    std::fabs(xy ? to.y : to.z), std::fabs(xy ? origin.y : origin.z)});
    const double rounding = 2.0 * static_cast<double>(std::numeric_limits<float>::epsilon()) * static_cast<double>(largest) / cell;

    // Liang-Barsky against the grid's rectangle.
    double enter = 0.0;
    double leave = 1.0;
    const double side[4] = {-du, du, -dv, dv};
    const double room[4] = {a.u, static_cast<double>(m_config.width) - a.u, a.v, static_cast<double>(m_config.height) - a.v};
    for (int edge = 0; edge < 4; ++edge) {
        if (side[edge] == 0.0) {
            if (room[edge] < 0.0) return;
            continue;
        }
        const double at = room[edge] / side[edge];
        if (side[edge] < 0.0) enter = std::max(enter, at);
        else leave = std::min(leave, at);
    }
    if (!(enter <= leave)) return;

    uint32_t x = cellIndex(a.u + du * enter, m_config.width);
    uint32_t y = cellIndex(a.v + dv * enter, m_config.height);
    const uint32_t endX = cellIndex(a.u + du * leave, m_config.width);
    const uint32_t endY = cellIndex(a.v + dv * leave, m_config.height);
    out.push_back(NavGrid::Cell{x, y});

    // Each step moves one cell towards the end cell, so the count of crossings is fixed and rounding can only reorder them.
    while (x != endX || y != endY) {
        const uint32_t nextX = x < endX ? x + 1u : x - 1u;
        const uint32_t nextY = y < endY ? y + 1u : y - 1u;
        if (x == endX) {
            y = nextY;
        } else if (y == endY) {
            x = nextX;
        } else {
            // Where the segment's parameter crosses the next boundary in each axis.
            const double tx = (static_cast<double>(x < endX ? x + 1u : x) - a.u) / du;
            const double ty = (static_cast<double>(y < endY ? y + 1u : y) - a.v) / dv;
            // A corner when it is within the rounding of the line, and no other boundary of either axis lies between the two
            // crossings (they are less than half a cell apart along both). Else the nearer one first.
            const double apart = std::fabs(tx - ty);
            const bool corner = apart * std::fabs(du * dv) <= rounding * length && apart * std::max(std::fabs(du), std::fabs(dv)) < 0.5;
            if (corner) {
                out.push_back(NavGrid::Cell{nextX, y});
                out.push_back(NavGrid::Cell{x, nextY});
                x = nextX;
                y = nextY;
            } else if (tx < ty) {
                x = nextX;
            } else {
                y = nextY;
            }
        }
        out.push_back(NavGrid::Cell{x, y});
    }
}

} // namespace Supersonic

#include "core/CrowdAvoidance.hpp"

#include <algorithm>
#include <cmath>

#include "core/JobSystem.hpp"

// Everything here is + - * / sqrt on floats, and SupersonicCore compiles with contraction off, so the numbers are the same on every
// machine and on every thread. Nothing draws a random number and nothing reads the order of a container.

namespace Supersonic {
namespace Orca {
namespace {

// Lines this close to parallel are parallel, and a unit of metres a second this small is nothing.
constexpr float kEps = 1e-5f;

float dot(const glm::vec2& a, const glm::vec2& b) { return a.x * b.x + a.y * b.y; }
float length(const glm::vec2& v) { return std::sqrt(dot(v, v)); }

// How far into a line's forbidden side `v` is: 0 or less is allowed.
float depth(const Line& line, const glm::vec2& v) { return dot(line.point - v, line.normal); }

// One of eight integer directions, a mix of the two keys and nothing else, the lower key taking one way and the higher the other. Two units on
// one spot with no velocity have no direction of their own.
glm::vec2 keyedDirection(uint64_t self, uint64_t other) {
    uint64_t x = std::min(self, other) * 0x9E3779B97F4A7C15ull + std::max(self, other);
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    x ^= x >> 31;
    static constexpr int kDirections[8][2] = {{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}};
    const auto& d = kDirections[x >> 61];
    glm::vec2 direction(static_cast<float>(d[0]), static_cast<float>(d[1]));
    if (d[0] != 0 && d[1] != 0) direction *= 0.70710678118654752440f;
    return self < other ? direction : -direction;
}

// The best velocity ON line `k` that is inside the disc and every line before it: the one nearest `target`, or, with `direction`, the one
// farthest along the unit vector `target`. False when there is none.
bool onLine(std::span<const Line> lines, size_t k, float maxSpeed, const glm::vec2& target, bool direction, glm::vec2& out) {
    const Line& line = lines[k];
    const glm::vec2 along(line.normal.y, -line.normal.x);
    // The line is point + along * t; the disc allows t^2 + 2 b t + c <= 0.
    const float b = dot(line.point, along);
    const float c = dot(line.point, line.point) - maxSpeed * maxSpeed;
    const float discriminant = b * b - c;
    if (discriminant < 0.0f) return false;
    const float root = std::sqrt(discriminant);
    float low = -b - root;
    float high = -b + root;
    for (size_t j = 0; j < k; ++j) {
        // t * slope >= need keeps line j.
        const float slope = dot(along, lines[j].normal);
        const float need = dot(lines[j].point - line.point, lines[j].normal);
        if (std::fabs(slope) <= kEps) {
            if (need > kEps) return false;  // parallel, and line k is entirely on j's wrong side
            continue;
        }
        const float t = need / slope;
        if (slope > 0.0f) low = std::max(low, t);
        else high = std::min(high, t);
        if (low > high) return false;
    }
    float t = 0.0f;
    if (direction) t = dot(target, along) > 0.0f ? high : low;
    else t = std::min(std::max(dot(target - line.point, along), low), high);
    out = line.point + along * t;
    return true;
}

// The incremental linear program: lines added in order, each violated one solved on its own line. Returns the first line it could not keep
// (lines.size() when it kept them all), and leaves `v` as the answer for the lines before it.
size_t incremental(std::span<const Line> lines, float maxSpeed, const glm::vec2& target, bool direction, glm::vec2& v) {
    if (direction) {
        v = target * maxSpeed;
    } else {
        v = target;
        const float size = length(v);
        // Cut only when past the disc by more than rounding, so that a velocity at the top speed keeps its bits.
        if (size > maxSpeed * (1.0f + 1e-5f)) v *= maxSpeed / size;
    }
    for (size_t k = 0; k < lines.size(); ++k) {
        if (!(depth(lines[k], v) > 0.0f)) continue;
        glm::vec2 next(0.0f);
        if (!onLine(lines, k, maxSpeed, target, direction, next)) return k;
        v = next;
    }
    return lines.size();
}

constexpr int kWallReachCells = 4;
// How close to a blocked cell, in cells, a unit's middle may still come: less than this is taken as touching. Without it the rounding of a
// position that reaches the edge can put it just inside, where it is given no lines and wanders in.
constexpr float kWallSkinCells = 0.01f;

} // namespace

void WallLines(const NavCostMap& map, const NavBounds& bounds, const glm::vec2& at, float maxSpeed, float horizon, std::vector<Line>& out) {
    const float cell = bounds.cellSize;
    if (!(cell > 0.0f) || !(maxSpeed > 0.0f) || !(horizon > 0.0f)) return;
    // The grid's own frame: x to the next column, y to the next row (rows count down on an XY grid).
    const bool xy = bounds.plane == NavBounds::Plane::XY;
    const float sign = xy ? -1.0f : 1.0f;
    const float gx = at.x - bounds.origin.x;
    const float gy = sign * (at.y - (xy ? bounds.origin.y : bounds.origin.z));
    const auto width = static_cast<int>(map.Width());
    const auto height = static_cast<int>(map.Height());
    if (!(gx >= 0.0f) || !(gy >= 0.0f) || !(gx / cell < static_cast<float>(width)) || !(gy / cell < static_cast<float>(height))) return;
    const int ux = static_cast<int>(gx / cell);
    const int uy = static_cast<int>(gy / cell);
    const auto blocked = [&](int x, int y) {
        return x < 0 || y < 0 || x >= width || y >= height || map.Blocked(static_cast<uint32_t>(x), static_cast<uint32_t>(y));
    };
    if (blocked(ux, uy)) return;
    const float reach = maxSpeed * horizon;
    const int cells = static_cast<int>(std::ceil(std::min(reach / cell, static_cast<float>(kWallReachCells))));
    for (int y = uy - cells; y <= uy + cells; ++y) {
        for (int x = ux - cells; x <= ux + cells; ++x) {
            if (!blocked(x, y)) continue;
            const float left = static_cast<float>(x) * cell;
            const float top = static_cast<float>(y) * cell;
            // Which way the unit is from the cell, along each axis: -1, 0 (level with it) or 1.
            const int tx = gx < left ? -1 : (gx > left + cell ? 1 : 0);
            const int ty = gy < top ? -1 : (gy > top + cell ? 1 : 0);
            // A blocked neighbour toward the unit stands in front of this cell: its half-plane keeps the unit out of this one too.
            if ((tx != 0 && blocked(x + tx, y)) || (ty != 0 && blocked(x, y + ty))) continue;
            const glm::vec2 d(gx - std::min(std::max(gx, left), left + cell), gy - std::min(std::max(gy, top), top + cell));
            const float distance = length(d);
            if (distance > reach) continue;
            glm::vec2 normal(0.0f);
            if (distance > kEps) {
                normal = d / distance;
            } else {
                // On the cell's edge: away from it, toward the cell the unit is in.
                normal = glm::vec2(static_cast<float>((ux > x) - (ux < x)), static_cast<float>((uy > y) - (uy < y)));
                const float size = length(normal);
                if (!(size > 0.0f)) continue;
                normal /= size;
            }
            // dot(v, normal) >= -(distance - skin) / horizon, never asking a unit to move away.
            const float room = std::max(0.0f, distance - kWallSkinCells * cell);
            const glm::vec2 planarNormal(normal.x, sign * normal.y);
            out.push_back(Line{planarNormal * (-room / horizon), planarNormal});
        }
    }
}

Line PairLine(const Pair& pair) {
    const glm::vec2 p = pair.relativePosition;
    const glm::vec2 v = pair.relativeVelocity;
    const float r = pair.combinedRadius;
    const float distance2 = dot(p, p);
    glm::vec2 normal(1.0f, 0.0f);
    glm::vec2 u(0.0f);
    if (distance2 > r * r) {
        // Apart. The velocity obstacle is the cone of the disc (p, r) cut off by the disc (p / tau, r / tau).
        const float inverse = 1.0f / pair.horizon;
        const glm::vec2 w = v - p * inverse;
        const float w2 = dot(w, w);
        const float along = dot(w, p);
        if (along < 0.0f && along * along > r * r * w2) {
            // Nearest the cut-off arc.
            const float size = std::sqrt(w2);
            normal = w / size;
            u = normal * (r * inverse - size);
        } else {
            // Nearest a leg: the tangent from the origin, on the side of p that v is, with the allowed side to the left of `d`.
            const float leg = std::sqrt(distance2 - r * r);
            glm::vec2 d(0.0f);
            if (p.x * w.y - p.y * w.x > 0.0f) {
                d = glm::vec2(p.x * leg - p.y * r, p.x * r + p.y * leg) / distance2;
            } else {
                d = -glm::vec2(p.x * leg + p.y * r, -p.x * r + p.y * leg) / distance2;
            }
            u = d * dot(v, d) - v;
            normal = glm::vec2(-d.y, d.x);
        }
    } else {
        // Overlapping: out of the disc (p / dt, r / dt), in one tick.
        const float inverse = 1.0f / pair.dt;
        const glm::vec2 w = v - p * inverse;
        const float size = length(w);
        if (size > kEps) normal = w / size;
        else if (distance2 > kEps * kEps) normal = -p / std::sqrt(distance2);
        else normal = keyedDirection(pair.selfKey, pair.otherKey);
        u = normal * (r * inverse - size);
    }
    return Line{pair.velocity + u * pair.share, normal};
}

glm::vec2 Solve(std::span<const Line> lines, size_t hardLines, float maxSpeed, const glm::vec2& preferred, std::vector<Line>& scratch) {
    if (!(maxSpeed > 0.0f)) return glm::vec2(0.0f);
    glm::vec2 v(0.0f);
    const size_t failed = incremental(lines, maxSpeed, preferred, false, v);
    if (failed == lines.size()) return v;
    // No velocity keeps them all: take the one whose largest penetration of a soft line is least (the paper's three-dimensional program),
    // the hard lines kept. Each soft line that is entered deeper than any before it is minimised over the region where it is the deepest.
    hardLines = std::min(hardLines, lines.size());
    float worst = 0.0f;
    for (size_t i = std::max(failed, hardLines); i < lines.size(); ++i) {
        if (!(depth(lines[i], v) > worst)) continue;
        scratch.assign(lines.begin(), lines.begin() + static_cast<std::ptrdiff_t>(hardLines));
        for (size_t j = hardLines; j < i; ++j) {
            // Where line j is no deeper than line i: v . (n_j - n_i) >= p_j . n_j - p_i . n_i.
            const glm::vec2 normal = lines[j].normal - lines[i].normal;
            const float size = length(normal);
            if (size <= kEps) continue;  // the same direction: where i is the deeper it is deeper everywhere
            const glm::vec2 n = normal / size;
            const float offset = (dot(lines[j].point, lines[j].normal) - dot(lines[i].point, lines[i].normal)) / size;
            scratch.push_back(Line{n * offset, n});
        }
        glm::vec2 candidate(0.0f);
        // A failure here is rounding alone: the answer so far is kept.
        if (incremental(scratch, maxSpeed, lines[i].normal, true, candidate) == scratch.size()) v = candidate;
        worst = depth(lines[i], v);
    }
    return v;
}

} // namespace Orca

void CrowdStore::Clear() {
    m_keys.clear();
    m_positions.clear();
    m_velocities.clear();
    m_preferred.clear();
    m_results.clear();
    m_radii.clear();
    m_speeds.clear();
    m_walls.clear();
    m_present.clear();
    m_skipped.clear();
    m_neighbourCount.clear();
    m_neighbourSlots.clear();
    m_stride = 0;
}

size_t CrowdStore::Add(uint64_t key, const glm::vec2& position, const glm::vec2& velocity, const glm::vec2& preferred, float radius,
                       float maxSpeed, const NavCostMap* walls) {
    const auto vector = [](const glm::vec2& v) { return std::isfinite(v.x) && std::isfinite(v.y) ? v : glm::vec2(0.0f); };
    const auto size = [](float v) { return std::isfinite(v) && v > 0.0f ? v : 0.0f; };
    m_keys.push_back(key);
    m_present.push_back(std::isfinite(position.x) && std::isfinite(position.y) ? 1 : 0);
    m_positions.push_back(vector(position));
    m_velocities.push_back(vector(velocity));
    m_preferred.push_back(vector(preferred));
    m_radii.push_back(size(radius));
    m_speeds.push_back(size(maxSpeed));
    m_walls.push_back(walls);
    m_results.emplace_back(0.0f);
    m_skipped.push_back(0);
    m_neighbourCount.push_back(0);
    return m_keys.size() - 1;
}

std::span<const uint32_t> CrowdStore::Neighbours(size_t slot) const {
    if (m_stride == 0) return {};
    return std::span<const uint32_t>(m_neighbourSlots.data() + slot * m_stride, m_neighbourCount[slot]);
}

// The units filed by where they are, for the neighbour queries: derived from the positions every solve. The grid is world x and z on an
// XZ plane with (x, y) of the units for them: a plane of its own, whatever plane the caller's game is in.
void CrowdStore::buildGrid() {
    m_entries.clear();
    double minX = 0.0, minY = 0.0, maxX = 0.0, maxY = 0.0;
    bool any = false;
    for (size_t i = 0; i < m_keys.size(); ++i) {
        if (m_present[i] == 0) continue;
        const double x = m_positions[i].x;
        const double y = m_positions[i].y;
        minX = any ? std::min(minX, x) : x;
        maxX = any ? std::max(maxX, x) : x;
        minY = any ? std::min(minY, y) : y;
        maxY = any ? std::max(maxY, y) : y;
        any = true;
        m_entries.push_back(SpatialGrid::Entry{m_keys[i], glm::vec3(m_positions[i].x, 0.0f, m_positions[i].y), m_radii[i], ~0u,
                                               static_cast<uint32_t>(i)});
    }
    const float distance = std::isfinite(settings.neighbourDistance) ? std::max(0.0f, settings.neighbourDistance) : 0.0f;
    float cell = std::max(0.5f, distance * 0.5f);
    const double most = static_cast<double>(std::min<size_t>(std::max<size_t>(4096, 4 * m_keys.size()), SpatialGrid::kMaxCells));
    double width = 1.0, height = 1.0;
    for (int doubling = 0; doubling < 200; ++doubling) {
        width = std::floor((maxX - minX) / cell) + 3.0;
        height = std::floor((maxY - minY) / cell) + 3.0;
        if (width * height <= most) break;
        cell *= 2.0f;
    }
    SpatialGrid::Config config;
    config.bounds.origin = glm::vec3(static_cast<float>(minX) - cell, 0.0f, static_cast<float>(minY) - cell);
    config.bounds.cellSize = cell;
    config.width = static_cast<uint32_t>(std::min(width, most));
    config.height = static_cast<uint32_t>(std::max(1.0, std::min(height, std::floor(most / std::max(1.0, width)))));
    // A refusal (positions past anything a game has) leaves no neighbours rather than stale ones.
    if (!m_grid.Configure(config)) m_entries.clear();
    m_grid.Build(m_entries);
}

void CrowdStore::findNeighbours(size_t i, Scratch& scratch) {
    m_neighbourCount[i] = 0;
    m_skipped[i] = 0;
    if (m_present[i] == 0) return;
    const float distance = std::isfinite(settings.neighbourDistance) ? std::max(0.0f, settings.neighbourDistance) : 0.0f;
    uint32_t count = 0;
    if (m_stride > 0) {
        SpatialGrid::Filter filter;
        filter.ignoreHandle = static_cast<uint32_t>(i);
        scratch.found.clear();
        m_grid.NearestN(glm::vec3(m_positions[i].x, 0.0f, m_positions[i].y), m_stride, distance + m_radii[i], filter, scratch.found);
        for (const SpatialGrid::Found& found : scratch.found) m_neighbourSlots[i * m_stride + count++] = found.handle;
    }
    m_neighbourCount[i] = count;
    // Idle and among idle ones that do not overlap it: nothing to work out. Read from the snapshot alone.
    const auto idle = [this](size_t slot) { return m_velocities[slot] == glm::vec2(0.0f) && m_preferred[slot] == glm::vec2(0.0f); };
    bool still = idle(i);
    for (uint32_t n = 0; n < count && still; ++n) {
        const uint32_t j = m_neighbourSlots[i * m_stride + n];
        const float apart = m_radii[i] + m_radii[j];
        const glm::vec2 offset = m_positions[j] - m_positions[i];
        still = idle(j) && !(offset.x * offset.x + offset.y * offset.y < apart * apart);
    }
    m_skipped[i] = still ? 1 : 0;
}

void CrowdStore::solveOne(size_t i, const NavBounds& bounds, float dt, Scratch& scratch) {
    m_results[i] = glm::vec2(0.0f);
    if (m_present[i] == 0 || m_skipped[i] != 0) return;
    const float horizon = std::isfinite(settings.timeHorizon) && settings.timeHorizon > dt ? settings.timeHorizon : dt;
    const float speed = m_speeds[i];
    scratch.lines.clear();
    if (m_walls[i] != nullptr) Orca::WallLines(*m_walls[i], bounds, m_positions[i], speed, settings.wallHorizon, scratch.lines);
    const size_t hard = scratch.lines.size();
    for (const uint32_t j : Neighbours(i)) {
        Orca::Pair pair;
        pair.relativePosition = m_positions[j] - m_positions[i];
        pair.relativeVelocity = m_velocities[i] - m_velocities[j];
        pair.velocity = m_velocities[i];
        pair.combinedRadius = m_radii[i] + m_radii[j];
        pair.horizon = horizon;
        pair.dt = dt;
        // One that cannot move, or does not solve this tick, does not give way: this one takes all of it.
        pair.share = m_speeds[j] == 0.0f || m_skipped[j] != 0 ? 1.0f : 0.5f;
        pair.selfKey = m_keys[i];
        pair.otherKey = m_keys[j];
        scratch.lines.push_back(Orca::PairLine(pair));
    }
    // Somebody in the way: turn the wanted velocity a little, the same way for everyone, or two that face each other would only brake.
    glm::vec2 wanted = m_preferred[i];
    for (size_t n = hard; n < scratch.lines.size(); ++n) {
        const Orca::Line& line = scratch.lines[n];
        if ((line.point.x - wanted.x) * line.normal.x + (line.point.y - wanted.y) * line.normal.y > 0.0f) {
            wanted += glm::vec2(wanted.y, -wanted.x) * settings.sideBias;
            break;
        }
    }
    m_results[i] = Orca::Solve(scratch.lines, hard, speed, wanted, scratch.program);
}

void CrowdStore::Solve(const NavBounds& bounds, float dt) {
    const size_t n = m_keys.size();
    if (!std::isfinite(dt) || !(dt > 0.0f)) {
        std::fill(m_results.begin(), m_results.end(), glm::vec2(0.0f));
        std::fill(m_skipped.begin(), m_skipped.end(), uint8_t{0});
        std::fill(m_neighbourCount.begin(), m_neighbourCount.end(), 0u);
        return;
    }
    if (n == 0) return;
    m_stride = std::min(settings.maxNeighbours, kMaxNeighbours);
    m_neighbourSlots.resize(n * m_stride);
    buildGrid();
    const auto count = static_cast<uint32_t>(n);
    m_scratch.resize((n + kGroupSize - 1) / kGroupSize);
    // Two passes: who is near whom and who is left alone, for everybody; then the solve, which reads that about its neighbours. Each job
    // writes its own unit's slots and a group's scratch and reads only what the pass before it wrote.
    JobSystem::Dispatch(count, kGroupSize, [this](JobSystem::JobArgs job) {
        findNeighbours(job.jobIndex, m_scratch[job.groupIndex]);
    }).Wait();
    JobSystem::Dispatch(count, kGroupSize, [this, &bounds, dt](JobSystem::JobArgs job) {
        solveOne(job.jobIndex, bounds, dt, m_scratch[job.groupIndex]);
    }).Wait();
}

} // namespace Supersonic

// Local avoidance and the crowd store (card HS6): the half-plane of a pair against a reference made from angles, the paper's no-collision
// theorem, the linear program against an enumeration of every candidate, the wall half-planes, the store, the parallel solve, the movement
// system with a crowd, a pinned 500-unit run at three pool sizes, and a replay. CPU only, no device.

#include "TestHarness.hpp"

#include "core/CrowdAvoidance.hpp"
#include "core/NavCostMap.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

// A small fixed generator of its own, so the random cases are the same on every run and compiler.
struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(seed * 0x9E3779B97F4A7C15ull + 1u) {}
    uint64_t next() {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state;
    }
    float unit() { return static_cast<float>(next() >> 40) / static_cast<float>(1u << 24); }
    float between(float low, float high) { return low + unit() * (high - low); }
    uint32_t below(uint32_t n) { return static_cast<uint32_t>(next() % n); }
    glm::vec2 vec(float span) {
        const float x = between(-span, span);
        const float y = between(-span, span);
        return {x, y};
    }
};

float dot(const glm::vec2& a, const glm::vec2& b) { return a.x * b.x + a.y * b.y; }
float len(const glm::vec2& v) { return std::sqrt(dot(v, v)); }
bool near(const glm::vec2& a, const glm::vec2& b, float tolerance) { return len(a - b) <= tolerance; }
std::string show(const glm::vec2& v) { return "(" + std::to_string(v.x) + ", " + std::to_string(v.y) + ")"; }

// How far into a line's forbidden side a velocity is (0 or less: allowed).
float depth(const Orca::Line& line, const glm::vec2& v) { return dot(line.point - v, line.normal); }

// ---- the pair line -------------------------------------------------------------------------------------------------------------------

Orca::Pair facing(const glm::vec2& offset, const glm::vec2& own, const glm::vec2& other, float radius, float horizon, float dt = 0.05f) {
    Orca::Pair pair;
    pair.relativePosition = offset;
    pair.relativeVelocity = own - other;
    pair.velocity = own;
    pair.combinedRadius = radius;
    pair.horizon = horizon;
    pair.dt = dt;
    return pair;
}

// What the paper says, computed from angles (libm, here only): the closest point of the velocity obstacle's boundary to the relative velocity,
// and the outward normal there. u = that point less the velocity.
struct Reference {
    glm::vec2 u{0.0f};
    glm::vec2 normal{0.0f};
    bool ambiguous{false};  // two pieces of the boundary as near as each other
};

Reference referencePair(const Orca::Pair& pair) {
    const double px = pair.relativePosition.x, py = pair.relativePosition.y;
    const double vx = pair.relativeVelocity.x, vy = pair.relativeVelocity.y;
    const double r = pair.combinedRadius;
    const double distance = std::sqrt(px * px + py * py);
    Reference out;
    if (distance <= r) {
        const double cx = px / pair.dt, cy = py / pair.dt, rc = r / pair.dt;
        const double wx = vx - cx, wy = vy - cy, w = std::sqrt(wx * wx + wy * wy);
        out.normal = {static_cast<float>(wx / w), static_cast<float>(wy / w)};
        out.u = {static_cast<float>((rc - w) * wx / w), static_cast<float>((rc - w) * wy / w)};
        return out;
    }
    const double tau = pair.horizon;
    const double cx = px / tau, cy = py / tau, rc = r / tau;
    const double theta = std::atan2(py, px);
    const double beta = std::asin(r / distance);
    const double start = std::sqrt(distance * distance - r * r) / tau;  // where the legs touch the cut-off disc
    struct Candidate {
        double x, y, nx, ny;
    };
    std::vector<Candidate> candidates;
    for (const int side : {1, -1}) {
        const double a = theta + side * beta;
        const double dx = std::cos(a), dy = std::sin(a);
        const double s = std::max(start, vx * dx + vy * dy);
        // Outward: a quarter turn from the leg, away from the cone's middle.
        candidates.push_back({s * dx, s * dy, side > 0 ? -dy : dy, side > 0 ? dx : -dx});
    }
    const double wx = vx - cx, wy = vy - cy, w = std::sqrt(wx * wx + wy * wy);
    if (w > 0) {
        const double alpha = std::acos(r / distance);  // half the arc that faces the origin
        double off = std::atan2(wy, wx) - (theta + 3.14159265358979323846);
        while (off > 3.14159265358979323846) off -= 2 * 3.14159265358979323846;
        while (off < -3.14159265358979323846) off += 2 * 3.14159265358979323846;
        if (std::fabs(off) <= alpha) candidates.push_back({cx + rc * wx / w, cy + rc * wy / w, wx / w, wy / w});
    }
    double best = 1e300, second = 1e300;
    Candidate chosen{};
    for (const Candidate& c : candidates) {
        const double d = std::hypot(c.x - vx, c.y - vy);
        if (d < best) {
            second = best;
            best = d;
            chosen = c;
        } else {
            second = std::min(second, d);
        }
    }
    out.u = {static_cast<float>(chosen.x - vx), static_cast<float>(chosen.y - vy)};
    out.normal = {static_cast<float>(chosen.nx), static_cast<float>(chosen.ny)};
    out.ambiguous = second - best < 1e-3 * (1.0 + best);
    return out;
}

} // namespace

static void testPairLineByHand() {
    // Head-on: 4 m ahead, closing at 8 m/s, radii 1, horizon 2. The velocity is inside the cone on its axis, past the cut-off disc:
    // the legs, both as near; the right-hand one in this unit's frame (det(p, w) is 0).
    const Orca::Line line = Orca::PairLine(facing({4, 0}, {4, 0}, {-4, 0}, 1.0f, 2.0f));
    CHECK_MSG(line.normal.y < -0.9f, "passes to its own right: normal " + show(line.normal));
    CHECK_NEAR(len(line.normal), 1.0f);
    // The half-plane forbids carrying on at 4 m/s and allows stopping.
    CHECK_MSG(depth(line, {4, 0}) > 0.0f, "carrying on is forbidden");
    CHECK_MSG(depth(line, {0, -4}) <= 0.0f, "turning away is allowed");

    // Slowly towards something far: within the cut-off disc's side the velocity obstacle does not reach, and nothing is forbidden.
    const Orca::Line far = Orca::PairLine(facing({20, 0}, {1, 0}, {0, 0}, 1.0f, 2.0f));
    CHECK_MSG(depth(far, {1, 0}) <= 0.0f, "nothing to fear 20 s away");
    CHECK_MSG(depth(far, {11, 0}) > 0.0f, "too fast within the horizon");

    // Overlapping and still: pushed apart in one tick. Half each: 0.3 m too close at 0.05 s is 3 m/s for this one.
    const Orca::Line over = Orca::PairLine(facing({0.7f, 0}, {0, 0}, {0, 0}, 1.0f, 2.0f));
    CHECK_MSG(near(over.normal, {-1, 0}, 1e-5f), show(over.normal));
    CHECK_MSG(near(over.point, {-3.0f, 0}, 1e-4f), show(over.point));

    // Two units on one spot with no velocity: an integer direction from the keys, opposite for the two.
    Orca::Pair same = facing({0, 0}, {0, 0}, {0, 0}, 1.0f, 2.0f);
    same.selfKey = 7;
    same.otherKey = 9;
    const Orca::Line mine = Orca::PairLine(same);
    std::swap(same.selfKey, same.otherKey);
    const Orca::Line theirs = Orca::PairLine(same);
    CHECK_NEAR(len(mine.normal), 1.0f);
    CHECK_MSG(near(mine.normal, -theirs.normal, 1e-6f), show(mine.normal) + " " + show(theirs.normal));
    CHECK_MSG(near(mine.point, -theirs.point, 1e-4f), show(mine.point) + " " + show(theirs.point));
    CHECK_NEAR(len(mine.point), 0.5f * 1.0f / 0.05f);
    // Other keys, other directions (the eight of them are used).
    std::vector<glm::vec2> seen;
    for (uint64_t k = 1; k < 200; ++k) {
        same.selfKey = k;
        same.otherKey = k + 1000;
        const glm::vec2 n = Orca::PairLine(same).normal;
        bool known = false;
        for (const glm::vec2& d : seen) known = known || near(d, n, 1e-3f);
        if (!known) seen.push_back(n);
    }
    CHECK_EQ(seen.size(), size_t{8});

    // Zero radius: on one spot nothing to separate; apart, a finite unit normal.
    const Orca::Line zero = Orca::PairLine(facing({0, 0}, {0, 0}, {0, 0}, 0.0f, 2.0f));
    CHECK_NEAR(len(zero.normal), 1.0f);
    CHECK_NEAR(len(zero.point), 0.0f);
    const Orca::Line point = Orca::PairLine(facing({2, 0}, {4, 0}, {0, 0}, 0.0f, 2.0f));
    CHECK_NEAR(len(point.normal), 1.0f);
}

static void testPairLineAgreesWithTheReference() {
    Rng rng(1);
    int compared = 0;
    int wrong = 0;
    int wrongShare = 0;
    for (int i = 0; i < 20000; ++i) {
        Orca::Pair pair;
        pair.relativePosition = rng.vec(6.0f);
        const glm::vec2 own = rng.vec(5.0f);
        const glm::vec2 other = rng.vec(5.0f);
        pair.velocity = own;
        pair.relativeVelocity = own - other;
        pair.combinedRadius = rng.between(0.1f, 2.0f);
        pair.horizon = rng.between(0.3f, 4.0f);
        pair.dt = rng.below(2) == 0 ? 0.05f : 1.0f / 60.0f;
        pair.share = rng.below(3) == 0 ? 1.0f : 0.5f;
        const Orca::Line line = Orca::PairLine(pair);
        const Reference ref = referencePair(pair);
        ++compared;
        const glm::vec2 u = (line.point - own) / pair.share;
        const float scale = 1.0f + len(ref.u);
        const bool sameSize = std::fabs(len(u) - len(ref.u)) <= 2e-3f * scale;
        const bool sameShape = ref.ambiguous || (near(u, ref.u, 2e-3f * scale) && near(line.normal, ref.normal, 2e-3f));
        if (!sameSize || !sameShape || std::fabs(len(line.normal) - 1.0f) > 1e-4f) ++wrong;
        // The control: a share of 1 where a half is meant is seen.
        const glm::vec2 halved = (line.point - own) / (pair.share * 2.0f);
        if (std::fabs(len(halved) - len(ref.u)) > 2e-3f * scale) ++wrongShare;
    }
    CHECK_EQ(compared, 20000);
    CHECK_MSG(wrong == 0, std::to_string(wrong) + " of " + std::to_string(compared) + " differ from the reference");
    CHECK_MSG(wrongShare > 15000, std::to_string(wrongShare));
}

// The paper's theorem: velocities inside both units' half-planes do not collide within the horizon (or, overlapping, separate in a tick).
static int collisions(float share, uint64_t seed, int cases, int* tried) {
    Rng rng(seed);
    int bad = 0;
    int checked = 0;
    for (int i = 0; i < cases; ++i) {
        const glm::vec2 offset = rng.vec(5.0f);
        const float radius = rng.between(0.2f, 1.5f);
        const float horizon = rng.between(0.5f, 3.0f);
        const float dt = 0.05f;
        const bool apart = len(offset) > radius;
        const glm::vec2 va = rng.vec(4.0f);
        const glm::vec2 vb = rng.vec(4.0f);
        Orca::Pair a = facing(offset, va, vb, radius, horizon, dt);
        Orca::Pair b = facing(-offset, vb, va, radius, horizon, dt);
        a.share = b.share = share;
        const Orca::Line la = Orca::PairLine(a);
        const Orca::Line lb = Orca::PairLine(b);
        // Each takes some velocity on its allowed side.
        const auto allowed = [&rng](const Orca::Line& line) {
            glm::vec2 v = rng.vec(8.0f);
            const float in = depth(line, v);
            if (in > 0.0f) v += line.normal * (in + rng.between(0.0f, 1.0f) * static_cast<float>(rng.below(2)));
            return v;
        };
        const glm::vec2 na = allowed(la);
        const glm::vec2 nb = allowed(lb);
        const glm::vec2 rel = nb - na;  // how the offset changes
        if (apart) {
            // The closest the two come in [0, horizon].
            const float s = dot(rel, rel);
            const float t = s > 0.0f ? std::clamp(-dot(offset, rel) / s, 0.0f, horizon) : 0.0f;
            ++checked;
            if (len(offset + rel * t) < radius - 1e-2f) ++bad;
        } else {
            ++checked;
            if (len(offset + rel * dt) < radius - 1e-2f) ++bad;
        }
    }
    *tried = checked;
    return bad;
}

static void testTheTheoremHolds() {
    int tried = 0;
    const int bad = collisions(0.5f, 2, 40000, &tried);
    CHECK_EQ(tried, 40000);
    CHECK_MSG(bad == 0, std::to_string(bad) + " of " + std::to_string(tried) + " pairs collide");
    // The control: each takes a quarter of the job and some do.
    CHECK_MSG(collisions(0.25f, 2, 40000, &tried) > 100, "a quarter share is seen");
}

// ---- the linear program --------------------------------------------------------------------------------------------------------------

// The nearest velocity to `preferred` inside every line and the disc, by trying every candidate: the preferred one, its feet on each line, the
// crossings of lines and of a line with the disc. Nothing when none is allowed.
struct Best {
    bool feasible{false};
    double distance{0.0};
};

static Best enumerate(const std::vector<Orca::Line>& lines, float maxSpeed, const glm::vec2& preferred) {
    const double r = maxSpeed;
    struct P {
        double x, y;
    };
    std::vector<P> candidates;
    const double length = std::hypot(preferred.x, preferred.y);
    candidates.push_back(length > r ? P{preferred.x * r / length, preferred.y * r / length} : P{preferred.x, preferred.y});
    for (size_t i = 0; i < lines.size(); ++i) {
        const double nx = lines[i].normal.x, ny = lines[i].normal.y;
        const double off = nx * lines[i].point.x + ny * lines[i].point.y;  // the line is n . v = off
        const double k = off - (nx * preferred.x + ny * preferred.y);
        candidates.push_back({preferred.x + k * nx, preferred.y + k * ny});
        const double base = off;  // the foot of the origin is base * n
        const double half = r * r - base * base;
        if (half >= 0) {
            const double s = std::sqrt(half);
            candidates.push_back({base * nx - s * ny, base * ny + s * nx});
            candidates.push_back({base * nx + s * ny, base * ny - s * nx});
        }
        for (size_t j = i + 1; j < lines.size(); ++j) {
            const double mx = lines[j].normal.x, my = lines[j].normal.y;
            const double det = nx * my - ny * mx;
            if (std::fabs(det) < 1e-9) continue;
            const double other = mx * lines[j].point.x + my * lines[j].point.y;
            candidates.push_back({(off * my - ny * other) / det, (nx * other - off * mx) / det});
        }
    }
    Best best;
    for (const P& c : candidates) {
        if (std::hypot(c.x, c.y) > r + 1e-6) continue;
        bool ok = true;
        for (const Orca::Line& line : lines) {
            if ((line.point.x - c.x) * line.normal.x + (line.point.y - c.y) * line.normal.y > 1e-6) ok = false;
        }
        if (!ok) continue;
        const double d = std::hypot(c.x - preferred.x, c.y - preferred.y);
        if (!best.feasible || d < best.distance) best = {true, d};
    }
    return best;
}

// The largest any line (from `hard` on) is entered by v; negative infinity with none.
static float largestDepth(const std::vector<Orca::Line>& lines, size_t hard, const glm::vec2& v) {
    float worst = 0.0f;
    for (size_t i = hard; i < lines.size(); ++i) worst = std::max(worst, depth(lines[i], v));
    return worst;
}

// The least largest penetration over the disc and the hard lines, by a grid refined about its best point (the function is convex).
static float leastPenetration(const std::vector<Orca::Line>& lines, size_t hard, float maxSpeed) {
    glm::vec2 centre(0.0f);
    float window = maxSpeed;
    float best = std::numeric_limits<float>::infinity();
    for (int round = 0; round < 6; ++round) {
        glm::vec2 found = centre;
        for (int iy = -40; iy <= 40; ++iy) {
            for (int ix = -40; ix <= 40; ++ix) {
                glm::vec2 v = centre + glm::vec2(static_cast<float>(ix), static_cast<float>(iy)) * (window / 40.0f);
                const float size = len(v);
                if (size > maxSpeed) v *= maxSpeed / size;
                bool ok = true;
                for (size_t i = 0; i < hard; ++i) ok = ok && depth(lines[i], v) <= 1e-6f;
                if (!ok) continue;
                const float worst = largestDepth(lines, hard, v);
                if (worst < best) {
                    best = worst;
                    found = v;
                }
            }
        }
        centre = found;
        window *= 0.15f;
    }
    return best;
}

static Orca::Line randomLine(Rng& rng) {
    Orca::Line line;
    const float x = rng.between(-1.0f, 1.0f);
    const float y = rng.between(-1.0f, 1.0f);
    const float size = std::sqrt(x * x + y * y);
    line.normal = size > 1e-3f ? glm::vec2(x / size, y / size) : glm::vec2(1.0f, 0.0f);
    line.point = rng.vec(2.0f);
    return line;
}

static void testSolveByHand() {
    std::vector<Orca::Line> scratch;
    // Nothing in the way: the preferred one, to the bit, or cut to the top speed.
    const glm::vec2 preferred(1.25f, -0.375f);
    CHECK(Orca::Solve({}, 0, 3.0f, preferred, scratch) == preferred);
    CHECK_MSG(near(Orca::Solve({}, 0, 2.0f, {3, 4}, scratch), {1.2f, 1.6f}, 1e-6f), "cut to the disc");
    // A preferred velocity on the disc keeps its bits (rounding does not cut it).
    const float third = 1.0f / 3.0f;
    const glm::vec2 full = glm::vec2(third, third * 2.0f) * (4.0f / std::sqrt(third * third * 5.0f));
    CHECK(Orca::Solve({}, 0, 4.0f, full, scratch) == full);
    // One wall of velocities: v.x <= 1.
    std::vector<Orca::Line> one{{{1, 0}, {-1, 0}}};
    CHECK_MSG(near(Orca::Solve(one, 0, 3.0f, {2, 0.5f}, scratch), {1.0f, 0.5f}, 1e-6f), "projected onto the line");
    CHECK(Orca::Solve(one, 0, 3.0f, {0.5f, 0.25f}, scratch) == glm::vec2(0.5f, 0.25f));
    // A corner.
    std::vector<Orca::Line> corner{{{1, 0}, {-1, 0}}, {{0, 1}, {0, -1}}};
    CHECK_MSG(near(Orca::Solve(corner, 0, 5.0f, {3, 3}, scratch), {1.0f, 1.0f}, 1e-5f), "the corner");
    // Two that cannot both hold (v.x >= 1 and v.x <= -1): halfway, penetrating each by 1.
    std::vector<Orca::Line> both{{{1, 0}, {1, 0}}, {{-1, 0}, {-1, 0}}};
    const glm::vec2 between = Orca::Solve(both, 0, 5.0f, {0, 2}, scratch);
    CHECK_MSG(std::fabs(between.x) < 1e-4f, "halfway: " + show(between));
    // The same with the first hard: it holds, the other is penetrated by 2.
    const glm::vec2 kept = Orca::Solve(both, 1, 5.0f, {0, 2}, scratch);
    CHECK_MSG(depth(both[0], kept) <= 1e-4f, "the hard line holds: " + show(kept));
    // Zero top speed: nothing moves.
    CHECK(Orca::Solve(both, 0, 0.0f, {1, 1}, scratch) == glm::vec2(0.0f));
}

static void testSolveAgreesWithTheReference() {
    Rng rng(3);
    std::vector<Orca::Line> scratch;
    int feasible = 0, infeasible = 0, wrong = 0, oneLess = 0, hardBroken = 0, faster = 0;
    for (int i = 0; i < 6000; ++i) {
        std::vector<Orca::Line> lines;
        const uint32_t hard = rng.below(3);
        for (uint32_t h = 0; h < hard; ++h) {
            // Holds (0, 0): the line is behind it.
            Orca::Line line = randomLine(rng);
            line.point = -line.normal * rng.between(0.0f, 1.5f);
            lines.push_back(line);
        }
        const uint32_t soft = 1 + rng.below(6);
        for (uint32_t s = 0; s < soft; ++s) lines.push_back(randomLine(rng));
        const float maxSpeed = rng.between(0.3f, 2.5f);
        const glm::vec2 preferred = rng.vec(2.5f);
        const glm::vec2 v = Orca::Solve(lines, hard, maxSpeed, preferred, scratch);
        if (len(v) > maxSpeed * (1.0f + 1e-4f)) ++faster;
        for (uint32_t h = 0; h < hard; ++h) hardBroken += depth(lines[h], v) > 1e-3f ? 1 : 0;
        const Best best = enumerate(lines, maxSpeed, preferred);
        if (best.feasible) {
            ++feasible;
            const bool inside = largestDepth(lines, 0, v) <= 1e-3f;
            if (!inside || std::fabs(len(v - preferred) - best.distance) > 2e-3f) ++wrong;
            std::vector<Orca::Line> less(lines.begin(), lines.end() - 1);
            const Best other = enumerate(less, maxSpeed, preferred);
            if (other.feasible && std::fabs(len(v - preferred) - other.distance) > 2e-3f) ++oneLess;
        } else {
            ++infeasible;
            const float least = leastPenetration(lines, hard, maxSpeed);
            if (largestDepth(lines, hard, v) > least + 1e-2f) ++wrong;
        }
    }
    CHECK_MSG(feasible > 2000 && infeasible > 500, std::to_string(feasible) + " feasible, " + std::to_string(infeasible) + " not");
    CHECK_MSG(wrong == 0, std::to_string(wrong) + " differ from the reference");
    CHECK_EQ(faster, 0);
    CHECK_EQ(hardBroken, 0);
    // The control: an answer computed against one line fewer is not the answer.
    CHECK_MSG(oneLess > 200, std::to_string(oneLess));
}

// ---- walls ----------------------------------------------------------------------------------------------------------------------------

struct Room {
    NavCostMap map;
    NavBounds bounds;
    Room(uint32_t width, uint32_t height, float cell, NavBounds::Plane plane = NavBounds::Plane::XZ) {
        CHECK(map.Resize(width, height));
        bounds.cellSize = cell;
        bounds.plane = plane;
    }
    void wall(uint32_t x, uint32_t y) { CHECK(map.SetCost(x, y, NavCostMap::kBlocked)); }
    // Where a planar position is: the column and row, or -1 off the grid. The test's own arithmetic.
    bool inside(const glm::vec2& at, float margin) const {
        const float gx = (at.x - bounds.origin.x) / bounds.cellSize;
        const float gy = (bounds.plane == NavBounds::Plane::XY ? bounds.origin.y - at.y : at.y - bounds.origin.z) / bounds.cellSize;
        for (int y = -1; y <= static_cast<int>(map.Height()); ++y) {
            for (int x = -1; x <= static_cast<int>(map.Width()); ++x) {
                const bool off = x < 0 || y < 0 || x >= static_cast<int>(map.Width()) || y >= static_cast<int>(map.Height());
                if (!off && !map.Blocked(static_cast<uint32_t>(x), static_cast<uint32_t>(y))) continue;
                if (gx > x + margin && gx < x + 1 - margin && gy > y + margin && gy < y + 1 - margin) return true;
            }
        }
        return false;
    }
};

static std::vector<Orca::Line> wallLines(const Room& room, const glm::vec2& at, float maxSpeed, float horizon) {
    std::vector<Orca::Line> lines;
    Orca::WallLines(room.map, room.bounds, at, maxSpeed, horizon, lines);
    return lines;
}

static void testWallsByHand() {
    Room room(8, 8, 1.0f);
    room.wall(3, 2);
    // Due west of the wall by 0.5 m: one half-plane, at most 1 m/s toward it over half a second.
    std::vector<Orca::Line> lines = wallLines(room, {2.5f, 2.5f}, 4.0f, 0.5f);
    CHECK_EQ(lines.size(), size_t{1});
    CHECK_MSG(near(lines.at(0).normal, {-1, 0}, 1e-5f), show(lines.at(0).normal));
    CHECK_NEAR(depth(lines.at(0), {1.0f, 3.0f}), 0.0f);
    CHECK(depth(lines.at(0), {1.5f, 0.0f}) > 0.0f);
    // Two walls in a row toward the unit: the far one is behind the near one, one line.
    room.wall(4, 2);
    CHECK_EQ(wallLines(room, {2.5f, 2.5f}, 4.0f, 0.5f).size(), size_t{1});
    // Out of reach: none. Reach is top speed times horizon.
    CHECK(wallLines(room, {2.5f, 5.5f}, 4.0f, 0.5f).empty());
    // A corner: the diagonal cell gives a diagonal normal.
    Room corner(8, 8, 1.0f);
    corner.wall(3, 3);
    lines = wallLines(corner, {2.5f, 2.5f}, 4.0f, 0.5f);
    CHECK_EQ(lines.size(), size_t{1});
    CHECK_MSG(near(lines.at(0).normal, {-0.70710678f, -0.70710678f}, 1e-4f), show(lines.at(0).normal));
    // The edge of the grid is a wall.
    lines = wallLines(corner, {0.5f, 4.5f}, 4.0f, 0.5f);
    CHECK_EQ(lines.size(), size_t{1});
    CHECK_MSG(near(lines.at(0).normal, {1, 0}, 1e-5f), show(lines.at(0).normal));
    // A unit inside a wall, or off the grid, is given nothing (that is how it gets out).
    CHECK(wallLines(room, {3.5f, 2.5f}, 4.0f, 0.5f).empty());
    CHECK(wallLines(room, {-1.0f, 2.5f}, 4.0f, 0.5f).empty());
    // XY: rows go down. Cell (8, 8) is at y in [-9, -8], and the unit above it (row 7) is pushed up.
    Room xy(16, 16, 1.0f, NavBounds::Plane::XY);
    xy.wall(8, 8);
    lines = wallLines(xy, {8.5f, -7.5f}, 4.0f, 0.5f);
    CHECK_EQ(lines.size(), size_t{1});
    CHECK_MSG(near(lines.at(0).normal, {0, 1}, 1e-5f), show(lines.at(0).normal));
    // A unit that stops or has no top speed or horizon needs none.
    CHECK(wallLines(room, {2.5f, 2.5f}, 0.0f, 0.5f).empty());
    CHECK(wallLines(room, {2.5f, 2.5f}, 4.0f, 0.0f).empty());
}

// The velocity the solve returns does not take a unit's middle into a blocked cell (or off the grid) within the horizon.
static void testWallsKeepAUnitOut() {
    Rng rng(4);
    std::vector<Orca::Line> lines, scratch;
    int cases = 0, entered = 0, without = 0;
    for (int trial = 0; trial < 400; ++trial) {
        const float cell = trial % 3 == 0 ? 0.5f : (trial % 3 == 1 ? 1.0f : 2.0f);
        Room room(10, 9, cell, trial % 2 == 0 ? NavBounds::Plane::XZ : NavBounds::Plane::XY);
        room.bounds.origin = trial % 4 < 2 ? glm::vec3(0.0f) : glm::vec3(-3.0f, 7.0f, 2.0f);
        for (int w = 0; w < 25; ++w) room.wall(rng.below(10), rng.below(9));
        const float horizon = 0.5f;
        const float maxSpeed = 4.0f * cell / horizon * rng.between(0.2f, 1.0f);  // reach of at most four cells
        for (int k = 0; k < 40; ++k) {
            const float gx = rng.between(0.0f, 10.0f);
            const float gy = rng.between(0.0f, 9.0f);
            if (room.map.Blocked(static_cast<uint32_t>(gx), static_cast<uint32_t>(gy))) continue;
            const float ox = room.bounds.origin.x;
            const bool xyPlane = room.bounds.plane == NavBounds::Plane::XY;
            const glm::vec2 at(ox + gx * cell, xyPlane ? room.bounds.origin.y - gy * cell : room.bounds.origin.z + gy * cell);
            lines = wallLines(room, at, maxSpeed, horizon);
            const glm::vec2 preferred = rng.vec(maxSpeed);
            const glm::vec2 v = Orca::Solve(lines, lines.size(), maxSpeed, preferred, scratch);
            const glm::vec2 loose = Orca::Solve({}, 0, maxSpeed, preferred, scratch);
            ++cases;
            bool hit = false, hitLoose = false;
            for (int i = 1; i <= 40; ++i) {
                const float t = horizon * static_cast<float>(i) / 40.0f;
                hit = hit || room.inside(at + v * t, 2e-3f);
                hitLoose = hitLoose || room.inside(at + loose * t, 2e-3f);
            }
            entered += hit ? 1 : 0;
            without += hitLoose ? 1 : 0;
        }
    }
    CHECK_MSG(cases > 8000, std::to_string(cases));
    CHECK_MSG(entered == 0, std::to_string(entered) + " of " + std::to_string(cases) + " end up in a wall");
    // The control: without the wall lines many do.
    CHECK_MSG(without > 500, std::to_string(without));
}

void runTests() {
    testPairLineByHand();
    testPairLineAgreesWithTheReference();
    testTheTheoremHolds();
    testSolveByHand();
    testSolveAgreesWithTheReference();
    testWallsByHand();
    testWallsKeepAUnitOut();
}

TEST_MAIN("test_crowd", 10)

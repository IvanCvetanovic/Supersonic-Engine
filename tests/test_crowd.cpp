// Local avoidance and the crowd store (card HS6): the half-plane of a pair against a reference made from angles, the paper's no-collision
// theorem, the linear program against an enumeration of every candidate, the wall half-planes, the store, the parallel solve, the movement
// system with a crowd, a pinned 500-unit run at three pool sizes, and a replay. CPU only, no device.

#include "TestHarness.hpp"

#include "core/Application.hpp"
#include "core/Components.hpp"
#include "core/CrowdAvoidance.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityLookup.hpp"
#include "core/FlowFieldCache.hpp"
#include "core/HeadlessRun.hpp"
#include "core/Input.hpp"
#include "core/JobSystem.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/NavClearance.hpp"
#include "core/NavCostMap.hpp"
#include "core/NavGrid.hpp"
#include "core/NavSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateHash.hpp"

#include <entt/entt.hpp>

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <sstream>
#include <numeric>
#include <optional>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

// A small fixed generator of its own, so the random cases are the same on every run and compiler. That holds only while no two draws share
// one expression that leaves their order open (a call's arguments, two operands): GCC 13 and Clang 18 take them in different orders and then
// build different worlds. Each draw has its own statement, and where GCC's order was not the written one (the last argument first) the
// statements keep GCC's, which the values here were read with.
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
            if (in > 0.0f) {
                const float past = rng.between(0.0f, 1.0f);
                const float taken = static_cast<float>(rng.below(2));
                v += line.normal * (in + past * taken);
            }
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
    // Due west of the wall by 0.5 m: one half-plane, at most 0.98 m/s toward it over half a second (a skin of a hundredth of a cell).
    std::vector<Orca::Line> lines = wallLines(room, {2.5f, 2.5f}, 4.0f, 0.5f);
    CHECK_EQ(lines.size(), size_t{1});
    CHECK_MSG(near(lines.at(0).normal, {-1, 0}, 1e-5f), show(lines.at(0).normal));
    CHECK_NEAR(depth(lines.at(0), {0.98f, 3.0f}), 0.0f);
    CHECK(depth(lines.at(0), {1.0f, 0.0f}) > 0.0f);
    // Touching it, a unit may not come closer, and is not asked to leave.
    lines = wallLines(room, {2.999f, 2.5f}, 4.0f, 0.5f);
    CHECK_EQ(lines.size(), size_t{1});
    CHECK_NEAR(depth(lines.at(0), {0.0f, 1.0f}), 0.0f);
    CHECK(depth(lines.at(0), {0.01f, 0.0f}) > 0.0f);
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
        for (int w = 0; w < 25; ++w) {
            const uint32_t y = rng.below(9);  // y first: see Rng
            const uint32_t x = rng.below(10);
            room.wall(x, y);
        }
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

// ---- the store ------------------------------------------------------------------------------------------------------------------------

struct Person {
    uint64_t key{0};
    glm::vec2 position{0.0f};
    glm::vec2 velocity{0.0f};
    glm::vec2 preferred{0.0f};
    float radius{0.4f};
    float maxSpeed{4.0f};
};

// A crowd of random people in a square of `span` metres each way, a third of them idle.
static std::vector<Person> crowd(Rng& rng, size_t count, float span) {
    std::vector<Person> people(count);
    for (size_t i = 0; i < count; ++i) {
        Person& p = people[i];
        p.key = 1000 + i * 7 + rng.below(7);
        p.position = rng.vec(span);
        p.radius = rng.between(0.2f, 0.7f);
        p.maxSpeed = rng.below(20) == 0 ? 0.0f : rng.between(1.0f, 4.0f);
        if (rng.below(3) != 0) {
            p.velocity = rng.vec(1.0f);
            p.preferred = rng.vec(2.0f);
        }
    }
    return people;
}

static void fill(CrowdStore& store, const std::vector<Person>& people, const std::vector<size_t>& order) {
    store.Clear();
    for (const size_t i : order) {
        const Person& p = people[i];
        store.Add(p.key, p.position, p.velocity, p.preferred, p.radius, p.maxSpeed);
    }
}

static std::vector<size_t> inOrder(size_t count) {
    std::vector<size_t> order(count);
    std::iota(order.begin(), order.end(), size_t{0});
    return order;
}

// Everybody within reach of i, nearest first by (squared distance, key), cut at k: no grid.
static std::vector<size_t> bruteNeighbours(const std::vector<Person>& people, size_t i, const CrowdSettings& settings, size_t k) {
    std::vector<std::pair<double, uint64_t>> found;
    for (size_t j = 0; j < people.size(); ++j) {
        if (j == i) continue;
        const double dx = static_cast<double>(people[j].position.x) - people[i].position.x;
        const double dy = static_cast<double>(people[j].position.y) - people[i].position.y;
        const double d2 = dx * dx + dy * dy;
        const double reach = static_cast<double>(settings.neighbourDistance + people[i].radius) + people[j].radius;
        if (d2 <= reach * reach) found.push_back({d2, j});
    }
    std::sort(found.begin(), found.end(), [&people](const auto& a, const auto& b) {
        return a.first != b.first ? a.first < b.first : people[a.second].key < people[b.second].key;
    });
    std::vector<size_t> out;
    for (size_t n = 0; n < found.size() && n < k; ++n) out.push_back(static_cast<size_t>(found[n].second));
    return out;
}

// The whole solve, by hand, from the definition: the slow reference.
static std::vector<glm::vec2> byHand(const std::vector<Person>& people, const CrowdSettings& s, float dt, size_t k) {
    const auto idle = [](const Person& p) { return p.velocity == glm::vec2(0.0f) && p.preferred == glm::vec2(0.0f); };
    std::vector<std::vector<size_t>> near(people.size());
    std::vector<bool> skip(people.size());
    for (size_t i = 0; i < people.size(); ++i) {
        near[i] = bruteNeighbours(people, i, s, k);
        bool still = idle(people[i]);
        for (const size_t j : near[i]) {
            still = still && idle(people[j]) && len(people[j].position - people[i].position) >= people[i].radius + people[j].radius;
        }
        skip[i] = still;
    }
    std::vector<glm::vec2> out(people.size(), glm::vec2(0.0f));
    std::vector<Orca::Line> lines, scratch;
    for (size_t i = 0; i < people.size(); ++i) {
        if (skip[i]) continue;
        const Person& p = people[i];
        lines.clear();
        for (const size_t j : near[i]) {
            const Person& q = people[j];
            Orca::Pair pair;
            pair.relativePosition = q.position - p.position;
            pair.relativeVelocity = p.velocity - q.velocity;
            pair.velocity = p.velocity;
            pair.combinedRadius = p.radius + q.radius;
            pair.horizon = s.timeHorizon;
            pair.dt = dt;
            pair.share = (q.maxSpeed == 0.0f || skip[j]) ? 1.0f : 0.5f;
            pair.selfKey = p.key;
            pair.otherKey = q.key;
            lines.push_back(Orca::PairLine(pair));
        }
        glm::vec2 wanted = p.preferred;
        bool blocked = false;
        for (const Orca::Line& line : lines) blocked = blocked || depth(line, wanted) > 0.0f;
        if (blocked) wanted += glm::vec2(wanted.y, -wanted.x) * s.sideBias;
        out[i] = Orca::Solve(lines, 0, p.maxSpeed, wanted, scratch);
    }
    return out;
}

static bool sameBits(const glm::vec2& a, const glm::vec2& b) { return std::memcmp(&a, &b, sizeof(a)) == 0; }

static void testTheStoreAgainstTheReference() {
    Rng rng(5);
    CrowdStore store;
    size_t units = 0, wrongNeighbours = 0, wrongVelocity = 0, oneFewer = 0, different = 0, skipped = 0, moved = 0;
    for (int trial = 0; trial < 24; ++trial) {
        const size_t count = trial < 4 ? 2 + trial : 200 + static_cast<size_t>(trial) * 6;
        std::vector<Person> people = crowd(rng, count, trial % 3 == 0 ? 6.0f : 40.0f);
        if (trial % 2 == 0) {
            for (size_t i = 0; i < count; i += 2) people[i].preferred = people[i].velocity = glm::vec2(0.0f);
        }
        fill(store, people, inOrder(count));
        store.Solve(NavBounds{}, 0.05f);
        const std::vector<glm::vec2> expect = byHand(people, store.settings, 0.05f, store.settings.maxNeighbours);
        const std::vector<glm::vec2> fewer = byHand(people, store.settings, 0.05f, store.settings.maxNeighbours - 1);
        for (size_t i = 0; i < count; ++i) {
            const std::vector<size_t> near = bruteNeighbours(people, i, store.settings, store.settings.maxNeighbours);
            const std::span<const uint32_t> got = store.Neighbours(i);
            const bool same = got.size() == near.size() && std::equal(near.begin(), near.end(), got.begin());
            wrongNeighbours += same ? 0 : 1;
            wrongVelocity += sameBits(store.Velocity(i), expect[i]) ? 0 : 1;
            oneFewer += bruteNeighbours(people, i, store.settings, store.settings.maxNeighbours - 1).size() != got.size() ? 1 : 0;
            different += sameBits(store.Velocity(i), fewer[i]) ? 0 : 1;
            skipped += store.Skipped(i) ? 1 : 0;
            moved += store.Velocity(i) != glm::vec2(0.0f) ? 1 : 0;
            ++units;
        }
    }
    CHECK_MSG(wrongNeighbours == 0, std::to_string(wrongNeighbours) + " of " + std::to_string(units));
    CHECK_MSG(wrongVelocity == 0, std::to_string(wrongVelocity) + " of " + std::to_string(units));
    // The controls: a reference with one neighbour fewer is told apart, and the cases are not trivial.
    CHECK_MSG(oneFewer > units / 4, std::to_string(oneFewer));
    CHECK_MSG(different > 20, std::to_string(different));
    CHECK_MSG(skipped > 100 && moved > units / 2, std::to_string(skipped) + " skipped, " + std::to_string(moved) + " moved");
}

static void testTheOrderOfAddingDoesNotMatter() {
    Rng rng(6);
    const std::vector<Person> people = crowd(rng, 300, 12.0f);
    CrowdStore store;
    fill(store, people, inOrder(people.size()));
    store.Solve(NavBounds{}, 0.05f);
    std::vector<glm::vec2> first;
    for (size_t i = 0; i < people.size(); ++i) first.push_back(store.Velocity(i));
    std::vector<size_t> order = inOrder(people.size());
    for (size_t i = order.size(); i > 1; --i) std::swap(order[i - 1], order[rng.below(static_cast<uint32_t>(i))]);
    fill(store, people, order);
    store.Solve(NavBounds{}, 0.05f);
    size_t differ = 0;
    for (size_t slot = 0; slot < order.size(); ++slot) differ += sameBits(store.Velocity(slot), first[order[slot]]) ? 0 : 1;
    CHECK_EQ(differ, size_t{0});
}

static void testTheStoreRules() {
    CrowdStore store;
    CHECK_EQ(store.Size(), size_t{0});
    store.Solve(NavBounds{}, 0.05f);  // nobody
    // Two idle units far apart are skipped; one idle beside an approaching one is not.
    store.Add(1, {0, 0}, {0, 0}, {0, 0}, 0.4f, 4.0f);
    store.Add(2, {1, 0}, {0, 0}, {0, 0}, 0.4f, 4.0f);
    store.Add(3, {30, 0}, {0, 0}, {0, 0}, 0.4f, 4.0f);
    store.Add(4, {33, 0}, {-3, 0}, {-3, 0}, 0.4f, 4.0f);
    store.Solve(NavBounds{}, 0.05f);
    CHECK(store.Skipped(0) && store.Skipped(1));
    CHECK(!store.Skipped(2) && !store.Skipped(3));
    CHECK(store.Velocity(0) == glm::vec2(0.0f));
    CHECK(store.Velocity(2).x < 0.0f);  // the idle one makes way
    // Two idle units that overlap are solved and separate.
    store.Clear();
    store.Add(1, {0, 0}, {0, 0}, {0, 0}, 0.4f, 4.0f);
    store.Add(2, {0.3f, 0}, {0, 0}, {0, 0}, 0.4f, 4.0f);
    store.Solve(NavBounds{}, 0.05f);
    CHECK(!store.Skipped(0) && !store.Skipped(1));
    CHECK(store.Velocity(0).x < 0.0f && store.Velocity(1).x > 0.0f);
    // Zero neighbours asked for: the wanted velocity, to the bit (walls only).
    store.settings.maxNeighbours = 0;
    store.Clear();
    store.Add(1, {0, 0}, {1, 0}, {1.25f, -0.5f}, 0.4f, 4.0f);
    store.Add(2, {1, 0}, {-1, 0}, {-1, 0}, 0.4f, 4.0f);
    store.Solve(NavBounds{}, 0.05f);
    CHECK(store.Neighbours(0).empty());
    CHECK(store.Velocity(0) == glm::vec2(1.25f, -0.5f));
    // More than the cap asked for: the cap.
    store.settings.maxNeighbours = 1000;
    store.Clear();
    for (uint64_t i = 0; i < 100; ++i) store.Add(i + 1, {static_cast<float>(i) * 0.01f, 0}, {0, 0}, {1, 0}, 0.1f, 4.0f);
    store.Solve(NavBounds{}, 0.05f);
    CHECK_EQ(store.Neighbours(0).size(), size_t{CrowdStore::kMaxNeighbours});
    // Numbers that are not finite: the unit takes no part, and nothing that leaves is not finite.
    store.settings = CrowdSettings{};
    store.Clear();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    store.Add(1, {nan, 0}, {1, 0}, {1, 0}, 0.4f, 4.0f);
    store.Add(2, {0, 0}, {nan, 0}, {1, nan}, nan, 4.0f);
    store.Add(3, {0.5f, 0}, {0, 0}, {-1, 0}, -1.0f, -2.0f);
    store.Solve(NavBounds{}, 0.05f);
    CHECK(store.Neighbours(0).empty() && store.Velocity(0) == glm::vec2(0.0f));
    CHECK(store.Velocity(2) == glm::vec2(0.0f));
    CHECK(std::isfinite(store.Velocity(1).x) && std::isfinite(store.Velocity(1).y));
    // A tick that is not positive moves nobody.
    store.Solve(NavBounds{}, 0.0f);
    CHECK(store.Velocity(1) == glm::vec2(0.0f));
}

// One unit parked far off (a unit left at the other end of the map) does not make everyone's search walk everyone else.
static void testAFarAwayUnitDoesNotMakeTheSearchDearer() {
    std::vector<Person> people;
    for (int y = 0; y < 55; ++y) {
        for (int x = 0; x < 55; ++x) {
            Person person;
            person.position = {static_cast<float>(x) * 1.5f, static_cast<float>(y) * 1.5f};
            person.preferred = {1.0f, 0.0f};
            people.push_back(person);
        }
    }
    CrowdStore store;
    std::vector<std::vector<uint32_t>> near;
    fill(store, people, inOrder(people.size()));
    store.Solve(NavBounds{}, 0.05f);
    const size_t crowded = store.Examined();
    for (size_t i = 0; i < people.size(); ++i) near.emplace_back(store.Neighbours(i).begin(), store.Neighbours(i).end());
    CHECK_MSG(crowded < people.size() * 150, std::to_string(crowded));
    for (const float far : {3000.0f, 1.0e5f, 1.0e30f, -1.0e30f}) {
        std::vector<Person> with = people;
        Person parked;
        parked.position = {far, far};
        with.push_back(parked);
        fill(store, with, inOrder(with.size()));
        store.Solve(NavBounds{}, 0.05f);
        CHECK_MSG(store.Examined() < crowded + 200, std::to_string(store.Examined()) + " with a unit at " + std::to_string(far) + ", " +
                                                        std::to_string(crowded) + " without");
        size_t differ = 0;
        for (size_t i = 0; i < people.size(); ++i) {
            differ += std::equal(near[i].begin(), near[i].end(), store.Neighbours(i).begin(), store.Neighbours(i).end()) ? 0 : 1;
        }
        CHECK_EQ(differ, size_t{0});
        CHECK(store.Neighbours(people.size()).empty());
    }
}

static void testThePoolSizeDoesNotMatter() {
    Rng rng(7);
    const std::vector<Person> people = crowd(rng, 700, 25.0f);  // eleven groups
    Room room(60, 60, 1.0f);
    room.bounds.origin = {-30.0f, 0.0f, -30.0f};
    for (int w = 0; w < 300; ++w) {
        const uint32_t y = rng.below(60);  // y first: see Rng
        const uint32_t x = rng.below(60);
        room.wall(x, y);
    }
    const auto run = [&people, &room](float speedOfOne) {
        CrowdStore store;
        store.Clear();
        for (size_t i = 0; i < people.size(); ++i) {
            const Person& p = people[i];
            store.Add(p.key, p.position, p.velocity, p.preferred, p.radius, i == 3 ? speedOfOne : p.maxSpeed, &room.map);
        }
        store.Solve(room.bounds, 0.05f);
        std::vector<glm::vec2> out;
        for (size_t i = 0; i < people.size(); ++i) out.push_back(store.Velocity(i));
        return out;
    };
    const auto equal = [](const std::vector<glm::vec2>& a, const std::vector<glm::vec2>& b) {
        return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(glm::vec2)) == 0;
    };
    JobSystem::Shutdown();
    const std::vector<glm::vec2> inlined = run(4.0f);
    for (const unsigned threads : {1u, 3u}) {
        JobSystem::Initialize(threads);
        for (int i = 0; i < 5; ++i) CHECK_MSG(equal(run(4.0f), inlined), std::to_string(threads) + " workers");
        CHECK_MSG(!equal(run(0.5f), inlined), "the comparison sees a changed unit");
        JobSystem::Shutdown();
    }
}

// Sixteen units in a walled field for a long time, going to new places. `nudge` is added to what unit 5 prefers, on both axes, from tick 3
// to the end: the control of the comparison. One tick is not enough. A velocity that the solve has decided by walls and neighbours does not
// move with what was preferred, and about two in five single-tick nudges along x changed nothing in this run.
static uint64_t soak(int ticks, float nudge, int* outOfBounds, int* tooFast) {
    Rng rng(8);
    Room room(14, 14, 1.0f);
    for (int w = 0; w < 24; ++w) {
        const uint32_t y = 2 + rng.below(10);  // y first: see Rng
        const uint32_t x = 2 + rng.below(10);
        room.wall(x, y);
    }
    CrowdStore store;
    struct Walker {
        glm::vec2 position{0.0f}, velocity{0.0f}, goal{0.0f};
    };
    const auto openPlace = [&rng, &room] {
        for (;;) {
            const float x = rng.between(0.0f, 14.0f);
            const float y = rng.between(0.0f, 14.0f);
            if (!room.map.Blocked(static_cast<uint32_t>(x), static_cast<uint32_t>(y))) return glm::vec2(x, y);
        }
    };
    std::vector<Walker> walkers(16);
    for (Walker& w : walkers) w.position = openPlace();
    uint64_t hash = 1469598103934665603ull;
    const float dt = 0.05f;
    for (int tick = 0; tick < ticks; ++tick) {
        store.Clear();
        for (size_t i = 0; i < walkers.size(); ++i) {
            Walker& w = walkers[i];
            if (tick % 200 == static_cast<int>(i) * 7 % 200) w.goal = openPlace();
            const glm::vec2 way = w.goal - w.position;
            const float d = len(way);
            glm::vec2 preferred = d > 0.3f ? way * (3.0f / d) : glm::vec2(0.0f);
            if (i == 5 && tick >= 3) preferred += glm::vec2(nudge);
            store.Add(i + 1, w.position, w.velocity, preferred, 0.3f, 3.0f, &room.map);
        }
        store.Solve(room.bounds, dt);
        for (size_t i = 0; i < walkers.size(); ++i) {
            Walker& w = walkers[i];
            w.velocity = store.Velocity(i);
            if (!(len(w.velocity) <= 3.0f * (1.0f + 1e-3f))) ++*tooFast;
            w.position += w.velocity * dt;
            if (room.inside(w.position, 1e-3f)) ++*outOfBounds;
            uint32_t bits[2];
            std::memcpy(bits, &w.position, sizeof(bits));
            hash = (hash ^ bits[0]) * 1099511628211ull;
            hash = (hash ^ bits[1]) * 1099511628211ull;
        }
    }
    return hash;
}

static void testSoak() {
    int out = 0, fast = 0;
    const uint64_t first = soak(100000, 0.0f, &out, &fast);
    CHECK_EQ(out, 0);
    CHECK_EQ(fast, 0);
    int out2 = 0, fast2 = 0;
    CHECK_EQ(soak(100000, 0.0f, &out2, &fast2), first);
    CHECK_MSG(soak(100000, 1e-3f, &out2, &fast2) != first, "a changed input is seen");
}

// ---- the movement system with a crowd --------------------------------------------------------------------------------------------------

namespace {

constexpr float kStep = 0.05f;
// Five hundred units, 600 ticks, two armies and a field between them, read on GCC 13.3. It moves only when the avoidance or the movement moves.
// Moved once, with the review fix that writes a turning unit's yaw (UPGRADING, HS6): three units that turn on the spot and give up face
// their heading now.
constexpr uint64_t kCrowdPin = 541505962062787365ull;

// A square of ground with a grid, an optional wall with a gap, and units on it.
struct Park {
    NavGrid grid;
    NavClearance classes;
    FlowFieldCache flows;
    CrowdStore store;
    NavAgentWorld world;
    entt::registry registry;
    std::vector<entt::entity> units;

    Park(uint32_t width, uint32_t height, bool crowd) {
        CHECK(grid.Resize(width, height));
        world.grid = &grid;
        world.classes = &classes;
        world.flows = &flows;
        if (crowd) world.crowd = &store;
        EntityIds::Attach(registry);
    }
    entt::entity add(const glm::vec2& at) {
        const entt::entity e = registry.create();
        registry.emplace<TransformComponent>(e).position = {at.x, 0.0f, at.y};
        registry.emplace<NavAgentComponent>(e);
        EntityIds::Assign(registry, e);
        units.push_back(e);
        return e;
    }
    void tick() {
        NavAgentSystem::Update(registry, world, kStep);
        flows.Step(400);
    }
    glm::vec2 at(entt::entity e) const {
        const glm::vec3 p = registry.get<TransformComponent>(e).position;
        return {p.x, p.z};
    }
    const NavAgentComponent::State& state(entt::entity e) const { return registry.get<NavAgentComponent>(e).state; }
    // The overlap of every pair, summed.
    float overlap() const {
        float sum = 0.0f;
        for (size_t i = 0; i < units.size(); ++i) {
            for (size_t j = i + 1; j < units.size(); ++j) {
                const float d = len(at(units[i]) - at(units[j]));
                sum += std::max(0.0f, registry.get<NavAgentComponent>(units[i]).radius + registry.get<NavAgentComponent>(units[j]).radius - d);
            }
        }
        return sum;
    }
    float closest() const {
        float best = 1e9f;
        for (size_t i = 0; i < units.size(); ++i) {
            for (size_t j = i + 1; j < units.size(); ++j) best = std::min(best, len(at(units[i]) - at(units[j])));
        }
        return best;
    }
};

struct Swap {
    float closest{1e9f};
    int arrived{0};
};

// Two units that change places across an open field.
Swap swap(bool crowd, float sideBias) {
    Park park(24, 24, crowd);
    park.store.settings.sideBias = sideBias;
    // Near enough to see each other before they are up to speed, and with no turn limit (turning from the +Z a unit starts facing would break the
    // symmetry the side bias is there for).
    const entt::entity a = park.add({10.0f, 12.0f});
    const entt::entity b = park.add({14.0f, 12.0f});
    for (const entt::entity unit : park.units) park.registry.get<NavAgentComponent>(unit).maxTurnRate = 0.0f;
    CHECK(NavAgentSystem::MoveTo(park.registry, a, {14.0f, 0, 12.0f}));
    CHECK(NavAgentSystem::MoveTo(park.registry, b, {10.0f, 0, 12.0f}));
    Swap out;
    for (int t = 0; t < 400; ++t) {
        park.tick();
        out.closest = std::min(out.closest, park.closest());
    }
    for (const entt::entity unit : park.units) out.arrived += park.state(unit).status == NavAgentComponent::Status::Arrived ? 1 : 0;
    return out;
}

} // namespace

static void testTwoUnitsPassEachOther() {
    const Swap with = swap(true, 0.01f);
    CHECK_MSG(with.closest > 0.72f, std::to_string(with.closest));
    CHECK_EQ(with.arrived, 2);
    // Without a crowd they walk through each other.
    CHECK_MSG(swap(false, 0.01f).closest < 0.2f, "the control");
    // And with no side bias two that face each other only brake.
    CHECK_MSG(swap(true, 0.0f).arrived == 0, "the control for the side bias");
}

static void testACrowdSentToOnePointDoesNotStack() {
    const auto run = [](bool crowd) {
        Park park(30, 30, crowd);
        for (int i = 0; i < 60; ++i) {
            const entt::entity unit = park.add({3.0f + static_cast<float>(i % 10) * 2.4f, 3.0f + static_cast<float>(i / 10) * 2.4f});
            CHECK(NavAgentSystem::MoveTo(park.registry, unit, {15.0f, 0, 15.0f}));
        }
        for (int t = 0; t < 600; ++t) park.tick();
        int arrived = 0;
        for (const entt::entity unit : park.units) arrived += park.state(unit).status == NavAgentComponent::Status::Arrived ? 1 : 0;
        return std::pair<float, int>(park.overlap(), arrived);
    };
    const auto with = run(true);
    const auto without = run(false);
    CHECK_MSG(with.first * 5.0f < without.first, std::to_string(with.first) + " against " + std::to_string(without.first));
    CHECK_MSG(with.second > 30, std::to_string(with.second) + " of 60 arrived");
}

static void testAnIdleUnitMakesWayWithoutTurning() {
    for (const bool crowd : {true, false}) {
        // A mover already at speed, too near to stop or to go round alone: the idle one has to take half of it.
        Park park(24, 24, crowd);
        const entt::entity mover = park.add({10.4f, 12.1f});
        const entt::entity idler = park.add({12.0f, 12.0f});
        park.registry.get<TransformComponent>(idler).rotation.y = 0.5f;
        CHECK(NavAgentSystem::MoveTo(park.registry, mover, {18.0f, 0, 12.1f}));
        park.registry.get<NavAgentComponent>(mover).state.velocity = {4.0f, 0.0f};
        park.registry.get<NavAgentComponent>(mover).state.heading = {1.0f, 0.0f};
        float closest = 1e9f;
        for (int t = 0; t < 400; ++t) {
            park.tick();
            closest = std::min(closest, park.closest());
        }
        const bool moved = len(park.at(idler) - glm::vec2(12.0f, 12.0f)) > 0.1f;
        CHECK_EQ(park.registry.get<TransformComponent>(idler).rotation.y, 0.5f);
        CHECK(park.state(idler).heading == glm::vec2(0.0f));
        CHECK(park.state(mover).status == NavAgentComponent::Status::Arrived);
        if (crowd) {
            CHECK_MSG(moved && closest > 0.72f, std::to_string(closest));
        } else {
            CHECK_MSG(!moved && closest < 0.3f, "the control: " + std::to_string(closest));
        }
    }
}

static void testTwoUnitsOnOneSpotSeparate() {
    for (const bool crowd : {true, false}) {
        Park park(24, 24, crowd);
        park.add({12.0f, 12.0f});
        park.add({12.0f, 12.0f});
        for (int t = 0; t < 60; ++t) park.tick();
        if (crowd) CHECK_MSG(park.closest() > 0.75f, std::to_string(park.closest()));
        else CHECK_MSG(park.closest() == 0.0f, "the control");
        for (const entt::entity unit : park.units) CHECK(park.state(unit).velocity == glm::vec2(0.0f) || park.closest() > 0.7f);
    }
}

static void testACrowdGoesThroughAGap() {
    for (const bool crowd : {true, false}) {
        Park park(20, 11, crowd);
        // A queue at the gap can hold a unit still for longer than HS5's patience: that rule is off below, so it is the avoidance that is read.
        for (uint32_t y = 0; y < 11; ++y) {
            if (y != 5) CHECK(park.grid.SetCost(9, y, NavGrid::kBlocked));
        }
        for (int i = 0; i < 12; ++i) {
            const entt::entity unit = park.add({1.5f + static_cast<float>(i % 3), 3.5f + static_cast<float>(i / 3)});
            park.registry.get<NavAgentComponent>(unit).stuckSeconds = 0.0f;
            CHECK(NavAgentSystem::FlowTo(park.registry, unit, {16.5f, 0, 5.5f}));
        }
        int inWall = 0;
        float worst = 0.0f;
        for (int t = 0; t < 900; ++t) {
            park.tick();
            for (const entt::entity unit : park.units) {
                uint32_t x = 0, y = 0;
                const glm::vec3 p = park.registry.get<TransformComponent>(unit).position;
                const NavCostMap& map = park.grid.CostMap();
                if (!park.world.bounds.CellAt(p, map.Width(), map.Height(), x, y) || map.Blocked(x, y)) ++inWall;
            }
            worst = std::max(worst, park.overlap());
        }
        int through = 0;
        for (const entt::entity unit : park.units) through += park.at(unit).x > 10.0f ? 1 : 0;
        CHECK_EQ(inWall, 0);
        CHECK_MSG(through == 12, std::to_string(through) + " of 12 through, crowd " + std::to_string(crowd));
        if (crowd) CHECK_MSG(worst < 2.0f, std::to_string(worst));
        else CHECK_MSG(worst > 4.0f, "the control: " + std::to_string(worst));
    }
}

// Two streams meeting in a gap one cell wide, too narrow for two to pass: the avoidance has no priorities, so it jams (a documented limit, see
// card HS6), but units that never give up do all get through in the end.
static void testTwoStreamsThroughANarrowGapClearInTheEnd() {
    Park park(30, 15, true);
    for (uint32_t y = 0; y < 15; ++y) {
        if (y != 7) CHECK(park.grid.SetCost(15, y, NavGrid::kBlocked));
    }
    const auto send = [&park](float x, float z, float goalX) {
        const entt::entity unit = park.add({x, z});
        park.registry.get<NavAgentComponent>(unit).stuckSeconds = 0.0f;
        const NavRoute route = NavSystem::FindRoute(park.grid, park.world.bounds, {x, 0, z}, {goalX, 0, z});
        CHECK(route.found);
        CHECK(NavAgentSystem::FollowPath(park.registry, unit, route.waypoints));
        return unit;
    };
    std::vector<entt::entity> leftward;
    std::vector<entt::entity> rightward;
    for (int i = 0; i < 12; ++i) {
        const float x = 3.5f + static_cast<float>(i % 3) * 1.2f;
        const float z = 3.5f + static_cast<float>(i / 3) * 2.0f;
        const float back = static_cast<float>(i % 3);
        rightward.push_back(send(x, z, 26.5f - back));
        leftward.push_back(send(30.0f - x, z, 3.5f + back));
    }
    const auto across = [&park, &rightward, &leftward] {
        int count = 0;
        for (const entt::entity unit : rightward) count += park.at(unit).x > 16.0f ? 1 : 0;
        for (const entt::entity unit : leftward) count += park.at(unit).x < 15.0f ? 1 : 0;
        return count;
    };
    for (int t = 0; t < 6000 && across() < 24; ++t) park.tick();
    CHECK_EQ(across(), 24);
}

// A unit with nobody and nothing near moves as it did before there was a crowd, to the bit.
static void testALoneUnitMovesAsBefore() {
    const auto run = [](bool crowd) {
        Park park(64, 64, crowd);
        const entt::entity unit = park.add({30.3f, 30.7f});
        std::vector<glm::vec3> out;
        CHECK(NavAgentSystem::MoveTo(park.registry, unit, {40.1f, 0, 25.9f}));
        for (int t = 0; t < 200; ++t) {
            if (t == 30) NavAgentSystem::MoveTo(park.registry, unit, {20.7f, 0, 35.3f});
            park.tick();
            out.push_back(park.registry.get<TransformComponent>(unit).position);
        }
        return out;
    };
    const std::vector<glm::vec3> with = run(true);
    const std::vector<glm::vec3> without = run(false);
    CHECK(with.size() == without.size() && std::memcmp(with.data(), without.data(), with.size() * sizeof(glm::vec3)) == 0);
}

// ---- the pinned run, at three pool sizes ------------------------------------------------------------------------------------------------

static uint64_t bigBattle(float speedOfOne) {
    Park park(72, 56, true);
    for (uint32_t y = 0; y < 56; ++y) {
        if (y % 14 >= 6) CHECK(park.grid.SetCost(36, y, NavGrid::kBlocked));
    }
    for (int i = 0; i < 500; ++i) {
        const bool left = i % 2 == 0;
        const int n = i / 2;  // 0 to 249, ten columns of twenty-five
        const float x = left ? 3.0f + static_cast<float>(n % 10) * 1.1f : 68.0f - static_cast<float>(n % 10) * 1.1f;
        const float z = 4.0f + static_cast<float>(n / 10) * 2.0f;
        const entt::entity unit = park.add({x, z});
        if (i == 3) park.registry.get<NavAgentComponent>(unit).maxSpeed = speedOfOne;
        if (i % 3 == 0) park.registry.get<NavAgentComponent>(unit).stuckSeconds = 0.0f;  // the others give up in a jam, which is pinned too
        const glm::vec3 goal(left ? 60.0f : 12.0f, 0.0f, z);
        if (i % 5 == 0) {
            CHECK(NavAgentSystem::FlowTo(park.registry, unit, glm::vec3(goal.x, 0.0f, 28.0f)));
        } else {
            CHECK(NavAgentSystem::MoveTo(park.registry, unit, goal));
        }
    }
    for (int t = 0; t < 600; ++t) park.tick();
    return StateHash::Compute(park.registry);
}

static void testThePinnedRunAtThreePoolSizes() {
    JobSystem::Shutdown();
    const uint64_t inlined = bigBattle(4.0f);
    CHECK_MSG(inlined == kCrowdPin, "the hash is " + std::to_string(inlined));
    for (const unsigned threads : {1u, 3u}) {
        JobSystem::Initialize(threads);
        const uint64_t pooled = bigBattle(4.0f);
        CHECK_MSG(pooled == inlined, std::to_string(threads) + " workers: " + std::to_string(pooled));
        JobSystem::Shutdown();
    }
    CHECK_MSG(bigBattle(4.001f) != inlined, "the control: one unit a little faster");
}

// ---- a replay ---------------------------------------------------------------------------------------------------------------------------

namespace {

// What a game does: orders on the first tick, then the movement system with its crowd and the fields' work, every tick.
class CrowdLayer : public EngineLayer {
public:
    explicit CrowdLayer(float speed) : m_speed(speed) {
        CHECK(m_grid.Resize(40, 40));
        for (uint32_t y = 10; y < 30; ++y) m_grid.SetCost(20, y, NavGrid::kBlocked);
        m_world.grid = &m_grid;
        m_world.classes = &m_classes;
        m_world.flows = &m_cache;
        m_world.crowd = &m_store;
    }
    const char* Name() const override { return "crowd"; }
    void OnFixedUpdate(entt::registry& registry, float fixedDelta) override {
        if (++m_ticks == 1) {
            for (int i = 0; i < 150; ++i) {
                const entt::entity unit = EntityLookup::FindByName(registry, "Unit " + std::to_string(i));
                if (unit == entt::null) continue;
                registry.get<NavAgentComponent>(unit).maxSpeed = m_speed;
                const glm::vec3 at = registry.get<TransformComponent>(unit).position;
                NavAgentSystem::MoveTo(registry, unit, {40.0f - at.x, 0, at.z});
            }
        }
        NavAgentSystem::Update(registry, m_world, fixedDelta);
        m_cache.Step(64);
    }

private:
    float m_speed;
    NavGrid m_grid;
    NavClearance m_classes;
    FlowFieldCache m_cache;
    CrowdStore m_store;
    NavAgentWorld m_world;
    uint32_t m_ticks{0};
};

void restProcess() {
    Input::IgnoreLiveDevices(false);
    Input::ClearBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
    Input::BeginTickInput();
    Input::DiscardPendingTickInput();
    Application::ClearQuitRequest();
}

} // namespace

static void testARecordedCrowdReplays() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "ss_hs6_replay";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
    const fs::path scene = root / "crowd.scene";
    {
        entt::registry registry;
        EntityIds::Attach(registry);
        for (int i = 0; i < 150; ++i) {
            const entt::entity e = registry.create();
            registry.emplace<TagComponent>(e, TagComponent{"Unit " + std::to_string(i)});
            const float x = i % 2 == 0 ? 2.5f + static_cast<float>(i / 2 % 5) : 37.5f - static_cast<float>(i / 2 % 5);
            registry.emplace<TransformComponent>(e).position = {x, 0.0f, 3.0f + static_cast<float>(i / 10) * 2.3f};
            registry.emplace<NavAgentComponent>(e);
            EntityIds::Assign(registry, e);
        }
        CHECK(SceneSerializer::Serialize(registry, scene.string()).ok);
    }
    const auto run = [&](const LaunchOptions& options, float speed, std::string& said) {
        restProcess();
        std::ostringstream out, err;
        const int code = RunHeadless(options, nullptr, [speed](SimulationHost& host) { host.PushLayer(std::make_unique<CrowdLayer>(speed)); },
                                     {&out, &err});
        said = out.str() + err.str();
        restProcess();
        return code;
    };
    LaunchOptions record;
    record.headless = true;
    record.scenePath = scene.string();
    record.maxFrames = 300;
    record.fixedDelta = 1.0f / 30.0f;
    record.recordPath = (root / "run.replay").string();
    std::string said;
    JobSystem::Shutdown();
    CHECK_MSG(run(record, 4.0f, said) == 0, said);
    CHECK_MSG(said.find("result=ok") != std::string::npos, said);

    // Recorded with no pool, replayed on one.
    LaunchOptions replay = record;
    replay.maxFrames = 0;
    replay.recordPath.clear();
    replay.replayPath = record.recordPath;
    JobSystem::Initialize(3);
    CHECK_MSG(run(replay, 4.0f, said) == 0, said);
    CHECK_MSG(said.find("Replay reproduced") != std::string::npos, said);
    CHECK_MSG(run(replay, 4.5f, said) == 1, "the control: faster units are not the recorded run: " + said);
    CHECK_MSG(said.find("Replay diverged at tick 60") != std::string::npos, said);
    JobSystem::Shutdown();
    fs::remove_all(root, ec);
}

void runTests() {
    testPairLineByHand();
    testPairLineAgreesWithTheReference();
    testTheTheoremHolds();
    testSolveByHand();
    testSolveAgreesWithTheReference();
    testWallsByHand();
    testWallsKeepAUnitOut();
    testTheStoreAgainstTheReference();
    testTheOrderOfAddingDoesNotMatter();
    testTheStoreRules();
    testAFarAwayUnitDoesNotMakeTheSearchDearer();
    testThePoolSizeDoesNotMatter();
    testSoak();
    testTwoUnitsPassEachOther();
    testACrowdSentToOnePointDoesNotStack();
    testAnIdleUnitMakesWayWithoutTurning();
    testTwoUnitsOnOneSpotSeparate();
    testACrowdGoesThroughAGap();
    testTwoStreamsThroughANarrowGapClearInTheEnd();
    testALoneUnitMovesAsBefore();
    testThePinnedRunAtThreePoolSizes();
    testARecordedCrowdReplays();
}

TEST_MAIN("test_crowd", 13280)

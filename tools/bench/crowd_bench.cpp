// The crowd at the sizes the card (HS6) names: what a tick of avoidance costs for one unit, and a checksum of where everybody ended up.
//
// 2,000 and 5,000 units (and another count with --units), as two armies that cross a field with a few walls in it or as a crowd sent to one
// point. Each tick the preferred velocity points at the unit's goal, the store solves, and every unit moves by its velocity. A row is the
// median tick over the run of the store alone (neighbours, lines and solve, not the movement), in microseconds for one unit, with no pool and
// on the job system, and the same for NavAgentSystem::Update with a crowd (which gathers, plans, avoids and moves). The checksum is of the
// final positions; it must be the same inline and pooled (the program exits 1 if not). Nothing is gated on time.
//
//     cmake -B build -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_BENCHMARKS=ON
//     cmake --build build --target crowd_bench && ./build/tools/bench/crowd_bench [--ticks 120] [--units 3000]
#include "core/Components.hpp"
#include "core/CrowdAvoidance.hpp"
#include "core/EntityIds.hpp"
#include "core/JobSystem.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/NavClearance.hpp"
#include "core/NavGrid.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace Supersonic;

namespace {

constexpr float kDt = 1.0f / 30.0f;

struct Scene {
    bool blob{false};
    float side{0.0f};  // metres of a square field
    std::vector<glm::vec2> start;
    std::vector<glm::vec2> goal;
    NavGrid grid;
    NavBounds bounds;
};

Scene makeScene(uint32_t units, bool blob) {
    Scene s;
    s.blob = blob;
    // About four square metres a unit, rounded up.
    s.side = std::ceil(std::sqrt(static_cast<float>(units) * 4.0f));
    const auto side = static_cast<uint32_t>(s.side);
    s.grid.Resize(side, side);
    for (uint32_t y = 0; y < side; ++y) {
        if (y % 16 >= 6) s.grid.SetCost(side / 2, y, NavGrid::kBlocked);
    }
    const float half = s.side * 0.5f;
    const uint32_t columns = static_cast<uint32_t>(std::max(1.0f, std::floor(half * 0.45f)));
    for (uint32_t i = 0; i < units; ++i) {
        const bool left = i % 2 == 0;
        const uint32_t n = i / 2;
        const float x = left ? 1.0f + static_cast<float>(n % columns) : s.side - 1.0f - static_cast<float>(n % columns);
        const float z = 1.0f + std::fmod(static_cast<float>(n / columns) * 1.05f, s.side - 2.0f);
        s.start.push_back({x, z});
        s.goal.push_back(blob ? glm::vec2(half + 6.0f, half) : glm::vec2(s.side - x, z));
    }
    return s;
}

uint64_t fold(uint64_t hash, const void* data, size_t size) {
    const unsigned char* bytes = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 1099511628211ull;
    return hash;
}

double median(std::vector<double>& times) {
    std::sort(times.begin(), times.end());
    return times.empty() ? 0.0 : times[times.size() / 2];
}

struct Result {
    double microsPerUnit{0.0};
    double overlap{0.0};  // the mean overlap of the nearest pair of each unit, metres, at the end
    uint64_t checksum{1469598103934665603ull};
};

double meanOverlap(const std::vector<glm::vec2>& at, float radius) {
    double sum = 0.0;
    for (size_t i = 0; i < at.size(); ++i) {
        float best = 2.0f * radius;
        for (size_t j = 0; j < at.size(); ++j) {
            if (i == j) continue;
            const glm::vec2 d = at[i] - at[j];
            best = std::min(best, std::sqrt(d.x * d.x + d.y * d.y));
        }
        sum += 2.0f * radius - best;
    }
    return at.empty() ? 0.0 : sum / static_cast<double>(at.size());
}

Result runStore(const Scene& s, int ticks) {
    constexpr float kRadius = 0.4f;
    std::vector<glm::vec2> at = s.start;
    std::vector<glm::vec2> velocity(at.size(), glm::vec2(0.0f));
    CrowdStore store;
    std::vector<double> times;
    for (int t = 0; t < ticks; ++t) {
        store.Clear();
        for (size_t i = 0; i < at.size(); ++i) {
            const glm::vec2 way = s.goal[i] - at[i];
            const float d = std::sqrt(way.x * way.x + way.y * way.y);
            const glm::vec2 preferred = d > 0.5f ? way * (3.0f / d) : glm::vec2(0.0f);
            store.Add(i + 1, at[i], velocity[i], preferred, kRadius, 3.0f, &s.grid.CostMap());
        }
        const auto start = std::chrono::steady_clock::now();
        store.Solve(s.bounds, kDt);
        times.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count());
        for (size_t i = 0; i < at.size(); ++i) {
            velocity[i] = store.Velocity(i);
            at[i] += velocity[i] * kDt;
        }
    }
    Result r;
    r.microsPerUnit = median(times) / static_cast<double>(at.size());
    r.overlap = meanOverlap(at, kRadius);
    r.checksum = fold(r.checksum, at.data(), at.size() * sizeof(glm::vec2));
    return r;
}

Result runSystem(const Scene& s, int ticks) {
    entt::registry registry;
    EntityIds::Attach(registry);
    std::vector<entt::entity> units;
    NavClearance classes;
    CrowdStore store;
    NavAgentWorld world;
    world.bounds = s.bounds;
    world.grid = &s.grid;
    world.classes = &classes;
    world.crowd = &store;
    for (size_t i = 0; i < s.start.size(); ++i) {
        const entt::entity e = registry.create();
        registry.emplace<TransformComponent>(e).position = {s.start[i].x, 0.0f, s.start[i].y};
        NavAgentComponent& agent = registry.emplace<NavAgentComponent>(e);
        agent.stuckSeconds = 0.0f;
        EntityIds::Assign(registry, e);
        NavAgentSystem::MoveTo(registry, e, {s.goal[i].x, 0.0f, s.goal[i].y});
        units.push_back(e);
    }
    std::vector<double> times;
    for (int t = 0; t < ticks; ++t) {
        const auto start = std::chrono::steady_clock::now();
        NavAgentSystem::Update(registry, world, kDt);
        times.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count());
    }
    std::vector<glm::vec2> at;
    for (const entt::entity e : units) {
        const glm::vec3 p = registry.get<TransformComponent>(e).position;
        at.push_back({p.x, p.z});
    }
    Result r;
    r.microsPerUnit = median(times) / static_cast<double>(units.size());
    r.overlap = meanOverlap(at, 0.4f);
    r.checksum = fold(r.checksum, at.data(), at.size() * sizeof(glm::vec2));
    return r;
}

} // namespace

int main(int argc, char** argv) {
    int ticks = 120;
    std::vector<uint32_t> counts{2000, 5000};
    for (int i = 1; i + 1 < argc; i += 2) {
        if (std::strcmp(argv[i], "--ticks") == 0) ticks = std::max(1, std::atoi(argv[i + 1]));
        if (std::strcmp(argv[i], "--units") == 0) counts = {static_cast<uint32_t>(std::max(2, std::atoi(argv[i + 1])))};
    }
    bool same = true;
    std::printf("%-6s %-6s %6s  %14s %14s %14s %14s  %9s\n", "units", "scene", "ticks", "store us/unit", "  pooled", "system us/unit", "  pooled",
                "overlap m");
    for (const uint32_t units : counts) {
        for (const bool blob : {false, true}) {
            const Scene s = makeScene(units, blob);
            JobSystem::Shutdown();
            const Result store = runStore(s, ticks);
            const Result system = runSystem(s, ticks);
            JobSystem::Initialize();
            const Result storePooled = runStore(s, ticks);
            const Result systemPooled = runSystem(s, ticks);
            JobSystem::Shutdown();
            same = same && store.checksum == storePooled.checksum && system.checksum == systemPooled.checksum;
            std::printf("%-6u %-6s %6d  %14.3f %14.3f %14.3f %14.3f  %9.4f  checksum %016llx %016llx\n", units, blob ? "blob" : "cross", ticks,
                        store.microsPerUnit, storePooled.microsPerUnit, system.microsPerUnit, systemPooled.microsPerUnit, system.overlap,
                        static_cast<unsigned long long>(store.checksum), static_cast<unsigned long long>(system.checksum));
        }
    }
    if (!same) std::printf("MISMATCH: pooled and inline results differ\n");
    return same ? 0 : 1;
}

// The flow-field service at the sizes the card (HS3) names: what a whole field costs, what a budgeted one costs, what reading it
// costs, and a checksum of what was built.
//
// 256, 512 and 1,024 cells a side (another side with --size), each on open ground and on a map with walls and mud. The rows are the
// median of the rounds: a field to the end in one step (NavGrid::Build over the same map beside it), the same field 2,000 cells a
// step, the direction of every cell, and a cache answering 16 move orders. The checksum is of the distances and directions of one
// field per map; it is printed and pinned nowhere, and it must not move between runs.
//
//     cmake -B build -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_BENCHMARKS=ON
//     cmake --build build --target flowfield_bench && ./build/tools/bench/flowfield_bench [--rounds 7] [--size 512]
#include "core/FlowFieldCache.hpp"
#include "core/NavGrid.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

using namespace Supersonic;

namespace {

struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(seed * 0x9E3779B97F4A7C15ull + 1u) {}
    uint32_t below(uint32_t n) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return static_cast<uint32_t>(state >> 32) % n;
    }
};

// Open ground, or 20 percent walls and 20 percent mud of cost 2 to 9. The goals are open whichever it is.
NavCostMap makeMap(uint32_t side, bool rough) {
    NavCostMap map;
    map.Resize(side, side);
    if (rough) {
        Rng rng(side);
        for (uint32_t y = 0; y < side; ++y) {
            for (uint32_t x = 0; x < side; ++x) {
                const uint32_t roll = rng.below(100);
                if (roll < 20) map.SetCost(x, y, NavCostMap::kBlocked);
                else if (roll < 40) map.SetCost(x, y, static_cast<NavCostMap::Cost>(2 + rng.below(8)));
            }
        }
    }
    map.SetCost(1, 1, NavCostMap::kNormal);
    map.SetCost(side - 2, side - 2, NavCostMap::kNormal);
    return map;
}

uint64_t fold(uint64_t hash, const void* data, size_t size) {
    const unsigned char* bytes = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 1099511628211ull;
    return hash;
}

template <typename F>
double medianMs(int rounds, F&& f) {
    std::vector<double> times;
    for (int r = 0; r < rounds; ++r) {
        const auto start = std::chrono::steady_clock::now();
        f();
        times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    std::sort(times.begin(), times.end());
    return times[times.size() / 2];
}

void run(uint32_t side, bool rough, int rounds, uint64_t& checksum) {
    const NavCostMap map = makeMap(side, rough);
    const auto frozen = std::make_shared<const NavCostMap>(map);
    const std::vector<NavCell> goals{NavCell{1, 1}};

    FlowField field;
    const double whole = medianMs(rounds, [&] {
        field.Begin(frozen, goals);
        field.Step(0xFFFFFFFFu);
    });

    NavGrid grid;
    grid.Resize(side, side);
    for (uint32_t y = 0; y < side; ++y) {
        for (uint32_t x = 0; x < side; ++x) grid.SetCost(x, y, map.CostAt(x, y));
    }
    const double gridBuild = medianMs(rounds, [&] { grid.Build(goals); });

    uint32_t steps = 0;
    double worstStep = 0.0;
    const double budgeted = medianMs(rounds, [&] {
        field.Begin(frozen, goals);
        steps = 0;
        while (!field.Complete()) {
            const auto start = std::chrono::steady_clock::now();
            field.Step(2000);
            worstStep = std::max(worstStep, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
            ++steps;
        }
    });

    float sum = 0.0f;
    const double directions = medianMs(rounds, [&] {
        for (uint32_t y = 0; y < side; ++y) {
            for (uint32_t x = 0; x < side; ++x) {
                const glm::vec2 way = field.FlowDirection(x, y);
                sum += way.x + way.y;
            }
        }
    });

    // Sixteen move orders asked every tick: the first pass builds them, the rest find them built.
    FlowFieldCache cache;
    std::vector<std::vector<NavCell>> orders;
    Rng rng(side + 3u);
    for (uint32_t i = 0; i < 16; ++i) orders.push_back({NavCell{rng.below(side), rng.below(side)}});
    uint64_t tick = 1;
    for (const auto& order : orders) cache.Request(map, order, tick);
    cache.Step(0xFFFFFFFFu);
    const double requests = medianMs(rounds, [&] {
        for (int i = 0; i < 100; ++i) {
            ++tick;
            for (const auto& order : orders) cache.Request(map, order, tick);
            cache.Step(1000);
        }
    });

    uint64_t hash = 14695981039346656037ull;
    for (uint32_t y = 0; y < side; ++y) {
        for (uint32_t x = 0; x < side; ++x) {
            const uint32_t distance = field.DistanceAt(x, y);
            const glm::vec2 way = field.FlowDirection(x, y);
            hash = fold(hash, &distance, sizeof distance);
            hash = fold(hash, &way, sizeof way);
        }
    }
    std::printf("%4u %-5s whole %8.3f ms (NavGrid::Build %8.3f) | 2,000 a step: %8.3f ms in %u steps, worst %6.3f | directions %7.3f ms | 1,600 requests %7.3f ms\n",
                side, rough ? "rough" : "open", whole, gridBuild, budgeted, steps, worstStep, directions, requests);
    checksum = fold(checksum, &hash, sizeof hash);
    if (sum == -1.0f) std::printf("(unlikely)\n");
}

} // namespace

int main(int argc, char** argv) {
    int rounds = 7;
    uint32_t only = 0;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (std::strcmp(argv[i], "--rounds") == 0) rounds = std::max(1, std::atoi(argv[i + 1]));
        else if (std::strcmp(argv[i], "--size") == 0) only = static_cast<uint32_t>(std::max(0, std::atoi(argv[i + 1])));
    }
    uint64_t checksum = 14695981039346656037ull;
    for (const uint32_t side : {256u, 512u, 1024u}) {
        if (only != 0 && side != 256u) continue;
        const uint32_t n = only != 0 ? std::clamp(only, 4u, 1024u) : side;
        run(n, false, rounds, checksum);
        run(n, true, rounds, checksum);
    }
    std::printf("checksum %016llx\n", static_cast<unsigned long long>(checksum));
    return 0;
}

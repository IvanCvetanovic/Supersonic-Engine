// The spatial grid at the size the card (HS1) names: what a rebuild and a tick's worth of questions cost, and a checksum of the answers.
//
// 5,000 and 20,000 entries (and another count with --entries) over a 200 by 200 metre field in 2 metre cells, spread evenly or in eight
// clusters. Each row is the median of the rounds: the rebuild (every entry, every tick, is the engine's way), then per 1,000 queries
// radius (6 m), box (6 by 6 m), nearest 8, a ray across the field, and the same radius answered by walking all the entries. The
// checksum is of every answer of one round; it is printed and pinned nowhere, and it must not move between runs.
//
//     cmake -B build -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_BENCHMARKS=ON
//     cmake --build build --target spatial_bench && ./build/tools/bench/spatial_bench [--rounds 15] [--entries 5000]
#include "core/SpatialGrid.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

using namespace Supersonic;

namespace {

struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(seed * 0x9E3779B97F4A7C15ull + 1u) {}
    float unit() {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return static_cast<float>(static_cast<uint32_t>(state >> 40)) / static_cast<float>(1u << 24);
    }
    float between(float low, float high) { return low + unit() * (high - low); }
};

// A point on the ground around (x, z): one draw per statement, because C++ leaves the order of a call's arguments unspecified
// (GCC and Clang pick opposite ones) and two compilers would build two different fields.
glm::vec3 drawGround(Rng& rng, float x, float z, float span) {
    const float dx = rng.between(-span, span);
    const float dz = rng.between(-span, span);
    return glm::vec3(x + dx, 0.0f, z + dz);
}

std::vector<SpatialGrid::Entry> field(uint32_t count, bool clustered) {
    Rng rng(count + (clustered ? 1u : 0u));
    float cx[8];
    float cz[8];
    for (int i = 0; i < 8; ++i) {
        cx[i] = rng.between(-80.0f, 80.0f);
        cz[i] = rng.between(-80.0f, 80.0f);
    }
    std::vector<SpatialGrid::Entry> entries(count);
    for (uint32_t i = 0; i < count; ++i) {
        SpatialGrid::Entry& e = entries[i];
        e.id = i + 1u;
        e.handle = i;
        e.radius = 0.5f;
        if (clustered) {
            const uint32_t c = i % 8u;
            e.position = drawGround(rng, cx[c], cz[c], 8.0f);
        } else {
            e.position = drawGround(rng, 0.0f, 0.0f, 100.0f);
        }
    }
    return entries;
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

void run(uint32_t count, bool clustered, int rounds, uint64_t& checksum) {
    const std::vector<SpatialGrid::Entry> entries = field(count, clustered);
    SpatialGrid grid;
    SpatialGrid::Config config;
    config.bounds.origin = glm::vec3(-100.0f, 0.0f, -100.0f);
    config.bounds.cellSize = 2.0f;
    config.width = 100;
    config.height = 100;
    grid.Configure(config);

    constexpr int kQueries = 1000;
    Rng rng(7u);
    std::vector<glm::vec3> at;
    for (int i = 0; i < kQueries; ++i) at.push_back(drawGround(rng, 0.0f, 0.0f, 100.0f));

    const double build = medianMs(rounds, [&] { grid.Build(entries); });

    // Where a crowd asks from: the positions of the first thousand entries.
    std::vector<glm::vec3> units;
    for (int i = 0; i < kQueries; ++i) units.push_back(entries[static_cast<size_t>(i) % entries.size()].position);

    std::vector<SpatialGrid::Found> found;
    std::vector<SpatialGrid::Hit> hits;
    size_t kept = 0;
    const float unbounded = std::numeric_limits<float>::infinity();
    const auto radiusAt = [&](const glm::vec3& c) { grid.OverlapSphere(c, 6.0f, {}, found); };
    const auto boxAt = [&](const glm::vec3& c) { grid.OverlapBox(c, glm::vec3(3.0f), {}, found); };
    const auto nearestAt = [&](const glm::vec3& c) { grid.NearestN(c, 8, unbounded, {}, found); };
    // The same radius question answered by walking every entry, the way a query with no index does (without the shape tests).
    const auto walkAt = [&](const glm::vec3& c) {
        for (const auto& e : entries) {
            const double dx = static_cast<double>(e.position.x) - c.x;
            const double dz = static_cast<double>(e.position.z) - c.z;
            const double d2 = dx * dx + dz * dz;
            const double reach = 6.0 + e.radius;
            if (d2 <= reach * reach) found.push_back({e.id, e.handle, d2});
        }
    };
    const auto timed = [&](const std::vector<glm::vec3>& from, const auto& ask) {
        return medianMs(rounds, [&] {
            for (const glm::vec3& c : from) {
                found.clear();
                ask(c);
                kept += found.size();
            }
        });
    };
    const double radius = timed(at, radiusAt);
    const double box = timed(at, boxAt);
    const double nearest = timed(at, nearestAt);
    const double crowd = timed(units, nearestAt);
    const double walk = timed(at, walkAt);
    const auto rayAt = [&](const glm::vec3& c) {
        hits.clear();
        grid.RaycastAll(c, glm::vec3(-c.x, 0.0f, -c.z), 400.0f, {}, hits);
    };
    const double ray = medianMs(rounds, [&] {
        for (const glm::vec3& c : at) {
            rayAt(c);
            kept += hits.size();
        }
    });

    // One untimed pass for the checksum, so that it does not depend on the rounds.
    uint64_t hash = 14695981039346656037ull;
    SpatialGrid::Stats stats;
    for (const glm::vec3& c : at) {
        for (const auto& ask : {0, 1, 2}) {
            found.clear();
            if (ask == 0) grid.OverlapSphere(c, 6.0f, {}, found, &stats);
            if (ask == 1) boxAt(c);
            if (ask == 2) nearestAt(c);
            for (const auto& f : found) {
                hash = fold(hash, &f.id, sizeof f.id);
                hash = fold(hash, &f.distanceSquared, sizeof f.distanceSquared);
            }
        }
        rayAt(c);
        for (const auto& h : hits) {
            hash = fold(hash, &h.id, sizeof h.id);
            hash = fold(hash, &h.distance, sizeof h.distance);
        }
    }
    std::printf("%6u %-9s rebuild %7.3f ms | per 1,000 queries: radius %7.3f box %7.3f nearest8 %7.3f nearest8-at-units %7.3f ray %7.3f (walk all %8.3f) | radius: %u cells, %u tested per query\n",
                count, clustered ? "clustered" : "even", build, radius, box, nearest, crowd, ray, walk, stats.cellsVisited / kQueries,
                stats.candidatesTested / kQueries);
    checksum = fold(checksum, &hash, sizeof hash);
    if (kept == 0) std::printf("(no query found anything)\n");
}

} // namespace

int main(int argc, char** argv) {
    int rounds = 15;
    uint32_t only = 0;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (std::strcmp(argv[i], "--rounds") == 0) rounds = std::max(1, std::atoi(argv[i + 1]));
        else if (std::strcmp(argv[i], "--entries") == 0) only = static_cast<uint32_t>(std::max(0, std::atoi(argv[i + 1])));
    }
    uint64_t checksum = 14695981039346656037ull;
    for (const uint32_t count : {5000u, 20000u}) {
        if (only != 0 && count != 5000u) continue;
        const uint32_t n = only != 0 ? only : count;
        run(n, false, rounds, checksum);
        run(n, true, rounds, checksum);
    }
    std::printf("checksum %016llx\n", static_cast<unsigned long long>(checksum));
    return 0;
}

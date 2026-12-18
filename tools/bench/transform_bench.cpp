// The transform pass, timed (card S17, step 1): what TransformSystem::UpdateWorldTransforms costs at scale, and what the
// bit-identical memo of step 2 buys.
//
// Not in ctest: a timing has no pass or fail. The ONE thing it does fail on is a bit: after every scene the world matrices of the
// shipped pass and of the old pass (tests/LegacyTransform.hpp, a verbatim copy of the function before the memo) are checksummed
// and the two must be equal, or the program exits 1. A memo that is faster and different is not a result.
//
//     cmake -B build -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_BENCHMARKS=ON
//     cmake --build build --target transform_bench && ./build/tools/bench/transform_bench
//
// Eighteen scenes: 2,000, 10,000 and 50,000 entities, flat (every entity a root, which is nearly every scene) and in chains of
// four (a root, a child, a grandchild, a great-grandchild), with 0, 10 and 100 percent of the entities moved between two passes
// (a moved entity gets a new x; in a chain its descendants therefore change too). Each scene is built twice, one registry for
// the old pass and one for the shipped pass, and given the same moves; the two passes of a round run back to back, in an order that swaps
// every round, so a load that comes and goes on a shared machine lands on both. Per round the program applies the moves (not timed),
// then times the FIRST pass after them and an immediate SECOND pass over a world nothing has touched: the application calls the
// pass twice a frame (SimulationDriver::ResolveWorldTransforms, before and after the editor's UI), and that second call is
// what a memo makes nearly free. The median of an odd number of rounds is printed, in milliseconds. The old side counts its
// getModelMatrix calls (one for each matrix it composes); the shipped side prints the memo's hits and misses once the pass
// keeps them (TransformPassStats), so "the cost is the calls" is a number and not a belief.
//
// Release only: a Debug timing measures the checks, not the engine.

#include "LegacyTransform.hpp"

#include "core/Components.hpp"
#include "core/TransformMemo.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace Supersonic;

namespace {

using Clock = std::chrono::steady_clock;

double millisecondsSince(const Clock::time_point& start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// A small deterministic generator, so both registries and every run build the same world (the checksum depends on it).
struct Lcg {
    uint64_t state;
    explicit Lcg(uint64_t seed) : state(seed) {}
    uint32_t next() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<uint32_t>(state >> 33);
    }
    float unit() { return static_cast<float>(next() & 0xFFFFFF) / static_cast<float>(0x1000000); }
};

struct Scene {
    entt::registry registry;
    std::vector<entt::entity> entities;
    std::vector<entt::entity> movers;   // a fixed shuffle: the first `moving` of them are moved each round
};

Scene build(uint32_t count, bool chains) {
    Scene scene;
    Lcg random(0x5EED0000u + count + (chains ? 1u : 0u));
    scene.entities.reserve(count);
    entt::entity parent = entt::null;
    for (uint32_t i = 0; i < count; ++i) {
        const entt::entity entity = scene.registry.create();
        TransformComponent transform;
        // One draw per statement, in this order: three draws in one argument list are evaluated right to left by GCC and left to right by
        // Clang, which built two different worlds (and two different checksums) from one seed, as physics_bench's `queries` once did.
        const float px = random.unit() * 100.0f;
        const float py = random.unit() * 100.0f;
        const float pz = random.unit() * 100.0f;
        const float rx = random.unit() * 180.0f - 90.0f;
        const float ry = random.unit() * 360.0f - 180.0f;
        const float rz = random.unit() * 360.0f - 180.0f;
        const float sx = 0.5f + random.unit();
        const float sy = 0.5f + random.unit();
        const float sz = 0.5f + random.unit();
        transform.position = glm::vec3(px, py, pz);
        transform.rotation = glm::vec3(rx, ry, rz);
        transform.scale = glm::vec3(sx, sy, sz);
        scene.registry.emplace<TransformComponent>(entity, transform);
        if (chains && (i % 4) != 0) scene.registry.emplace<HierarchyComponent>(entity, parent);
        parent = entity;
        scene.entities.push_back(entity);
    }
    scene.movers = scene.entities;
    for (size_t i = scene.movers.size(); i > 1; --i) std::swap(scene.movers[i - 1], scene.movers[random.next() % i]);
    return scene;
}

void move(Scene& scene, size_t moving, uint32_t round) {
    for (size_t i = 0; i < moving; ++i) {
        scene.registry.get<TransformComponent>(scene.movers[i]).position.x += 0.125f * static_cast<float>(1 + (round & 7));
    }
}

uint64_t checksum(const Scene& scene) {
    uint64_t hash = 1469598103934665603ull;
    for (const entt::entity entity : scene.entities) {
        const glm::mat4& matrix = scene.registry.get<WorldTransformComponent>(entity).matrix;
        unsigned char bytes[sizeof(glm::mat4)];
        std::memcpy(bytes, &matrix, sizeof(bytes));
        for (const unsigned char byte : bytes) {
            hash ^= byte;
            hash *= 1099511628211ull;
        }
    }
    return hash;
}

double median(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

struct Side {
    std::vector<double> first, second;
    uint32_t calls{0};
    uint64_t sum{0};
};

// Both registries get the same moves in the same round, and the two passes of a round run back to back, in an order that swaps every
// round, so that a load that comes and goes on a shared machine lands on both sides alike.
template <typename OldPass, typename NewPass>
void compare(Scene& oldScene, Scene& newScene, size_t moving, int rounds, OldPass oldPass, NewPass newPass, Side& oldSide, Side& newSide) {
    oldPass(oldScene.registry);   // the world's first pass: every entity new, not timed
    newPass(newScene.registry);
    for (int round = 0; round < rounds; ++round) {
        move(oldScene, moving, static_cast<uint32_t>(round));
        move(newScene, moving, static_cast<uint32_t>(round));
        for (int turn = 0; turn < 2; ++turn) {
            const bool oldFirst = ((round + turn) & 1) == 0;
            for (int which = 0; which < 2; ++which) {
                const bool isOld = (which == 0) == oldFirst;
                Side& side = isOld ? oldSide : newSide;
                entt::registry& registry = isOld ? oldScene.registry : newScene.registry;
                const Clock::time_point start = Clock::now();
                const uint32_t calls = isOld ? oldPass(registry) : newPass(registry);
                (turn == 0 ? side.first : side.second).push_back(millisecondsSince(start));
                if (turn == 0) side.calls = calls;
            }
        }
    }
    oldSide.sum = checksum(oldScene);
    newSide.sum = checksum(newScene);
}

} // namespace

int main() {
    std::printf("transform_bench: ms per pass (median of rounds); first = the pass after the moves, second = the pass right after it\n");
    std::printf("%-6s %-7s %-6s | %9s %9s %6s | %9s %9s %6s | %9s | %9s | %s\n", "n", "shape", "moving", "old 1st", "new 1st", "x", "old 2nd", "new 2nd", "x",
                "old calls", "new calls", "checksum");

    const uint32_t counts[] = {2000, 10000, 50000};
    const uint32_t percents[] = {0, 10, 100};
    bool allEqual = true;
    for (const uint32_t count : counts) {
        const int rounds = count <= 2000 ? 101 : count <= 10000 ? 41 : 11;
        for (const bool chains : {false, true}) {
            for (const uint32_t percent : percents) {
                const size_t moving = static_cast<size_t>(count) * percent / 100;
                Scene oldScene = build(count, chains);
                Scene newScene = build(count, chains);
                newScene.registry.ctx().emplace<TransformPassStats>();
                Side before, after;
                compare(oldScene, newScene, moving, rounds,
                        [](entt::registry& r) { return legacy_transform::UpdateWorldTransforms(r); },
                        [](entt::registry& r) {
                            // The getModelMatrix calls of the pass: its memo misses (one call each), taken from the stats the pass keeps.
                            TransformPassStats& stats = r.ctx().get<TransformPassStats>();
                            const uint64_t missesBefore = stats.memoMisses;
                            TransformSystem::UpdateWorldTransforms(r);
                            return static_cast<uint32_t>(stats.memoMisses - missesBefore);
                        }, before, after);
                const bool equal = before.sum == after.sum;
                allEqual = allEqual && equal;
                std::printf("%-6u %-7s %5u%% | %9.3f %9.3f %5.2fx | %9.3f %9.3f %5.2fx | %9u | %9u | %016llx %s\n", count, chains ? "chains4" : "flat", percent,
                            median(before.first), median(after.first), median(before.first) / median(after.first), median(before.second), median(after.second), median(before.second) / median(after.second),
                            before.calls, after.calls, static_cast<unsigned long long>(after.sum), equal ? "" : "DIFFERENT FROM THE OLD PASS");
            }
        }
    }
    if (!allEqual) {
        std::printf("FAILED: the shipped pass and the old pass disagree on a matrix.\n");
        return 1;
    }
    return 0;
}

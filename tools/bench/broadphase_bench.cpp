// What the broadphase and the queries cost in a world of many colliders (card HS2): the measurement the card is gated on.
//
// Two scenes, both 2,000 static colliders (boxes, a tenth capsules, a tenth spheres) and 300 dynamic bodies of which 270 sleep and 30 are kept moving:
//
//   field  the colliders jittered over a square of 200 x 200 m, a 3D map seen from above. The sweep runs on X, so every collider of a column is tested
//          against the others of it.
//   strip  the same counts along 2,000 m of X and 20 m of height, one deep: a side view (2D), the arrangement the X sweep is best at.
//
// For each it prints the median of several rounds of: a whole PhysicsSystem::Update; the sweep alone (PhysicsSystem::SweepAndPrune, the sort and the scan,
// on the proxies the step gathers, rebuilt here; the control is that it finds as many pairs as the step counted); the step of the static colliders
// alone, which is the gather and the sort and scan with nothing to solve; and the queries of a step, 200 raycasts and 50 sphere overlaps of radius 3, with what
// a walk of the colliders that sees none of them costs; then the same queries through a PhysicsQueryIndex, with the time it takes to build one, and an exit status
// of 1 when its answers differ from the walk's by one bit. The numbers are of this machine and compiler and are read, never asserted.
//
//     cmake -B build -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_BENCHMARKS=ON
//     cmake --build build --target broadphase_bench && ./build/tools/bench/broadphase_bench [--rounds 9]
#include "core/Components.hpp"
#include "core/FloatOrdering.hpp"
#include "core/PhysicsQueryIndex.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/SimCounts.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

constexpr float kDt = 1.0f / 60.0f;

// A generator of its own, draws taken one statement at a time: the same scene under every compiler (physics_bench's scene D says why).
struct Pick {
    uint64_t state;
    explicit Pick(uint64_t seed) : state(seed * 6364136223846793005ull + 1442695040888963407ull) {}
    float operator()(float lo, float hi) {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        const float unit = static_cast<float>(static_cast<uint32_t>(state >> 40)) / 16777216.0f;
        return lo + (hi - lo) * unit;
    }
};

struct Scene {
    entt::registry registry;
    std::vector<entt::entity> awake;   // the 30 kept moving
    int phase{0};
};

enum class Layout { Field, Strip };

void staticCollider(entt::registry& r, const glm::vec3& position, int index, Pick& pick) {
    const auto e = r.create();
    auto& t = r.emplace<TransformComponent>(e);
    t.position = position;
    t.rotation.y = pick(-3.1f, 3.1f);
    if (index % 10 == 1) {
        auto& capsule = r.emplace<CapsuleColliderComponent>(e);
        capsule.radius = 0.5f;
        capsule.height = 2.0f;
    } else if (index % 10 == 2) {
        r.emplace<SphereColliderComponent>(e).radius = 0.7f;
    } else {
        const float x = pick(0.8f, 2.0f);
        const float y = pick(0.5f, 2.0f);
        const float z = pick(0.8f, 2.0f);
        t.scale = glm::vec3(x, y, z);
        r.emplace<BoxColliderComponent>(e);
    }
}

// The scene. `dynamic` false leaves the 300 out (the gather and sweep alone).
void build(Scene& scene, Layout layout, bool dynamic) {
    entt::registry& r = scene.registry;
    r.clear();
    scene.awake.clear();
    scene.phase = 0;
    PhysicsSettings settings;
    settings.hasGroundPlane = true;
    settings.groundPlaneY = 0.0f;
    r.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));

    Pick pick(layout == Layout::Field ? 41u : 43u);
    for (int i = 0; i < 2000; ++i) {
        glm::vec3 position(0.0f);
        if (layout == Layout::Field) {
            // A jittered grid of 45 x 45 (the last 25 cells are left empty).
            const float x = static_cast<float>(i % 45) * 4.4f - 99.0f;
            const float z = static_cast<float>(i / 45) * 4.4f - 99.0f;
            const float jitterX = pick(-0.9f, 0.9f);
            const float jitterZ = pick(-0.9f, 0.9f);
            position = glm::vec3(x + jitterX, 0.7f, z + jitterZ);
        } else {
            // Two thirds a floor of blocks along X, a third platforms above it.
            if (i % 3 != 0) {
                position = glm::vec3(static_cast<float>(i) * 1.0f - 1000.0f, 0.3f, 0.0f);
            } else {
                const float x = pick(-1000.0f, 1000.0f);
                const float y = pick(3.0f, 18.0f);
                position = glm::vec3(x, y, 0.0f);
            }
        }
        staticCollider(r, position, i, pick);
    }
    if (!dynamic) return;

    for (int i = 0; i < 300; ++i) {
        const auto e = r.create();
        auto& t = r.emplace<TransformComponent>(e);
        if (layout == Layout::Field) {
            const float x = static_cast<float>((i * 7) % 45) * 4.4f - 96.8f;
            const float z = static_cast<float>((i * 7) / 45) * 4.4f - 96.8f;
            t.position = glm::vec3(x, 0.5f, z);
        } else {
            t.position = glm::vec3(static_cast<float>(i) * 6.5f - 975.0f, 1.3f, 0.0f);
        }
        auto& body = r.emplace<RigidBodyComponent>(e);
        body.mass = 1.0f;
        if (i % 2 == 0) r.emplace<BoxColliderComponent>(e);
        else r.emplace<SphereColliderComponent>(e).radius = 0.5f;
        if (i % 10 == 0) {
            scene.awake.push_back(e);
        } else {
            body.isSleeping = true;
            body.sleepPosition = t.position;
        }
    }
}

// What a step of the bench does: the thirty awake bodies are driven back and forth so they stay awake, then the solver runs.
void step(Scene& scene, std::vector<PhysicsSystem::Contact>* contacts = nullptr) {
    const float along = (scene.phase / 60) % 2 == 0 ? 1.5f : -1.5f;
    for (const entt::entity entity : scene.awake) {
        auto& body = scene.registry.get<RigidBodyComponent>(entity);
        body.velocity.x = along;
    }
    ++scene.phase;
    PhysicsSystem::Update(scene.registry, kDt, contacts);
}

// The proxies the step gathers for this scene's three kinds, by the same arithmetic (PhysicsSystem.cpp, `collect`): the sweep can then be
// timed by itself. Box, else capsule, else sphere, in the order of the views.
std::vector<PhysicsSystem::Proxy> proxiesOf(entt::registry& r) {
    std::vector<PhysicsSystem::Proxy> out;
    const auto add = [&](entt::entity entity, int kind, glm::vec3 localHalf) {
        const auto& t = r.get<TransformComponent>(entity);
        const auto* rigid = r.try_get<RigidBodyComponent>(entity);
        const glm::mat4 world = t.getModelMatrix();
        const glm::mat3 basis(world);
        const glm::vec3 centre(world[3]);
        glm::vec3 half(std::abs(basis[0].x) * localHalf.x + std::abs(basis[1].x) * localHalf.y + std::abs(basis[2].x) * localHalf.z,
                       std::abs(basis[0].y) * localHalf.x + std::abs(basis[1].y) * localHalf.y + std::abs(basis[2].y) * localHalf.z,
                       std::abs(basis[0].z) * localHalf.x + std::abs(basis[1].z) * localHalf.y + std::abs(basis[2].z) * localHalf.z);
        glm::vec3 scaled(0.0f);
        glm::vec3 axes[3];
        for (int i = 0; i < 3; ++i) {
            const float length = glm::length(basis[i]);
            axes[i] = length > 1e-6f ? basis[i] / length : glm::vec3(i == 0, i == 1, i == 2);
            scaled[i] = localHalf[i] * length;
        }
        if (kind == 2) {
            half = glm::vec3(std::max({scaled.x, scaled.y, scaled.z}));
        } else if (kind == 1) {
            const float radius = std::max(scaled.x, scaled.z);
            const float segment = std::max(std::max(scaled.y, radius) - radius, 0.0f);
            half = glm::abs(axes[1]) * segment + glm::vec3(radius);
        }
        PhysicsSystem::Proxy proxy;
        proxy.entity = entity;
        proxy.index = out.size();
        const float inverseMass = (rigid && !rigid->isKinematic && rigid->mass > 0.0f) ? 1.0f / rigid->mass : 0.0f;
        const glm::vec3 sweep = (rigid && (inverseMass > 0.0f && !rigid->isSleeping)) ? glm::abs(rigid->velocity) * kDt : glm::vec3(0.0f);
        proxy.min = centre - half - sweep;
        proxy.max = centre + half + sweep;
        proxy.inverseMass = inverseMass;
        proxy.hasBody = rigid != nullptr;
        out.push_back(proxy);
    };
    for (const auto entity : r.view<BoxColliderComponent>()) add(entity, 0, r.get<BoxColliderComponent>(entity).size * 0.5f);
    for (const auto entity : r.view<CapsuleColliderComponent>()) {
        if (r.all_of<BoxColliderComponent>(entity)) continue;
        const auto& capsule = r.get<CapsuleColliderComponent>(entity);
        add(entity, 1, glm::vec3(capsule.radius, capsule.height * 0.5f, capsule.radius));
    }
    for (const auto entity : r.view<SphereColliderComponent>()) {
        if (r.any_of<BoxColliderComponent, CapsuleColliderComponent>(entity)) continue;
        add(entity, 2, glm::vec3(r.get<SphereColliderComponent>(entity).radius));
    }
    return out;
}

double millisecondsSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

double median(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    return values.empty() ? 0.0 : values[values.size() / 2];
}

// The mean of `repeat` calls, taken `rounds` times: the median of the rounds.
template <typename Body>
double timed(int rounds, int repeat, Body&& body) {
    std::vector<double> means;
    for (int round = 0; round < rounds; ++round) {
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < repeat; ++i) body();
        means.push_back(millisecondsSince(start) / repeat);
    }
    return median(means);
}

struct QuerySet {
    std::vector<glm::vec3> origins, directions, overlaps;
};

QuerySet queriesOf(Layout layout) {
    QuerySet set;
    Pick pick(layout == Layout::Field ? 101u : 103u);
    for (int i = 0; i < 200; ++i) {
        glm::vec3 origin(0.0f), direction(0.0f);
        if (layout == Layout::Field) {
            const float x = pick(-95.0f, 95.0f);
            const float z = pick(-95.0f, 95.0f);
            if (i % 2 == 0) {   // a hitscan across the map at one metre
                const float dx = pick(-1.0f, 1.0f);
                const float dz = pick(-1.0f, 1.0f);
                origin = glm::vec3(x, 1.0f, z);
                direction = glm::vec3(dx, 0.0f, dz);
            } else {   // straight down onto the ground
                origin = glm::vec3(x, 10.0f, z);
                direction = glm::vec3(0.0f, -1.0f, 0.0f);
            }
        } else {
            const float x = pick(-980.0f, 980.0f);
            if (i % 2 == 0) {
                const float y = pick(1.0f, 12.0f);
                const float dy = pick(-0.4f, 0.4f);
                origin = glm::vec3(x, y, 0.0f);
                direction = glm::vec3((i % 4 == 0) ? 1.0f : -1.0f, dy, 0.0f);
            } else {
                origin = glm::vec3(x, 20.0f, 0.0f);
                direction = glm::vec3(0.0f, -1.0f, 0.0f);
            }
        }
        set.origins.push_back(origin);
        set.directions.push_back(direction);
    }
    for (int i = 0; i < 50; ++i) {
        const float x = pick(layout == Layout::Field ? -95.0f : -980.0f, layout == Layout::Field ? 95.0f : 980.0f);
        const float y = pick(0.3f, 2.0f);
        const float z = layout == Layout::Field ? pick(-95.0f, 95.0f) : 0.0f;
        set.overlaps.push_back(glm::vec3(x, y, z));
    }
    return set;
}

constexpr float kRayRange = 60.0f;

// The answers to a set of queries, as bytes: two of these are equal only when the answers are bit for bit the same, in the same order.
template <typename T>
void put(std::string& out, const T& value) {
    out.append(reinterpret_cast<const char*>(&value), sizeof(T));
}
void put(std::string& out, const PhysicsSystem::RayHit& hit) {
    put(out, hit.hit);
    put(out, hit.entity);
    put(out, hit.distance);
    put(out, hit.point.x);
    put(out, hit.point.y);
    put(out, hit.point.z);
    put(out, hit.normal.x);
    put(out, hit.normal.y);
    put(out, hit.normal.z);
}

template <typename Ray, typename Sphere>
std::string answers(const QuerySet& set, Ray&& ray, Sphere&& sphere) {
    std::string out;
    std::vector<entt::entity> found;
    for (size_t i = 0; i < set.origins.size(); ++i) put(out, ray(set.origins[i], set.directions[i]));
    for (const glm::vec3& centre : set.overlaps) {
        found.clear();
        sphere(centre, found);
        put(out, found.size());
        for (const entt::entity entity : found) put(out, entity);
    }
    return out;
}

// False when the index answered differently from the walk.
bool report(const char* name, Layout layout, int rounds) {
    Scene scene;
    build(scene, layout, true);
    for (int i = 0; i < 60; ++i) step(scene);
    scene.registry.ctx().insert_or_assign<SimCounts>(SimCounts{});
    step(scene);
    const SimCounts counts = scene.registry.ctx().get<SimCounts>();
    scene.registry.ctx().erase<SimCounts>();

    const double full = timed(rounds, 30, [&] { step(scene); });

    // The sweep alone, on the same state. The copy it sorts is made inside the loop and measured by itself, then taken off.
    const std::vector<PhysicsSystem::Proxy> proxies = proxiesOf(scene.registry);
    std::vector<PhysicsSystem::Proxy> work;
    std::vector<std::pair<size_t, size_t>> pairs;
    const double copy = timed(rounds, 200, [&] { work = proxies; });
    const double sweep = timed(rounds, 200, [&] { work = proxies; PhysicsSystem::SweepAndPrune(work, pairs); }) - copy;
    // Its sort alone, with the sweep's own comparator: what a persistent sweep (one that repairs last step's order) could save at most.
    const double sort = timed(rounds, 200, [&] {
        work = proxies;
        std::sort(work.begin(), work.end(), [](const PhysicsSystem::Proxy& a, const PhysicsSystem::Proxy& b) {
            if (AscendingNaNLast(a.min.x, b.min.x)) return true;
            if (AscendingNaNLast(b.min.x, a.min.x)) return false;
            return a.index < b.index;
        });
    }) - copy;
    // The control: the reconstructed proxies are the ones the step gathers when they find as many pairs as the step counted on the same state.
    scene.registry.ctx().insert_or_assign<SimCounts>(SimCounts{});
    std::vector<PhysicsSystem::Proxy> before = proxiesOf(scene.registry);
    PhysicsSystem::SweepAndPrune(before, pairs);
    const size_t mine = pairs.size();
    step(scene);
    const size_t theirs = scene.registry.ctx().get<SimCounts>().broadphasePairs;
    scene.registry.ctx().erase<SimCounts>();

    // The statics alone: the gather and the sweep of 2,000 with nothing to integrate or solve.
    Scene statics;
    build(statics, layout, false);
    for (int i = 0; i < 5; ++i) step(statics);
    const double staticStep = timed(rounds, 30, [&] { step(statics); });
    const std::vector<PhysicsSystem::Proxy> staticProxies = proxiesOf(statics.registry);
    const double staticCopy = timed(rounds, 200, [&] { work = staticProxies; });
    const double staticSweep = timed(rounds, 200, [&] { work = staticProxies; PhysicsSystem::SweepAndPrune(work, pairs); }) - staticCopy;

    std::printf("%s: %u colliders (%u static, %u awake, %u sleeping), %u broadphase pairs, %u contact points\n", name, counts.colliders,
                counts.staticBodies, counts.awakeBodies, counts.sleepingBodies, counts.broadphasePairs, counts.contactPoints);
    std::printf("  step          %8.3f ms\n", full);
    std::printf("  sweep alone   %8.3f ms   %5.1f %% of the step   (rebuilt proxies find %zu pairs, the step counted %zu)\n", sweep,
                full > 0.0 ? 100.0 * sweep / full : 0.0, mine, theirs);
    std::printf("    its sort    %8.3f ms   %5.1f %% of the step   (the most a persistent sweep could save)\n", sort, full > 0.0 ? 100.0 * sort / full : 0.0);
    std::printf("  statics only  %8.3f ms   of which the sweep %.3f, the gather and the rest %.3f\n", staticStep, staticSweep,
                staticStep - staticSweep);

    // The queries of a step over the settled scene (the world is not stepped, as a game's queries see one state).
    const QuerySet set = queriesOf(layout);
    size_t hits = 0;
    std::vector<entt::entity> found;
    const double rays = timed(rounds, 3, [&] {
        for (size_t i = 0; i < set.origins.size(); ++i) {
            hits += PhysicsSystem::Raycast(scene.registry, set.origins[i], set.directions[i], kRayRange).hit ? 1 : 0;
        }
    });
    const double spheres = timed(rounds, 3, [&] {
        for (const glm::vec3& centre : set.overlaps) {
            found.clear();
            PhysicsSystem::OverlapSphere(scene.registry, centre, 3.0f, found);
            hits += found.size();
        }
    });
    // A walk of every collider that sees none: the cost of looking at each, before any placement or test.
    QueryFilter none;
    none.layerMask = 0;
    const double walk = timed(rounds, 3, [&] {
        for (size_t i = 0; i < set.origins.size(); ++i) hits += PhysicsSystem::Raycast(scene.registry, set.origins[i], set.directions[i], kRayRange, none).hit ? 1 : 0;
    });
    std::printf("  200 raycasts  %8.3f ms   %6.1f us each   (of which walking the colliders unseen %.3f)\n", rays, rays * 1000.0 / 200.0, walk);
    std::printf("  50 overlaps   %8.3f ms   %6.1f us each\n", spheres, spheres * 1000.0 / 50.0);
    std::printf("  the queries of a step are %.1f times the step itself   (%zu hits counted)\n", full > 0.0 ? (rays + spheres) / full : 0.0, hits);

    // The same queries through an index built on the same state.
    PhysicsQueryIndex index;
    const double buildIndex = timed(rounds, 10, [&] { index.Build(scene.registry); });
    const QueryFilter all;
    const double indexedRays = timed(rounds, 20, [&] {
        for (size_t i = 0; i < set.origins.size(); ++i) hits += index.Raycast(set.origins[i], set.directions[i], kRayRange, all).hit ? 1 : 0;
    });
    const double indexedSpheres = timed(rounds, 20, [&] {
        for (const glm::vec3& centre : set.overlaps) {
            found.clear();
            index.OverlapSphere(centre, 3.0f, found, all);
            hits += found.size();
        }
    });
    const std::string walked = answers(
        set, [&](const glm::vec3& o, const glm::vec3& d) { return PhysicsSystem::Raycast(scene.registry, o, d, kRayRange, all); },
        [&](const glm::vec3& c, std::vector<entt::entity>& out) { PhysicsSystem::OverlapSphere(scene.registry, c, 3.0f, out, all); });
    const std::string indexed = answers(
        set, [&](const glm::vec3& o, const glm::vec3& d) { return index.Raycast(o, d, kRayRange, all); },
        [&](const glm::vec3& c, std::vector<entt::entity>& out) { index.OverlapSphere(c, 3.0f, out, all); });
    const double total = buildIndex + indexedRays + indexedSpheres;
    std::printf("  index: build  %8.3f ms   (%zu shapes filed)\n", buildIndex, index.Size());
    std::printf("  200 raycasts  %8.3f ms   %6.1f us each\n", indexedRays, indexedRays * 1000.0 / 200.0);
    std::printf("  50 overlaps   %8.3f ms   %6.1f us each\n", indexedSpheres, indexedSpheres * 1000.0 / 50.0);
    std::printf("  build and both %7.3f ms against %.3f for the walk: %.1f times less   (answers %s)\n", total, rays + spheres,
                total > 0.0 ? (rays + spheres) / total : 0.0, walked == indexed ? "equal bit for bit" : "DIFFER");
    return walked == indexed;
}

} // namespace

int main(int argc, char** argv) {
    int rounds = 9;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--rounds") == 0) rounds = std::max(1, std::atoi(argv[i + 1]));
    }
    const bool field = report("field", Layout::Field, rounds);
    const bool strip = report("strip", Layout::Strip, rounds);
    return field && strip ? 0 : 1;
}

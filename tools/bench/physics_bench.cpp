// Physics step timings on four synthetic scenes, with a bitwise checksum of the
// result, and two more lines (`exact` and `casts`) for the query layer and the shape casts.
//
// The checksum is the point of the file as much as the timing: a speed-up is only
// an improvement here if it changes nothing, and "changes nothing" is a claim about
// every bit of every body after the run (60 warm-up and 600 timed steps). Run the same scene before and
// after a change; the timings may move, the checksums must not (on one machine and
// compiler - they are not a cross-platform golden, the StateHash suites are).
//
//     cmake -B build -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_BENCHMARKS=ON
//     cmake --build build --target physics_bench && ./build/tools/bench/physics_bench
//
// The fourth scene (triggers, S1) is the one number in this file that is MEANT to move: forty kinematic platforms, moved by code, cross forty static
// trigger boxes over two hundred dynamic boxes, Update is given a contact list, and the line says how many trigger contacts that list held. Before S1's pair
// rule a static trigger never reported a kinematic body (two immovable proxies are skipped by the broadphase), so the count was 0 and the timing was the
// broadphase's alone; after it the count is the number of platform-steps spent inside a trigger and the timing is what the new pairs cost the narrowphase.
// Its CHECKSUM must be identical before and after: the new pairs are trigger pairs, which leave the pair loop before anything is written.
// (The letters below name the scenes the cards that added them gave them on their own branches, which were written side by side; S1's is called by its printed name, `triggers`, in every document.)
//
// Scenes A, B and C are the solver and the queries beside it: their checksums are of the BODIES, so they prove the solver was
// not touched by a change to the queries (queries are reads). Scene B's printed "hits" count is NOT such a proof and may
// move when the queries' answers do - S3 made them exact, so a ray or an overlap that the old bounding-box tests decided one
// way can be decided the other, and that is a change in the answer and not a regression. Its checksum may not.
//
// Scene D (S3) times the exact queries alone, on rotated boxes, capsules and prisms - the shapes the old queries answered as
// the box that holds them - and times the same sphere overlaps against the old body (QueryFilter::approximateShapes) and the
// exact one, which is the cost the exact narrowphase adds. Its checksum is over every bit the queries return. A card that
// moves the query layer adds a scene of its own (X1 adds scene E), so two cards never edit the same lines.
//
// Scene E (X1) times the shape casts alone: 100 capsule casts and 100 box casts per iteration over a mixed scene (boxes, capsules,
// prisms), each a few metres long, the world not stepped. Its checksum is over every bit the casts return (fraction, point, normal,
// entity, flags). It has its own generator and its own scene, so that it and scene D never share a line.
//
// Scene F (S35, printed as `tiles`) is a tile map: 256 x 64 cells (platforms of solid cells with gaps, a floor two cells deep) with 200 dynamic crates dropped onto it, so that
// every crate is one pair with the map's single proxy and what a step costs is the cells under each. Its checksum is over the crates' bodies, as scenes A to C are. It is
// printed and PINNED NOWHERE: tools/verify-bench-checksums.sh holds the four of the older scenes, and this one waits until the owner's two laptops agree on it (the handoff says how).
// No existing scene has a TilemapColliderComponent, so none of the four held checksums can move because of it.
//
// Release only: a Debug timing measures the checks, not the engine.
#include "core/PhysicsSystem.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/Components.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using namespace Supersonic;

static entt::entity box(entt::registry& r, glm::vec3 p, float mass, glm::vec3 size = glm::vec3(1.0f), bool dynamic = true) {
    const auto e = r.create();
    auto& t = r.emplace<TransformComponent>(e);
    t.position = p;
    t.scale = size;
    if (dynamic) r.emplace<RigidBodyComponent>(e).mass = mass;
    r.emplace<BoxColliderComponent>(e);
    return e;
}
static entt::entity sphere(entt::registry& r, glm::vec3 p, float radius) {
    const auto e = r.create();
    r.emplace<TransformComponent>(e).position = p;
    r.emplace<RigidBodyComponent>(e).mass = 1.0f;
    r.emplace<SphereColliderComponent>(e).radius = radius;
    return e;
}
static void groundPlane(entt::registry& r) {
    PhysicsSettings s; s.hasGroundPlane = true; s.groundPlaneY = 0.0f;
    r.ctx().insert_or_assign<PhysicsSettings>(std::move(s));
}
static uint64_t checksum(entt::registry& r) {
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&](const void* p, size_t n) {
        const auto* b = static_cast<const unsigned char*>(p);
        for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    };
    for (auto [e, t, rb] : r.view<TransformComponent, RigidBodyComponent>().each()) {
        mix(&t.position, sizeof(t.position)); mix(&t.rotation, sizeof(t.rotation));
        mix(&rb.velocity, sizeof(rb.velocity)); mix(&rb.angularVelocity, sizeof(rb.angularVelocity));
        mix(&rb.isSleeping, sizeof(rb.isSleeping));
    }
    return h;
}

// A triangular prism as an OBJ, which is what a hull collider is built from: scene D's hulls.
static std::string writePrism(const char* name) {
    const std::string path = (std::filesystem::temp_directory_path() / name).string();
    std::ofstream out(path);
    out << "v -1 -1 1\nv 1 -1 1\nv 1 1 1\nv -1 -1 -1\nv 1 -1 -1\nv 1 1 -1\n"
           "f 1 2 3\nf 4 6 5\nf 1 4 5\nf 1 5 2\nf 2 5 6\nf 2 6 3\nf 3 6 4\nf 3 4 1\n";
    return path;
}

template <typename Step>
static double timeSteps(int warm, int steps, Step&& step) {
    for (int i = 0; i < warm; ++i) step();
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < steps; ++i) step();
    const auto t1 = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(t1 - t0).count() / steps;
}

int main() {
    const float dt = 1.0f / 60.0f;
    // A: 400 boxes in 10x10 stacks of four, falling onto the ground plane.
    {
        entt::registry r; groundPlane(r);
        for (int i = 0; i < 10; ++i) for (int j = 0; j < 10; ++j) for (int k = 0; k < 4; ++k)
            box(r, glm::vec3(i * 1.2f, 0.6f + k * 1.1f, j * 1.2f), 1.0f);
        const double ms = timeSteps(60, 600, [&] { PhysicsSystem::Update(r, dt); });
        std::printf("stacks   %7.3f ms/step  checksum %016llx\n", ms, (unsigned long long)checksum(r));
    }
    // B: 300 spheres at rest plus 200 raycasts and 50 overlaps per step.
    {
        entt::registry r; groundPlane(r);
        std::mt19937 rng(7); std::uniform_real_distribution<float> u(0.0f, 30.0f);
        // The numbers are drawn into locals, z first and x last: the arguments of one call are evaluated in an UNSPECIFIED order, and GCC evaluates them right to left
        // where Clang goes left to right, so `glm::vec3(u(rng), ..., u(rng))` built a different scene under each (the checksum below was cbcced82187a528c under GCC and
        // 8e644dd8cb1f3060 under Clang, hits 181952 and 181548: two worlds, not a difference in the engine). GCC's order is kept, so the recorded checksum is the same.
        for (int i = 0; i < 300; ++i) {
            const float z = u(rng);
            const float y = 0.5f + u(rng) * 0.3f;
            const float x = u(rng);
            sphere(r, glm::vec3(x, y, z), 0.5f);
        }
        std::vector<glm::vec3> origins;
        for (int i = 0; i < 200; ++i) {
            const float z = u(rng);
            const float x = u(rng);
            origins.push_back(glm::vec3(x, 20.0f, z));
        }
        size_t hits = 0;
        const double ms = timeSteps(30, 300, [&] {
            PhysicsSystem::Update(r, dt);
            for (const auto& o : origins) hits += PhysicsSystem::Raycast(r, o, glm::vec3(0, -1, 0), 50.0f).hit ? 1 : 0;
            std::vector<entt::entity> found;
            for (int i = 0; i < 50; ++i) { found.clear(); PhysicsSystem::OverlapSphere(r, origins[i] - glm::vec3(0, 19.0f, 0), 3.0f, found); hits += found.size(); }
        });
        std::printf("queries  %7.3f ms/step  checksum %016llx  hits %zu\n", ms, (unsigned long long)checksum(r), hits);
    }
    // C: ten chains of twenty links on distance joints, hanging from the world, over 60 boxes.
    {
        entt::registry r; groundPlane(r);
        for (int c = 0; c < 10; ++c) {
            entt::entity previous = entt::null;
            for (int l = 0; l < 20; ++l) {
                const auto link = box(r, glm::vec3(c * 3.0f, 12.0f - l * 0.45f, 0.0f), 0.5f, glm::vec3(0.3f));
                auto& joint = r.emplace<JointComponent>(link);
                joint.type = JointComponent::Type::Distance;
                joint.distance = 0.45f;
                if (previous == entt::null) {
                    joint.connectedBody = entt::null;
                    joint.connectedAnchor = glm::vec3(c * 3.0f, 12.45f, 0.0f);
                } else {
                    joint.connectedBody = previous;
                }
                previous = link;
            }
        }
        for (int i = 0; i < 60; ++i) box(r, glm::vec3((i % 10) * 3.0f + 0.4f, 0.5f + (i / 10) * 1.1f, 0.3f), 1.0f);
        const double ms = timeSteps(60, 600, [&] { PhysicsSystem::Update(r, dt); });
        std::printf("chains   %7.3f ms/step  checksum %016llx\n", ms, (unsigned long long)checksum(r));
    }
    // T (S1, printed as `triggers`): forty kinematic platforms, moved by code (position and velocity written before every step, as a game that owns a mover does), cross forty static
    // trigger boxes, high above 200 dynamic boxes that fall onto the ground plane. Update is given a contact list, as the app gives one. The platform
    // runs 6 m along x and back in 120 steps; its trigger is a 2 m box 3 m along that line, so it is inside it for part of every pass. Triggers are
    // reported by contact: the last number is how many trigger contacts the list held over the timed steps (0 where a static trigger cannot report a
    // kinematic body).
    {
        entt::registry r; groundPlane(r);
        for (int i = 0; i < 10; ++i) for (int j = 0; j < 5; ++j) for (int k = 0; k < 4; ++k)
            box(r, glm::vec3(i * 1.2f, 0.6f + k * 1.1f, j * 1.2f), 1.0f);
        std::vector<entt::entity> platforms;
        for (int i = 0; i < 40; ++i) {
            const float z = 10.0f + (i % 8) * 3.0f, y = 8.0f + (i / 8) * 2.0f;
            const auto trigger = box(r, glm::vec3(3.0f, y, z), 1.0f, glm::vec3(2.0f, 1.0f, 2.0f), false);
            r.get<BoxColliderComponent>(trigger).isTrigger = true;
            const auto platform = box(r, glm::vec3(0.0f, y, z), 1.0f, glm::vec3(1.5f, 0.4f, 1.5f));
            r.get<RigidBodyComponent>(platform).isKinematic = true;
            platforms.push_back(platform);
        }
        std::vector<PhysicsSystem::Contact> contacts;
        size_t triggerContacts = 0;
        int tick = 0;
        const auto move = [&] {
            const int phase = (tick + 3) % 120;
            const bool forward = phase < 60;
            const float along = (forward ? phase : 120 - phase) * 0.1f;
            for (const auto platform : platforms) {
                r.get<TransformComponent>(platform).position.x = along;
                r.get<RigidBodyComponent>(platform).velocity = glm::vec3(forward ? 6.0f : -6.0f, 0.0f, 0.0f);
            }
            ++tick;
        };
        for (int i = 0; i < 60; ++i) { move(); PhysicsSystem::Update(r, dt, &contacts); }
        const double ms = timeSteps(0, 600, [&] {
            move();
            PhysicsSystem::Update(r, dt, &contacts);
            for (const auto& contact : contacts) triggerContacts += contact.isTrigger ? 1 : 0;
        });
        std::printf("triggers %7.3f ms/step  checksum %016llx  trigger contacts %zu\n", ms, (unsigned long long)checksum(r), triggerContacts);
    }
    // D: the exact queries on 120 colliders (rotated boxes, capsules, prisms), 200 rays, 50 RaycastAll, 50 box and 50 capsule
    // overlaps, and the same 50 sphere overlaps put to the old body and to the exact one. The world is not stepped.
    {
        entt::registry r;
        const std::string prism = writePrism("supersonic_bench_prism.obj");
        // Scene D's own generator, and its draws taken IN ORDER. std::uniform_real_distribution is implementation-defined, and so is the order
        // `glm::vec3(pick(), pick(), pick())` evaluates its arguments in (right to left on GCC, left to right on Clang), so a scene built from
        // them is a different scene on another compiler or library and its checksum cannot be compared between a cloud and a laptop. (Scenes A
        // to C are older and keep the generator their pinned checksums were made with: they are same-machine values.)
        uint64_t lcg = 11ull * 6364136223846793005ull + 1442695040888963407ull;
        const auto pick = [&](float lo, float hi) {
            lcg = lcg * 6364136223846793005ull + 1442695040888963407ull;
            const float unit = static_cast<float>(static_cast<uint32_t>(lcg >> 40)) / 16777216.0f;   // 24 bits: exact in a float, in [0, 1)
            return lo + (hi - lo) * unit;
        };
        const auto pick3 = [&](float loX, float hiX, float loY, float hiY, float loZ, float hiZ) {
            const float x = pick(loX, hiX);
            const float y = pick(loY, hiY);
            const float z = pick(loZ, hiZ);
            return glm::vec3(x, y, z);
        };
        for (int i = 0; i < 120; ++i) {
            const auto e = r.create();
            auto& t = r.emplace<TransformComponent>(e);
            t.position = pick3(0.0f, 40.0f, 0.0f, 6.0f, 0.0f, 40.0f);
            t.rotation = pick3(-3.1f, 3.1f, -3.1f, 3.1f, -3.1f, 3.1f);
            switch (i % 3) {
            case 0: t.scale = pick3(0.8f, 2.0f, 0.8f, 2.0f, 0.8f, 2.0f); r.emplace<BoxColliderComponent>(e); break;
            case 1: { auto& c = r.emplace<CapsuleColliderComponent>(e); c.radius = pick(0.3f, 0.7f); c.height = pick(1.0f, 2.5f); break; }
            default: t.scale = glm::vec3(pick(0.8f, 1.6f)); r.emplace<ConvexHullColliderComponent>(e).sourcePath = prism; break;
            }
        }
        std::vector<glm::vec3> origins, targets;
        for (int i = 0; i < 200; ++i) {
            const float fromX = pick(0.0f, 40.0f);
            const float fromZ = pick(0.0f, 40.0f);
            origins.push_back(glm::vec3(fromX, 15.0f, fromZ));
            targets.push_back(pick3(0.0f, 40.0f, 0.0f, 4.0f, 0.0f, 40.0f));
        }
        std::vector<PhysicsShape> boxes, capsules;
        for (int i = 0; i < 50; ++i) {
            const glm::vec3 centre = pick3(0.0f, 40.0f, 0.0f, 5.0f, 0.0f, 40.0f);
            const float half = pick(0.4f, 1.2f);
            const float radius = pick(0.3f, 0.6f);
            const float height = pick(1.0f, 2.5f);
            boxes.push_back(PhysicsShape::MakeBox(centre, glm::mat3(1.0f), glm::vec3(half)));
            capsules.push_back(PhysicsShape::MakeCapsule(centre, glm::mat3(1.0f), radius, height));
        }
        QueryFilter all; all.includeTriggers = true;
        size_t hits = 0;
        const auto queries = [&](bool hash, uint64_t& h) {
            const auto mix = [&](const void* p, size_t n) {
                const auto* b = static_cast<const unsigned char*>(p);
                for (size_t k = 0; k < n; ++k) { h ^= b[k]; h *= 1099511628211ull; }
            };
            std::vector<PhysicsSystem::RayHit> all_hits;
            for (size_t i = 0; i < origins.size(); ++i) {
                const glm::vec3 d = targets[i] - origins[i];
                const auto hit = PhysicsSystem::Raycast(r, origins[i], d, 100.0f, all);
                hits += hit.hit ? 1 : 0;
                if (hash) { mix(&hit.hit, sizeof(hit.hit)); mix(&hit.distance, sizeof(float)); mix(&hit.normal, sizeof(glm::vec3)); mix(&hit.entity, sizeof(hit.entity)); }
                if (i < 50) {
                    all_hits.clear();
                    PhysicsSystem::RaycastAll(r, origins[i], d, 100.0f, all, all_hits, 8);
                    hits += all_hits.size();
                    if (hash) for (const auto& a : all_hits) { mix(&a.distance, sizeof(float)); mix(&a.entity, sizeof(a.entity)); mix(&a.startsInside, 1); }
                }
            }
            std::vector<entt::entity> found;
            std::vector<PhysicsSystem::OverlapHit> overlaps;
            for (int i = 0; i < 50; ++i) {
                found.clear(); overlaps.clear();
                PhysicsSystem::OverlapShape(r, boxes[i], found, all);
                PhysicsSystem::OverlapShapeHits(r, capsules[i], overlaps, all);
                hits += found.size() + overlaps.size();
                if (hash) {
                    for (const auto e : found) mix(&e, sizeof(e));
                    for (const auto& o : overlaps) { mix(&o.entity, sizeof(o.entity)); mix(&o.depth, sizeof(float)); mix(&o.normal, sizeof(glm::vec3)); }
                }
            }
        };
        uint64_t sum = 1469598103934665603ull;
        queries(true, sum);                       // one pass, hashed (and the memo is warm for the timing below)
        const size_t oneIteration = hits;
        const double ms = timeSteps(5, 40, [&] { uint64_t ignored = 0; queries(false, ignored); });

        // The same 50 sphere overlaps: the old body (the closest-point test of each collider's bounding box) against the exact one.
        QueryFilter old = all; old.approximateShapes = true;
        size_t found = 0;
        std::vector<entt::entity> out;
        const auto spheres = [&](const QueryFilter& filter) {
            for (int i = 0; i < 50; ++i) { out.clear(); PhysicsSystem::OverlapSphere(r, boxes[i].centre, 3.0f, out, filter); found += out.size(); }
        };
        const double oldMs = timeSteps(5, 100, [&] { spheres(old); });
        const double exactMs = timeSteps(5, 100, [&] { spheres(all); });
        std::printf("exact    %7.3f ms/iter  checksum %016llx  hits %zu\n", ms, (unsigned long long)sum, oneIteration);
        std::printf("spheres  old %7.3f ms  exact %7.3f ms per 50 overlaps of radius 3 (%zu found in all)\n", oldMs, exactMs, found);
        std::remove((std::filesystem::temp_directory_path() / "supersonic_bench_prism.obj").string().c_str());
    }
    // E: 100 capsule casts and 100 box casts through the same kind of world as D (rotated boxes, capsules and prisms: 120 colliders), each from a point
    // above the scene a few metres along a motion that goes down and across it. The world is not stepped; the checksum is over every bit of every hit.
    {
        entt::registry r;
        const std::string prism = writePrism("supersonic_bench_prism_e.obj");
        uint64_t lcg = 13ull * 6364136223846793005ull + 1442695040888963407ull;
        const auto pick = [&](float lo, float hi) {
            lcg = lcg * 6364136223846793005ull + 1442695040888963407ull;
            const float unit = static_cast<float>(static_cast<uint32_t>(lcg >> 40)) / 16777216.0f;
            return lo + (hi - lo) * unit;
        };
        const auto pick3 = [&](float loX, float hiX, float loY, float hiY, float loZ, float hiZ) {
            const float x = pick(loX, hiX);
            const float y = pick(loY, hiY);
            const float z = pick(loZ, hiZ);
            return glm::vec3(x, y, z);
        };
        for (int i = 0; i < 120; ++i) {
            const auto e = r.create();
            auto& t = r.emplace<TransformComponent>(e);
            t.position = pick3(0.0f, 40.0f, 0.0f, 6.0f, 0.0f, 40.0f);
            t.rotation = pick3(-3.1f, 3.1f, -3.1f, 3.1f, -3.1f, 3.1f);
            switch (i % 3) {
            case 0: t.scale = pick3(0.8f, 2.0f, 0.8f, 2.0f, 0.8f, 2.0f); r.emplace<BoxColliderComponent>(e); break;
            case 1: { auto& c = r.emplace<CapsuleColliderComponent>(e); c.radius = pick(0.3f, 0.7f); c.height = pick(1.0f, 2.5f); break; }
            default: t.scale = glm::vec3(pick(0.8f, 1.6f)); r.emplace<ConvexHullColliderComponent>(e).sourcePath = prism; break;
            }
        }
        std::vector<PhysicsShape> shapes;
        std::vector<glm::vec3> motions;
        for (int i = 0; i < 200; ++i) {
            const glm::vec3 from = pick3(2.0f, 38.0f, 6.0f, 10.0f, 2.0f, 38.0f);
            const glm::vec3 motion = pick3(-4.0f, 4.0f, -9.0f, -4.0f, -4.0f, 4.0f);
            if (i % 2 == 0) {
                // Two draws in one call's arguments would be evaluated in the compiler's order (GCC's last first, Clang's first first): named, they are in this one.
                const float radius = pick(0.3f, 0.5f);
                const float height = pick(1.2f, 2.0f);
                shapes.push_back(PhysicsShape::MakeCapsule(from, glm::mat3(1.0f), radius, height));
            } else {
                shapes.push_back(PhysicsShape::MakeBox(from, glm::mat3(1.0f), pick3(0.3f, 0.6f, 0.3f, 0.6f, 0.3f, 0.6f)));
            }
            motions.push_back(motion);
        }
        QueryFilter all; all.includeTriggers = true;
        size_t hits = 0;
        const auto casts = [&](bool hash, uint64_t& h) {
            const auto mix = [&](const void* p, size_t n) {
                const auto* b = static_cast<const unsigned char*>(p);
                for (size_t k = 0; k < n; ++k) { h ^= b[k]; h *= 1099511628211ull; }
            };
            for (size_t i = 0; i < shapes.size(); ++i) {
                const ShapeCastHit hit = PhysicsSystem::ShapeCast(r, shapes[i], motions[i], all);
                hits += hit.hit ? 1 : 0;
                if (hash) {
                    mix(&hit.hit, sizeof(hit.hit)); mix(&hit.fraction, sizeof(float)); mix(&hit.point, sizeof(glm::vec3));
                    mix(&hit.normal, sizeof(glm::vec3)); mix(&hit.entity, sizeof(hit.entity)); mix(&hit.startsOverlapping, 1);
                    mix(&hit.iterations, 1);
                }
            }
        };
        uint64_t sum = 1469598103934665603ull;
        casts(true, sum);
        const size_t oneIteration = hits;
        const double ms = timeSteps(5, 40, [&] { uint64_t ignored = 0; casts(false, ignored); });
        std::printf("casts    %7.3f ms/iter  checksum %016llx  hits %zu  (100 capsule casts and 100 box casts, 120 colliders)\n", ms, (unsigned long long)sum, oneIteration);
        std::remove((std::filesystem::temp_directory_path() / "supersonic_bench_prism_e.obj").string().c_str());
    }
    // F (S35): 200 crates on a 256 x 64 tile map.
    {
        entt::registry r;
        const auto map = r.create();
        r.emplace<TransformComponent>(map).position = glm::vec3(0.0f, 64.0f, 0.0f);
        auto& tiles = r.emplace<TilemapComponent>(map);
        tiles.atlasColumns = 1;
        tiles.Resize(256, 64);
        for (uint32_t row = 0; row < 64; ++row) {
            const bool floor = row >= 62;
            const bool platformRow = row == 20 || row == 32 || row == 44 || row == 56;
            for (uint32_t column = 0; column < 256; ++column) {
                // Platforms of sixteen cells with sixteen of gap, each row shifted a little so that the gaps do not line up.
                const bool platform = platformRow && ((column + row * 3) / 16) % 2 == 0;
                if (floor || platform) tiles.Set(column, row, TilemapComponent::MakeCell(0));
            }
        }
        r.emplace<TilemapColliderComponent>(map);
        // Integer arithmetic only: mt19937 is specified, the distributions are not.
        std::mt19937 rng(11);
        for (int i = 0; i < 200; ++i) {
            const float x = 1.0f + static_cast<float>(rng() % 2500u) * 0.1f;
            const float y = 46.0f + static_cast<float>(rng() % 170u) * 0.1f;
            box(r, glm::vec3(x, y, 0.0f), 1.0f, glm::vec3(0.8f));
        }
        const double ms = timeSteps(60, 600, [&] { PhysicsSystem::Update(r, dt); });
        std::printf("tiles    %7.3f ms/step  checksum %016llx\n", ms, (unsigned long long)checksum(r));
    }
    return 0;
}

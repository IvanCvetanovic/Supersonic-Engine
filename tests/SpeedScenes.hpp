#pragma once

// FOUR FIXED SCENES for the speed suite (test_speed, tools/bench/speed_bench, tools/speed.py): a workload each, built from a
// fixed seed into a registry, so that "how much work was that" has the same answer on every machine and a number that moves
// means a workload moved. Header only, so a game's own suites can reuse the builders through Supersonic::TestHarness.
//
//   cubes_10k       a 100 x 100 grid of identical cubes: one mesh, one material (or ten, to break the batches). The draw path
//                   and the transform pass at ten thousand entities, which is under the 65,536 instance records a frame holds.
//   bodies_1k       a thousand boxes and spheres in two hundred and fifty stacks of four, on a static floor slab. The solver, the
//                   broad phase, sleeping.
//   characters_300  three hundred bender.gltf characters, each with an Animator. Bender has two joints, so three hundred of
//                   them are 600 palette matrices, far under the palette's default (VulkanRenderer::kDefaultSkinPaletteMatrices).
//   lit2d           an orthographic level: about two thousand unlit blended quads that take 2D light, 48 Light2DComponents
//                   (under kMaxLights2D, 64) and, in process only, 64 shadow strips.
//
// THE SIZES ARE GUESSES until the owner has run one real level of each game with `--frames 300 --fixed-step` and compared its
// [Counts] block with these scenes' (docs/planning/2026-11-28-s28-local-handoff.md says how); change a number here and every
// count in tools/speed/counts.json moves with it, which is the file's point.
//
// SHADOW STRIPS cannot be saved: Light2DShadowsComponent is runtime only, so a .scene cannot carry them. BuildLit2D takes a flag.
// The in-process suite builds the scene WITH its 64 strips and asserts GatherShadows2D keeps them; the engine run loads the saved
// file, which has none, so tools/speed.py does not time the strip path of the shader (test_gpupass covers it for correctness).
// The two legs are two different scenes, and counts.json keeps them in separate sections.
//
// Random numbers here are std::mt19937's raw output mapped by hand: the engine's output is fixed by the standard and the
// standard's distributions are not, so a std::uniform_real_distribution would make the layout, and every count after it, differ
// between libstdc++, libc++ and MSVC. And every draw is its own statement: how an argument list orders its evaluations is
// unspecified, so two draws in one expression would differ between GCC and Clang (see Seeded::Vec3).

#include "core/AnimationLibrary.hpp"
#include "core/AnimationSystem.hpp"
#include "core/Components.hpp"
#include "core/Light2D.hpp"
#include "core/ParticleSystem.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/ScriptEngine.hpp"
#include "core/SimCounts.hpp"
#include "core/TransformSystem.hpp"

#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace Supersonic::SpeedScenes {

inline constexpr const char* kBenderModel = "assets/models/bender.gltf";

// One scene of the four: its name, the number of frames the CPU suite steps it (the counts are exact for THAT number and no
// other), and whether it is heavy enough that a build with checked iterators (MSVC Debug) skips it with a printed reason.
struct SceneSpec {
    const char* name;
    int ticks;
    bool heavy;
};

inline constexpr SceneSpec kScenes[] = {
    {"cubes_10k", 6, false},
    {"bodies_1k", 300, true},
    {"characters_300", 30, true},
    {"lit2d", 6, false},
};

class Seeded {
public:
    explicit Seeded(uint32_t seed) : m_engine(seed) {}

    // [0, 1), twenty-four bits: exact in a float, the same on every library.
    float Unit() { return static_cast<float>(m_engine() >> 8) * (1.0f / 16777216.0f); }
    float Range(float low, float high) { return low + (high - low) * Unit(); }

    // Three numbers in the order a reader sees them: x, then y, then z. THIS is how a builder takes more than one number at a
    // time. Two Range calls inside one argument list (glm::vec3(a + random.Range(..), b, c + random.Range(..))) have no order the
    // language fixes: GCC evaluates arguments right to left and Clang left to right, so the layout of the scene, and every count
    // after it, would be a property of the compiler. (test_speed pins the order against a generator read one number at a time.)
    glm::vec3 Vec3(float low, float high) {
        const float x = Range(low, high);
        const float y = Range(low, high);
        const float z = Range(low, high);
        return glm::vec3(x, y, z);
    }

private:
    std::mt19937 m_engine;
};

inline entt::entity AddCamera(entt::registry& registry, glm::vec3 position, float yaw, float pitch,
                              bool orthographic = false, float orthoHeight = 10.0f) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, "Main Camera");
    registry.emplace<TransformComponent>(entity).position = position;
    auto& camera = registry.emplace<CameraComponent>(entity);
    camera.position = position;
    camera.yaw = yaw;
    camera.pitch = pitch;
    camera.fov = 50.0f;
    camera.farPlane = 400.0f;
    camera.isPrimary = true;
    camera.flyControlsEnabled = false;
    if (orthographic) {
        camera.projection = CameraComponent::Projection::Orthographic;
        camera.orthoHeight = orthoHeight;
    }
    return entity;
}

inline entt::entity AddSun(entt::registry& registry, bool castsShadow) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, "Sun");
    registry.emplace<TransformComponent>(entity);
    auto& light = registry.emplace<LightComponent>(entity);
    light.type = 0;
    light.direction = glm::vec3(0.5f, 0.8f, 0.4f);
    light.intensity = 1.6f;
    light.castsShadow = castsShadow;
    return entity;
}

// ---- cubes_10k -----------------------------------------------------------------------------------------------------------

// With tenMaterials the cubes cycle through ten different materials (three albedo textures by two normal maps, then unlit
// ones), which breaks the draw batches the single-material grid is one run of.
inline void BuildCubes10k(entt::registry& registry, bool tenMaterials = false) {
    AddCamera(registry, glm::vec3(0.0f, 140.0f, 110.0f), -90.0f, -52.0f);
    AddSun(registry, false);   // ten thousand casters in four cascades would measure the shadow passes, not the draw path

    static const char* const kAlbedo[] = {"", "assets/textures/uv_grid.png", "assets/textures/floor_tiles.png"};
    static const char* const kNormal[] = {"", "assets/textures/tiles_normal.png"};

    for (int row = 0; row < 100; ++row) {
        for (int column = 0; column < 100; ++column) {
            const entt::entity cube = registry.create();
            registry.emplace<TagComponent>(cube, "Cube");
            registry.emplace<TransformComponent>(cube).position =
                glm::vec3((static_cast<float>(column) - 49.5f) * 1.5f, 0.0f, (static_cast<float>(row) - 49.5f) * 1.5f);
            registry.emplace<MeshComponent>(cube).primitiveType = "Cube";
            auto& material = registry.emplace<MaterialComponent>(cube);
            material.albedoColor = glm::vec4(0.8f, 0.7f, 0.6f, 1.0f);
            if (tenMaterials) {
                const int which = (row * 100 + column) % 10;
                material.albedoTexturePath = kAlbedo[which % 3];
                material.normalTexturePath = kNormal[(which / 3) % 2];
                material.unlit = which >= 6;
            }
            registry.emplace<RenderableComponent>(cube);
        }
    }
}

// ---- bodies_1k -----------------------------------------------------------------------------------------------------------

inline void BuildBodies1k(entt::registry& registry) {
    // A FLOOR THAT IS A COLLIDER, not the settings' ground plane. The plane only holds a body up: it has no friction, so a box
    // that touches it slides for ever and nothing in the scene ever falls asleep (measured: 600 frames, none of 24 bodies
    // asleep, all of them moving at several metres a second). A static slab has the friction the solver gives every contact,
    // so the stacks settle, topple and sleep, which is the part of the solver this scene is for.
    const entt::entity floor = registry.create();
    registry.emplace<TagComponent>(floor, "Floor");
    registry.emplace<TransformComponent>(floor).position = glm::vec3(15.6f, -0.5f, 5.85f);
    registry.emplace<MeshComponent>(floor).primitiveType = "Cube";
    registry.get<TransformComponent>(floor).scale = glm::vec3(40.0f, 1.0f, 24.0f);
    registry.emplace<MaterialComponent>(floor).albedoColor = glm::vec4(0.55f, 0.55f, 0.58f, 1.0f);
    registry.emplace<RenderableComponent>(floor);
    registry.emplace<BoxColliderComponent>(floor);

    AddCamera(registry, glm::vec3(16.0f, 18.0f, 40.0f), -90.0f, -24.0f);
    AddSun(registry, true);

    Seeded random(7u);
    // Two hundred and fifty stacks, twenty-five by ten, four bodies high: the shape of physics_bench's first scene (stacks of
    // four boxes falling onto the ground), scaled up. A stack is a little wider apart than its bodies, each body is nudged
    // sideways by the seed so that no stack is a perfect one, and the top of every third stack is a sphere, which rests on a flat
    // surface wherever it lands on it.
    for (int layer = 0; layer < 4; ++layer) {
        for (int row = 0; row < 10; ++row) {
            for (int column = 0; column < 25; ++column) {
                const entt::entity body = registry.create();
                registry.emplace<TagComponent>(body, "Body");
                auto& transform = registry.emplace<TransformComponent>(body);
                const float jitterX = random.Range(-0.15f, 0.15f);   // x, then z: a fixed order (see Seeded::Vec3)
                const float jitterZ = random.Range(-0.15f, 0.15f);
                transform.position = glm::vec3(static_cast<float>(column) * 1.3f + jitterX,
                                               0.6f + static_cast<float>(layer) * 1.15f,
                                               static_cast<float>(row) * 1.3f + jitterZ);
                const bool sphere = layer == 3 && (column + row) % 3 == 0;
                registry.emplace<MeshComponent>(body).primitiveType = sphere ? "Sphere" : "Cube";
                auto& material = registry.emplace<MaterialComponent>(body);
                material.albedoColor = glm::vec4(random.Vec3(0.3f, 1.0f), 1.0f);
                registry.emplace<RenderableComponent>(body);
                registry.emplace<RigidBodyComponent>(body).mass = 1.0f;
                if (sphere) {
                    registry.emplace<SphereColliderComponent>(body).radius = 0.5f;
                } else {
                    registry.emplace<BoxColliderComponent>(body);
                }
            }
        }
    }
}

// ---- characters_300 ------------------------------------------------------------------------------------------------------

inline void BuildCharacters300(entt::registry& registry) {
    AddCamera(registry, glm::vec3(0.0f, 30.0f, 48.0f), -90.0f, -30.0f);
    AddSun(registry, false);

    for (int row = 0; row < 15; ++row) {
        for (int column = 0; column < 20; ++column) {
            const entt::entity character = registry.create();
            registry.emplace<TagComponent>(character, "Character");
            auto& transform = registry.emplace<TransformComponent>(character);
            transform.position = glm::vec3((static_cast<float>(column) - 9.5f) * 2.4f, 0.0f, (static_cast<float>(row) - 7.0f) * 2.4f);
            transform.scale = glm::vec3(1.2f);
            registry.emplace<MeshComponent>(character).filePath = kBenderModel;
            registry.emplace<MaterialComponent>(character);
            registry.emplace<RenderableComponent>(character);
            auto& animator = registry.emplace<AnimatorComponent>(character);
            animator.clipName = (row + column) % 2 == 0 ? "Bend" : "Twist";
            // Out of step with one another, or every character is in the same pose and the work is one pose three hundred times.
            animator.time = 0.05f * static_cast<float>((row * 20 + column) % 17);
        }
    }
}

// The rig is resolved from the mesh path by SyncSkeletons (a SkinnedMeshComponent is never saved), as the app does at its
// resource sync. Reads assets/models/bender.gltf from the working directory.
inline void PrepareCharacters(entt::registry& registry, AnimationLibrary& library) {
    AnimationSystem::SyncSkeletons(registry, library);
}

// ---- lit2d ---------------------------------------------------------------------------------------------------------------

inline constexpr uint32_t kLit2DLights = 48;
inline constexpr uint32_t kLit2DStrips = 64;

inline void BuildLit2D(entt::registry& registry, bool withStrips) {
    AddCamera(registry, glm::vec3(0.0f, 0.0f, 10.0f), -90.0f, 0.0f, true, 20.0f);

    Seeded random(11u);
    // 64 x 32 blended quads, half a unit apart: the view is 20 units high and about 35 wide.
    for (int row = 0; row < 32; ++row) {
        for (int column = 0; column < 64; ++column) {
            const entt::entity quad = registry.create();
            registry.emplace<TagComponent>(quad, "Sprite");
            auto& transform = registry.emplace<TransformComponent>(quad);
            transform.position = glm::vec3((static_cast<float>(column) - 31.5f) * 0.5f, (static_cast<float>(row) - 15.5f) * 0.5f,
                                           static_cast<float>((row + column) % 4) * 0.01f);
            transform.scale = glm::vec3(0.45f, 0.45f, 1.0f);
            registry.emplace<MeshComponent>(quad).primitiveType = "Quad";
            auto& material = registry.emplace<MaterialComponent>(quad);
            material.albedoColor = glm::vec4(random.Vec3(0.4f, 1.0f), 0.85f);
            material.unlit = true;
            material.transparent = true;
            material.clampToEdge = true;
            material.sprite2D.enabled = true;
            material.sprite2D.ambient = glm::vec3(0.1f, 0.1f, 0.13f);
            material.sprite2D.lightMask = 1;
            auto& renderable = registry.emplace<RenderableComponent>(quad);
            renderable.castsShadow = false;
        }
    }

    // Forty-eight lamps in an 8 x 6 lattice over the same area.
    std::vector<entt::entity> lamps;
    for (uint32_t index = 0; index < kLit2DLights; ++index) {
        const entt::entity lamp = registry.create();
        registry.emplace<TagComponent>(lamp, "Lamp");
        registry.emplace<TransformComponent>(lamp).position =
            glm::vec3((static_cast<float>(index % 8) - 3.5f) * 4.2f, (static_cast<float>(index / 8) - 2.5f) * 3.2f, 0.0f);
        auto& light = registry.emplace<Light2DComponent>(lamp);
        light.color = random.Vec3(0.5f, 1.0f);
        light.intensity = 1.5f;
        light.range = 4.0f;
        light.height = 0.8f;
        lamps.push_back(lamp);
    }

    // Runtime only: nothing saves a strip, so the file the engine run loads has none.
    if (withStrips) {
        for (uint32_t strip = 0; strip < kLit2DStrips; ++strip) {
            const entt::entity lamp = lamps[strip % 16];
            auto& shadows = registry.get_or_emplace<Light2DShadowsComponent>(lamp);
            const glm::vec3 centre = registry.get<TransformComponent>(lamp).position;
            const float spread = 0.3f * static_cast<float>(strip / 16 + 1);
            Light2DShadowsComponent::Strip one;
            one.corners[0] = glm::vec2(centre.x + spread, centre.y - 0.5f);
            one.corners[1] = glm::vec2(centre.x + spread, centre.y + 0.5f);
            one.corners[2] = glm::vec2(centre.x + spread + 1.0f, centre.y - 0.6f);
            one.corners[3] = glm::vec2(centre.x + spread + 1.0f, centre.y + 0.6f);
            one.corners[4] = glm::vec2(centre.x + spread + 1.5f, centre.y);
            one.opacity = 0.8f;
            shadows.strips.push_back(one);
        }
    }
}

// ---- running a scene -----------------------------------------------------------------------------------------------------

// What the three systems that allocate asked the allocator for in one frame (tests/AllocationCounter.hpp counts, where it can):
// the physics step, the worse of the two transform passes, and the pose evaluation.
struct AllocationSample {
    uint64_t physics{0};
    uint64_t transform{0};
    uint64_t poses{0};

    void Merge(const AllocationSample& other) {
        if (other.physics > physics) physics = other.physics;
        if (other.transform > transform) transform = other.transform;
        if (other.poses > poses) poses = other.poses;
    }
};

// Returns how many allocations have been made so far in this process (Allocations::Count, or nothing where it does not count).
using AllocationCounterFn = uint64_t (*)();

// One frame's systems, in the order the app runs them (SupersonicApp::Run): the tick's physics and scripts, the frame's animation
// clock and particles, the transform pass, the poses the renderer is about to read, and the second transform pass, which the
// app runs after the editor so the renderer sees what it moved. With `count` and `allocations`, what the three systems that
// allocate asked of the allocator this frame is written to `allocations`.
inline void StepFrame(entt::registry& registry, const AnimationLibrary& library,
                      AllocationCounterFn count = nullptr, AllocationSample* allocations = nullptr) {
    constexpr float kDelta = 1.0f / 60.0f;
    const auto measure = [&](uint64_t& into, auto&& call) {
        const uint64_t before = count != nullptr ? count() : 0;
        call();
        const uint64_t spent = count != nullptr ? count() - before : 0;
        if (spent > into) into = spent;
    };
    AllocationSample frame;

    measure(frame.physics, [&] { PhysicsSystem::Update(registry, kDelta); });
    ScriptEngine::Update(registry, kDelta);
    AnimationSystem::Advance(registry, library, kDelta);
    ParticleSystem::Update(registry, kDelta);
    measure(frame.transform, [&] { TransformSystem::UpdateWorldTransforms(registry); });
    measure(frame.poses, [&] { AnimationSystem::EvaluatePoses(registry, library); });
    measure(frame.transform, [&] { TransformSystem::UpdateWorldTransforms(registry); });

    if (allocations != nullptr) *allocations = frame;
}

// What a scene did over its ticks: the last frame's SimCounts whole (gauges and flows), and the flows summed over every frame
// (a trajectory's fingerprint: the contact points over a whole run say more than the last frame's). And, when asked, the most
// allocations each system made in any of the last few frames: the steady state, after the first frames have grown what grows.
struct RunCounts {
    SimCounts last;
    SimCounts flowSums;
    AllocationSample allocations;
};

inline constexpr int kSteadyStateFrames = 3;

inline RunCounts RunScene(entt::registry& registry, const AnimationLibrary& library, int ticks,
                          AllocationCounterFn count = nullptr) {
    RunCounts result;
    auto& sim = registry.ctx().insert_or_assign<SimCounts>(SimCounts{});
    for (int tick = 0; tick < ticks; ++tick) {
        sim.Reset();
        AllocationSample frame;
        StepFrame(registry, library, count, &frame);
        if (tick >= ticks - kSteadyStateFrames) result.allocations.Merge(frame);
        for (const SimCountsField& field : kSimCountsFields) {
            if (!field.gauge) result.flowSums.*field.member += sim.*field.member;
        }
    }
    result.last = sim;
    return result;
}

} // namespace Supersonic::SpeedScenes

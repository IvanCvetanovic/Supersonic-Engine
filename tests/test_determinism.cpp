// Tests that the simulation does the same thing twice.
//
// It did not. Three runs of one binary over one scene produced three different
// images, because everything that needed a clock read the frame delta - the
// real, variable time the last frame took to draw - and accumulated it.
// ScriptComponent::elapsed did exactly that and drove std::sin off the result.
//
// That is not a small inaccuracy. Nothing can be replayed, no test can assert
// on what a simulation produced, two machines in a network game disagree
// immediately, and a bug a player reports cannot be reproduced by the person
// fixing it. It is also what stopped the shadow-pass cache from being tested
// end to end: a rendered frame could not be compared against anything, because
// the same scene did not render the same way twice.

#include "TestHarness.hpp"
#include "NavFixtures.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include "core/StateHash.hpp"
#include "core/TickPacer.hpp"
#include "core/TimeControl.hpp"
#include "core/SimulationClock.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/RandomService.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptRegistry.hpp"
#include "core/Components.hpp"
#include "core/TerrainGenerator.hpp"
#include "core/EntityIds.hpp"
#include "core/EventQueue.hpp"
#include "core/GlobalState.hpp"
#include "core/NavSystem.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/SceneSerializer.hpp"
#include "core/TransformSystem.hpp"
#include "core/TimeTravelDebugger.hpp"

#include <array>
#include <functional>
#include <limits>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace Supersonic;

namespace {

// A scene with something to get wrong: bodies at different heights that land,
// bounce, interact and settle, plus a static floor to land on.
void buildScene(entt::registry& registry) {
    const auto floorEntity = registry.create();
    registry.emplace<TransformComponent>(floorEntity, glm::vec3(0.0f, 0.0f, 0.0f),
                                         glm::vec3(0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
    registry.emplace<BoxColliderComponent>(floorEntity);

    for (int i = 0; i < 6; ++i) {
        const auto box = registry.create();
        registry.emplace<TransformComponent>(
            box, glm::vec3(static_cast<float>(i) * 0.9f - 2.0f, 2.0f + static_cast<float>(i) * 1.3f,
                           static_cast<float>(i % 3) * 0.4f));
        auto& body = registry.emplace<RigidBodyComponent>(box);
        body.restitution = 0.1f * static_cast<float>(i);
        registry.emplace<BoxColliderComponent>(box);
    }

    const auto ball = registry.create();
    registry.emplace<TransformComponent>(ball, glm::vec3(0.3f, 8.0f, 0.1f));
    registry.emplace<RigidBodyComponent>(ball).restitution = 0.6f;
    registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;
}

uint64_t runFor(int ticks) {
    entt::registry registry;
    buildScene(registry);

    auto& clock = registry.ctx().emplace<SimulationClock>();
    clock.fixedDelta = 1.0f / 60.0f;

    for (int i = 0; i < ticks; ++i) {
        ++clock.tick;
        PhysicsSystem::Update(registry, clock.fixedDelta);
    }
    return StateHash::Compute(registry);
}

// ---- The default path, recorded before integrateAfterSolve existed ----------
//
// kCanonical below pins one scene: boxes and a ball falling onto a floor. It
// does not reach a joint, a body put to sleep, a platform a script moves, a
// parented body turning about two axes at once, a hull or a capsule, or the
// world ground plane - and those are the paths a change to the order of a step
// can disturb without moving it.
//
// The two scenes here are scripted to reach all of them. Their hashes were
// recorded by running them on the engine as it stood BEFORE a body could ask to
// be moved after the solve, and they are asserted unchanged by the engine that
// can. Comparing a second world on the new code would prove nothing: both
// worlds run the same code, so a default path the change had altered would be
// altered in both.

// What a script owns in the mixed world: the platform it moves by hand.
struct MixedWorld {
    entt::entity platform{entt::null};
};

MixedWorld buildMixedWorld(entt::registry& registry) {
    MixedWorld world;

    const auto fixed = [&](const glm::vec3& position, const glm::vec3& rotation,
                           const glm::vec3& scale) {
        const auto entity = registry.create();
        registry.emplace<TransformComponent>(entity, position, rotation, scale);
        registry.emplace<BoxColliderComponent>(entity);
        return entity;
    };
    const auto crate = [&](const glm::vec3& position, float mass, float restitution) {
        const auto entity = registry.create();
        registry.emplace<TransformComponent>(entity, position);
        auto& body = registry.emplace<RigidBodyComponent>(entity);
        body.mass = mass;
        body.restitution = restitution;
        registry.emplace<BoxColliderComponent>(entity);
        return entity;
    };
    const auto ball = [&](const glm::vec3& position, float restitution) {
        const auto entity = registry.create();
        registry.emplace<TransformComponent>(entity, position);
        registry.emplace<RigidBodyComponent>(entity).restitution = restitution;
        registry.emplace<SphereColliderComponent>(entity).radius = 0.5f;
        return entity;
    };

    // The floor, and a ramp tilted about Z for a ball to roll down.
    fixed(glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(80.0f, 1.0f, 40.0f));
    fixed(glm::vec3(9.0f, 1.5f, 0.0f), glm::vec3(0.0f, 0.0f, -0.35f), glm::vec3(5.0f, 0.4f, 3.0f));
    registry.get<RigidBodyComponent>(ball(glm::vec3(8.0f, 3.4f, 0.0f), 0.1f)).friction = 0.8f;

    // A stack of three, which settles and goes to sleep.
    for (int i = 0; i < 3; ++i) {
        crate(glm::vec3(-6.0f, 1.0f + 1.15f * static_cast<float>(i), 0.0f), 1.0f,
              0.05f * static_cast<float>(i));
    }

    // Balls: one that bounces, spinning about Z, and one spinning about a diagonal.
    registry.get<RigidBodyComponent>(ball(glm::vec3(-3.0f, 6.0f, 0.0f), 0.7f)).angularVelocity =
        glm::vec3(0.0f, 0.0f, 4.0f);
    registry.get<RigidBodyComponent>(ball(glm::vec3(-1.5f, 7.0f, 0.2f), 0.4f)).angularVelocity =
        glm::vec3(1.0f, 2.0f, 0.0f);

    // A heavy crate tumbling about all three axes, damped in both senses.
    const auto tumbler = crate(glm::vec3(0.0f, 3.0f, 0.0f), 2.0f, 0.2f);
    registry.get<TransformComponent>(tumbler).rotation = glm::vec3(0.3f, 0.5f, 0.2f);
    auto& tumbling = registry.get<RigidBodyComponent>(tumbler);
    tumbling.angularVelocity = glm::vec3(2.0f, 1.0f, 3.0f);
    tumbling.linearDamping = 0.1f;
    tumbling.angularDamping = 0.1f;

    // A capsule, and a hull cube dropped turned.
    const auto capsule = registry.create();
    registry.emplace<TransformComponent>(capsule, glm::vec3(2.5f, 3.0f, 0.0f));
    registry.emplace<RigidBodyComponent>(capsule);
    auto& capsuleShape = registry.emplace<CapsuleColliderComponent>(capsule);
    capsuleShape.radius = 0.4f;
    capsuleShape.height = 2.0f;

    const auto hull = registry.create();
    registry.emplace<TransformComponent>(hull, glm::vec3(5.0f, 3.0f, 0.0f),
                                         glm::vec3(0.4f, 0.0f, 0.3f), glm::vec3(1.0f));
    registry.emplace<MeshComponent>(hull, std::string("Cube"), std::string(), 0u, 0u);
    registry.emplace<ConvexHullColliderComponent>(hull);
    registry.emplace<RigidBodyComponent>(hull);

    // A platform a script slides, with cargo that is not allowed to sleep.
    world.platform = fixed(glm::vec3(14.0f, 1.5f, 0.0f), glm::vec3(0.0f), glm::vec3(4.0f, 0.5f, 3.0f));
    auto& platformBody = registry.emplace<RigidBodyComponent>(world.platform);
    platformBody.isKinematic = true;
    platformBody.friction = 1.0f;
    platformBody.restitution = 0.0f;
    const auto cargo = crate(glm::vec3(14.0f, 2.5f, 0.0f), 1.0f, 0.0f);
    registry.get<RigidBodyComponent>(cargo).friction = 1.0f;
    registry.get<RigidBodyComponent>(cargo).allowSleep = false;

    // A box put to sleep directly, and one dropped on it to wake it.
    const auto sleeper = crate(glm::vec3(20.0f, 1.0f, 0.0f), 1.0f, 0.1f);
    auto& asleep = registry.get<RigidBodyComponent>(sleeper);
    asleep.isSleeping = true;
    asleep.sleepPosition = glm::vec3(20.0f, 1.0f, 0.0f);
    crate(glm::vec3(20.1f, 4.0f, 0.0f), 1.0f, 0.1f);

    // A child of a parent turned about two axes, spinning about two of its own.
    const auto parent = registry.create();
    registry.emplace<TransformComponent>(parent, glm::vec3(24.0f, 6.0f, 0.0f),
                                         glm::vec3(0.0f, 0.7f, 0.2f), glm::vec3(1.0f));
    const auto child = crate(glm::vec3(0.0f), 1.0f, 0.3f);
    registry.emplace<HierarchyComponent>(child, parent);
    registry.get<RigidBodyComponent>(child).angularVelocity = glm::vec3(1.0f, 2.0f, 0.5f);

    // Bodies with their rotation or position locked.
    const auto frozen = crate(glm::vec3(28.0f, 3.0f, 0.0f), 1.0f, 0.2f);
    registry.get<RigidBodyComponent>(frozen).freezeRotation = true;
    registry.get<RigidBodyComponent>(frozen).angularVelocity = glm::vec3(1.0f, 2.0f, 3.0f);
    const auto planar = crate(glm::vec3(30.0f, 3.0f, 0.0f), 1.0f, 0.2f);
    registry.get<RigidBodyComponent>(planar).lockPosition = glm::bvec3(false, false, true);
    registry.get<RigidBodyComponent>(planar).lockRotation = glm::bvec3(true, true, false);
    registry.get<RigidBodyComponent>(planar).angularVelocity = glm::vec3(1.0f, 2.0f, 3.0f);
    registry.get<RigidBodyComponent>(planar).velocity = glm::vec3(0.5f, 0.0f, 0.5f);

    // A pendulum from a point in the world.
    const auto bob = crate(glm::vec3(-5.0f, 8.0f, 0.0f), 1.0f, 0.2f);
    registry.get<RigidBodyComponent>(bob).allowSleep = false;
    auto& rope = registry.emplace<JointComponent>(bob);
    rope.type = JointComponent::Type::Distance;
    rope.connectedAnchor = glm::vec3(-10.0f, 8.0f, 0.0f);
    rope.distance = 5.0f;

    // Two links: the first hung from the world, the second from the first.
    const auto upper = crate(glm::vec3(-22.0f, 8.0f, 0.0f), 1.0f, 0.2f);
    registry.get<RigidBodyComponent>(upper).allowSleep = false;
    registry.get<RigidBodyComponent>(upper).velocity = glm::vec3(2.0f, 0.0f, 0.0f);
    auto& upperJoint = registry.emplace<JointComponent>(upper);
    upperJoint.type = JointComponent::Type::Distance;
    upperJoint.connectedAnchor = glm::vec3(-22.0f, 10.0f, 0.0f);
    upperJoint.distance = 2.0f;
    const auto lower = crate(glm::vec3(-22.0f, 6.0f, 0.0f), 1.0f, 0.2f);
    registry.get<RigidBodyComponent>(lower).allowSleep = false;
    auto& lowerJoint = registry.emplace<JointComponent>(lower);
    lowerJoint.type = JointComponent::Type::Distance;
    lowerJoint.connectedBody = upper;
    lowerJoint.distance = 2.0f;

    // A door on a hinge, horizontal at the start so it swings down under gravity.
    const auto door = registry.create();
    registry.emplace<TransformComponent>(door, glm::vec3(-16.0f, 6.0f, 0.0f));
    auto& doorBody = registry.emplace<RigidBodyComponent>(door);
    doorBody.allowSleep = false;
    doorBody.angularDamping = 0.0f;
    registry.emplace<BoxColliderComponent>(door).size = glm::vec3(3.0f, 0.3f, 1.0f);
    auto& hinge = registry.emplace<JointComponent>(door);
    hinge.type = JointComponent::Type::Hinge;
    hinge.anchor = glm::vec3(-1.5f, 0.0f, 0.0f);
    hinge.connectedAnchor = glm::vec3(-17.5f, 6.0f, 0.0f);
    hinge.axis = glm::vec3(0.0f, 0.0f, 1.0f);
    hinge.connectedAxis = glm::vec3(0.0f, 0.0f, 1.0f);

    return world;
}

// No collider anywhere under it: the world ground plane is the floor.
void buildPlaneWorld(entt::registry& registry) {
    PhysicsSettings settings;
    settings.hasGroundPlane = true;
    settings.groundPlaneY = 0.0f;
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));

    const auto crate = [&](const glm::vec3& position, float mass, float restitution) {
        const auto entity = registry.create();
        registry.emplace<TransformComponent>(entity, position);
        auto& body = registry.emplace<RigidBodyComponent>(entity);
        body.mass = mass;
        body.restitution = restitution;
        registry.emplace<BoxColliderComponent>(entity);
        return entity;
    };

    const auto turned = crate(glm::vec3(0.0f, 4.0f, 0.0f), 1.0f, 0.5f);
    registry.get<TransformComponent>(turned).rotation = glm::vec3(0.2f, 0.1f, 0.3f);
    registry.get<RigidBodyComponent>(turned).angularVelocity = glm::vec3(1.0f, 2.0f, 3.0f);
    crate(glm::vec3(0.0f, 6.0f, 0.0f), 3.0f, 0.2f);
    crate(glm::vec3(5.0f, 0.5f, 0.0f), 1.0f, 0.0f); // resting on the plane: goes to sleep

    const auto ball = registry.create();
    registry.emplace<TransformComponent>(ball, glm::vec3(2.0f, 6.0f, 0.0f));
    registry.emplace<RigidBodyComponent>(ball).restitution = 0.8f;
    registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;

    const auto damped = crate(glm::vec3(-3.0f, 5.0f, 0.0f), 1.0f, 0.3f);
    registry.get<RigidBodyComponent>(damped).velocity = glm::vec3(3.0f, 1.0f, 0.0f);
    registry.get<RigidBodyComponent>(damped).linearDamping = 0.3f;

    const auto capsule = registry.create();
    registry.emplace<TransformComponent>(capsule, glm::vec3(-6.0f, 4.0f, 0.0f));
    registry.emplace<RigidBodyComponent>(capsule);
    registry.emplace<CapsuleColliderComponent>(capsule);

    const auto hull = registry.create();
    registry.emplace<TransformComponent>(hull, glm::vec3(-9.0f, 4.0f, 0.0f),
                                         glm::vec3(0.3f, 0.2f, 0.1f), glm::vec3(1.0f));
    registry.emplace<MeshComponent>(hull, std::string("Cube"), std::string(), 0u, 0u);
    registry.emplace<ConvexHullColliderComponent>(hull);
    registry.emplace<RigidBodyComponent>(hull);

    const auto parent = registry.create();
    registry.emplace<TransformComponent>(parent, glm::vec3(8.0f, 6.0f, 0.0f),
                                         glm::vec3(0.0f, 0.9f, 0.0f), glm::vec3(1.0f));
    const auto child = crate(glm::vec3(0.0f), 1.0f, 0.4f);
    registry.emplace<HierarchyComponent>(child, parent);
    registry.get<RigidBodyComponent>(child).angularVelocity = glm::vec3(0.5f, 1.5f, 1.0f);
}

constexpr std::array<int, 13> kTrailTicks = { 1, 2, 3, 5, 8, 13, 21, 34, 55, 89, 144, 233, 377 };
using Trail = std::array<uint64_t, kTrailTicks.size()>;

// The state hash at each checkpoint of a run of the fixed step, with the world's
// transforms refreshed between steps as a running game refreshes them.
template <typename Script>
Trail trailOf(entt::registry& registry, Script&& beforeEachStep) {
    Trail hashes{};
    size_t next = 0;
    TransformSystem::UpdateWorldTransforms(registry);
    for (int tick = 1; tick <= kTrailTicks.back(); ++tick) {
        beforeEachStep();
        PhysicsSystem::Update(registry, 1.0f / 60.0f);
        TransformSystem::UpdateWorldTransforms(registry);
        if (tick == kTrailTicks[next]) hashes[next++] = StateHash::Compute(registry);
    }
    return hashes;
}

// Every body asks to be moved after the solve. A kinematic one is flagged too,
// on purpose: the flag has to be ignored there, and a world that left it out
// would not say so.
void flagEveryBody(entt::registry& registry) {
    for (auto entity : registry.view<RigidBodyComponent>()) {
        registry.get<RigidBodyComponent>(entity).integrateAfterSolve = true;
    }
}

// What a script does to a lift: the transform by a step's worth, and the
// velocity that says so.
void slideTheLift(entt::registry& registry, const MixedWorld& world) {
    registry.get<TransformComponent>(world.platform).position +=
        glm::vec3(0.8f, 0.0f, 0.0f) * (1.0f / 60.0f);
    registry.get<RigidBodyComponent>(world.platform).velocity = glm::vec3(0.8f, 0.0f, 0.0f);
}

Trail mixedWorldTrail(bool flagged = false) {
    entt::registry registry;
    const MixedWorld world = buildMixedWorld(registry);
    if (flagged) flagEveryBody(registry);
    return trailOf(registry, [&] { slideTheLift(registry, world); });
}

Trail planeWorldTrail(bool flagged = false) {
    entt::registry registry;
    buildPlaneWorld(registry);
    if (flagged) flagEveryBody(registry);
    return trailOf(registry, [] {});
}

// The same fixture scene as runFor, flagged or not, loaded through the file or
// built in place, and handed back as the hash it ends at.
uint64_t runForWithTheFlag(int ticks, bool flagged) {
    entt::registry registry;
    buildScene(registry);
    if (flagged) flagEveryBody(registry);
    for (int i = 0; i < ticks; ++i) PhysicsSystem::Update(registry, 1.0f / 60.0f);
    return StateHash::Compute(registry);
}

uint64_t runLoadedFor(const std::string& text, int ticks) {
    entt::registry registry;
    const SerializationResult loaded = SceneSerializer::DeserializeFromString(registry, text);
    if (!loaded.ok) return 0;
    for (int i = 0; i < ticks; ++i) PhysicsSystem::Update(registry, 1.0f / 60.0f);
    return StateHash::Compute(registry);
}

// Reports every checkpoint, and - when any differ - the lines to paste in, so a
// deliberate change of the default path is a pasted block and not an archaeology
// of which tick moved first.
void checkTrail(const char* scene, const Trail& actual, const Trail& recorded) {
    bool differs = false;
    for (size_t i = 0; i < actual.size(); ++i) {
        char line[160];
        std::snprintf(line, sizeof line, "%s tick %d hashed to 0x%016llx, recorded 0x%016llx", scene,
                      kTrailTicks[i], static_cast<unsigned long long>(actual[i]),
                      static_cast<unsigned long long>(recorded[i]));
        CHECK_MSG(actual[i] == recorded[i], line);
        differs = differs || actual[i] != recorded[i];
    }
    if (!differs) return;
    std::printf("  %s as it hashes now:\n", scene);
    for (size_t i = 0; i < actual.size(); ++i) {
        std::printf("    0x%016llxull, // tick %d\n", static_cast<unsigned long long>(actual[i]),
                    kTrailTicks[i]);
    }
}

// Recorded on the engine at 5781518, the commit before integrateAfterSolve, and RE-recorded when the friction solve was given axes that are fixed
// for a contact's step and a signed accumulator each (PhysicsSystem, the velocity solve): the plane world's first 34 ticks are as they were, the mixed
// world's boxes are in contact from its first tick and none of its checkpoints is.
// Re-recorded once more when a body in contact stopped holding its neighbour awake (the wake rule reads a neighbour's velocity from the START of the
// step, not with the step's own gravity in it): the mixed world's stacks now sleep, and its checkpoints from tick 34 on moved; the plane world's did not.
// Re-recorded again when restitution was applied at the contact and not at a gap (a pair closing inside the step is left alone for the step that closes it): every scene whose bodies bounce moved.
// Re-recorded again with the rest speed of the bounce tied to gravity (an approach slower than twice what gravity adds in a step is not a bounce): the scenes whose bodies bounce moved.
constexpr Trail kRecordedMixedWorld = {{
    0x6639a751603c3c0bull, // tick 1
    0xf8caa43318cd9829ull, // tick 2
    0x9fd49068da4b9ae0ull, // tick 3
    0x4e58ce94e50475e3ull, // tick 5
    0x7f6bb982783926e6ull, // tick 8
    0x70e409f360fa51deull, // tick 13
    0xe259220a8690a7eeull, // tick 21
    0x37944497f4820818ull, // tick 34
    0xdb8a524f5433f94dull, // tick 55
    0xdcbdd3404b95bedeull, // tick 89
    0x493d4718feee54f1ull, // tick 144
    0xbaf7e3d6e3c76ffaull, // tick 233
    0x8b3871801fce8913ull, // tick 377
}};
constexpr Trail kRecordedPlaneWorld = {{
    0xff6a8bc1da27ac5bull, // tick 1
    0x77a5cfbcbe018f61ull, // tick 2
    0xd02cf8ee8f86aa6bull, // tick 3
    0x2b540946484163b7ull, // tick 5
    0x591daf672637eb34ull, // tick 8
    0x8cab6aeb7b8f581aull, // tick 13
    0x13e511022cac31adull, // tick 21
    0x5fc3b1c7fbc9f185ull, // tick 34
    0x1ccf0187b45a1d46ull, // tick 55
    0xdbe93c72f6f4016aull, // tick 89
    0x471937bc047f913bull, // tick 144
    0xd420c4ad58fb483aull, // tick 233
    0x1b7f3c7dc12a1ee8ull, // tick 377
}};

} // namespace

static void testTheSameSceneSteppedTwiceAgreesExactly() {
    // The whole claim, and it is bit equality rather than a tolerance. A
    // tolerance would be a decision about how far two runs may drift before it
    // counts, which is the question this test exists to answer - so it cannot
    // also be the test's parameter.
    const uint64_t first = runFor(240);
    const uint64_t second = runFor(240);

    CHECK_MSG(first == second,
              "four seconds of simulation must reproduce exactly: " +
                  std::to_string(first) + " vs " + std::to_string(second));

    // And again from a third run, because two agreeing could still be two
    // copies of the same accident.
    CHECK_MSG(runFor(240) == first, "and a third time");
}

static void testTheCanonicalSceneHashesToTheSameNumberOnEveryBuild() {
    // THE CROSS-TOOLCHAIN GATE, and the only test here that is about a machine
    // rather than about the code.
    //
    // Every other test compares two hashes computed in one process, so a build
    // whose floats behave differently agrees with itself perfectly and passes
    // all of them. That is exactly the shape of failure this suite exists to
    // catch, one level up: reproducibility that holds within a binary and not
    // between two. A recording is only worth sending to somebody if the number
    // means the same thing on their machine.
    //
    // So the number is written down. Four seconds of the fixture scene - six
    // boxes and a ball falling onto a floor, which runs the integrator, the
    // broadphase, the SAT narrowphase and the impulse solver - has one answer,
    // and it is this one.
    //
    // WHEN THIS FAILS, it is a decision and not a chore. Either the simulation
    // changed, in which case every recording on disk has stopped comparing and
    // the constant should move deliberately; or the toolchain changed, in which
    // case a replay does not cross that boundary and that is the thing worth
    // knowing. Updating the number to make the suite green without deciding
    // which of those happened is how this stops meaning anything.
    //
    // ONE NUMBER ON EVERY PLATFORM, since 10 September 2026.
    //
    // Before that it was one number per C runtime. MSVC and GCC on Windows
    // share the UCRT and agreed on 8818694387102185031; GCC 13.3, GCC 14.2 and
    // clang 18.1 against glibc 2.39 all gave 7854318744396420989. The owner
    // decided the claim is cross-platform, and measuring the difference found
    // it was entirely libm: an atan2f one ulp apart on tick 29, then asinf,
    // sinf and cosf. So the simulation stopped calling libm - DetMath.hpp
    // builds those functions from operations IEEE 754 fixes everywhere, and
    // contraction is off - and this constant moved ONCE, deliberately, to the
    // value both runtimes now produce
    // (docs/planning/2026-09-10-cross-platform-determinism.md).
    //
    // Verified on 10 September on MSVC 14.50 against the UCRT and GCC 13.3
    // against glibc 2.39, both x64 Release, at the value that stood then. The value
    // below is the one after the friction rewrite below, measured on GCC 13.3 and on
    // Clang 18.1.3 (libstdc++), both against glibc 2.39 (28 November, the second at S8:
    // docs/planning/2026-11-28-measured-determinism-legs.md) and not yet on MSVC. A platform that disagrees is a
    // finding about that platform, not a second number to write down.
    //
    // Moved once more the same day, and deliberately, from 881310125714727098.
    // The narrowphase's face bias multiplied a NEGATIVE overlap too, so two
    // shapes a hair apart gave the tie to an edge axis (ARCHITECTURE.md, the SAT
    // details), and the canonical scene has such approaches. Checked that the
    // move is that and nothing else: putting back the old arithmetic for an
    // overlapping edge contact's depth - the one other number the fix touched -
    // leaves this value exactly where it is.
    //
    // And once more, deliberately, from 6794834318059694172, when friction's two tangent axes were fixed for the step (the solver had derived
    // the axis again on every pass from the contact's sliding direction, with one unsigned accumulator, and walked a box at rest sideways at a
    // combined friction of 0.4 to 0.6). The scene's boxes land on a floor and rest there, which is what the change touches.
    // Re-recorded again when restitution was applied at the contact and not at a gap (a pair closing inside the step is left alone for the step that closes it): every scene whose bodies bounce moved.
    // Re-recorded again with the rest speed of the bounce tied to gravity (an approach slower than twice what gravity adds in a step is not a bounce): the scenes whose bodies bounce moved.
    constexpr uint64_t kCanonical = 9336017844395371136ull;

    const uint64_t actual = runFor(240);
    CHECK_MSG(actual == kCanonical,
              "the canonical scene hashed to " + std::to_string(actual) +
                  ", and this build expects " + std::to_string(kCanonical));
}

static void testTheDefaultPathHashesAsItDidBeforeABodyCouldMoveAfterTheSolve() {
    // WHAT THIS PINS. Every body in these two scenes is left at its defaults, and
    // the hashes were recorded by the engine that had no way to say otherwise. If
    // a change to the order of a step - a body moved after the solve, a branch
    // added to the integrate loop, a helper pulled out of it - altered one float
    // of what an ordinary body does, a checkpoint here moves. The first scene
    // reaches contacts, sleep, joints (to the world and body to body), a hinge, a
    // hull, a capsule, a kinematic platform, a parented spinning child and the
    // axis locks; the second reaches the world ground plane.
    //
    // WHEN THIS FAILS it is a decision, as with kCanonical: either the default
    // path changed on purpose and the block printed above is pasted in, or it
    // changed by accident and that is the bug.
    //
    // Fails under: moving any body's integration after the solve when it did not
    // ask; running the rotation of an ordinary body through a different formula;
    // applying a deferred move to a body that is asleep, kinematic or under the
    // ground plane.
    checkTrail("mixed world", mixedWorldTrail(), kRecordedMixedWorld);
    checkTrail("plane world", planeWorldTrail(), kRecordedPlaneWorld);
}

static void testTheGroundPlaneWorldHashesAsItDidWhenEveryBodyIsFlagged() {
    // The plane is resolved inside the integrate loop, so the flag is ignored
    // under it: a world in which EVERY body asks for the new order must hash,
    // tick for tick, to the numbers recorded before the order existed.
    //
    // Fails under: honouring the flag when the scene has the ground plane on.
    checkTrail("plane world, every body flagged", planeWorldTrail(true), kRecordedPlaneWorld);
}

static void testAFlaggedWorldIsAsReproducibleAsAnyOtherAndIsNotTheSameWorld() {
    // Both halves, as for the hash itself. The flagged mixed world, run twice,
    // lands on the same number at every checkpoint - the deferral keeps nothing
    // between runs - and it is NOT the number the unflagged world lands on,
    // which is the flag doing something in a scene with contacts, joints and
    // sleepers. A flag that changed nothing would pass the first half alone.
    //
    // Fails under: state kept across steps or runs in the deferral (the two
    // runs disagree); the flag not read (the flagged world is the recorded one).
    const Trail first = mixedWorldTrail(true);
    const Trail second = mixedWorldTrail(true);
    CHECK_MSG(first == second, "a flagged world run twice must hash the same at every checkpoint");
    CHECK_MSG(first.back() != kRecordedMixedWorld.back(),
              "and it must not be the world the flag was not set in");
    CHECK_MSG(runForWithTheFlag(240, true) == runForWithTheFlag(240, true),
              "the fixture scene flagged is as reproducible");
    CHECK_MSG(runForWithTheFlag(240, true) != runForWithTheFlag(240, false),
              "and is not the unflagged fixture scene");
}

static void testAFlaggedBodyThatTouchesNothingLeavesTheRestOfTheWorldAlone() {
    // The deferral is a list that lives for one step. A flagged body far from
    // everything, in a world full of contacts and joints, must not change what
    // any OTHER body does by a bit: not through the list (an entry applied to
    // the wrong body, an entry that outlives its step), and not through the
    // early return (taken by the solve having nothing to do, which this world
    // never does).
    //
    // Compared body for body against the same world without it.
    //
    // Fails under: a deferred entry applied to the wrong entity; entries kept
    // between steps; the move applied to every body when the list is not empty.
    entt::registry alone;
    entt::registry crowded;
    const MixedWorld aloneWorld = buildMixedWorld(alone);
    const MixedWorld crowdedWorld = buildMixedWorld(crowded);

    const auto stray = crowded.create();
    crowded.emplace<TransformComponent>(stray, glm::vec3(300.0f, 300.0f, 0.0f));
    auto& strayBody = crowded.emplace<RigidBodyComponent>(stray);
    strayBody.velocity = glm::vec3(0.0f, 30.0f, 1.0f);
    strayBody.angularVelocity = glm::vec3(1.0f, 2.0f, 3.0f);
    strayBody.integrateAfterSolve = true;
    crowded.emplace<BoxColliderComponent>(stray);

    TransformSystem::UpdateWorldTransforms(alone);
    TransformSystem::UpdateWorldTransforms(crowded);
    int firstDifference = -1;
    for (int tick = 0; tick < 240 && firstDifference < 0; ++tick) {
        slideTheLift(alone, aloneWorld);
        slideTheLift(crowded, crowdedWorld);
        PhysicsSystem::Update(alone, 1.0f / 60.0f);
        PhysicsSystem::Update(crowded, 1.0f / 60.0f);
        TransformSystem::UpdateWorldTransforms(alone);
        TransformSystem::UpdateWorldTransforms(crowded);

        for (auto entity : alone.view<RigidBodyComponent>()) {
            const auto& a = alone.get<TransformComponent>(entity);
            const auto& b = crowded.get<TransformComponent>(entity);
            const auto& ra = alone.get<RigidBodyComponent>(entity);
            const auto& rb = crowded.get<RigidBodyComponent>(entity);
            if (a.position != b.position || a.rotation != b.rotation || ra.velocity != rb.velocity ||
                ra.angularVelocity != rb.angularVelocity || ra.isSleeping != rb.isSleeping) {
                firstDifference = tick;
                break;
            }
        }
    }
    CHECK_MSG(firstDifference < 0,
              "a flagged body that touches nothing must not disturb any other body; first "
              "difference on tick " + std::to_string(firstDifference));
    CHECK_MSG(crowded.get<TransformComponent>(stray).position.y > 330.0f,
              "while it does fly, by its own velocity");
}

static void testABodyNothingTouchesIsMovedTheSameWhetherOrNotItMovesAfterTheSolve() {
    // THE EARLY RETURN. Update stops before the solve when there is nothing to
    // solve - fewer than two colliders, or none that can meet - and a move that
    // waited for the solve would be lost there. No scene with contacts reaches
    // that line, which is why the checks above, all of them in worlds the solver
    // works in, cannot see it: delete the call that applies the moves on the
    // early return and every one of them stays green, a flagged world still
    // reproduces and still differs from the unflagged one. This is the test that
    // goes red.
    //
    // Three scenes, each a single body nothing can touch, tumbling about two or
    // three axes and damped both ways: with no collider anywhere; with a lone
    // collider; and a child of a parent that is turned about two axes and scaled
    // unevenly (the basis the move is converted through, kept across the solve).
    // The flagged body must end every step EXACTLY where its unflagged twin
    // does, and it must have gone somewhere - a body that never moves is also
    // "the same" as another that never moves.
    //
    // Fails under: the deferred moves not applied on the early return (the
    // flagged body stays where it started); applied twice; applied from a velocity
    // the step did not leave it; the move not converted through the parent's
    // basis; the rotation formula differing from the integrate loop's.
    for (int variant = 0; variant < 3; ++variant) {
        const auto build = [variant](entt::registry& registry, bool flagged) {
            entt::entity parent = entt::null;
            if (variant == 2) {
                parent = registry.create();
                registry.emplace<TransformComponent>(parent, glm::vec3(5.0f, 10.0f, 0.0f),
                                                     glm::vec3(0.4f, 0.7f, 0.2f),
                                                     glm::vec3(2.0f, 1.0f, 3.0f));
            }
            const auto body = registry.create();
            auto& transform = registry.emplace<TransformComponent>(body);
            if (variant != 2) {
                transform.position = glm::vec3(0.0f, 10.0f, 0.0f);
                transform.rotation = glm::vec3(0.3f, 0.5f, 0.2f);
            } else {
                registry.emplace<HierarchyComponent>(body, parent);
            }
            auto& rigid = registry.emplace<RigidBodyComponent>(body);
            rigid.velocity = glm::vec3(1.0f, 2.0f, 0.5f);
            rigid.angularVelocity = glm::vec3(2.0f, 1.0f, 3.0f);
            rigid.linearDamping = 0.1f;
            rigid.angularDamping = 0.1f;
            rigid.allowSleep = false;
            rigid.integrateAfterSolve = flagged;
            if (variant == 1) registry.emplace<BoxColliderComponent>(body);
            TransformSystem::UpdateWorldTransforms(registry);
            return body;
        };

        entt::registry unflagged;
        entt::registry flagged;
        const auto plain = build(unflagged, false);
        const auto asked = build(flagged, true);
        const glm::vec3 start = flagged.get<TransformComponent>(asked).position;

        int firstDifference = -1;
        for (int step = 0; step < 120 && firstDifference < 0; ++step) {
            PhysicsSystem::Update(unflagged, 1.0f / 60.0f);
            PhysicsSystem::Update(flagged, 1.0f / 60.0f);
            TransformSystem::UpdateWorldTransforms(unflagged);
            TransformSystem::UpdateWorldTransforms(flagged);

            const auto& a = unflagged.get<TransformComponent>(plain);
            const auto& b = flagged.get<TransformComponent>(asked);
            const auto& ra = unflagged.get<RigidBodyComponent>(plain);
            const auto& rb = flagged.get<RigidBodyComponent>(asked);
            if (a.position != b.position || a.rotation != b.rotation || ra.velocity != rb.velocity ||
                ra.angularVelocity != rb.angularVelocity) {
                firstDifference = step;
            }
        }
        CHECK_MSG(firstDifference < 0,
                  "scene " + std::to_string(variant) + ": a body nothing touches must be moved "
                  "exactly as the unflagged one is; first difference on step " +
                      std::to_string(firstDifference));
        CHECK_MSG(glm::length(flagged.get<TransformComponent>(asked).position - start) > 0.5f,
                  "scene " + std::to_string(variant) + ": and it must have gone somewhere");
    }
}

static void testTheFlagInASceneFileReachesTheSimulationAndIsNotState() {
    // Two things about a flag that comes in from a file. It survives the file -
    // a scene saved flagged and loaded plays out as the flagged world does, and
    // not as the world it was before it was flagged - and it is authored
    // configuration, like friction, so it is NOT folded into the state hash: a
    // world's hash before anything has stepped is the same flagged or not. The
    // second half is a decision, not an accident: a recording only ever
    // diverges where the flag changes what a step does.
    //
    // Fails under: a codec that drops the key (the loaded scene plays out
    // unflagged); a state hash that includes the flag (the tick-zero hashes
    // differ).
    entt::registry flaggedSource;
    entt::registry plainSource;
    buildScene(flaggedSource);
    buildScene(plainSource);
    flagEveryBody(flaggedSource);

    CHECK_MSG(StateHash::Compute(flaggedSource) == StateHash::Compute(plainSource),
              "the flag is configuration and not state: tick zero hashes alike");

    const std::string flaggedText = SceneSerializer::SerializeToString(flaggedSource);
    const std::string plainText = SceneSerializer::SerializeToString(plainSource);
    CHECK_MSG(flaggedText.find("\"IntegrateAfterSolve\": true") != std::string::npos,
              "a flagged scene says so in its file");
    CHECK_MSG(plainText.find("IntegrateAfterSolve") == std::string::npos,
              "and an unflagged one does not mention it");

    const uint64_t viaFlaggedFile = runLoadedFor(flaggedText, 240);
    CHECK_MSG(viaFlaggedFile != 0 && viaFlaggedFile == runLoadedFor(flaggedText, 240),
              "a flagged scene loaded twice plays out the same way");
    CHECK_MSG(viaFlaggedFile != runLoadedFor(plainText, 240),
              "and not the way the same scene unflagged does: the flag reached the simulation");
}

static void testTheHashMovesWhenTheSimulationDoes() {
    // The other half. A hash that never changes agrees with everything and
    // proves nothing - which is exactly what a state oracle would look like if
    // it were reading a field the simulation does not touch.
    const uint64_t early = runFor(1);
    const uint64_t settling = runFor(30);
    const uint64_t late = runFor(240);

    CHECK_MSG(early != settling, "one tick and thirty are different states");
    CHECK_MSG(settling != late, "thirty and two hundred and forty likewise");
}

static void testTheHashDoesNotDependOnEntityCreationOrder() {
    // EnTT iterates in an order that comes from how components were added and
    // removed, not from the state. Two registries holding identical values can
    // walk them differently, and a hash that folded them in sequence would call
    // that a divergence - a determinism test that fails on scenes that agree.
    entt::registry forward;
    entt::registry shuffled;

    std::vector<entt::entity> made;
    for (int i = 0; i < 5; ++i) {
        const auto e = forward.create();
        forward.emplace<TransformComponent>(e, glm::vec3(static_cast<float>(i), 1.0f, 0.0f));
        made.push_back(e);
    }

    // The same entities and values, but the components attached back to front.
    std::vector<entt::entity> mirror;
    for (int i = 0; i < 5; ++i) mirror.push_back(shuffled.create());
    for (int i = 4; i >= 0; --i) {
        shuffled.emplace<TransformComponent>(mirror[static_cast<size_t>(i)],
                                             glm::vec3(static_cast<float>(i), 1.0f, 0.0f));
    }

    CHECK_MSG(StateHash::Compute(forward) == StateHash::Compute(shuffled),
              "the same state must hash the same however it was built");
}

static void testTheSameSceneHashesTheSameHoweverManyLoadsPrecededIt() {
    // THE ONE THAT DECIDES WHETHER ANY OF THIS SURVIVES LEAVING THE PROCESS.
    //
    // Every other test here builds one registry and never reloads it, so all
    // of them agree with a hash that depends on how many scenes have been
    // loaded before this one. A real run does not look like that: the editor
    // loads a scene, plays it, stops, loads it again; a packaged game loads a
    // level, the player dies, it loads the same level. If the hash moves across
    // a reload then "this run reproduces" is a claim about one process that has
    // done nothing else, which is not a claim anybody can use.
    //
    // EnTT's entity handle is an index and a VERSION packed into one integer,
    // and destroying an entity bumps the version so a stale handle can be
    // spotted. registry.clear() destroys everything, so the second load gets
    // the same indices back carrying different versions - and a seed taken from
    // the whole handle therefore differs while the state is identical.
    entt::registry registry;

    buildScene(registry);
    const uint64_t first = StateHash::Compute(registry);

    // The same scene again, into the same registry, exactly as a reload does.
    registry.clear();
    buildScene(registry);
    const uint64_t second = StateHash::Compute(registry);

    CHECK_MSG(first == second,
              "a reloaded scene is the same state and must hash the same: " +
                  std::to_string(first) + " vs " + std::to_string(second));

    // And a third, because the version increments each time: two loads could
    // agree by an accident that three would not survive.
    registry.clear();
    buildScene(registry);
    CHECK_MSG(StateHash::Compute(registry) == first, "and again on the third load");
}

static void testASceneLoadedTwiceThroughTheSerializerHashesTheSame() {
    // The test above proves the HASH does not care how many times a registry
    // has been cleared. This proves the thing that actually has to be true for
    // a replay to be worth anything: that the real load path - the one an
    // editor Stop/Play and a packaged game's level reload both go through -
    // puts the world back in a state the oracle calls identical.
    //
    // Those are two different claims and only this one involves
    // SceneSerializer, which clears the registry and then creates one entity
    // per array element in file order. That order is what makes the indices
    // line up; if a load ever started creating before clearing, or resolved
    // parents by creating out of order, the hash would move and this would say
    // so.
    entt::registry authored;
    buildScene(authored);
    const std::string text = SceneSerializer::SerializeToString(authored);

    entt::registry loaded;
    const SerializationResult first = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(first.ok, "the scene must load at all: " + first.message);
    const uint64_t firstHash = StateHash::Compute(loaded);

    // The same text again, into the registry that already holds it. This is a
    // reload, not a fresh process.
    const SerializationResult second = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(second.ok, "and load again: " + second.message);

    CHECK_MSG(StateHash::Compute(loaded) == firstHash,
              "reloading a scene must land on the state it was already in");

    // And a registry that has never loaded anything agrees with one that has,
    // which is the cross-PROCESS half: a recording made this morning and a
    // replay run this afternoon are two different registries with two different
    // histories, and they have to agree about tick zero or nothing after it
    // means anything.
    entt::registry fresh;
    CHECK_MSG(SceneSerializer::DeserializeFromString(fresh, text).ok, "a fresh registry loads it");
    CHECK_MSG(StateHash::Compute(fresh) == firstHash,
              "a scene's state does not depend on what the registry did before it");
}

static void testAValueOnTheWrongEntityIsADifferentState() {
    // Two crates swapping positions is not the same world, even though the set
    // of positions is unchanged. A hash that summed per-entity contributions
    // without seeding them by entity would be blind to it.
    entt::registry a;
    entt::registry b;

    const auto a0 = a.create();
    const auto a1 = a.create();
    a.emplace<TransformComponent>(a0, glm::vec3(1.0f, 0.0f, 0.0f));
    a.emplace<TransformComponent>(a1, glm::vec3(2.0f, 0.0f, 0.0f));

    const auto b0 = b.create();
    const auto b1 = b.create();
    b.emplace<TransformComponent>(b0, glm::vec3(2.0f, 0.0f, 0.0f));
    b.emplace<TransformComponent>(b1, glm::vec3(1.0f, 0.0f, 0.0f));

    CHECK_MSG(StateHash::Compute(a) != StateHash::Compute(b),
              "swapping two entities' positions is a different state");
}

// ---------------------------------------------------------------------------
// Stable entity ids and the hash (X2)
// ---------------------------------------------------------------------------

namespace {

// One entity at a known place, made the way the engine's own paths make one: it has an id
// if the registry is in use and none if it is not.
entt::entity placed(entt::registry& registry, float x) {
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "E");
    registry.emplace<TransformComponent>(entity, glm::vec3(x, 1.0f, 0.0f));
    EntityIds::AssignIfInUse(registry, entity);
    return entity;
}

// FNV-1a as the hash folds it, written out here so the extended-coverage case below can
// compute what the contributor should have produced instead of asking the contributor.
uint64_t fnv(uint64_t hash, const void* data, size_t bytes) {
    const auto* input = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < bytes; ++i) {
        hash ^= input[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

// What a load installs into the context, so a registry that was built by hand and one that
// was loaded are compared on identity and not on whether gravity has been folded in.
void withDefaultSettings(entt::registry& registry) {
    registry.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
}

} // namespace

static void testAWorldRestoredFromItsOwnSnapshotHashesLikeTheLiveOne() {
    // THE DEFECT, and its fix. Build A, B, C, destroy B, create D. EnTT hands B's slot to D,
    // so the live indices are A0 C2 D1; written out and read into a FRESH registry the same
    // three come back as A0 C1 D2. The hash was seeded on the index, so the same world hashed
    // differently depending on which process held it: a save-game, a rollback or a replay made
    // in one process and read in another could never agree with the live one.
    //
    // With ids the entity is its own seed, and the slot does not matter.
    entt::registry live;
    EntityIds::Attach(live);
    withDefaultSettings(live);
    placed(live, 1.0f);
    const auto b = placed(live, 2.0f);
    placed(live, 3.0f);
    live.destroy(b);
    const auto d = placed(live, 4.0f);
    CHECK_MSG(entt::to_entity(d) == entt::to_entity(b), "D sits in the slot B freed (the shape of the defect)");

    const std::string snapshot = SceneSerializer::SerializeSnapshot(live);
    entt::registry fresh;
    CHECK(SceneSerializer::DeserializeFromString(fresh, snapshot).ok);
    CHECK_MSG(StateHash::Compute(live) == StateHash::Compute(fresh),
              "a world restored from its own snapshot hashes like the live one, whichever slots it landed in");

    // And the number itself, for the path no other pin covers: every value above is of a world
    // with no ids, or a comparison of two registries that could agree on a wrong number. This is
    // the id-seeded hash (the domain constant and the 8-byte id for each entity, the counter
    // folded after them) of this very world, read back from the snapshot. It was captured on
    // GCC 13.3 (x86-64, Linux) when the pin was added, not produced by an older engine: it is
    // here so that the one run on MSVC checks that the id-seeded path agrees with GCC, which
    // nothing else short of a replay across machines would. A run that disagrees is a finding
    // about the hash, never a number to re-pin.
    constexpr uint64_t kIdSeededOnGcc = 912080616527429447ull;
    CHECK_MSG(StateHash::Compute(live) == kIdSeededOnGcc,
              "the id-seeded hash of this world is the value captured on GCC 13.3");
    CHECK_MSG(StateHash::Compute(fresh) == kIdSeededOnGcc, "and so is the restored one's");

    // And it is still a hash: move one entity and it differs.
    live.get<TransformComponent>(d).position.x += 1.0f;
    CHECK_MSG(StateHash::Compute(live) != StateHash::Compute(fresh), "an edit is still a different state");

    // The same shape in registries that were never put in use is the defect, kept and pinned
    // so nobody mistakes the fix for something it is not. The three numbers were produced by
    // the engine BEFORE ids existed (on a registry given the settings a load installs): the
    // live world and the world a fresh registry reads back disagree, and loaded back into the
    // SAME registry the slots return (clear() keeps the packed order and create() hands the
    // slots out front to back), so Play and Stop were never affected.
    constexpr uint64_t kLiveBeforeIds = 18159749333208168103ull;
    constexpr uint64_t kFreshBeforeIds = 14409948574961410087ull;
    entt::registry raw;
    withDefaultSettings(raw);
    placed(raw, 1.0f);
    const auto rawB = placed(raw, 2.0f);
    placed(raw, 3.0f);
    raw.destroy(rawB);
    placed(raw, 4.0f);
    const std::string text = SceneSerializer::SerializeSnapshot(raw);
    CHECK_MSG(!EntityIds::InUse(raw), "nothing here turned the raw registry on");
    CHECK_MSG(StateHash::Compute(raw) == kLiveBeforeIds, "a raw registry hashes as it did before ids existed");
    entt::registry rawFresh;
    CHECK(SceneSerializer::DeserializeFromString(rawFresh, text).ok);
    CHECK_MSG(!EntityIds::InUse(rawFresh), "and loading its text does not turn a registry on");
    CHECK_MSG(StateHash::Compute(rawFresh) == kFreshBeforeIds, "and so does the fresh one, to a different number");
    CHECK_MSG(kLiveBeforeIds != kFreshBeforeIds,
              "which is the defect: live A0 C2 D1 against fresh A0 C1 D2 are not the same hash");
    CHECK(SceneSerializer::DeserializeFromString(raw, text).ok);
    CHECK_MSG(StateHash::Compute(raw) == kLiveBeforeIds, "loaded back into the same registry the indices return");
}

static void testARegistryNeverInUseHashesAndRoundTripsExactlyAsItAlwaysDid() {
    // kCanonical and the recorded trails above are built with a bare registry.create() and
    // must not have moved; this adds the other halves of the guarantee. Every registry that is
    // not in use hashes with the index seed and no counter, writes no id, and reads back to
    // the text it wrote.
    entt::registry registry;
    buildScene(registry);
    CHECK_MSG(!EntityIds::InUse(registry), "a raw-built registry holds no allocator state");
    // The value the engine produced for this scene at tick zero before ids existed.
    CHECK_MSG(StateHash::Compute(registry) == 659507729677990463ull,
              "the hash of a registry that is not in use is the number it always was");

    // From here the comparison is with a registry that was LOADED, and a load installs the
    // world's settings, which the hash folds in: the live one is given the same first.
    withDefaultSettings(registry);

    // The snapshot, which writes every float at the digits that read back as the same float:
    // a file keeps six, and a scene whose positions are not exact at six would hash differently
    // after a round trip for a reason that has nothing to do with ids.
    const std::string text = SceneSerializer::SerializeSnapshot(registry);
    CHECK_MSG(text.find("\"Id\"") == std::string::npos && text.find("NextEntityId") == std::string::npos,
              "and its text carries no id and no counter");
    entt::registry restored;
    CHECK(SceneSerializer::DeserializeFromString(restored, text).ok);
    CHECK_MSG(!EntityIds::InUse(restored), "reading it back does not turn the registry on");
    CHECK_MSG(SceneSerializer::SerializeSnapshot(restored) == text, "the restored registry writes the same text");
    CHECK_MSG(StateHash::Compute(restored) == StateHash::Compute(registry),
              "and, with no churn, hashes like the live one");

    // A registry that is in use but has handed out no id (the app's, before it loads a scene)
    // hashes exactly as one that is not: no counter is folded in at 1.
    entt::registry attached;
    buildScene(attached);
    withDefaultSettings(attached);
    EntityIds::Attach(attached);
    CHECK_MSG(StateHash::Compute(attached) == StateHash::Compute(registry),
              "in use with no id handed out hashes as not in use");
}

static void testTheAllocatorCounterIsPartOfTheHash() {
    // The next spawn reads the counter, so it is state by the rule at the top of the header:
    // two worlds with the same entities and the same ids that will name their next entity
    // differently have not agreed. One of these spawned and destroyed a transient.
    auto world = [](bool transient) {
        entt::registry registry;
        EntityIds::Attach(registry);
        placed(registry, 1.0f);
        placed(registry, 2.0f);
        if (transient) registry.destroy(placed(registry, 3.0f));
        return registry;
    };
    entt::registry quiet = world(false);
    entt::registry churned = world(true);
    CHECK_EQ(EntityIds::NextToAllocate(quiet), EntityIds::Id{3});
    CHECK_EQ(EntityIds::NextToAllocate(churned), EntityIds::Id{4});
    CHECK_MSG(StateHash::Compute(quiet) != StateHash::Compute(churned),
              "the same entities and ids with a different counter are a different state");

    // And the same counter hashes the same: the two are built the same way.
    entt::registry again = world(false);
    CHECK_MSG(StateHash::Compute(again) == StateHash::Compute(quiet), "an equal counter is an equal hash");
}

static void testTheExtendedCoverageSeedsIdBearingEntitiesByIdAndTheRestExactlyAsBefore() {
    // RegisterExtendedCoverage seeds its per-entity Mixer with the 8-byte index. That is
    // unchanged for an entity with no id (its contribution is computed here, independently,
    // the way the contributor does), and an entity with an id is seeded by it, so rebuilding
    // the entity at another index does not change the hash.
    StateHash::ClearContributors();

    entt::registry plain;
    const auto body = plain.create();
    plain.emplace<TransformComponent>(body);
    plain.emplace<RigidBodyComponent>(body).sleepPosition = glm::vec3(1.0f, 2.0f, 3.0f);
    const uint64_t without = StateHash::Compute(plain);

    CHECK(StateHash::RegisterExtendedCoverage());
    const uint64_t with = StateHash::Compute(plain);

    StateHash::Mixer one(1469598103934665603ull);
    one.U64(static_cast<uint64_t>(entt::to_entity(body)));
    one.F32(1.0f);
    one.F32(2.0f);
    one.F32(3.0f);
    StateHash::Mixer outer(fnv(1469598103934665603ull, "SupersonicExtended", 18));
    outer.U64(one.Value());   // the entities' contributions, added: one entity
    outer.U64(1);             // how many there were
    const uint64_t gameTotal = outer.Value();
    const uint64_t gameCount = 1;
    const uint64_t expected = fnv(fnv(without, &gameTotal, sizeof(gameTotal)), &gameCount, sizeof(gameCount));
    CHECK_MSG(with == expected,
              "an entity with no id contributes exactly what the index-seeded contributor always gave");

    // The same body with an id, at index 0 in one registry and at a later index in another.
    auto withId = [](bool detour) {
        entt::registry registry;
        EntityIds::Attach(registry);
        std::vector<entt::entity> filler;
        if (detour) {
            for (int i = 0; i < 4; ++i) filler.push_back(registry.create());   // bare, so no id is spent
        }
        const auto entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        registry.emplace<RigidBodyComponent>(entity).sleepPosition = glm::vec3(1.0f, 2.0f, 3.0f);
        EntityIds::Assign(registry, entity);
        for (const auto f : filler) registry.destroy(f);
        return std::pair<uint64_t, uint32_t>(StateHash::Compute(registry),
                                             static_cast<uint32_t>(entt::to_entity(entity)));
    };
    const auto here = withId(false);
    const auto elsewhere = withId(true);
    CHECK_MSG(here.second != elsewhere.second, "the entity was rebuilt at another index");
    CHECK_MSG(here.first == elsewhere.first,
              "and an id-seeded entity hashes the same at either, in both the main hash and the extended one");
    CHECK_MSG(here.first != with, "an id-bearing entity is not the id-less one");

    StateHash::ClearContributors();
}

// ---- The random service in the hash (S8) -----------------------------------------------------------------
//
// The term is folded only once a stream exists, so landing the service changed no hash that was already
// recorded: kCanonical, every checkpoint of every recording and every game's baseline are what they were.
// And the term is independent of the world hold's (core/TimeControl.hpp), which has the same guard.

namespace {

// The canonical scene's state after `ticks`, with whatever `prepare` does to the registry before the first tick.
template <class Prepare>
uint64_t runForWith(int ticks, Prepare prepare) {
    entt::registry registry;
    buildScene(registry);
    auto& clock = registry.ctx().emplace<SimulationClock>();
    clock.fixedDelta = 1.0f / 60.0f;
    prepare(registry);
    for (int i = 0; i < ticks; ++i) {
        ++clock.tick;
        PhysicsSystem::Update(registry, clock.fixedDelta);
    }
    return StateHash::Compute(registry);
}

// A small world to hash, so the cases below are about the term and not about a solver.
uint64_t hashOfASmallWorld(const std::function<void(entt::registry&)>& prepare) {
    entt::registry registry;
    for (int i = 0; i < 3; ++i) {
        const auto entity = registry.create();
        registry.emplace<TransformComponent>(entity, glm::vec3(static_cast<float>(i), 1.0f, 2.0f));
    }
    registry.ctx().emplace<SimulationClock>();
    prepare(registry);
    return StateHash::Compute(registry);
}

} // namespace

static void testAServiceWithNoStreamHashesAsNoServiceAtAll() {
    // THE GUARD. A service in the context that nothing has drawn from, and a service that did nothing but have a
    // seed pinned or claimed, add nothing: the canonical scene, run through the physics, hashes to what it
    // hashed before the service existed. (The value itself, 9336017844395371136, is pinned by
    // testTheCanonicalSceneHashesToTheSameNumberOnEveryBuild; this is the same run with a service beside it.)
    const uint64_t plain = runFor(240);
    CHECK_MSG(runForWith(240, [](entt::registry& r) { RandomService::Get(r); }) == plain,
              "an empty service leaves the canonical scene's hash alone");
    CHECK_MSG(runForWith(240, [](entt::registry& r) { RandomService::Get(r).PinRunSeed(77); }) == plain,
              "and so does one that only has a seed pinned");
    CHECK_MSG(runForWith(240, [](entt::registry& r) { RandomService::Get(r).ClaimRunSeed(5); }) == plain,
              "or claimed");

    const uint64_t none = hashOfASmallWorld([](entt::registry&) {});
    CHECK_MSG(hashOfASmallWorld([](entt::registry& r) { RandomService::Get(r); }) == none, "a small world agrees too");

    // The first stream moves it: creating one is the first thing that is state, and drawing from it moves it again.
    const uint64_t created = hashOfASmallWorld([](entt::registry& r) { RandomService::Get(r).Stream("loot"); });
    const uint64_t drawn = hashOfASmallWorld([](entt::registry& r) { RandomService::Get(r).Stream("loot").NextU64(); });
    const uint64_t drawnTwice = hashOfASmallWorld([](entt::registry& r) {
        RandomService::Get(r).Stream("loot").NextU64();
        RandomService::Get(r).Stream("loot").NextU64();
    });
    CHECK_MSG(created != none && drawn != created && drawnTwice != drawn, "a stream, a draw and another draw each move it");
    CHECK_MSG(drawn == hashOfASmallWorld([](entt::registry& r) { RandomService::Get(r).Stream("loot").NextU64(); }),
              "and the same draw in another registry is the same state");

    // The root seed is in it once a stream exists: two services holding the SAME stream (the same key and the same
    // state) under different roots are two states.
    const auto withRoot = [](uint64_t root) {
        return hashOfASmallWorld([root](entt::registry& r) {
            RandomService& service = RandomService::Get(r);
            service.Reseed(root);
            service.Stream("loot").SetState(1234);
        });
    };
    CHECK_MSG(withRoot(1) != withRoot(2) && withRoot(1) == withRoot(1), "the root seed is in the hash");

    // And the claimed flag is not: it says how the seed arrived, not what a tick will draw.
    const uint64_t claimed = hashOfASmallWorld([](entt::registry& r) {
        RandomService& service = RandomService::Get(r);
        service.ClaimRunSeed(9);
        service.Stream("loot").SetState(1234);
    });
    const uint64_t reseeded = hashOfASmallWorld([](entt::registry& r) {
        RandomService& service = RandomService::Get(r);
        service.Reseed(9);
        service.Stream("loot").SetState(1234);
    });
    CHECK_MSG(claimed == reseeded, "a claimed seed and a reseeded one with the same state are the same state");
}

static void testTheOrderStreamsWereCreatedInIsNotState() {
    const uint64_t forward = hashOfASmallWorld([](entt::registry& r) {
        RandomService& service = RandomService::Get(r);
        service.Stream("a").NextU64();
        service.Stream("b", 2).NextU64();
        service.Stream("c").NextU64();
    });
    const uint64_t backward = hashOfASmallWorld([](entt::registry& r) {
        RandomService& service = RandomService::Get(r);
        service.Stream("c").NextU64();
        service.Stream("b", 2).NextU64();
        service.Stream("a").NextU64();
    });
    CHECK_MSG(forward == backward, "streams created in another order, drawn the same, hash the same");

    // But which stream was drawn from is: one draw from A is not one draw from B.
    const uint64_t drewA = hashOfASmallWorld([](entt::registry& r) {
        RandomService& service = RandomService::Get(r);
        service.Stream("a").NextU64();
        service.Stream("b");
    });
    const uint64_t drewB = hashOfASmallWorld([](entt::registry& r) {
        RandomService& service = RandomService::Get(r);
        service.Stream("a");
        service.Stream("b").NextU64();
    });
    CHECK_MSG(drewA != drewB, "which stream moved is state");
}

static void testTheRandomTermAndTheHoldTermFoldIndependently() {
    // Both terms are guarded by "only when non-zero", and they sit side by side in the fold (the hold, then the
    // pending events, then the streams, then the game's contributors). Each alone, both together, and neither:
    // four different values, and a service with no stream adds nothing to either.
    const auto hold = [](entt::registry& r) { r.ctx().get<SimulationClock>().heldTicks = 3; };
    const auto draw = [](entt::registry& r) { RandomService::Get(r).Stream("loot").NextU64(); };
    const auto emptyService = [](entt::registry& r) { RandomService::Get(r); };

    const uint64_t neither = hashOfASmallWorld([](entt::registry&) {});
    const uint64_t holdOnly = hashOfASmallWorld(hold);
    const uint64_t randomOnly = hashOfASmallWorld(draw);
    const uint64_t both = hashOfASmallWorld([&](entt::registry& r) { hold(r); draw(r); });

    CHECK_MSG(neither != holdOnly && neither != randomOnly && neither != both, "each term moves the hash");
    CHECK_MSG(holdOnly != randomOnly && holdOnly != both && randomOnly != both, "and the three are three different states");
    CHECK_MSG(hashOfASmallWorld([&](entt::registry& r) { hold(r); emptyService(r); }) == holdOnly,
              "a service with no stream adds nothing to the hold's hash");
    CHECK_MSG(hashOfASmallWorld([&](entt::registry& r) { emptyService(r); draw(r); }) == randomOnly,
              "and the hold adds nothing when it is not held");

    // And a game's own contributor still folds after both.
    StateHash::ClearContributors();
    StateHash::RegisterContributor("S8Probe", [](const entt::registry&, StateHash::Mixer& out) { out.U64(5); });
    const uint64_t withContributor = hashOfASmallWorld(draw);
    StateHash::ClearContributors();
    CHECK_MSG(withContributor != randomOnly, "a contributor registered beside the service still moves the hash");
}

static void testTheHoldTheEventsAndTheStreamsFoldInTheOrderTheHeaderStates() {
    // THE SHARED FOLD ORDER is a contract between cards: the entity walk, the id counter, PhysicsSettings, the world
    // hold, the pending events, the random streams, then the game's contributors (core/StateHash.cpp, and the rule at
    // the foot of Compute). Every term is guarded by "only when non-zero" and every test above holds ONE of them, or
    // two that are not neighbours, so nothing could fail if two terms traded places: a recording made before the swap
    // would stop reproducing, and no suite would have said so. This world has all three at once, and its hash is
    // pinned, so a reorder of any pair of them moves it. (Generated on GCC 13.3, x64 Linux, then agreed by Clang 18.1.3;
    // a mismatch on another platform is a finding about that platform and never a number to write down.)
    const uint64_t all = hashOfASmallWorld([](entt::registry& r) {
        r.ctx().get<SimulationClock>().heldTicks = 3;
        EventQueue::Event event;
        event.name = 7;
        event.source = 2;
        event.target = 3;
        event.value[0] = 1.5f;
        EventQueue::BeginTick(r);
        CHECK_MSG(EventQueue::Emit(r, event), "the event is accepted inside a tick");
        EventQueue::EndTick(r);
        RandomService::Get(r).Stream("loot").NextU64();
    });

    // The three are all present: dropping any one is another state, so the pin below is a pin of all of them.
    const uint64_t noHold = hashOfASmallWorld([](entt::registry& r) {
        EventQueue::Event event;
        event.name = 7;
        event.source = 2;
        event.target = 3;
        event.value[0] = 1.5f;
        EventQueue::BeginTick(r);
        EventQueue::Emit(r, event);
        EventQueue::EndTick(r);
        RandomService::Get(r).Stream("loot").NextU64();
    });
    const uint64_t noEvent = hashOfASmallWorld([](entt::registry& r) {
        r.ctx().get<SimulationClock>().heldTicks = 3;
        RandomService::Get(r).Stream("loot").NextU64();
    });
    const uint64_t noStream = hashOfASmallWorld([](entt::registry& r) {
        r.ctx().get<SimulationClock>().heldTicks = 3;
        EventQueue::Event event;
        event.name = 7;
        event.source = 2;
        event.target = 3;
        event.value[0] = 1.5f;
        EventQueue::BeginTick(r);
        EventQueue::Emit(r, event);
        EventQueue::EndTick(r);
    });
    CHECK_MSG(all != noHold && all != noEvent && all != noStream, "each of the three terms is in the hash");

    constexpr uint64_t kHoldEventsStreams = 13354133636452122143ull;
    CHECK_MSG(all == kHoldEventsStreams, "a world with a hold, a pending event and a stream hashes to " + std::to_string(all));
}

// ---- The physics-free random soak (S8) -------------------------------------------------------------------
//
// kCanonical pins the PHYSICS leg of the cross-platform proof, and it has moved three times with the solver. This
// pins the RANDOM leg on its own: a registry of scripted entities that have a Transform and a ScriptComponent and NO
// rigid body, collider or PhysicsSettings (so StateHash folds nothing physical and no solver change can move these
// constants), driven for 1200 ticks through ScriptEngine::Update with a test-ticked SimulationClock, by scripts that
// draw from a shared stream and from each entity's own streams THROUGH THE REAL ABI and write what they drew into
// their position and their script state. The hash at every 60th tick is pinned: twenty constants. A mismatch on a
// new platform is therefore the generator, the conversions, the script path or the hash itself, and nothing else.
//
// THE TRUST MODEL IS kCANONICAL'S. The constants were generated once, on GCC 13.3 against glibc 2.39 (x64 Linux), and
// they prove nothing about another platform until that platform agrees: Clang 18 (libstdc++, x64 Linux) agreed on
// 28 November; MSVC on both laptops, arm64, macOS, libc++ and Android have not been run
// (docs/planning/2026-11-28-measured-determinism-legs.md). A disagreement is a finding about that platform, never a
// number to write down.

namespace {

// What a game's scripts do with random numbers: roll against a shared stream every entity reads (a gust of wind) and
// against the entity's own (a wobble, a die, a coin), and write the results into where the entity is and what it keeps.
void soakDrifter(SupersonicScriptContext* ctx) {
    const SupersonicScriptRandom* rng = ctx->rng;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicEntity self = ctx->entityId;
    const float gust = rng->range(rng->opaque, "gust", 0, -0.02f, 0.02f);
    const float wobble = rng->unit(rng->opaque, "wobble", 1);
    const int die = rng->intRange(rng->opaque, "die", 1, 1, 6);
    const int coin = rng->chance(rng->opaque, "coin", 1, 0.3f);
    ctx->position[0] += gust + (wobble - 0.5f) * 0.01f;
    ctx->position[1] += static_cast<float>(die) * 0.001f;
    if (coin != 0) ctx->position[2] -= 0.0025f;
    data->setState(data->opaque, self, "rolls", data->getState(data->opaque, self, "rolls", 0.0f) + static_cast<float>(die));
}

// An entity whose number of draws a tick DEPENDS ON WHAT IT DREW, as game logic's is: it always flips a coin and, only on
// heads, picks a direction from its own stream and a distance from a shared one. So the shared stream is read in an order
// that follows the registry's view order and the entities' luck, which is exactly what makes a shared stream order-sensitive.
void soakSparse(SupersonicScriptContext* ctx) {
    const SupersonicScriptRandom* rng = ctx->rng;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicEntity self = ctx->entityId;
    if (rng->chance(rng->opaque, "act", 1, 0.25f) != 0) {
        const int direction = rng->intRange(rng->opaque, "direction", 1, 0, 3);
        const float distance = rng->range(rng->opaque, "distance", 0, 0.01f, 0.05f);
        const float signed_ = (direction & 2) != 0 ? -distance : distance;
        if ((direction & 1) != 0) ctx->position[2] += signed_;
        else ctx->position[0] += signed_;
        data->setState(data->opaque, self, "acted", data->getState(data->opaque, self, "acted", 0.0f) + 1.0f);
    }
}

// The pinned hashes, after 60, 120, ... 1200 ticks.
constexpr uint64_t kSoakHashes[20] = {
    14306669722493830201ull,
    11689513446433451489ull,
    7358457729531710462ull,
    4189128303666642225ull,
    10778220389539627094ull,
    8661035394572065919ull,
    13939579472455885953ull,
    15845993029740464702ull,
    11262650627275081825ull,
    4976712603914027256ull,
    13889955590711478830ull,
    17219318500430645952ull,
    5346539071678157809ull,
    12387910465559104879ull,
    11558974558806622325ull,
    10431465222677064794ull,
    16104342610068793562ull,
    13559784828241624547ull,
    536667815177108087ull,
    11863519442777030884ull
};

constexpr int kSoakTicks = 1200;
constexpr int kSoakEvery = 60;

// One run of the soak: the hash after every 60th tick. `rootSeed` is the service's, 0 by default.
std::vector<uint64_t> runTheSoak(uint64_t rootSeed) {
    ScriptRegistry::Get().Register("SoakDrifter", soakDrifter, ScriptRegistry::Origin::Plugin);
    ScriptRegistry::Get().Register("SoakSparse", soakSparse, ScriptRegistry::Origin::Plugin);

    entt::registry registry;
    for (int i = 0; i < 12; ++i) {
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity, glm::vec3(static_cast<float>(i) * 0.5f, 0.0f, static_cast<float>(i % 4)));
        registry.emplace<ScriptComponent>(entity).scriptName = (i % 3 == 2) ? "SoakSparse" : "SoakDrifter";
    }
    auto& clock = registry.ctx().emplace<SimulationClock>();
    clock.fixedDelta = 1.0f / 60.0f;
    if (rootSeed != 0) RandomService::Get(registry).Reseed(rootSeed);

    std::vector<uint64_t> hashes;
    for (int tick = 1; tick <= kSoakTicks; ++tick) {
        ++clock.tick;
        ScriptEngine::Update(registry, clock.fixedDelta);
        ScriptEngine::ApplyPendingCommands(registry);
        if (tick % kSoakEvery == 0) hashes.push_back(StateHash::Compute(registry));
    }

    // Physics-free by construction: nothing here for a solver change to move.
    CHECK_MSG(registry.ctx().find<PhysicsSettings>() == nullptr, "the soak has no PhysicsSettings in its context");
    CHECK_MSG(registry.view<RigidBodyComponent>().empty() && registry.view<BoxColliderComponent>().empty(),
              "and no rigid body or collider");
    ScriptRegistry::Get().UnregisterPluginScripts();
    return hashes;
}

} // namespace

static void testThePhysicsFreeRandomSoakMatchesThePinnedConstants() {
    const std::vector<uint64_t> hashes = runTheSoak(0);
    CHECK_EQ(static_cast<int>(hashes.size()), 20);
    if (hashes.size() != 20) return;

    for (size_t i = 0; i < 20; ++i) {
        CHECK_MSG(hashes[i] == kSoakHashes[i],
                  "after " + std::to_string((i + 1) * kSoakEvery) + " ticks the soak hashed to " + std::to_string(hashes[i]) +
                      " and this build expects " + std::to_string(kSoakHashes[i]));
    }

    // The soak is not a constant in disguise: it moves, it reproduces, and it is the seed's.
    CHECK_MSG(hashes[0] != hashes[19] && hashes[9] != hashes[10], "the hash moves from checkpoint to checkpoint");
    CHECK_MSG(runTheSoak(0) == hashes, "and a second run in the same process agrees with the first, to every checkpoint");
    CHECK_MSG(runTheSoak(1)[0] != hashes[0], "and another root seed is another run from the first checkpoint");
}

static void testLoadingASceneStartsItsClockAtZero() {
    // The context survives registry.clear(), so a scene load used to inherit
    // the tick counter of everything the process had already simulated. It read
    // as harmless - a counter nobody prints - and it is not, because the number
    // it feeds is narrowed to a float BEFORE anything subtracts from it:
    // SecondsF() is tick * fixedDelta as a float, and a script's elapsed time
    // is derived from that. The lattice it lands on gets coarser as the tick
    // count grows, so the same logical tick of the same scene produced a
    // different number depending on what had run beforehand, and a script
    // driving std::sin off it moved somewhere else.
    entt::registry registry;
    buildScene(registry);

    // A process that has been running a while.
    auto& before = registry.ctx().emplace<SimulationClock>();
    before.tick = 500000;
    before.droppedSeconds = 4.25;
    before.alpha = 0.5f;
    before.fixedDelta = 1.0f / 20.0f;

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(SceneSerializer::DeserializeFromString(registry, text).ok, "the scene loads");

    const auto& after = registry.ctx().get<SimulationClock>();
    CHECK_EQ(after.tick, uint64_t{0});
    CHECK_MSG(after.droppedSeconds == 0.0, "a fresh scene has lost no time yet");
    CHECK_NEAR(after.alpha, 0.0f);

    // And the authored rate still arrives, which is the part that must NOT be
    // reset to a default - the scene said 20 Hz and it means it.
    CHECK_NEAR(after.fixedDelta, 1.0f / 20.0f);
}

static void testTheRunTickIsNotRestartedByALoadAndEveryKindOfLoadCarriesIt() {
    // S19, step 2. `tick` is the scene's and starts again at every load (the case above, pinned: a script's elapsed time must not
    // depend on what the process ran before). `runTick` is the RUN's: the recording indexes its input, takes its checkpoints and ends a
    // replay by it, and a number that started again at a load would index the first scene's ticks a second time. So the loader that
    // installs the fresh clock carries it over, whatever kind of load it is, and nothing hashes it.
    entt::registry registry;
    buildScene(registry);

    auto& before = registry.ctx().emplace<SimulationClock>();
    before.tick = 500000;
    before.runTick = 700123;
    before.heldTicks = 3;
    before.fixedDelta = 1.0f / 20.0f;

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(SceneSerializer::DeserializeFromString(registry, text).ok, "the scene loads");
    const auto& after = registry.ctx().get<SimulationClock>();
    CHECK_EQ(after.tick, uint64_t{0});
    CHECK_MSG(after.runTick == 700123, "a load starts the scene's tick over and keeps the run's (" + std::to_string(after.runTick) + ")");
    CHECK_MSG(after.heldTicks == 0, "the held ticks are the scene's, as they were");
    CHECK_NEAR(after.fixedDelta, 1.0f / 20.0f);

    // Every route that installs a clock: a snapshot (undo, redo and Stop restore one) and a scene with nothing in it.
    registry.ctx().get<SimulationClock>().runTick = 800000;
    CHECK(SceneSerializer::DeserializeFromString(registry, SceneSerializer::SerializeSnapshot(registry)).ok);
    CHECK_MSG(registry.ctx().get<SimulationClock>().runTick == 800000, "a snapshot restore keeps it too: a run's tick index never goes backwards");
    registry.ctx().get<SimulationClock>().runTick = 900000;
    CHECK(SceneSerializer::DeserializeFromString(registry, "{\"Entities\": []}").ok);
    CHECK_MSG(registry.ctx().get<SimulationClock>().runTick == 900000, "and so does an empty scene (a New scene)");

    // A registry that had no clock yet starts the run at zero, and a load that FAILS changes nothing.
    entt::registry bare;
    CHECK(SceneSerializer::DeserializeFromString(bare, text).ok);
    CHECK_MSG(bare.ctx().get<SimulationClock>().runTick == 0, "a registry with no clock before the load starts its run at zero");
    registry.ctx().get<SimulationClock>().runTick = 1234;
    CHECK(!SceneSerializer::DeserializeFromString(registry, "this is not json {").ok);
    CHECK_MSG(registry.ctx().get<SimulationClock>().runTick == 1234, "a load that failed left the clock alone");

    // In no hash: two worlds that differ only in the run's tick are the same state.
    entt::registry a;
    entt::registry b;
    buildScene(a);
    buildScene(b);
    a.ctx().emplace<SimulationClock>().runTick = 5;
    b.ctx().emplace<SimulationClock>().runTick = 77777;
    CHECK_MSG(StateHash::Compute(a) == StateHash::Compute(b), "the run tick is in no hash: it counts what the process did, as the scene's tick is not hashed either");
}

static void testASceneWithNoAuthoredRateDoesNotInheritTheLastOnes() {
    // Every scene written before the tick could be authored has no Simulation
    // block, and the rate assignment used to sit inside the check for one - so
    // such a scene silently kept whatever the previous scene had asked for.
    // Loading a 20 Hz level and then a 60 Hz one that predates the block ran the
    // second at 20, which is the file's own stated rule about the context being
    // always assigned rather than merely read, broken three lines below where it
    // is written down.
    entt::registry registry;

    auto& clock = registry.ctx().emplace<SimulationClock>();
    clock.fixedDelta = 1.0f / 20.0f;

    // A scene from before the block existed: entities and nothing else.
    CHECK_MSG(SceneSerializer::DeserializeFromString(registry, R"({"Entities": []})").ok,
              "a scene with no Simulation block still loads");

    CHECK_NEAR(registry.ctx().get<SimulationClock>().fixedDelta, 1.0f / 60.0f);
}

static void testAnEntityWithNoPlaceInTheWorldIsStillState() {
    // A HUD element has no transform, by design, because it lives in screen
    // space - and ScriptEngine deliberately runs scripts on entities with or
    // without one, so that a script can drive it.
    //
    // While the hash opened on view<TransformComponent> such an entity was
    // invisible twice: it contributed nothing, and it was not even counted, so
    // the count that exists to stop things hiding was itself inside the filter
    // that hid them. An entire menu hashed the same as an empty registry, and a
    // replay of one would have reported success without looking at anything.
    entt::registry empty;
    entt::registry withHud;

    const auto hud = withHud.create();
    withHud.emplace<ScriptComponent>(hud);

    CHECK_MSG(StateHash::Compute(empty) != StateHash::Compute(withHud),
              "an entity with no transform is still an entity");

    // And existing is enough on its own. A spawn that has not been given a
    // position yet must still move the number, or a replay that diverged by one
    // spawn says nothing until the spawned thing is placed.
    entt::registry bare;
    (void)bare.create();
    CHECK_MSG(StateHash::Compute(bare) != StateHash::Compute(empty),
              "spawning an entity that carries nothing is still a change");
}

static void testWhereAScriptIsCountsAsState() {
    // THE ONE THAT WOULD HAVE MADE A REPLAY LIE. Script state is written by one
    // tick and read by the next, which is the inclusion rule the header states,
    // and it was not in the hash. A script keeping a cooldown or a state-machine
    // phase could therefore diverge on tick one and be reported as agreeing -
    // until the tick that finally turned the counter into a position, which
    // names a tick thousands after the one that actually went wrong.
    entt::registry a;
    entt::registry b;

    for (entt::registry* r : { &a, &b }) {
        const auto e = r->create();
        r->emplace<TransformComponent>(e, glm::vec3(1.0f, 2.0f, 3.0f));
        r->emplace<ScriptComponent>(e);
    }

    CHECK_MSG(StateHash::Compute(a) == StateHash::Compute(b),
              "two identical scripts agree to begin with");

    // One of them has been somewhere the other has not, and nothing it can be
    // seen to have done has happened yet.
    for (auto e : b.view<ScriptComponent>()) {
        b.get<ScriptComponent>(e).state.emplace_back("cooldown", 0.5f);
    }

    CHECK_MSG(StateHash::Compute(a) != StateHash::Compute(b),
              "a counter a later tick will read is state, even before it moves anything");

    // The name is part of it, not only the number: two scripts holding 0.5
    // under different keys are in different places.
    for (auto e : a.view<ScriptComponent>()) {
        a.get<ScriptComponent>(e).state.emplace_back("charge", 0.5f);
    }
    CHECK_MSG(StateHash::Compute(a) != StateHash::Compute(b),
              "and which counter holds it matters as much as what it holds");
}

static void testGroupsAreStateAndHowTheyAreSpelledIsNot() {
    // A group an entity is in is read by a script on the next tick, so it is state (test_lookup holds the
    // lookup side and the codec; this holds the fold itself). The invariant the fold relies on - sorted,
    // unique, none empty - is kept by every mutator, but a game can fill `names` in directly, and an
    // insertion order is not state.
    const auto world = [](std::vector<std::string> names) {
        auto registry = std::make_unique<entt::registry>();
        const auto e = registry->create();
        registry->emplace<TransformComponent>(e, glm::vec3(1.0f, 2.0f, 3.0f));
        if (!names.empty()) registry->emplace<GroupsComponent>(e).names = std::move(names);
        return registry;
    };
    const uint64_t none = StateHash::Compute(*world({}));

    CHECK_MSG(StateHash::Compute(*world({"a"})) != none, "a group is state");
    CHECK_MSG(StateHash::Compute(*world({"a"})) != StateHash::Compute(*world({"b"})), "which group matters");
    CHECK_MSG(StateHash::Compute(*world({"a", "b"})) != StateHash::Compute(*world({"a"})), "and how many");

    // Spelled differently, the same set: one hash.
    CHECK_MSG(StateHash::Compute(*world({"b", "a"})) == StateHash::Compute(*world({"a", "b"})),
              "a component filled in directly in the other order is the same state");
    CHECK_MSG(StateHash::Compute(*world({"a", "b", "a", ""})) == StateHash::Compute(*world({"a", "b"})),
              "and so is one with a repeat and an empty name");

    // The names are delimited: ("ab", "c") and ("a", "bc") are two states, not one run of bytes.
    CHECK_MSG(StateHash::Compute(*world({"ab", "c"})) != StateHash::Compute(*world({"a", "bc"})),
              "where one name ends and the next begins is part of the state");

    // A component that holds nothing is not a group: it hashes as the world without one, which is also
    // what keeps every existing world's hash where it was.
    auto empty = world({});
    empty->emplace<GroupsComponent>(*empty->view<TransformComponent>().begin());
    CHECK_MSG(StateHash::Compute(*empty) == none, "an empty GroupsComponent adds nothing");

    // The name (TagComponent) is not state: renaming an entity does not move the hash.
    auto named = world({});
    const auto entity = *named->view<TransformComponent>().begin();
    named->emplace<TagComponent>(entity, "one");
    const uint64_t first = StateHash::Compute(*named);
    named->get<TagComponent>(entity).tag = "two";
    CHECK_MSG(StateHash::Compute(*named) == first && first == none, "TagComponent is not in the hash, and still is not");
}

static void testTheWorldsGravityIsPartOfTheState() {
    // Everything else the hash walks is on an entity, and the registry's
    // CONTEXT is read by every tick and was hashed by nothing. Most of what
    // lives there is a pointer to a subsystem or a cache and is rightly out;
    // gravity is not. Every integration step reads it, so two runs under
    // different gravity are two different simulations - and the oracle called
    // them identical until something had fallen far enough for a transform to
    // notice, which names a tick long after the one that differed.
    entt::registry earth;
    entt::registry moon;

    for (entt::registry* r : { &earth, &moon }) {
        const auto e = r->create();
        r->emplace<TransformComponent>(e, glm::vec3(0.0f, 5.0f, 0.0f));
        r->emplace<RigidBodyComponent>(e);
        r->ctx().emplace<PhysicsSettings>();
    }
    moon.ctx().get<PhysicsSettings>().gravity = glm::vec3(0.0f, -1.62f, 0.0f);

    CHECK_MSG(StateHash::Compute(earth) != StateHash::Compute(moon),
              "two worlds pulling differently are different worlds, before anything has moved");

    // And the ground plane, which the solver also reads every step.
    entt::registry floored;
    const auto e = floored.create();
    floored.emplace<TransformComponent>(e, glm::vec3(0.0f, 5.0f, 0.0f));
    floored.emplace<RigidBodyComponent>(e);
    auto& settings = floored.ctx().emplace<PhysicsSettings>();
    settings.hasGroundPlane = true;

    CHECK_MSG(StateHash::Compute(floored) != StateHash::Compute(earth),
              "a world with a floor is not the same as one without");
}

// --- a game whose state is not in the registry ------------------------------
//
// The shape this engine recommends for a real game, and the shape the oracle
// could not see. Wolf Brigade's authoritative state is a C++ object graph owned
// by an EngineLayer - a match, its units, a map of resources - and none of it is
// components. `Compute` walks a registry, so it walked one containing none of it
// and returned a number that agreed with itself perfectly.

namespace {

// Stands in for that object graph. Deliberately not components, and reached the
// way a layer's singleton actually is: a pointer in the registry's context.
struct PretendMatch {
    int gold{0};
    float timer{0.0f};
    std::vector<int> unitHealth;
};

void registerMatchContributor() {
    StateHash::RegisterContributor("PretendMatch",
        [](const entt::registry& registry, StateHash::Mixer& out) {
            const auto* slot = registry.ctx().find<PretendMatch*>();
            if (!slot || !*slot) return;
            const PretendMatch& match = **slot;
            out.I64(match.gold);
            out.F32(match.timer);
            for (const int health : match.unitHealth) out.I64(health);
        });
}

} // namespace

static void testAGamesOwnStateIsInvisibleUntilItRegisters() {
    // THE ONE THAT SHOWS WHY THE API EXISTS. Two matches that differ in every
    // number a player would care about, hashing identically, because none of it
    // is in the registry.
    StateHash::ClearContributors();

    entt::registry winning;
    entt::registry losing;
    PretendMatch ahead{900, 12.5f, {100, 100, 100}};
    PretendMatch behind{40, 3.25f, {7, 0, 0}};

    winning.ctx().emplace<PretendMatch*>(&ahead);
    losing.ctx().emplace<PretendMatch*>(&behind);

    CHECK_MSG(StateHash::Compute(winning) == StateHash::Compute(losing),
              "before registering, two completely different matches hash the same - "
              "which is the failure this closes, and it looks exactly like success");

    // And with the game's state declared, they stop agreeing.
    registerMatchContributor();
    CHECK_MSG(StateHash::Compute(winning) != StateHash::Compute(losing),
              "a registered contributor makes the game's own state part of the oracle");

    StateHash::ClearContributors();
}

static void testExtendedCoverageIsOptInAndSeesWhatTheDefaultMisses() {
    // The default hash does not see a joint's `broken` flag or a body's
    // sleepPosition: a tick writes both and a later tick reads them, and a replay
    // in which a joint let go on a different tick would reproduce regardless. That
    // is pinned here as a known gap rather than fixed, because the default is what
    // every recording and kCanonical were made against.
    StateHash::ClearContributors();

    entt::registry registry;
    const auto anchor = registry.create();
    registry.emplace<TransformComponent>(anchor);
    const auto bob = registry.create();
    registry.emplace<TransformComponent>(bob, glm::vec3(0.0f, -2.0f, 0.0f));
    registry.emplace<RigidBodyComponent>(bob);
    registry.emplace<JointComponent>(bob).connectedBody = anchor;

    const uint64_t intact = StateHash::Compute(registry);
    registry.get<JointComponent>(bob).broken = true;
    CHECK_MSG(StateHash::Compute(registry) == intact,
              "by default a joint breaking is invisible to the hash (the known gap)");
    registry.get<JointComponent>(bob).broken = false;

    CHECK_MSG(StateHash::RegisterExtendedCoverage(), "the extended coverage registers");
    CHECK_MSG(!StateHash::RegisterExtendedCoverage(), "and only once");
    const uint64_t widenedIntact = StateHash::Compute(registry);
    CHECK_MSG(widenedIntact != intact, "registering it changes the number, as any contributor does");

    registry.get<JointComponent>(bob).broken = true;
    CHECK_MSG(StateHash::Compute(registry) != widenedIntact, "with it, a joint breaking is seen");
    registry.get<JointComponent>(bob).broken = false;

    registry.get<RigidBodyComponent>(bob).sleepPosition = glm::vec3(0.0f, -2.0f, 0.0f);
    CHECK_MSG(StateHash::Compute(registry) != widenedIntact, "and so is where a body went to sleep");

    StateHash::ClearContributors();
    registry.get<RigidBodyComponent>(bob).sleepPosition = glm::vec3(0.0f);
    CHECK_MSG(StateHash::Compute(registry) == intact, "cleared, the hash is what it always was");
}

static void testTheOptInPhysicsSwitchesAreInTheHashOnlyWhenOn() {
    // Both switches change what a tick computes, so a run with one on is a
    // different simulation from the same scene with it off - but with both off the
    // hash must be byte for byte what it was, which is what every recording and
    // kCanonical were made against.
    StateHash::ClearContributors();

    const auto hashWith = [](bool stable, bool sorted) {
        entt::registry registry;
        buildScene(registry);
        PhysicsSettings settings;
        settings.stableContactOrder = stable;
        settings.sortedContactExits = sorted;
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
        return StateHash::Compute(registry);
    };

    const uint64_t off = hashWith(false, false);
    entt::registry untouched;
    buildScene(untouched);
    untouched.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
    CHECK_MSG(StateHash::Compute(untouched) == off, "default settings hash as they always did");

    CHECK_MSG(hashWith(true, false) != off, "stable contact order is part of the simulation");
    CHECK_MSG(hashWith(false, true) != off, "and so is sorted contact exits");
    CHECK_MSG(hashWith(true, true) != hashWith(true, false) && hashWith(true, true) != hashWith(false, true),
              "and the two together are a third world");
}

static void testAnUnregisteredEngineHashesExactlyAsItAlwaysDid() {
    // The compatibility claim, and it is not cosmetic: a recording made before
    // this existed has to keep comparing against the engine that made it, or
    // every replay on disk quietly stops meaning anything.
    StateHash::ClearContributors();

    entt::registry registry;
    buildScene(registry);
    const uint64_t before = StateHash::Compute(registry);

    // Registering something that contributes NOTHING still counts as a
    // contributor, so this also pins that the guard is on the list being empty
    // rather than on the bytes being zero.
    CHECK_MSG(StateHash::RegisterContributor("Nothing",
                  [](const entt::registry&, StateHash::Mixer&) {}),
              "an empty contributor registers");
    CHECK_MSG(StateHash::Compute(registry) != before,
              "and declaring one changes the number, because the count is part of it");

    StateHash::ClearContributors();
    CHECK_MSG(StateHash::Compute(registry) == before,
              "with none registered the hash is exactly what it was before any of this");
}

static void testTheOrderContributorsRegisteredInCannotMatter() {
    // The same argument the entity walk makes about EnTT's iteration order, one
    // level up. Two contributors registered in the other order is not a
    // divergence, and a hash that folded them in sequence would call it one -
    // which would make moving a registration between two translation units a
    // failing replay.
    entt::registry registry;
    PretendMatch match{5, 1.0f, {3}};
    registry.ctx().emplace<PretendMatch*>(&match);

    auto goldOnly = [](const entt::registry& r, StateHash::Mixer& out) {
        const auto* slot = r.ctx().find<PretendMatch*>();
        if (slot && *slot) out.I64((*slot)->gold);
    };
    auto timerOnly = [](const entt::registry& r, StateHash::Mixer& out) {
        const auto* slot = r.ctx().find<PretendMatch*>();
        if (slot && *slot) out.F32((*slot)->timer);
    };

    StateHash::ClearContributors();
    StateHash::RegisterContributor("Gold", goldOnly);
    StateHash::RegisterContributor("Timer", timerOnly);
    const uint64_t forward = StateHash::Compute(registry);

    StateHash::ClearContributors();
    StateHash::RegisterContributor("Timer", timerOnly);
    StateHash::RegisterContributor("Gold", goldOnly);
    const uint64_t backward = StateHash::Compute(registry);

    CHECK_MSG(forward == backward,
              "registration order is not state: " + std::to_string(forward) + " vs " +
                  std::to_string(backward));

    // But WHICH contributor holds a value still matters, or seeding by name
    // would be pointless - two contributors swapping what they read is a
    // different world, exactly as two entities swapping positions is.
    StateHash::ClearContributors();
    StateHash::RegisterContributor("Gold", timerOnly);
    StateHash::RegisterContributor("Timer", goldOnly);
    CHECK_MSG(StateHash::Compute(registry) != forward,
              "and the name a value is filed under is part of the state");

    StateHash::ClearContributors();
}

static void testAContributorNameIsClaimedOnce() {
    StateHash::ClearContributors();
    const auto noop = [](const entt::registry&, StateHash::Mixer&) {};

    CHECK(StateHash::RegisterContributor("Match", noop));
    CHECK_MSG(!StateHash::RegisterContributor("Match", noop),
              "a second registration under one name is refused rather than shadowing");
    CHECK_EQ(StateHash::ContributorCount(), size_t{1});

    CHECK_MSG(!StateHash::RegisterContributor("", noop), "an unnamed contributor has no seed");
    CHECK_MSG(!StateHash::RegisterContributor("Empty", nullptr), "and nothing to call");
    CHECK_EQ(StateHash::ContributorCount(), size_t{1});

    StateHash::ClearContributors();
    CHECK_EQ(StateHash::ContributorCount(), size_t{0});
}

static void testSleepStateIsPartOfTheState() {
    // A body asleep on one machine and awake on another has not diverged yet
    // and will on the next thing that touches it. Leaving it out of the hash
    // would let a desync go unreported until the frame it became visible.
    entt::registry awake;
    entt::registry asleep;

    for (entt::registry* r : { &awake, &asleep }) {
        const auto e = r->create();
        r->emplace<TransformComponent>(e, glm::vec3(0.0f, 1.0f, 0.0f));
        r->emplace<RigidBodyComponent>(e);
    }
    for (auto e : asleep.view<RigidBodyComponent>()) {
        asleep.get<RigidBodyComponent>(e).isSleeping = true;
    }

    CHECK_MSG(StateHash::Compute(awake) != StateHash::Compute(asleep),
              "sleeping is state, not an optimisation detail");
}

static void testTheClockIsDerivedRatherThanAccumulated() {
    // Summing a float sixty times a second drifts, and drifts differently
    // depending on where the sum started - which would put the reproducibility
    // straight back where it was found. Multiplying gives the same answer for
    // the same tick however that tick was reached.
    SimulationClock clock;
    clock.fixedDelta = 1.0f / 60.0f;

    float accumulated = 0.0f;
    for (int i = 0; i < 100000; ++i) {
        ++clock.tick;
        accumulated += clock.fixedDelta;
    }

    // Against the SAME step, not against the mathematical 1/60. A float cannot
    // hold 1/60 exactly, so the honest question is not "does the clock equal
    // 100000/60" - it does not and should not - but "is it exactly the step
    // taken that many times", which is what a second machine would also get.
    const double derived = clock.Seconds();
    const double exact = 100000.0 * static_cast<double>(clock.fixedDelta);

    CHECK_MSG(std::fabs(derived - exact) < 1e-9,
              "the derived clock must be the step, multiplied: " + std::to_string(derived));

    // The accumulated one has visibly drifted by here, which is the point.
    const double drift = std::fabs(static_cast<double>(accumulated) - exact);
    CHECK_MSG(drift > 1e-3,
              "and the accumulated one has drifted, which is why it is not used: drift = " +
                  std::to_string(drift));
}

// --- the accumulator, at two frame rates ----------------------------------
//
// The engine's loop cannot be linked into a suite - it owns a window and a
// device - but its ARITHMETIC can: the accumulator, the cap, the write-off and
// alpha are TickPacer (core/TickPacer.hpp), which SupersonicApp::Run drives.
// This used to be "a transliteration of SupersonicApp's loop", two descriptions
// of one rule with nothing to say they still agreed; it is now the class the
// app runs. The old loop, verbatim, is test_timecontrol's oracle, and that
// suite holds the two to the same bits.
//
// This is the rule the whole clock rests on: the number of ticks a run
// produces depends on how much time passed, and NOT on how that time was
// delivered. Sixty frames of 1/60 and six frames of 1/6 are the same second and
// must be the same simulation.

struct TickPump {
    // What the tests in this file read and set. The loop itself is TickPacer's.
    float gameTick{1.0f / 60.0f};
    static constexpr int maxStepsPerFrame = TickPacer::kMaxTicksPerFrame;
    uint64_t ticks{0};
    double dropped{0.0};
    float alpha{0.0f};
    TimeControl time;     // at its defaults: real time, so this is the old loop
    TickPacer pacer;

    // A frame, driven the way SupersonicApp::Run drives the pacer. The 0.10 s
    // clamp is upstream of it in the app and is not repeated here.
    void Frame(float delta) {
        pacer.BeginFrame(time, delta, gameTick);
        while (pacer.NextTick()) {
            pacer.BeginTick();
            ++ticks;
            pacer.EndTick();
        }
        pacer.EndFrame();
        dropped += pacer.Dropped();
        alpha = pacer.Alpha();
    }
};

static void testOneSecondIsTheSameNumberOfTicksAtAnyFrameRate() {
    // BINARY-EXACT DELTAS, so this measures the loop rather than the floating
    // point summation underneath it. 1/64 and 1/128 are exact; 1/30 and 1/144
    // are not, and 144 of the latter add up to slightly LESS than a second - so
    // a test built on them asserts that the loop should invent the tick that
    // time did not pay for. It should not, and the next test says so.
    TickPump slow;
    slow.gameTick = 1.0f / 64.0f;
    for (int i = 0; i < 64; ++i) slow.Frame(1.0f / 64.0f);

    TickPump fast;
    fast.gameTick = 1.0f / 64.0f;
    for (int i = 0; i < 128; ++i) fast.Frame(1.0f / 128.0f);

    CHECK_MSG(slow.ticks == fast.ticks,
              "a second of simulation is a second however it was delivered: got "
              + std::to_string(slow.ticks) + " one way and "
              + std::to_string(fast.ticks) + " the other");
    CHECK_EQ(slow.ticks, uint64_t{64});

    // And nothing was thrown away on either, which is the other half: two runs
    // that both dropped everything would also report equal tick counts.
    CHECK_MSG(slow.dropped == 0.0, "the slow machine dropped nothing");
    CHECK_MSG(fast.dropped == 0.0, "and neither did the fast one");
}

static void testAnInexactFrameRateCostsAtMostOneTick() {
    // The honest version of the above, with the frame rates a machine actually
    // produces. 1/144 is not representable, so 144 of them are a hair under a
    // second and the last tick has genuinely not been paid for.
    //
    // This is not drift: the accumulator KEEPS the remainder, so the shortfall
    // is bounded by one tick forever rather than growing. Asserted here so that
    // if it ever does grow, something says so.
    TickPump slow;
    for (int i = 0; i < 30; ++i) slow.Frame(1.0f / 30.0f);

    TickPump fast;
    for (int i = 0; i < 144; ++i) fast.Frame(1.0f / 144.0f);

    const long long difference =
        static_cast<long long>(slow.ticks) - static_cast<long long>(fast.ticks);
    CHECK_MSG(difference <= 1 && difference >= -1,
              "at most one tick between two frame rates over a second: got "
              + std::to_string(slow.ticks) + " and " + std::to_string(fast.ticks));

    // Ten seconds, to show it stays bounded rather than accumulating.
    TickPump longRun;
    for (int i = 0; i < 1440; ++i) longRun.Frame(1.0f / 144.0f);
    const long long drift = 600 - static_cast<long long>(longRun.ticks);
    CHECK_MSG(drift <= 1 && drift >= -1,
              "and it is still at most one tick after ten seconds: got "
              + std::to_string(longRun.ticks) + " of an expected 600");
}

static void testATickRateIsIndependentOfTheFrameRate() {
    // The whole point of the split: a game that asks for 20 Hz gets 20 ticks a
    // second whether it is drawn at 64 or at 128.
    TickPump slow;
    slow.gameTick = 1.0f / 20.0f;
    for (int i = 0; i < 64; ++i) slow.Frame(1.0f / 64.0f);

    TickPump fast;
    fast.gameTick = 1.0f / 20.0f;
    for (int i = 0; i < 128; ++i) fast.Frame(1.0f / 128.0f);

    // THE CLAIM IS INDEPENDENCE, and this is the assertion that carries it:
    // two very different frame rates, the same number of ticks.
    CHECK_EQ(slow.ticks, fast.ticks);

    // The absolute count is 19 rather than 20, and that is correct. A twentieth
    // of a second is not representable in binary, so the step is a hair MORE
    // than 0.05 and twenty of them do not fit in a second. Asserting 20 here
    // would be asserting that the loop should run a tick nobody paid for.
    CHECK_MSG(slow.ticks == 19 || slow.ticks == 20,
              "within a tick of twenty: got " + std::to_string(slow.ticks));
}

static void testTimeTheLoopCannotRunIsCountedRatherThanVanished() {
    // A frame so long the loop hits its ceiling. Dropping is the right answer -
    // catching up under sustained load never catches up - but dropping in
    // SILENCE was not: a machine that could not keep up ran every mission timer
    // short and told nobody.
    TickPump pump;
    pump.Frame(1.0f);   // sixty ticks' worth, five allowed

    CHECK_EQ(pump.ticks, uint64_t{5});
    CHECK_MSG(pump.dropped > 0.9, "the fifty-five ticks it could not run were counted");

    // Close to the truth, not merely non-zero: one second in, five sixtieths
    // simulated, and the rest recorded.
    const double expected = 1.0 - 5.0 / 60.0;
    CHECK_MSG(std::fabs(pump.dropped - expected) < 1e-3,
              "got " + std::to_string(pump.dropped) + ", expected "
              + std::to_string(expected));

    // And the accumulator really was cleared, or the next frame would run the
    // ceiling again on time that has already been written off.
    CHECK_NEAR(pump.alpha, 0.0f);
}

static void testTheOverstepFractionIsTheRemainder() {
    // What interpolation will read. Half a tick in, alpha is a half - and at
    // exactly a tick boundary it is zero rather than one, because the tick has
    // already run.
    TickPump pump;
    pump.Frame(1.0f / 120.0f);          // half of a 1/60 tick
    CHECK_EQ(pump.ticks, uint64_t{0});
    CHECK_NEAR(pump.alpha, 0.5f);

    pump.Frame(1.0f / 120.0f);          // the other half
    CHECK_EQ(pump.ticks, uint64_t{1});
    CHECK_NEAR(pump.alpha, 0.0f);
}

static void testTheDefaultRateReproducesTheOldBehaviour() {
    // The regression that would be easiest to ship: every scene in the project
    // predates an authored tick, so the default has to be the rate they all
    // ran at. One physics substep per tick, and the same step length.
    const float gameTick = 1.0f / 60.0f;
    const float physicsStep = 1.0f / 60.0f;
    const int substeps = std::max(1, static_cast<int>(std::lround(gameTick / physicsStep)));
    CHECK_EQ(substeps, 1);
    CHECK_NEAR(gameTick / static_cast<float>(substeps), physicsStep);

    // And a 20 Hz game still integrates physics at 1/60, which is what keeps
    // changing the tick rate from quietly changing how collisions feel.
    const float slowTick = 1.0f / 20.0f;
    const int slowSubsteps = std::max(1, static_cast<int>(std::lround(slowTick / physicsStep)));
    CHECK_EQ(slowSubsteps, 3);
    CHECK_NEAR(slowTick / static_cast<float>(slowSubsteps), physicsStep);
}

// --- drawing between two ticks --------------------------------------------
//
// A simulation thinking twenty times a second and drawn a hundred and
// forty-four times a second draws the same twenty positions seven times each,
// and looks exactly like that. Interpolation hides the tick rate without
// changing it - and the way to get it wrong is to let the drawn value leak back
// into the simulation, which would make the world depend on the frame rate and
// undo the entire reason the tick is fixed.

static void tickOnce(entt::registry& registry, const glm::vec3& moveTo) {
    InterpolationSystem::BeginTick(registry);
    for (auto entity : registry.view<TransformComponent>()) {
        registry.get<TransformComponent>(entity).position = moveTo;
    }
    InterpolationSystem::EndTick(registry);
}

static void testAFrameIsDrawnBetweenTheLastTwoTicks() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = glm::vec3(0.0f);
    registry.emplace<InterpolatedTransformComponent>(entity);

    tickOnce(registry, glm::vec3(0.0f));    // settles previous == current
    tickOnce(registry, glm::vec3(10.0f, 0.0f, 0.0f));

    InterpolationSystem::Apply(registry, 0.0f);
    CHECK_NEAR(registry.get<TransformComponent>(entity).position.x, 0.0f);

    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<TransformComponent>(entity).position.x, 5.0f);

    InterpolationSystem::Apply(registry, 1.0f);
    CHECK_NEAR(registry.get<TransformComponent>(entity).position.x, 10.0f);
}

static void testTheDrawnValueNeverReachesTheSimulation() {
    // THE ONE THAT MATTERS. If a tick reads the interpolated transform rather
    // than the simulated one, the world's state depends on the frame rate - the
    // exact bug the fixed tick exists to prevent, reintroduced by the feature
    // meant to hide it. And it would be invisible: the motion would look right.
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = glm::vec3(0.0f);
    registry.emplace<InterpolatedTransformComponent>(entity);

    tickOnce(registry, glm::vec3(0.0f));
    tickOnce(registry, glm::vec3(10.0f, 0.0f, 0.0f));

    // A frame is drawn part way between the two ticks...
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<TransformComponent>(entity).position.x, 5.0f);

    // ...and the next tick must start from TEN, not from five. BeginTick puts
    // the authoritative value back before anything reads it.
    InterpolationSystem::BeginTick(registry);
    CHECK_MSG(std::fabs(registry.get<TransformComponent>(entity).position.x - 10.0f) < 1e-4f,
              "the tick starts from the simulated position, not the drawn one: got "
              + std::to_string(registry.get<TransformComponent>(entity).position.x));

    // And a run of ticks lands where the simulation says regardless of how many
    // frames were drawn between them.
    for (auto e : registry.view<TransformComponent>()) {
        registry.get<TransformComponent>(e).position = glm::vec3(20.0f, 0.0f, 0.0f);
    }
    InterpolationSystem::EndTick(registry);
    InterpolationSystem::Apply(registry, 1.0f);
    CHECK_NEAR(registry.get<TransformComponent>(entity).position.x, 20.0f);
}

static void testAnEntitysFirstTickDoesNotStreakInFromNowhere() {
    // Before an entity has run a tick there is no previous state. Interpolating
    // out of an uninitialised one drags it in from wherever that memory
    // pointed, which for an entity spawned far from the origin is a visible
    // streak across the map on the frame it appears.
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = glm::vec3(500.0f, 0.0f, -300.0f);
    registry.emplace<InterpolatedTransformComponent>(entity);

    // Drawn before it has ever ticked: left exactly where it was put.
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<TransformComponent>(entity).position.x, 500.0f);
    CHECK_NEAR(registry.get<TransformComponent>(entity).position.z, -300.0f);

    // And after its first tick it still sits still rather than sliding in.
    tickOnce(registry, glm::vec3(500.0f, 0.0f, -300.0f));
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<TransformComponent>(entity).position.x, 500.0f);
}

static void testAnEntityWithoutTheComponentIsUntouched() {
    // Opt-in. Scenery, UI, and anything a script moves per frame must draw
    // where they are rather than one tick in the past.
    entt::registry registry;
    const entt::entity plain = registry.create();
    registry.emplace<TransformComponent>(plain).position = glm::vec3(7.0f, 8.0f, 9.0f);

    InterpolationSystem::BeginTick(registry);
    InterpolationSystem::EndTick(registry);
    InterpolationSystem::Apply(registry, 0.5f);

    CHECK_NEAR(registry.get<TransformComponent>(plain).position.x, 7.0f);
    CHECK_NEAR(registry.get<TransformComponent>(plain).position.y, 8.0f);
    CHECK_NEAR(registry.get<TransformComponent>(plain).position.z, 9.0f);
}

static void testARotationTakesTheShortWayRound() {
    // Euler angles wrap. A turret at 179 degrees turning to -179 has moved two
    // degrees; a straight lerp takes it three hundred and fifty-eight the other
    // way, which is the turret spinning a full circle for one frame, once per
    // lap.
    entt::registry registry;
    const entt::entity entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    registry.emplace<InterpolatedTransformComponent>(entity);

    const float nearPi = 3.12413936f;    // +179 degrees
    const float nearNegPi = -3.12413936f;

    transform.rotation = glm::vec3(0.0f, nearPi, 0.0f);
    tickOnce(registry, glm::vec3(0.0f));
    for (auto e : registry.view<TransformComponent>()) {
        registry.get<TransformComponent>(e).rotation = glm::vec3(0.0f, nearNegPi, 0.0f);
    }
    InterpolationSystem::EndTick(registry);

    InterpolationSystem::Apply(registry, 0.5f);
    const float y = registry.get<TransformComponent>(entity).rotation.y;

    // Half way across a two-degree gap is one degree past 179, which wraps to
    // just under -180. What it must NOT be is anywhere near zero - that is the
    // long way round.
    CHECK_MSG(std::fabs(y) > 3.0f,
              "the short way round keeps it near the wrap, not through zero: got "
              + std::to_string(y));
}

// --- the camera, drawn between two ticks ------------------------------------
//
// The renderer draws a camera from CameraComponent, not from its transform, so
// everything above does nothing for it. A game that moves its camera on the
// tick - HUSK does, so a click resolved against the camera replays - needs the
// same guarantees for the camera's pose.

static entt::entity makeTickedCamera(entt::registry& registry) {
    const entt::entity camera = registry.create();
    registry.emplace<CameraComponent>(camera);
    registry.emplace<InterpolatedCameraComponent>(camera);
    return camera;
}

static void tickCamera(entt::registry& registry, entt::entity camera, const glm::vec3& position,
                       float yaw, float pitch) {
    InterpolationSystem::BeginTick(registry);
    auto& c = registry.get<CameraComponent>(camera);
    c.position = position;
    c.yaw = yaw;
    c.pitch = pitch;
    c.updateCameraVectors();
    InterpolationSystem::EndTick(registry);
}

static void testACameraMovedOnTheTickIsDrawnBetweenTicks() {
    entt::registry registry;
    const entt::entity camera = makeTickedCamera(registry);
    tickCamera(registry, camera, glm::vec3(0.0f, 10.0f, 0.0f), -90.0f, -50.0f);
    tickCamera(registry, camera, glm::vec3(8.0f, 10.0f, 0.0f), -80.0f, -60.0f);

    InterpolationSystem::Apply(registry, 0.5f);
    const auto& c = registry.get<CameraComponent>(camera);
    CHECK_NEAR(c.position.x, 4.0f);
    CHECK_NEAR(c.yaw, -85.0f);
    CHECK_NEAR(c.pitch, -55.0f);

    // And the direction it LOOKS, which is what the view matrix is built from.
    // A pose written without rebuilding the basis would move the camera and
    // leave it facing where it faced before.
    const float expected = std::cos(glm::radians(-85.0f)) * std::cos(glm::radians(-55.0f));
    CHECK_NEAR(c.front.x, expected);
}

// The zoom is part of the pose (found by the review pass's statement sweep: deleting either line of the drawn pose left every suite green): a camera that changes its
// field of view or its orthographic height on the tick is drawn between the two values, not at the later one.
static void testACameraZoomIsDrawnBetweenTicksToo() {
    entt::registry registry;
    const entt::entity camera = makeTickedCamera(registry);
    registry.get<CameraComponent>(camera).fov = 40.0f;
    registry.get<CameraComponent>(camera).orthoHeight = 10.0f;
    tickCamera(registry, camera, glm::vec3(0.0f), -90.0f, -50.0f);
    InterpolationSystem::BeginTick(registry);
    registry.get<CameraComponent>(camera).fov = 60.0f;
    registry.get<CameraComponent>(camera).orthoHeight = 20.0f;
    InterpolationSystem::EndTick(registry);

    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<CameraComponent>(camera).fov, 50.0f);
    CHECK_NEAR(registry.get<CameraComponent>(camera).orthoHeight, 15.0f);
    InterpolationSystem::Apply(registry, 1.0f);
    CHECK_NEAR(registry.get<CameraComponent>(camera).fov, 60.0f);
    CHECK_NEAR(registry.get<CameraComponent>(camera).orthoHeight, 20.0f);

    // And the tick that follows starts from the ticked values, not the drawn ones.
    InterpolationSystem::Apply(registry, 0.25f);
    InterpolationSystem::BeginTick(registry);
    CHECK_NEAR(registry.get<CameraComponent>(camera).fov, 60.0f);
    CHECK_NEAR(registry.get<CameraComponent>(camera).orthoHeight, 20.0f);
}

static void testTheDrawnCameraNeverReachesTheTick() {
    // As for transforms, the one that matters: a tick that read the drawn pose
    // would make the camera - and every click resolved against it - depend on
    // the frame rate.
    entt::registry registry;
    const entt::entity camera = makeTickedCamera(registry);
    tickCamera(registry, camera, glm::vec3(0.0f), -90.0f, -50.0f);
    tickCamera(registry, camera, glm::vec3(8.0f, 0.0f, 0.0f), -80.0f, -50.0f);
    InterpolationSystem::Apply(registry, 0.5f);

    InterpolationSystem::BeginTick(registry);
    const auto& c = registry.get<CameraComponent>(camera);
    CHECK_MSG(std::fabs(c.position.x - 8.0f) < 1e-4f,
              "the tick starts from the ticked camera, not the drawn one: got " +
                  std::to_string(c.position.x));
    CHECK_NEAR(c.yaw, -80.0f);
}

static void testACamerasFirstTickDoesNotSwingInFromNowhere() {
    entt::registry registry;
    const entt::entity camera = makeTickedCamera(registry);
    auto& c = registry.get<CameraComponent>(camera);
    c.position = glm::vec3(-32.0f, 40.0f, -10.0f);

    // Drawn before it has ever ticked: left exactly where the game put it.
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<CameraComponent>(camera).position.x, -32.0f);
}

static void testACameraTurnsTheShortWayRound() {
    entt::registry registry;
    const entt::entity camera = makeTickedCamera(registry);
    tickCamera(registry, camera, glm::vec3(0.0f), 179.0f, 0.0f);
    tickCamera(registry, camera, glm::vec3(0.0f), -179.0f, 0.0f);

    InterpolationSystem::Apply(registry, 0.5f);
    const float yaw = registry.get<CameraComponent>(camera).yaw;
    // Half way across a two-degree turn is 180; what it must not be is near
    // zero, which is the view swinging all the way round for a frame.
    CHECK_MSG(std::fabs(yaw) > 170.0f, "the short way round: got " + std::to_string(yaw));
}

static void testACameraWithoutTheComponentIsLeftAlone() {
    entt::registry registry;
    const entt::entity camera = registry.create();
    auto& c = registry.emplace<CameraComponent>(camera);
    c.position = glm::vec3(1.0f, 2.0f, 3.0f);
    c.yaw = -45.0f;

    InterpolationSystem::BeginTick(registry);
    InterpolationSystem::EndTick(registry);
    InterpolationSystem::Apply(registry, 0.5f);

    CHECK_NEAR(registry.get<CameraComponent>(camera).position.z, 3.0f);
    CHECK_NEAR(registry.get<CameraComponent>(camera).yaw, -45.0f);
}

// ---- S17, step 3: a teleport is a cut, not a slide -------------------------------------------------------------------------------------

// A transform entity at the origin that has ticked twice (so previous and current are both set), moved to `x` by the third tick.
static entt::entity interpolatedAt(entt::registry& registry, float x) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = glm::vec3(x, 0.0f, 0.0f);
    registry.emplace<InterpolatedTransformComponent>(entity);
    return entity;
}

static void tickEachTo(entt::registry& registry, const std::vector<std::pair<entt::entity, float>>& moves) {
    InterpolationSystem::BeginTick(registry);
    for (const auto& move : moves) registry.get<TransformComponent>(move.first).position = glm::vec3(move.second, 0.0f, 0.0f);
    InterpolationSystem::EndTick(registry);
}

static float drawnX(entt::registry& registry, entt::entity entity, float alpha) {
    InterpolationSystem::Apply(registry, alpha);
    return registry.get<TransformComponent>(entity).position.x;
}

static void testASnapIsACutAndNotASlide() {
    entt::registry registry;
    const entt::entity cut = interpolatedAt(registry, 0.0f);
    const entt::entity slid = interpolatedAt(registry, 0.0f);
    tickEachTo(registry, {{cut, 0.0f}, {slid, 0.0f}});
    tickEachTo(registry, {{cut, 10.0f}, {slid, 10.0f}});

    // The tick that moves both a long way; one of them asks for a cut, from inside the tick, after moving it.
    InterpolationSystem::BeginTick(registry);
    registry.get<TransformComponent>(cut).position.x = 100.0f;
    registry.get<TransformComponent>(slid).position.x = 100.0f;
    InterpolationSystem::Snap(registry, cut);
    InterpolationSystem::EndTick(registry);

    CHECK_NEAR(drawnX(registry, cut, 0.0f), 100.0f);
    CHECK_NEAR(drawnX(registry, cut, 0.5f), 100.0f);
    CHECK_NEAR(drawnX(registry, slid, 0.5f), 55.0f);    // the control: without a Snap it slides from 10
    CHECK(!registry.get<InterpolatedTransformComponent>(cut).snapPending);

    // And only that one tick is cut: the next move is interpolated again.
    tickEachTo(registry, {{cut, 110.0f}, {slid, 110.0f}});
    CHECK_NEAR(drawnX(registry, cut, 0.5f), 105.0f);
}

// A cut reseeds the whole pose, not the position alone: an entity that is cut while it turns and grows is drawn turned and grown at once.
// (Found by the mutation pass: a cut that left the old scale as the start of the slide passed every other case.)
static void testACutReseedsRotationAndScaleToo() {
    entt::registry registry;
    const entt::entity snapped = interpolatedAt(registry, 0.0f);
    const entt::entity far = interpolatedAt(registry, 0.0f);
    registry.get<InterpolatedTransformComponent>(far).teleportDistance = 5.0f;
    const entt::entity slid = interpolatedAt(registry, 0.0f);
    tickEachTo(registry, {{snapped, 0.0f}, {far, 0.0f}, {slid, 0.0f}});
    tickEachTo(registry, {{snapped, 1.0f}, {far, 1.0f}, {slid, 1.0f}});

    InterpolationSystem::BeginTick(registry);
    for (const entt::entity entity : {snapped, far, slid}) {
        auto& transform = registry.get<TransformComponent>(entity);
        transform.position.x = 100.0f;
        transform.rotation = glm::vec3(0.0f, 1.0f, 0.0f);
        transform.scale = glm::vec3(3.0f, 3.0f, 3.0f);
    }
    InterpolationSystem::Snap(registry, snapped);
    InterpolationSystem::EndTick(registry);

    for (const entt::entity entity : {snapped, far}) {
        InterpolationSystem::Apply(registry, 0.5f);
        const auto& transform = registry.get<TransformComponent>(entity);
        CHECK_NEAR(transform.position.x, 100.0f);
        CHECK_NEAR(transform.rotation.y, 1.0f);
        CHECK_NEAR(transform.scale.x, 3.0f);
        CHECK_NEAR(transform.scale.z, 3.0f);
    }
    // The control: the entity nobody cut slides in all three, half way at alpha 0.5.
    InterpolationSystem::Apply(registry, 0.5f);
    const auto& control = registry.get<TransformComponent>(slid);
    CHECK_NEAR(control.position.x, 50.5f);
    CHECK_NEAR(control.rotation.y, 0.5f);
    CHECK_NEAR(control.scale.x, 2.0f);
}

static void testASnapAsksAndWritesNothingTheSimulationCanSee() {
    entt::registry registry;
    const entt::entity entity = interpolatedAt(registry, 0.0f);
    tickEachTo(registry, {{entity, 0.0f}});
    tickEachTo(registry, {{entity, 10.0f}});
    InterpolationSystem::Apply(registry, 0.5f);

    const auto before = registry.get<InterpolatedTransformComponent>(entity);
    const glm::vec3 drawnBefore = registry.get<TransformComponent>(entity).position;
    const uint64_t hashBefore = StateHash::Compute(registry);
    InterpolationSystem::Snap(registry, entity);
    const auto& after = registry.get<InterpolatedTransformComponent>(entity);
    CHECK(after.snapPending);
    CHECK(after.previousPosition == before.previousPosition && after.currentPosition == before.currentPosition && after.captured == before.captured);
    CHECK(registry.get<TransformComponent>(entity).position == drawnBefore);
    CHECK(StateHash::Compute(registry) == hashBefore);
}

static void testASnapBetweenTicksCutsTheNextTicksMove() {
    entt::registry registry;
    const entt::entity entity = interpolatedAt(registry, 0.0f);
    tickEachTo(registry, {{entity, 0.0f}});
    tickEachTo(registry, {{entity, 10.0f}});
    CHECK_NEAR(drawnX(registry, entity, 0.5f), 5.0f);   // a frame is drawn, then a layer's per-frame code asks for the cut
    InterpolationSystem::Snap(registry, entity);
    tickEachTo(registry, {{entity, 20.0f}});
    CHECK_NEAR(drawnX(registry, entity, 0.5f), 20.0f);
    // The tick started from the authoritative 10, not from the drawn 5, however the cut was asked for.
    tickEachTo(registry, {{entity, 30.0f}});
    CHECK_NEAR(drawnX(registry, entity, 0.5f), 25.0f);
}

static void testSnapAllCutsEveryInterpolatedEntityAndCameraAndAddsNothing() {
    entt::registry registry;
    const entt::entity a = interpolatedAt(registry, 0.0f);
    const entt::entity b = interpolatedAt(registry, 0.0f);
    const entt::entity plain = registry.create();
    registry.emplace<TransformComponent>(plain);
    const entt::entity camera = makeTickedCamera(registry);
    tickEachTo(registry, {{a, 0.0f}, {b, 0.0f}, {plain, 0.0f}});
    tickCamera(registry, camera, glm::vec3(0.0f), -90.0f, 0.0f);
    tickEachTo(registry, {{a, 10.0f}, {b, 10.0f}, {plain, 10.0f}});
    tickCamera(registry, camera, glm::vec3(8.0f, 0.0f, 0.0f), -90.0f, 0.0f);

    InterpolationSystem::SnapAll(registry);
    CHECK(!registry.all_of<InterpolatedTransformComponent>(plain));   // nothing was added to an entity that is not interpolated
    // One tick moves all of them (a second call would be a second tick, and the cut would be spent on the first).
    InterpolationSystem::BeginTick(registry);
    for (const entt::entity moved : {a, b, plain}) registry.get<TransformComponent>(moved).position.x = 50.0f;
    registry.get<CameraComponent>(camera).position.x = 40.0f;
    InterpolationSystem::EndTick(registry);
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<TransformComponent>(a).position.x, 50.0f);
    CHECK_NEAR(registry.get<TransformComponent>(b).position.x, 50.0f);
    CHECK_NEAR(registry.get<CameraComponent>(camera).position.x, 40.0f);
    CHECK(!registry.get<InterpolatedCameraComponent>(camera).snapPending && !registry.get<InterpolatedTransformComponent>(a).snapPending);
}

static void testASnapOfSomethingThatCannotBeSnappedIsHarmless() {
    entt::registry registry;
    const entt::entity plain = registry.create();
    registry.emplace<TransformComponent>(plain);
    const entt::entity gone = registry.create();
    registry.destroy(gone);
    InterpolationSystem::Snap(registry, plain);
    InterpolationSystem::Snap(registry, gone);
    InterpolationSystem::Snap(registry, entt::null);
    InterpolationSystem::SnapAll(registry);
    CHECK(!registry.all_of<InterpolatedTransformComponent>(plain) && !registry.all_of<InterpolatedCameraComponent>(plain));
}

static void testTeleportDistanceCutsAJumpAndNotAWalk() {
    entt::registry registry;
    const entt::entity entity = interpolatedAt(registry, 0.0f);
    registry.get<InterpolatedTransformComponent>(entity).teleportDistance = 5.0f;
    tickEachTo(registry, {{entity, 0.0f}});

    tickEachTo(registry, {{entity, 3.0f}});
    CHECK_NEAR(drawnX(registry, entity, 0.5f), 1.5f);      // a walk of 3: interpolated
    tickEachTo(registry, {{entity, 8.0f}});
    CHECK_NEAR(drawnX(registry, entity, 0.5f), 5.5f);      // exactly 5: not greater than, so not a jump
    tickEachTo(registry, {{entity, 14.0f}});
    CHECK_NEAR(drawnX(registry, entity, 0.5f), 14.0f);     // 6: a jump, cut
    tickEachTo(registry, {{entity, 16.0f}});
    CHECK_NEAR(drawnX(registry, entity, 0.5f), 15.0f);     // and the next walk slides again

    // The distance is a distance, not a per-axis limit: (3, 4, 0) is 5 away, (3, 4, 1) is not.
    InterpolationSystem::BeginTick(registry);
    registry.get<TransformComponent>(entity).position = glm::vec3(19.0f, 4.0f, 0.0f);
    InterpolationSystem::EndTick(registry);
    CHECK_NEAR(drawnX(registry, entity, 0.5f), 17.5f);
    InterpolationSystem::BeginTick(registry);
    registry.get<TransformComponent>(entity).position = glm::vec3(22.0f, 8.0f, 1.0f);
    InterpolationSystem::EndTick(registry);
    CHECK_NEAR(drawnX(registry, entity, 0.5f), 22.0f);
}

static void testTeleportDistanceOffNegativeAndNaNNeverCut() {
    for (const float distance : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN()}) {
        entt::registry registry;
        const entt::entity entity = interpolatedAt(registry, 0.0f);
        registry.get<InterpolatedTransformComponent>(entity).teleportDistance = distance;
        tickEachTo(registry, {{entity, 0.0f}});
        tickEachTo(registry, {{entity, 1.0e6f}});
        CHECK_MSG(std::fabs(drawnX(registry, entity, 0.5f) - 5.0e5f) < 1.0f, "a distance of " + std::to_string(distance) + " must never cut");
    }
}

static void testACameraSnapAndTeleportDistanceCutLikeAnEntity() {
    entt::registry registry;
    const entt::entity camera = makeTickedCamera(registry);
    registry.get<InterpolatedCameraComponent>(camera).teleportDistance = 5.0f;
    tickCamera(registry, camera, glm::vec3(0.0f), -90.0f, 0.0f);
    tickCamera(registry, camera, glm::vec3(4.0f, 0.0f, 0.0f), -80.0f, 0.0f);
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<CameraComponent>(camera).position.x, 2.0f);     // a walk of 4
    tickCamera(registry, camera, glm::vec3(30.0f, 0.0f, 0.0f), -70.0f, 0.0f);
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<CameraComponent>(camera).position.x, 30.0f);    // a jump of 26: cut
    CHECK_NEAR(registry.get<CameraComponent>(camera).yaw, -70.0f);          // the whole pose, not only the position
    // A turn alone is not a jump, and a Snap cuts it.
    tickCamera(registry, camera, glm::vec3(30.0f, 0.0f, 0.0f), -50.0f, 0.0f);
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<CameraComponent>(camera).yaw, -60.0f);
    InterpolationSystem::Snap(registry, camera);
    tickCamera(registry, camera, glm::vec3(30.0f, 0.0f, 0.0f), -20.0f, 0.0f);
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<CameraComponent>(camera).yaw, -20.0f);
}

static void testARunWithSnapCallsHashesLikeTheRunWithoutThem() {
    // The point of deferring the cut to the tick: what the simulation reads and what a checkpoint hashes are the same with or
    // without it, at every tick (the hash is taken after BeginTick, where the recording takes it).
    const auto run = [](bool snapping) {
        entt::registry registry;
        const entt::entity entity = interpolatedAt(registry, 0.0f);
        const entt::entity camera = makeTickedCamera(registry);
        registry.get<InterpolatedTransformComponent>(entity).teleportDistance = snapping ? 5.0f : 0.0f;
        std::vector<uint64_t> hashes;
        for (int tick = 0; tick < 12; ++tick) {
            InterpolationSystem::BeginTick(registry);
            hashes.push_back(StateHash::Compute(registry));
            registry.get<TransformComponent>(entity).position.x = static_cast<float>(tick * tick);
            registry.get<CameraComponent>(camera).position.x = static_cast<float>(tick * 3);
            if (snapping && tick % 3 == 0) {
                InterpolationSystem::Snap(registry, entity);
                InterpolationSystem::SnapAll(registry);
            }
            InterpolationSystem::EndTick(registry);
            InterpolationSystem::Apply(registry, tick % 2 ? 0.25f : 0.75f);
        }
        return hashes;
    };
    CHECK(run(true) == run(false));
}

static void testTheOldPokesAndTheOldFieldsStillMeanWhatTheyMeant() {
    // Magic Portals pokes `captured` and the previous values directly; every field keeps its name, type and meaning.
    InterpolatedTransformComponent transform;
    glm::vec3& a = transform.previousPosition; glm::vec3& b = transform.previousRotation; glm::vec3& c = transform.previousScale;
    glm::vec3& d = transform.currentPosition;  glm::vec3& e = transform.currentRotation;  glm::vec3& f = transform.currentScale;
    bool& captured = transform.captured;
    InterpolatedCameraComponent camera;
    InterpolatedCameraComponent::Pose& previous = camera.previous;
    InterpolatedCameraComponent::Pose& current = camera.current;
    bool& cameraCaptured = camera.captured;
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)previous; (void)current;
    CHECK(!captured && !cameraCaptured && transform.teleportDistance == 0.0f && !transform.snapPending && camera.teleportDistance == 0.0f && !camera.snapPending);

    entt::registry registry;
    const entt::entity entity = interpolatedAt(registry, 0.0f);
    tickEachTo(registry, {{entity, 0.0f}});
    tickEachTo(registry, {{entity, 10.0f}});
    registry.get<InterpolatedTransformComponent>(entity).captured = false;   // the poke
    tickEachTo(registry, {{entity, 50.0f}});
    CHECK_NEAR(drawnX(registry, entity, 0.5f), 50.0f);
}

// ---- S17, step 4: the switch that draws dynamic bodies between ticks ---------------------------------------------------------------------

static entt::entity addBody(entt::registry& registry, float x, bool kinematic = false) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = glm::vec3(x, 0.0f, 0.0f);
    registry.emplace<RigidBodyComponent>(entity).isKinematic = kinematic;
    return entity;
}

static void setSwitch(entt::registry& registry, bool on) {
    registry.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
    registry.ctx().get<PhysicsSettings>().interpolateDynamicBodies = on;
}

static void testTheSwitchInterpolatesEveryDynamicBodyAndNothingElse() {
    entt::registry registry;
    setSwitch(registry, true);
    const entt::entity dynamic = addBody(registry, 0.0f);
    const entt::entity kinematic = addBody(registry, 0.0f, true);
    const entt::entity scenery = registry.create();                          // a collider with no body
    registry.emplace<TransformComponent>(scenery);
    const entt::entity parented = addBody(registry, 0.0f);                    // a body under something: its transform is local
    registry.emplace<HierarchyComponent>(parented, scenery);
    const entt::entity compound = addBody(registry, 0.0f);                    // a body with a child: the child would read its drawn pose (H1 x H3)
    const entt::entity part = registry.create();
    registry.emplace<TransformComponent>(part);
    registry.emplace<HierarchyComponent>(part, compound);
    const entt::entity authored = addBody(registry, 0.0f, true);              // by hand: not the switch's to touch
    registry.emplace<InterpolatedTransformComponent>(authored);

    tickEachTo(registry, {{dynamic, 0.0f}});
    CHECK_MSG(registry.all_of<InterpolatedTransformComponent>(dynamic) && registry.get<InterpolatedTransformComponent>(dynamic).automatic, "a dynamic body is made interpolated, marked as the engine's");
    CHECK_MSG(!registry.all_of<InterpolatedTransformComponent>(kinematic), "a kinematic body is not");
    CHECK_MSG(!registry.all_of<InterpolatedTransformComponent>(scenery) && !registry.all_of<InterpolatedTransformComponent>(part), "nor are entities with no body");
    CHECK_MSG(!registry.all_of<InterpolatedTransformComponent>(parented), "nor a body under a parent");
    CHECK_MSG(!registry.all_of<InterpolatedTransformComponent>(compound), "nor a body with children");
    CHECK_MSG(registry.all_of<InterpolatedTransformComponent>(authored) && !registry.get<InterpolatedTransformComponent>(authored).automatic, "and a component made by hand is left as it is");

    // It really is drawn between ticks from the second tick on.
    tickEachTo(registry, {{dynamic, 10.0f}});
    CHECK_NEAR(drawnX(registry, dynamic, 0.5f), 5.0f);
    CHECK_NEAR(drawnX(registry, dynamic, 1.0f), 10.0f);
}

static void testTheSwitchOffTakesBackOnlyWhatItMadeAndLeavesTheAuthoritativeValue() {
    entt::registry registry;
    setSwitch(registry, true);
    const entt::entity dynamic = addBody(registry, 0.0f);
    const entt::entity authored = addBody(registry, 0.0f);
    registry.emplace<InterpolatedTransformComponent>(authored);
    for (const float x : {0.0f, 10.0f}) tickEachTo(registry, {{dynamic, x}, {authored, x}});
    CHECK_NEAR(drawnX(registry, dynamic, 0.5f), 5.0f);        // the frame draws 5; the world is at 10

    setSwitch(registry, false);
    InterpolationSystem::BeginTick(registry);
    CHECK_MSG(!registry.all_of<InterpolatedTransformComponent>(dynamic), "turned off, the engine's components are taken back");
    CHECK_MSG(registry.all_of<InterpolatedTransformComponent>(authored), "and the one made by hand is not");
    CHECK_MSG(registry.get<TransformComponent>(dynamic).position.x == 10.0f, "after the world's own value is put back over the drawn one, so the tick reads the simulation");
    InterpolationSystem::EndTick(registry);
}

// Found by the statement sweep: deleting the restore of the rotation or of the scale from the switch-off passed every case, which only looked at the position.
static void testTheSwitchOffRestoresTheWholePoseNotTheMovementAlone() {
    entt::registry registry;
    setSwitch(registry, true);
    const entt::entity body = addBody(registry, 0.0f);
    tickEachTo(registry, {{body, 0.0f}});
    InterpolationSystem::BeginTick(registry);
    {
        auto& transform = registry.get<TransformComponent>(body);
        transform.position.x = 10.0f;
        transform.rotation = glm::vec3(0.0f, 1.0f, 0.0f);
        transform.scale = glm::vec3(3.0f, 3.0f, 3.0f);
    }
    InterpolationSystem::EndTick(registry);
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<TransformComponent>(body).rotation.y, 0.5f);      // what the frame draws is neither end
    CHECK_NEAR(registry.get<TransformComponent>(body).scale.x, 2.0f);

    setSwitch(registry, false);
    InterpolationSystem::BeginTick(registry);
    const auto& restored = registry.get<TransformComponent>(body);
    CHECK_MSG(!registry.all_of<InterpolatedTransformComponent>(body), "the component is taken back");
    CHECK_NEAR(restored.position.x, 10.0f);
    CHECK_NEAR(restored.rotation.y, 1.0f);
    CHECK_NEAR(restored.scale.x, 3.0f);
    CHECK_NEAR(restored.scale.z, 3.0f);
    InterpolationSystem::EndTick(registry);
}

// Found by the statement sweep, in code S17 did not write: the scale had no case of its own (the position and the rotation did), and a camera's slide on the THIRD
// tick, which is the first one whose start is not the cut's seed.
static void testAPoseSlidesFromWhereTheTickBeganAndEveryTickPutsItBack() {
    entt::registry registry;
    const entt::entity entity = interpolatedAt(registry, 0.0f);
    tickEachTo(registry, {{entity, 0.0f}});
    InterpolationSystem::BeginTick(registry);
    registry.get<TransformComponent>(entity).scale = glm::vec3(2.0f, 2.0f, 2.0f);
    registry.get<TransformComponent>(entity).rotation = glm::vec3(0.0f, 0.8f, 0.0f);
    InterpolationSystem::EndTick(registry);
    InterpolationSystem::Apply(registry, 0.0f);
    CHECK_NEAR(registry.get<TransformComponent>(entity).scale.y, 1.0f);       // alpha 0 is where the tick began
    CHECK_NEAR(registry.get<TransformComponent>(entity).rotation.y, 0.0f);
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<TransformComponent>(entity).scale.y, 1.5f);
    CHECK_NEAR(registry.get<TransformComponent>(entity).rotation.y, 0.4f);
    InterpolationSystem::Apply(registry, 1.0f);
    CHECK_NEAR(registry.get<TransformComponent>(entity).scale.y, 2.0f);
    CHECK_NEAR(registry.get<TransformComponent>(entity).rotation.y, 0.8f);

    // A frame draws 1.5; the next tick starts from the simulated 2, and grows to 4: the slide is 2 to 4, not 1 to 4. The same for the turn.
    InterpolationSystem::Apply(registry, 0.5f);
    InterpolationSystem::BeginTick(registry);
    CHECK_NEAR(registry.get<TransformComponent>(entity).scale.y, 2.0f);
    CHECK_NEAR(registry.get<TransformComponent>(entity).rotation.y, 0.8f);
    registry.get<TransformComponent>(entity).scale = glm::vec3(4.0f, 4.0f, 4.0f);
    registry.get<TransformComponent>(entity).rotation = glm::vec3(0.0f, 1.6f, 0.0f);
    InterpolationSystem::EndTick(registry);
    InterpolationSystem::Apply(registry, 0.0f);
    CHECK_NEAR(registry.get<TransformComponent>(entity).scale.y, 2.0f);
    CHECK_NEAR(registry.get<TransformComponent>(entity).rotation.y, 0.8f);
}

static void testACameraSlidesFromWhereTheLastTickLeftItOnTheThirdTick() {
    entt::registry registry;
    const entt::entity camera = makeTickedCamera(registry);
    tickCamera(registry, camera, glm::vec3(0.0f), -90.0f, 0.0f);
    tickCamera(registry, camera, glm::vec3(10.0f, 0.0f, 0.0f), -90.0f, 0.0f);
    tickCamera(registry, camera, glm::vec3(30.0f, 0.0f, 0.0f), -90.0f, 0.0f);
    InterpolationSystem::Apply(registry, 0.0f);
    CHECK_NEAR(registry.get<CameraComponent>(camera).position.x, 10.0f);      // the start of the third tick is the end of the second, not the first tick's seed
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<CameraComponent>(camera).position.x, 20.0f);
}

static void testABodyThatStopsBeingEligibleLosesItsAutomaticComponent() {
    entt::registry registry;
    setSwitch(registry, true);
    const entt::entity body = addBody(registry, 0.0f);
    tickEachTo(registry, {{body, 0.0f}});
    CHECK(registry.all_of<InterpolatedTransformComponent>(body));
    registry.get<RigidBodyComponent>(body).isKinematic = true;
    tickEachTo(registry, {{body, 1.0f}});
    CHECK_MSG(!registry.all_of<InterpolatedTransformComponent>(body), "a body that became kinematic is not interpolated by the switch any more");
    registry.get<RigidBodyComponent>(body).isKinematic = false;
    registry.emplace<HierarchyComponent>(body, registry.create());
    tickEachTo(registry, {{body, 2.0f}});
    CHECK_MSG(!registry.all_of<InterpolatedTransformComponent>(body), "nor one that was given a parent");
}

static void testTheSwitchIsOffWithNoSettingsAndChangesNothingTheSimulationHashes() {
    // No PhysicsSettings in the registry (a game that never made one): nothing is added. And with the switch on or off, a scripted motion hashes the same at every tick.
    entt::registry none;
    const entt::entity lone = addBody(none, 0.0f);
    tickEachTo(none, {{lone, 1.0f}});
    CHECK(!none.all_of<InterpolatedTransformComponent>(lone));

    const auto run = [](bool on) {
        entt::registry registry;
        setSwitch(registry, on);
        const entt::entity body = addBody(registry, 0.0f);
        std::vector<uint64_t> hashes;
        float drawn = 0.0f;
        for (int tick = 0; tick < 10; ++tick) {
            InterpolationSystem::BeginTick(registry);
            hashes.push_back(StateHash::Compute(registry));
            registry.get<TransformComponent>(body).position.x = static_cast<float>(tick * 2);
            InterpolationSystem::EndTick(registry);
            InterpolationSystem::Apply(registry, 0.5f);
            drawn += registry.get<TransformComponent>(body).position.x;
        }
        return std::make_pair(hashes, drawn);
    };
    const auto off = run(false);
    const auto on = run(true);
    CHECK_MSG(off.first == on.first, "the state hash, taken where a recording takes it, is the same with the switch on");
    CHECK_MSG(off.second != on.second, "and the control: what is drawn is not (a switch that did nothing would pass the line above)");
}

// ---- S17, review pass: the switch is presentation only, including for what a tick reads and what is written between ticks ------------------

// One frame as the app runs it, ending in a tick that READS the body's world matrix the way a layer's OnFixedUpdate or a script does: the previous frame was
// drawn at `alpha` and resolved (the frame's transform pass), `ticksBefore` ticks move the body on, then a tick attaches a child that sits at x = 10, and
// SetParent keeps its place by reading the body's cached world matrix. Returns the child's local x. Found by the reviewers: the cache holds the DRAWN pose
// for a body the switch interpolates, so the child's local transform, which IS hashed, depended on the frame's alpha.
static float childLocalAfterATickThatReadsTheBodysMatrix(bool switchOn, float alpha, int ticksBefore) {
    entt::registry registry;
    setSwitch(registry, switchOn);
    const entt::entity body = addBody(registry, 0.0f);
    const entt::entity child = registry.create();
    registry.emplace<TransformComponent>(child).position = glm::vec3(10.0f, 0.0f, 0.0f);
    tickEachTo(registry, {{body, 1.0f}});
    tickEachTo(registry, {{body, 2.0f}});
    InterpolationSystem::Apply(registry, alpha);
    TransformSystem::UpdateWorldTransforms(registry);
    for (int tick = 0; tick < ticksBefore; ++tick) tickEachTo(registry, {{body, 3.0f + static_cast<float>(tick)}});
    InterpolationSystem::BeginTick(registry);
    TransformSystem::SetParent(registry, child, body);
    InterpolationSystem::EndTick(registry);
    return registry.get<TransformComponent>(child).position.x;
}

static void testATickThatReadsABodysWorldMatrixReadsTheSameWithTheSwitchOnAtAnyAlpha() {
    for (const int ticksBefore : {0, 1, 2}) {
        const float off = childLocalAfterATickThatReadsTheBodysMatrix(false, 0.5f, ticksBefore);
        CHECK_MSG(off == 8.0f, "the control: with the switch off the child is placed against the matrix the frame resolved, the world at x = 2");
        for (const float alpha : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
            CHECK_MSG(childLocalAfterATickThatReadsTheBodysMatrix(true, alpha, ticksBefore) == off,
                      "a tick reads the same matrix of a switched body whatever the last frame's alpha was, and the one the switch off would have read");
        }
    }
}

// A body that gains a child BETWEEN ticks stops being eligible at the next tick; its cached matrix must not keep the picture of the frame for the child's first tick to read.
static void testABodyThatGainsAChildBetweenTicksIsPutBackOnTheWorldsMatrix() {
    for (const float alpha : {0.25f, 0.75f}) {
        entt::registry registry;
        setSwitch(registry, true);
        const entt::entity body = addBody(registry, 0.0f);
        const entt::entity part = registry.create();
        registry.emplace<TransformComponent>(part);
        tickEachTo(registry, {{body, 0.0f}});
        tickEachTo(registry, {{body, 10.0f}});
        InterpolationSystem::Apply(registry, alpha);
        TransformSystem::UpdateWorldTransforms(registry);
        CHECK_MSG(registry.get<WorldTransformComponent>(body).matrix[3][0] != 10.0f, "the frame was drawn between the ticks (vacuity guard)");
        registry.emplace<HierarchyComponent>(part, body);
        InterpolationSystem::BeginTick(registry);
        CHECK_MSG(!registry.all_of<InterpolatedTransformComponent>(body), "a body with a child is no longer the switch's");
        CHECK_MSG(registry.get<TransformComponent>(body).position.x == 10.0f, "and the tick starts from the world's value");
        CHECK_MSG(registry.get<WorldTransformComponent>(body).matrix[3][0] == 10.0f, "and the matrix its child's collider is placed by is the world's, not the picture's");
        InterpolationSystem::EndTick(registry);
    }
}

// What the switch must not take from a person: a write made to a switched body since the frame was drawn (the gizmo, the inspector, a reparent) is the world's value, as with the
// switch off, and is not put back over by the pose the last tick left.
static void testAWriteToASwitchedBodyBetweenTicksIsKeptAndTheSlideStartsFromIt() {
    entt::registry registry;
    setSwitch(registry, true);
    const entt::entity body = addBody(registry, 0.0f);
    tickEachTo(registry, {{body, 1.0f}});
    tickEachTo(registry, {{body, 2.0f}});
    InterpolationSystem::Apply(registry, 0.5f);
    registry.get<TransformComponent>(body).position.x = 50.0f;               // a nudge outside any tick
    InterpolationSystem::BeginTick(registry);
    CHECK_MSG(registry.get<TransformComponent>(body).position.x == 50.0f, "the tick starts from what was written, as it does with the switch off");
    InterpolationSystem::EndTick(registry);                                   // the tick moved nothing
    CHECK_NEAR(drawnX(registry, body, 0.5f), 50.0f);                          // not a slide in from the old pose
    CHECK_NEAR(drawnX(registry, body, 0.0f), 50.0f);

    // And a body nobody touched still gets the world's pose back over the drawn one (the rule the switch exists for).
    tickEachTo(registry, {{body, 60.0f}});
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<TransformComponent>(body).position.x, 55.0f);
    InterpolationSystem::BeginTick(registry);
    CHECK_MSG(registry.get<TransformComponent>(body).position.x == 60.0f, "a drawn pose nobody wrote to is put back");
    InterpolationSystem::EndTick(registry);
}

// The same write, but to a component somebody authored: unchanged (the card keeps what a game already has).
static void testAWriteToAnAuthoredInterpolatedBodyIsStillPutBack() {
    entt::registry registry;
    setSwitch(registry, false);
    const entt::entity body = addBody(registry, 0.0f);
    registry.emplace<InterpolatedTransformComponent>(body);
    tickEachTo(registry, {{body, 1.0f}});
    tickEachTo(registry, {{body, 2.0f}});
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_MSG(!registry.get<InterpolatedTransformComponent>(body).drawn, "a hand-made component records nothing of what it drew: its state is what it was before the switch existed");
    registry.get<TransformComponent>(body).position.x = 50.0f;
    InterpolationSystem::BeginTick(registry);
    CHECK_MSG(registry.get<TransformComponent>(body).position.x == 2.0f, "an authored component restores over whatever the frame left, as it always did");
    InterpolationSystem::EndTick(registry);

    // And a frame that runs no tick draws over the write, as it always did (the card keeps what a game already has).
    registry.get<TransformComponent>(body).position.x = 70.0f;
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_MSG(registry.get<TransformComponent>(body).position.x != 70.0f, "an authored component is drawn over a write on a frame with no tick");
}

// A frame with NO tick is the other place a write made since the last draw could be lost: Apply draws the slide over whatever the transform holds. At 144 frames a second
// and 60 ticks, most frames are like that, and a layer's per-frame write (made after the draw, in OnUpdate) or a gizmo's would have lasted only until the next one.
static void testAWriteToASwitchedBodyIsKeptByAFrameThatRunsNoTick() {
    entt::registry registry;
    setSwitch(registry, true);
    const entt::entity body = addBody(registry, 0.0f);
    tickEachTo(registry, {{body, 1.0f}});
    tickEachTo(registry, {{body, 2.0f}});
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<TransformComponent>(body).position.x, 1.5f);
    registry.get<TransformComponent>(body).position.x = 50.0f;               // after the draw, before the next one
    InterpolationSystem::Apply(registry, 0.75f);                              // a frame that ran no tick
    CHECK_MSG(registry.get<TransformComponent>(body).position.x == 50.0f, "the frame does not draw the old slide over what was written");
    InterpolationSystem::Apply(registry, 0.9f);
    CHECK_MSG(registry.get<TransformComponent>(body).position.x == 50.0f, "nor the next one");
    InterpolationSystem::BeginTick(registry);
    CHECK_MSG(registry.get<TransformComponent>(body).position.x == 50.0f, "and the tick that follows starts from it");
    InterpolationSystem::EndTick(registry);
    CHECK_NEAR(drawnX(registry, body, 0.5f), 50.0f);                          // nothing slides in from the old pose

    // A frame that was not written to still draws the slide, to the end: the adoption must not stop a body being drawn.
    tickEachTo(registry, {{body, 60.0f}});
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<TransformComponent>(body).position.x, 55.0f);
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_NEAR(registry.get<TransformComponent>(body).position.x, 55.0f);     // drawn twice with nothing written between: the same picture
    InterpolationSystem::Apply(registry, 1.0f);
    CHECK_NEAR(registry.get<TransformComponent>(body).position.x, 60.0f);
}

// A write is told from the picture by BITS, not by value (found by the mutation pass of the review fix: a value comparison passed every case before): the same number with another
// sign, written over a pose that was drawn as +0.0, is a different pose, and a NaN is never equal to itself.
static void testAWriteIsToldFromThePictureByItsBitsNotItsValue() {
    entt::registry registry;
    setSwitch(registry, true);
    const entt::entity body = addBody(registry, 0.0f);
    tickEachTo(registry, {{body, 0.0f}});
    tickEachTo(registry, {{body, 10.0f}});
    InterpolationSystem::Apply(registry, 0.0f);                              // drawn at the start of the slide: exactly +0.0
    CHECK_MSG(registry.get<TransformComponent>(body).position.x == 0.0f && !std::signbit(registry.get<TransformComponent>(body).position.x), "vacuity: the frame drew +0.0");
    registry.get<TransformComponent>(body).position.x = -0.0f;               // equal as a number, a write as bits
    InterpolationSystem::BeginTick(registry);
    CHECK_MSG(registry.get<TransformComponent>(body).position.x == 0.0f && std::signbit(registry.get<TransformComponent>(body).position.x),
              "a -0.0 written over a drawn +0.0 is the world's value, not put back (the pose the last tick left was 10)");
    InterpolationSystem::EndTick(registry);

    // And a NaN somebody wrote is a write too (a NaN is not equal to the NaN that was there).
    InterpolationSystem::Apply(registry, 0.5f);
    registry.get<TransformComponent>(body).position.y = std::numeric_limits<float>::quiet_NaN();
    InterpolationSystem::BeginTick(registry);
    CHECK_MSG(std::isnan(registry.get<TransformComponent>(body).position.y), "a NaN written is kept, as the world with the switch off would keep it");
    InterpolationSystem::EndTick(registry);
}

// What a write is compared with is what was drawn LAST, so a write that is later written back to an older drawn value is still a write (found by the mutation pass of the review fix:
// an adoption that did not remember what it adopted passed every case before).
static void testAWriteBackToAnOlderDrawnPoseIsStillAWrite() {
    entt::registry registry;
    setSwitch(registry, true);
    const entt::entity body = addBody(registry, 0.0f);
    tickEachTo(registry, {{body, 1.0f}});
    tickEachTo(registry, {{body, 2.0f}});
    InterpolationSystem::Apply(registry, 0.5f);
    const float firstDrawn = registry.get<TransformComponent>(body).position.x;
    registry.get<TransformComponent>(body).position.x = 50.0f;
    InterpolationSystem::Apply(registry, 0.75f);                              // a frame with no tick takes the 50 up
    registry.get<TransformComponent>(body).position.x = firstDrawn;           // the pose of two frames ago, written back
    InterpolationSystem::BeginTick(registry);
    CHECK_MSG(registry.get<TransformComponent>(body).position.x == firstDrawn, "the pose that was drawn two frames ago, written now, is the world's value");
    InterpolationSystem::EndTick(registry);
}

// One transform is nine numbers, and each is the picture or a write on its own (found while finishing the review fix: a rule that took the transform as one thing meant a gizmo that only
// TURNED a body also took the drawn position as the world's, a pose that depends on the frame's alpha). Every case starts from a body drawn at alpha 0.5 between
// (0,0,0), turn 0, size 1 and (10,20,30), turn 1, size 3.
static void testAWriteToOneNumberOfTheTransformAdoptsThatNumberOnly() {
    const auto drawnBody = [](entt::registry& registry) {
        setSwitch(registry, true);
        const entt::entity body = addBody(registry, 0.0f);
        const auto tickTo = [&](const glm::vec3& position, const glm::vec3& rotation, const glm::vec3& scale) {
            InterpolationSystem::BeginTick(registry);
            auto& transform = registry.get<TransformComponent>(body);
            transform.position = position;
            transform.rotation = rotation;
            transform.scale = scale;
            InterpolationSystem::EndTick(registry);
        };
        tickTo(glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(1.0f));
        tickTo(glm::vec3(10.0f, 20.0f, 30.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(3.0f));
        InterpolationSystem::Apply(registry, 0.5f);
        return body;
    };

    {   // a turn alone: the position and the size are the world's, not the picture's
        entt::registry registry;
        const entt::entity body = drawnBody(registry);
        CHECK_NEAR(registry.get<TransformComponent>(body).position.y, 10.0f);   // vacuity: the picture is between the ticks
        registry.get<TransformComponent>(body).rotation.y = 0.75f;
        InterpolationSystem::BeginTick(registry);
        const auto& transform = registry.get<TransformComponent>(body);
        CHECK_MSG(transform.rotation.y == 0.75f, "the turn that was written is the world's");
        CHECK_MSG(transform.position == glm::vec3(10.0f, 20.0f, 30.0f) && transform.scale == glm::vec3(3.0f), "and nothing else was taken from the picture");
        InterpolationSystem::EndTick(registry);
    }
    {   // one axis of the position: the other two are the world's
        entt::registry registry;
        const entt::entity body = drawnBody(registry);
        registry.get<TransformComponent>(body).position.y = -4.0f;
        InterpolationSystem::BeginTick(registry);
        const auto& transform = registry.get<TransformComponent>(body);
        CHECK_MSG(transform.position == glm::vec3(10.0f, -4.0f, 30.0f), "one axis written: that axis is kept and the other two are put back");
        CHECK_MSG(transform.rotation.y == 1.0f && transform.scale == glm::vec3(3.0f), "and so are the turn and the size");
        InterpolationSystem::EndTick(registry);
    }
    {   // a frame with no tick: the number that was written is not drawn over, the rest still slide
        entt::registry registry;
        const entt::entity body = drawnBody(registry);
        registry.get<TransformComponent>(body).scale.z = 9.0f;
        InterpolationSystem::Apply(registry, 0.75f);
        const auto& transform = registry.get<TransformComponent>(body);
        CHECK_MSG(transform.scale.z == 9.0f, "the size written is not drawn over");
        CHECK_NEAR(transform.scale.x, 2.5f);
        CHECK_NEAR(transform.position.x, 7.5f);
        CHECK_NEAR(transform.rotation.y, 0.75f);
        InterpolationSystem::BeginTick(registry);
        CHECK_MSG(transform.scale == glm::vec3(3.0f, 3.0f, 9.0f) && transform.position == glm::vec3(10.0f, 20.0f, 30.0f), "and the tick that follows has the world's value for each");
        InterpolationSystem::EndTick(registry);
    }
    {   // a size alone, with a tick straight after: the position and the turn are the world's
        entt::registry registry;
        const entt::entity body = drawnBody(registry);
        registry.get<TransformComponent>(body).scale.x = 6.0f;
        InterpolationSystem::BeginTick(registry);
        const auto& transform = registry.get<TransformComponent>(body);
        CHECK_MSG(transform.scale == glm::vec3(6.0f, 3.0f, 3.0f), "the size written is the world's, the two axes of it that were not written are put back");
        CHECK_MSG(transform.position == glm::vec3(10.0f, 20.0f, 30.0f) && transform.rotation.y == 1.0f, "and the position and the turn are the world's");
        InterpolationSystem::EndTick(registry);
    }
    {   // a tick that began and was abandoned (a replay that ran out): the pose drawn at alpha 1 is the world's end, with the write in it
        entt::registry registry;
        const entt::entity body = drawnBody(registry);
        registry.get<TransformComponent>(body).rotation.y = 0.75f;
        InterpolationSystem::BeginTick(registry);                               // and no EndTick
        InterpolationSystem::Apply(registry, 1.0f);
        const auto& transform = registry.get<TransformComponent>(body);
        CHECK_MSG(transform.rotation.y == 0.75f && transform.position == glm::vec3(10.0f, 20.0f, 30.0f), "the end of the slide is the world's pose with the write in it");
    }
}

// A body that is parented between two ticks keeps the matrix the frame resolved for it, which is a world composed under its new parent; the world's pose is put back over its LOCAL transform,
// and a local matrix written into the cache would be a body that jumps to the origin's side of its parent for the one tick that reads it.
static void testAReparentedBodysMatrixIsNotMadeIntoItsLocalOne() {
    entt::registry registry;
    setSwitch(registry, true);
    const entt::entity body = addBody(registry, 0.0f);
    const entt::entity holder = registry.create();
    registry.emplace<TransformComponent>(holder).position = glm::vec3(100.0f, 0.0f, 0.0f);
    tickEachTo(registry, {{body, 0.0f}});
    tickEachTo(registry, {{body, 10.0f}});
    InterpolationSystem::Apply(registry, 0.5f);
    registry.emplace<HierarchyComponent>(body, holder);                       // parented between ticks, its local transform not written to
    TransformSystem::UpdateWorldTransforms(registry);
    const glm::mat4 composed = registry.get<WorldTransformComponent>(body).matrix;
    CHECK_MSG(composed[3][0] == 105.0f, "vacuity: the frame resolved the body under its parent, at its drawn pose");
    InterpolationSystem::BeginTick(registry);
    CHECK_MSG(!registry.all_of<InterpolatedTransformComponent>(body), "a parented body is not the switch's");
    CHECK_MSG(registry.get<TransformComponent>(body).position.x == 10.0f, "its local transform is the world's");
    CHECK_MSG(std::memcmp(&registry.get<WorldTransformComponent>(body).matrix, &composed, sizeof(glm::mat4)) == 0, "and its matrix is the one the frame resolved, not its local one");
    InterpolationSystem::EndTick(registry);
}

// The time-travel debugger writes the pose it recorded (the drawn one) and, once the scrub ends, the world resumes from it; with the switch on the next tick used to put
// the pre-scrub pose back over it.
static void testAScrubbedBackSwitchedBodyResumesFromWhereTheScrubberLeftIt() {
    TimeTravelDebugger::Clear();
    entt::registry registry;
    setSwitch(registry, true);
    const entt::entity body = addBody(registry, 0.0f);
    std::vector<float> drawn;
    for (int frame = 0; frame < 5; ++frame) {
        tickEachTo(registry, {{body, 10.0f * static_cast<float>(frame)}});
        InterpolationSystem::Apply(registry, 0.5f);
        TimeTravelDebugger::RecordFrame(registry, static_cast<float>(frame));
        drawn.push_back(registry.get<TransformComponent>(body).position.x);
    }
    CHECK_MSG(drawn[3] != 30.0f && drawn[3] != 20.0f, "the recorder holds the picture, between two ticks (vacuity guard)");
    TimeTravelDebugger::SetRewinding(true);
    CHECK(TimeTravelDebugger::RestoreFrame(registry, 3) == 1);
    TimeTravelDebugger::SetRewinding(false);
    InterpolationSystem::BeginTick(registry);
    CHECK_MSG(registry.get<TransformComponent>(body).position.x == drawn[3], "the first tick after a scrub starts where the scrubber left the body");
    InterpolationSystem::EndTick(registry);
    TimeTravelDebugger::Clear();
}

// A body that is reparented or switched off after a write keeps the write: taking the component back must not put the pre-write pose over it.
static void testTakingTheComponentBackKeepsAWriteMadeSinceTheFrameWasDrawn() {
    {
        entt::registry registry;
        setSwitch(registry, true);
        const entt::entity body = addBody(registry, 0.0f);
        const entt::entity holder = registry.create();
        registry.emplace<TransformComponent>(holder).position = glm::vec3(100.0f, 0.0f, 0.0f);
        tickEachTo(registry, {{body, 0.0f}});
        tickEachTo(registry, {{body, 10.0f}});
        InterpolationSystem::Apply(registry, 0.5f);                          // drawn at 5
        TransformSystem::UpdateWorldTransforms(registry);
        TransformSystem::SetParent(registry, body, holder);                  // the editor drops it under `holder`: its local is written
        const float local = registry.get<TransformComponent>(body).position.x;
        CHECK_NEAR(local, -95.0f);
        InterpolationSystem::BeginTick(registry);
        CHECK_MSG(!registry.all_of<InterpolatedTransformComponent>(body), "a parented body is not the switch's");
        CHECK_MSG(registry.get<TransformComponent>(body).position.x == local, "and the local transform the reparent wrote is not replaced by the world pose the last tick left");
        InterpolationSystem::EndTick(registry);
    }
    {
        entt::registry registry;
        setSwitch(registry, true);
        const entt::entity body = addBody(registry, 0.0f);
        tickEachTo(registry, {{body, 0.0f}});
        tickEachTo(registry, {{body, 10.0f}});
        InterpolationSystem::Apply(registry, 0.5f);
        registry.get<TransformComponent>(body).position.x = 50.0f;
        setSwitch(registry, false);
        InterpolationSystem::BeginTick(registry);
        CHECK_MSG(!registry.all_of<InterpolatedTransformComponent>(body), "turned off, the component is taken back");
        CHECK_MSG(registry.get<TransformComponent>(body).position.x == 50.0f, "with the write that was made since the frame was drawn");
        InterpolationSystem::EndTick(registry);
    }
}

// ---- S32: the solver's settings are in the hash only when they are not the defaults ------------------------------------------------------

// Each of the thirteen fields moved off its default to a value that is in range, so that Sanitised() leaves it alone.
struct SolverFieldMove {
    const char* name;
    void (*set)(SolverSettings&);
};

static const SolverFieldMove kSolverFieldMoves[] = {
    {"velocityIterations", [](SolverSettings& s) { s.velocityIterations = 9; }},
    {"jointIterations", [](SolverSettings& s) { s.jointIterations = 5; }},
    {"slop", [](SolverSettings& s) { s.slop = 0.006f; }},
    {"correction", [](SolverSettings& s) { s.correction = 0.7f; }},
    {"restVelocity", [](SolverSettings& s) { s.restVelocity = 0.2f; }},
    {"bounceBurial", [](SolverSettings& s) { s.bounceBurial = 0.1f; }},
    {"sleepLinearVelocity", [](SolverSettings& s) { s.sleepLinearVelocity = 0.06f; }},
    {"sleepAngularVelocity", [](SolverSettings& s) { s.sleepAngularVelocity = 0.04f; }},
    {"sleepTime", [](SolverSettings& s) { s.sleepTime = 0.6f; }},
    {"sleepWakeDistance", [](SolverSettings& s) { s.sleepWakeDistance = 2e-4f; }},
    {"defaultFriction", [](SolverSettings& s) { s.defaultFriction = 0.5f; }},
    {"defaultRestitution", [](SolverSettings& s) { s.defaultRestitution = 0.2f; }},
    {"stepHz", [](SolverSettings& s) { s.stepHz = 120.0f; }},
};

// A SECOND value for each field, in range, not the default and not the first: two blocks that differ in this one field only must hash differently, or the
// field is not in the hash at all (the marker byte alone already separates any non-default block from the default one).
static const SolverFieldMove kSolverFieldAlternatives[] = {
    {"velocityIterations", [](SolverSettings& s) { s.velocityIterations = 10; }},
    {"jointIterations", [](SolverSettings& s) { s.jointIterations = 6; }},
    {"slop", [](SolverSettings& s) { s.slop = 0.007f; }},
    {"correction", [](SolverSettings& s) { s.correction = 0.6f; }},
    {"restVelocity", [](SolverSettings& s) { s.restVelocity = 0.3f; }},
    {"bounceBurial", [](SolverSettings& s) { s.bounceBurial = 0.2f; }},
    {"sleepLinearVelocity", [](SolverSettings& s) { s.sleepLinearVelocity = 0.07f; }},
    {"sleepAngularVelocity", [](SolverSettings& s) { s.sleepAngularVelocity = 0.03f; }},
    {"sleepTime", [](SolverSettings& s) { s.sleepTime = 0.7f; }},
    {"sleepWakeDistance", [](SolverSettings& s) { s.sleepWakeDistance = 3e-4f; }},
    {"defaultFriction", [](SolverSettings& s) { s.defaultFriction = 0.6f; }},
    {"defaultRestitution", [](SolverSettings& s) { s.defaultRestitution = 0.1f; }},
    {"stepHz", [](SolverSettings& s) { s.stepHz = 90.0f; }},
};

static uint64_t hashWithSolver(const SolverSettings& solver) {
    entt::registry registry;
    buildScene(registry);
    PhysicsSettings settings;
    settings.solver = solver;
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
    return StateHash::Compute(registry);
}

// Which entities of buildScene's world (in creation order: the floor, six boxes and the ball), for the exceptions below.
static std::vector<entt::entity> entitiesOf(entt::registry& registry) {
    std::vector<entt::entity> all;
    for (const auto entity : registry.view<TransformComponent>()) all.push_back(entity);
    return all;
}

static void testIgnoredPairsAreInTheHashOnlyWhenPresent() {
    // S1: a per-pair collision exception (PhysicsSystem::IgnoreCollision) is simulation state, so a world with one and the same world without are two simulations; but with
    // none the hash is byte for byte what it was (the pin below is the hash of buildScene with a default PhysicsSettings, measured at c877307 and unmoved by S32).
    StateHash::ClearContributors();
    constexpr uint64_t kDefaultSettingsHash = 1412746410774041804ull;

    const auto base = [] {
        auto registry = std::make_unique<entt::registry>();
        buildScene(*registry);
        registry->ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
        return registry;
    };

    {
        auto registry = base();
        CHECK_MSG(StateHash::Compute(*registry) == kDefaultSettingsHash, "with no exceptions the hash is what it was");
        registry->ctx().insert_or_assign<CollisionExceptions>(CollisionExceptions{});
        CHECK_MSG(StateHash::Compute(*registry) == kDefaultSettingsHash, "and an empty list in the context is no exception");
    }

    // One exception changes it, and the same pair given the other way round hashes alike.
    uint64_t one = 0;
    {
        auto registry = base();
        const auto all = entitiesOf(*registry);
        CHECK(PhysicsSystem::IgnoreCollision(*registry, all[1], all[2]));
        one = StateHash::Compute(*registry);
        CHECK_MSG(one != kDefaultSettingsHash, "one exception is a different world");
        auto swapped = base();
        const auto others = entitiesOf(*swapped);
        CHECK(PhysicsSystem::IgnoreCollision(*swapped, others[2], others[1]));
        CHECK_MSG(StateHash::Compute(*swapped) == one, "the pair given as (b, a) hashes as (a, b)");
        auto different = base();
        const auto third = entitiesOf(*different);
        CHECK(PhysicsSystem::IgnoreCollision(*different, third[1], third[3]));
        CHECK_MSG(StateHash::Compute(*different) != one, "and another pair is another world");
        // Lifting it puts the hash back.
        CHECK(PhysicsSystem::IgnoreCollision(*registry, all[2], all[1], false));
        CHECK_MSG(StateHash::Compute(*registry) == kDefaultSettingsHash, "lifting the only exception is the old hash again");
    }

    // THREE OR MORE PAIRS hash alike however the pairs were added and however the registry's handles came to be: the same world built after another one (so every handle
    // has a different version and the stored vector sorts differently) and with the pairs given in another order and the other way round.
    const auto three = [](bool afterAnotherWorld, bool reversed, std::vector<std::pair<uint32_t, uint32_t>>* storedOrder = nullptr) {
        entt::registry registry;
        if (afterAnotherWorld) {
            // Churn the allocator so that the world below gets the SAME slots (indices 0 to 7, in order: the hash seeds an entity that has no id by its index) and a different
            // VERSION in each: make eight, give each of them a different number of lives by destroying and re-making it in place, then free them all in reverse so that the
            // next eight creations pop slot 0 first. The pairs' stored keys (version in the high bits) then sort in another order than in a fresh registry.
            std::vector<entt::entity> scratch;
            for (int i = 0; i < 8; ++i) scratch.push_back(registry.create());
            for (size_t i = 0; i < scratch.size(); ++i) {
                for (size_t life = 0; life < (i * 5) % 7; ++life) {
                    registry.destroy(scratch[i]);
                    scratch[i] = registry.create();
                }
            }
            for (size_t i = scratch.size(); i-- > 0;) registry.destroy(scratch[i]);
        }
        buildScene(registry);
        registry.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
        const auto all = entitiesOf(registry);
        std::vector<std::pair<size_t, size_t>> pairs = {{1, 2}, {3, 5}, {2, 7}, {6, 4}};
        if (reversed) std::reverse(pairs.begin(), pairs.end());
        for (const auto& [x, y] : pairs) {
            if (reversed) PhysicsSystem::IgnoreCollision(registry, all[y], all[x]);
            else PhysicsSystem::IgnoreCollision(registry, all[x], all[y]);
        }
        if (storedOrder != nullptr) {
            // The pairs as the vector holds them, by the slots they name: the premise that the version history changed the stored order.
            const auto* held = registry.ctx().find<CollisionExceptions>();
            for (const uint64_t key : held != nullptr ? held->pairs : std::vector<uint64_t>()) {
                storedOrder->emplace_back(static_cast<uint32_t>(entt::to_entity(static_cast<entt::entity>(static_cast<uint32_t>(key & 0xFFFFFFFFull)))),
                                          static_cast<uint32_t>(entt::to_entity(static_cast<entt::entity>(static_cast<uint32_t>(key >> 32)))));
            }
        }
        return StateHash::Compute(registry);
    };
    std::vector<std::pair<uint32_t, uint32_t>> freshOrder;
    std::vector<std::pair<uint32_t, uint32_t>> churnedOrder;
    const uint64_t plain = three(false, false, &freshOrder);
    (void)three(true, false, &churnedOrder);
    CHECK_MSG(!freshOrder.empty() && freshOrder != churnedOrder, "the premise: the version history changed the order the pairs are stored in");
    CHECK_MSG(plain != kDefaultSettingsHash && plain != one, "four pairs are a world of their own");
    CHECK_MSG(three(false, true) == plain, "added in the other order and the other way round, four pairs hash alike");
    CHECK_MSG(three(true, false) == plain, "and in a registry whose handles carry other versions, so the stored vector sorts differently");
    CHECK_MSG(three(true, true) == plain, "both at once");

    // THE BYTES OF THE FOLD, pinned against an independent computation (a few lines of Python over the layout the comment in StateHash.cpp states: FNV-1a over the entity seeds,
    // the per-pair hash seeded and domain-tagged, their SUM, then the marker and the sum). One pair of buildScene's world (the entities at slots 1 and 2), and four pairs,
    // given by slot so that the view's order does not matter. A moved byte of the marker, the domain, the seeds or the sum moves these.
    {
        auto single = base();
        CHECK(PhysicsSystem::IgnoreCollision(*single, entt::entity{1}, entt::entity{2}));
        CHECK_MSG(StateHash::Compute(*single) == 9638767098357283481ull, "one exception hashes as an independent FNV-1a over the documented layout says: " + std::to_string(StateHash::Compute(*single)));
        auto four = base();
        for (const auto& [x, y] : std::vector<std::pair<uint32_t, uint32_t>>{{1, 2}, {3, 5}, {2, 7}, {6, 4}}) {
            CHECK(PhysicsSystem::IgnoreCollision(*four, entt::entity{x}, entt::entity{y}));
        }
        CHECK_MSG(StateHash::Compute(*four) == 13772031513322851614ull, "and four of them: " + std::to_string(StateHash::Compute(*four)));
    }

    // A pair of entities that HAVE stable ids is seeded by them and not by where they sit: the same world built twice with its entities at other slots (three live
    // dummies first, freed afterwards) and the same exceptions between the same entities hashes alike.
    {
        const auto world = [](uint32_t shift) {
            auto registry = std::make_unique<entt::registry>();
            EntityIds::Attach(*registry);
            std::vector<entt::entity> dummies;
            for (uint32_t i = 0; i < shift; ++i) dummies.push_back(registry->create());
            buildScene(*registry);
            std::vector<entt::entity> made = entitiesOf(*registry);
            std::reverse(made.begin(), made.end());   // creation order
            for (const entt::entity entity : made) EntityIds::Assign(*registry, entity);
            for (const entt::entity dummy : dummies) registry->destroy(dummy);
            registry->ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
            return std::make_pair(std::move(registry), made);
        };
        auto [plainWorld, plainMade] = world(0);
        auto [shiftedWorld, shiftedMade] = world(5);
        CHECK_MSG(StateHash::Compute(*plainWorld) == StateHash::Compute(*shiftedWorld), "the premise: the two worlds, with ids and no exceptions, hash alike though their slots differ");
        CHECK_MSG(entt::to_entity(plainMade[1]) != entt::to_entity(shiftedMade[1]), "and the entities really are at other slots");
        for (const auto& [x, y] : std::vector<std::pair<size_t, size_t>>{{1, 2}, {3, 5}}) {
            CHECK(PhysicsSystem::IgnoreCollision(*plainWorld, plainMade[x], plainMade[y]));
            CHECK(PhysicsSystem::IgnoreCollision(*shiftedWorld, shiftedMade[x], shiftedMade[y]));
        }
        CHECK_MSG(StateHash::Compute(*plainWorld) == StateHash::Compute(*shiftedWorld), "and the same exceptions between the same entities hash alike: a pair is seeded by the stable ids");
        CHECK_MSG(StateHash::Compute(*plainWorld) != StateHash::Compute(*base()), "(and are not nothing)");
    }

    // A pair that holds a destroyed handle is not folded, even before any Update has pruned it, and a recycled slot is not the old entity.
    {
        auto registry = base();
        auto all = entitiesOf(*registry);
        CHECK(PhysicsSystem::IgnoreCollision(*registry, all[1], all[2]));
        CHECK(PhysicsSystem::IgnoreCollision(*registry, all[3], all[4]));
        const uint64_t both = StateHash::Compute(*registry);
        registry->destroy(all[4]);
        CHECK_MSG(registry->ctx().find<CollisionExceptions>() != nullptr && registry->ctx().find<CollisionExceptions>()->pairs.size() == 2, "the premise: nothing has pruned the vector");
        auto without = base();
        auto others = entitiesOf(*without);
        CHECK(PhysicsSystem::IgnoreCollision(*without, others[1], others[2]));
        without->destroy(others[4]);
        // The same two worlds, one with a stale pair in its vector and one without it, hash alike.
        CHECK_MSG(StateHash::Compute(*registry) == StateHash::Compute(*without), "a pair with a destroyed half is not state");
        CHECK_MSG(StateHash::Compute(*registry) != both, "and the world changed");
        // A recycled slot does not revive it: the new entity has the old one's index and another version.
        const auto recycled = registry->create();
        registry->emplace<TransformComponent>(recycled);
        CHECK_MSG(entt::to_entity(recycled) == entt::to_entity(all[4]), "the premise: the new entity took the destroyed one's slot");
        auto cleanTwin = base();
        auto twinEntities = entitiesOf(*cleanTwin);
        CHECK(PhysicsSystem::IgnoreCollision(*cleanTwin, twinEntities[1], twinEntities[2]));
        cleanTwin->destroy(twinEntities[4]);
        const auto twinRecycled = cleanTwin->create();
        cleanTwin->emplace<TransformComponent>(twinRecycled);
        CHECK_MSG(StateHash::Compute(*registry) == StateHash::Compute(*cleanTwin), "a recycled handle is not folded as the entity that was ignored");
    }

    // A vector written by hand that names a pair twice counts it once.
    {
        auto registry = base();
        const auto all = entitiesOf(*registry);
        CHECK(PhysicsSystem::IgnoreCollision(*registry, all[1], all[2]));
        const uint64_t once = StateHash::Compute(*registry);
        auto* held = registry->ctx().find<CollisionExceptions>();
        CHECK_MSG(held != nullptr && !held->pairs.empty(), "the premise: the exception is stored");
        if (held != nullptr && !held->pairs.empty()) {
            held->pairs.push_back(held->pairs.front());
            CHECK_MSG(StateHash::Compute(*registry) == once, "a duplicate is not a second exception");
        }
    }

    // An entity paired with ITSELF is no exception (IgnoreCollision refuses it, and the solver can never meet a body with itself), but a vector written by hand can hold
    // one: it must not be state either, alone or beside a real pair.
    {
        auto registry = base();
        const auto all = entitiesOf(*registry);
        registry->ctx().insert_or_assign<CollisionExceptions>(CollisionExceptions{{CollisionExceptions::KeyFor(all[1], all[1])}});
        CHECK_MSG(StateHash::Compute(*registry) == kDefaultSettingsHash, "a hand-written self-pair alone is the old hash: it is not an exception");
        CHECK(PhysicsSystem::IgnoreCollision(*registry, all[1], all[2]));
        CHECK_MSG(registry->ctx().get<CollisionExceptions>().pairs.size() == 2, "the premise: the self-pair is still in the vector beside the real one");
        CHECK_MSG(StateHash::Compute(*registry) == one, "and beside a real pair the hash is the real pair's alone");
    }

    // Layer names are labels: they are not in the hash.
    {
        auto registry = base();
        registry->ctx().get<PhysicsSettings>().layerNames = {"Default", "Player"};
        CHECK_MSG(StateHash::Compute(*registry) == kDefaultSettingsHash, "layer names are labels and are not hashed");
    }
}

static void testNonDefaultSolverSettingsAreInTheHashOnlyWhenSet() {
    StateHash::ClearContributors();

    // THE DEFAULT IS WHAT IT WAS. The number is the hash of buildScene's world with a default PhysicsSettings in the context, measured on the
    // unmodified tree (c877307, GCC 13.3) before the block existed: nothing is mixed at the defaults, so it does not move. It reads no float
    // that a simulation produced, so it does not depend on the machine.
    constexpr uint64_t kDefaultSettingsHash = 1412746410774041804ull;
    const uint64_t standing = hashWithSolver(SolverSettings{});
    CHECK_MSG(standing == kDefaultSettingsHash, "default settings hash as they did before the block existed: " + std::to_string(standing) + " against " + std::to_string(kDefaultSettingsHash));

    // Any one field moved is a different simulation, and no two fields are the same one.
    std::vector<uint64_t> seen;
    for (const SolverFieldMove& move : kSolverFieldMoves) {
        SolverSettings changed;
        move.set(changed);
        CHECK_MSG(!changed.IsDefault(), std::string(move.name) + ": the premise, a value that is not the default");
        const uint64_t hash = hashWithSolver(changed);
        CHECK_MSG(hash != standing, std::string(move.name) + " is part of the hash");
        CHECK_MSG(std::find(seen.begin(), seen.end(), hash) == seen.end(), std::string(move.name) + " hashes differently from every other field's change");
        seen.push_back(hash);
    }
    CHECK_MSG(std::size(kSolverFieldMoves) == 13 && std::size(kSolverFieldAlternatives) == 13, "all thirteen fields are in the tables");

    // Each field is IN the hash: the same block with only that field at another value hashes differently.
    for (size_t i = 0; i < std::size(kSolverFieldMoves) && i < std::size(kSolverFieldAlternatives); ++i) {
        SolverSettings first;
        kSolverFieldMoves[i].set(first);
        SolverSettings second;
        kSolverFieldAlternatives[i].set(second);
        CHECK_MSG(std::string(kSolverFieldMoves[i].name) == kSolverFieldAlternatives[i].name && !second.IsDefault() && !(first == second),
                  std::string(kSolverFieldMoves[i].name) + ": the premise, a second value that is not the default and not the first");
        CHECK_MSG(hashWithSolver(first) != hashWithSolver(second), std::string(kSolverFieldMoves[i].name) + " is IN the hash: another value of it alone is another world");
    }

    // The ORDER the fields are folded in, and the width of each, are pinned by the hash of the block with every field moved: the number is what this
    // build's fold makes of it, and was checked against an independent computation (FNV-1a over the documented layout in Python, started from the default
    // hash above: marker 0x53, the two counts as four bytes each, the eleven floats by their bits, in declaration order). Adding a pin is not re-pinning
    // one. Any swap of two fields, a field dropped or a count folded at another width moves it, and it reads no float a simulation made, so it does not
    // depend on the machine.
    SolverSettings everything;
    for (const SolverFieldMove& move : kSolverFieldMoves) move.set(everything);
    constexpr uint64_t kEveryFieldMoved = 6751758342330531339ull;
    CHECK_MSG(hashWithSolver(everything) == kEveryFieldMoved, "the fold order is pinned: " + std::to_string(hashWithSolver(everything)) + " against " + std::to_string(kEveryFieldMoved));

    // (An earlier version of this case compared the block of all thirteen moved forward with the same moved backward and called that "the order the fields were set in is
    // not state". The thirteen setters touch thirteen different fields, so the two blocks are equal by construction and the check could not fail: it is gone.)
    CHECK_MSG(hashWithSolver(everything) != standing, "(and all of them moved is not the default)");

    // The hash is a function of what the solver USES: a value that sanitises to the default hashes as the default, and one that sanitises to
    // another value hashes as that.
    SolverSettings nan;
    nan.slop = std::numeric_limits<float>::quiet_NaN();
    nan.stepHz = std::numeric_limits<float>::infinity();
    CHECK_MSG(hashWithSolver(nan) == standing, "a NaN slop and an infinite rate hash as the defaults they become");
    SolverSettings tooMany;
    tooMany.velocityIterations = 1000;
    SolverSettings atTheCeiling;
    atTheCeiling.velocityIterations = 64;
    CHECK_MSG(hashWithSolver(tooMany) == hashWithSolver(atTheCeiling) && hashWithSolver(tooMany) != standing, "a count of 1000 hashes as the 64 it is used as");
    SolverSettings none;
    none.velocityIterations = 0;
    SolverSettings one;
    one.velocityIterations = 1;
    CHECK_MSG(hashWithSolver(none) == hashWithSolver(one), "and 0 as 1");
    SolverSettings negativeZero;
    negativeZero.sleepTime = -0.0f;
    SolverSettings positiveZero;
    positiveZero.sleepTime = 0.0f;
    CHECK_MSG(hashWithSolver(negativeZero) == hashWithSolver(positiveZero), "-0 hashes as +0 (the hash reads bits, and Sanitised() makes them the same)");

    // IT FOLDS AFTER THE TWO SWITCHES AND TOUCHES NEITHER (UPGRADING 4). Two sets of pins, and the second is what holds the ORDER.
    //  (1) buildScene's world with a switch on (the opt-in byte: stable contact order is bit 1, sorted exits bit 2) and the DEFAULT solver is the hash it had before the solver
    //      block existed. These three numbers were measured on the unmodified tree (c877307, GCC 13.3) in the S32 review, by a probe built against that tree's own library:
    //      nothing is mixed at the default solver, so none of them moved. They read no float a simulation made.
    //  (2) the same worlds with slop 0.006 are the switch hash CONTINUED by the solver's fold (marker 0x53, the two counts, the eleven floats), which was computed
    //      independently, in Python, as FNV-1a started from the values of (1). A fold that came BEFORE the switch byte, or that replaced it, or a block folded under another
    //      marker, is another number. (A test that only compared the hash with and without the solver change could not tell the orders apart.)
    constexpr uint64_t kStableOnly = 3862434114686834775ull;
    constexpr uint64_t kSortedOnly = 3862435214198462986ull;
    constexpr uint64_t kBothSwitches = 3862436313710091197ull;
    constexpr uint64_t kStableThenSlop = 432635006967452367ull;
    constexpr uint64_t kSortedThenSlop = 7687336679525475588ull;
    constexpr uint64_t kBothThenSlop = 15273173620154279441ull;
    const auto hashWithSwitches = [](bool stable, bool sorted, const SolverSettings& solver) {
        entt::registry registry;
        buildScene(registry);
        PhysicsSettings settings;
        settings.stableContactOrder = stable;
        settings.sortedContactExits = sorted;
        settings.solver = solver;
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
        return StateHash::Compute(registry);
    };
    SolverSettings slopOnly;
    slopOnly.slop = 0.006f;
    CHECK_MSG(hashWithSwitches(true, false, SolverSettings{}) == kStableOnly, "stable contact order alone hashes as it did before the solver block existed");
    CHECK_MSG(hashWithSwitches(false, true, SolverSettings{}) == kSortedOnly, "sorted contact exits alone hash as they did before the solver block existed");
    CHECK_MSG(hashWithSwitches(true, true, SolverSettings{}) == kBothSwitches, "both switches hash as they did before the solver block existed");
    CHECK_MSG(hashWithSwitches(true, false, slopOnly) == kStableThenSlop, "a solver change under stable contact order is the switch's hash continued by the solver's fold: " + std::to_string(hashWithSwitches(true, false, slopOnly)));
    CHECK_MSG(hashWithSwitches(false, true, slopOnly) == kSortedThenSlop, "under sorted contact exits too: " + std::to_string(hashWithSwitches(false, true, slopOnly)));
    CHECK_MSG(hashWithSwitches(true, true, slopOnly) == kBothThenSlop, "and under both: " + std::to_string(hashWithSwitches(true, true, slopOnly)));
}

// --- S5 step 0c: the rule that decides where an interpolated entity may be written -----------------------------------
//
// TransformComponent holds the DRAWN value between ticks (Apply writes the lerp every frame) and the simulated one only
// while a tick runs (BeginTick puts it back). So for an entity that interpolates, today and for every entity whatever
// its state:
//
//  - a write OUTSIDE a tick - a layer's per-frame code, an editor drag, a pool placing a quad - is draw-only: the next
//    BeginTick puts interp.current back over it and the write is lost;
//  - a write INSIDE a tick, between BeginTick and EndTick, is simulation state: it is kept and becomes current.
//
// S5's activation flag does not change either half (InterpolationSystem keeps running for an inactive entity, so a tick
// reads the simulated transform however the entity became inactive), and the pooling recipe it documents - write the
// transform, then SetActive(true) in the same step - exists because of the first half. Pinned here first, on an entity
// that is simply active, so that the later cases can say "exactly as for an active entity".

// S2: the three opt-in RigidBody fields reach the hash only when one of them is not its default. A body at the defaults hashes exactly as it did before the fields existed (the
// canonical scene's pin above is the proof for a whole world; this is the statement for one body), setting any one of them moves the hash, setting it back restores the number, and the
// value is folded and not only the fact that it is set (two different gravity scales are two different states). They are state by the rule at the top of StateHash.hpp: game code
// writes them at run time (a fall multiplier switched on at the apex) and a later tick reads them.
static void testTheOptInBodyFieldsAreInTheHashOnlyWhenSet() {
    entt::registry registry;
    const entt::entity body = registry.create();
    registry.emplace<TransformComponent>(body).position = glm::vec3(1.0f, 2.0f, 3.0f);
    registry.emplace<RigidBodyComponent>(body).velocity = glm::vec3(0.5f, 0.0f, 0.0f);
    const uint64_t plain = StateHash::Compute(registry);

    // The fields exist and are at their defaults: no change from a registry whose body never heard of them (the hash reads only what a tick writes).
    auto& rigid = registry.get<RigidBodyComponent>(body);
    CHECK_MSG(rigid.gravityScale == 1.0f && rigid.maxLinearSpeed == 0.0f && rigid.maxFallSpeed == 0.0f, "the defaults are 1, 0 and 0");
    CHECK_MSG(StateHash::Compute(registry) == plain, "a body at the defaults hashes as it did");

    rigid.gravityScale = 2.0f;
    const uint64_t scaled = StateHash::Compute(registry);
    CHECK_MSG(scaled != plain, "a gravity scale of 2 moves the hash");
    rigid.gravityScale = 3.0f;
    CHECK_MSG(StateHash::Compute(registry) != scaled, "and a gravity scale of 3 is another state, not the same flag");
    rigid.gravityScale = 1.0f;
    CHECK_MSG(StateHash::Compute(registry) == plain, "set back to 1, the hash is the old number");

    rigid.maxLinearSpeed = 20.0f;
    const uint64_t limited = StateHash::Compute(registry);
    CHECK_MSG(limited != plain, "a speed limit moves the hash");
    rigid.maxLinearSpeed = 0.0f;
    CHECK_MSG(StateHash::Compute(registry) == plain, "and set back to 0 restores it");

    rigid.maxFallSpeed = 12.0f;
    const uint64_t falling = StateHash::Compute(registry);
    CHECK_MSG(falling != plain && falling != limited, "a fall limit moves it too, to another number than the speed limit does");
    rigid.maxFallSpeed = 13.0f;
    CHECK_MSG(StateHash::Compute(registry) != falling, "a fall limit of 13 is another state than 12: the value is folded");
    rigid.maxFallSpeed = 0.0f;
    CHECK_MSG(StateHash::Compute(registry) == plain, "and set back to 0 restores it");
    rigid.maxLinearSpeed = 21.0f;
    CHECK_MSG(StateHash::Compute(registry) != limited, "a speed limit of 21 is another state than 20");
    rigid.maxLinearSpeed = 0.0f;

    // The three are three terms: the same number in another field is another state.
    rigid.maxLinearSpeed = 12.0f;
    CHECK_MSG(StateHash::Compute(registry) != falling, "12 as a speed limit is not 12 as a fall limit");
    rigid.maxLinearSpeed = 0.0f;

    // A pin, because "moves the hash" cannot see the framing: this world of one body, with all three set, hashes to this number on every machine. It holds the domain tag, the order of the
    // three and the width of each (a block that kept the numbers and lost its tag would still move the hash, and would not be this one). Made by this card, with GCC 13.3 and Clang 18.
    rigid.gravityScale = 2.5f;
    rigid.maxLinearSpeed = 7.0f;
    rigid.maxFallSpeed = 3.0f;
    const uint64_t pinned = StateHash::Compute(registry);
    std::printf("    the one-body world with all three limits set: %016llx\n", static_cast<unsigned long long>(pinned));
    CHECK_MSG(pinned == 0xe2f0307762ac5271ull, "the one-body world with a gravity scale of 2.5, a speed limit of 7 and a fall limit of 3 is the number this build recorded");
    rigid.gravityScale = 1.0f;
    rigid.maxLinearSpeed = 0.0f;
    rigid.maxFallSpeed = 0.0f;
    CHECK_MSG(StateHash::Compute(registry) == plain, "and unset again it is the plain world's");

    // Another body is not the one that was set (the seed carries the entity).
    const entt::entity other = registry.create();
    registry.emplace<TransformComponent>(other).position = glm::vec3(1.0f, 2.0f, 3.0f);
    registry.emplace<RigidBodyComponent>(other).velocity = glm::vec3(0.5f, 0.0f, 0.0f);
    const uint64_t two = StateHash::Compute(registry);
    registry.get<RigidBodyComponent>(other).gravityScale = 0.0f;
    CHECK_MSG(StateHash::Compute(registry) != two, "a hover on the second body moves the hash of the pair");
}

// S19, step 3: whether an entity is kept across a scene switch is state (a script's loadSceneMode reads it, and what the world holds afterwards depends on it), folded only while some entity has it.
static void testThePersistOnLoadTagIsInTheHashOnlyWhileItIsThere() {
    const auto build = [](entt::registry& registry) {
        const entt::entity a = registry.create();
        registry.emplace<TransformComponent>(a).position = glm::vec3(1.0f, 2.0f, 3.0f);
        const entt::entity b = registry.create();
        registry.emplace<TransformComponent>(b).position = glm::vec3(4.0f, 5.0f, 6.0f);
        return std::pair<entt::entity, entt::entity>(a, b);
    };
    entt::registry first;
    const auto [firstA, firstB] = build(first);
    entt::registry second;
    build(second);
    const uint64_t plain = StateHash::Compute(first);
    CHECK_MSG(plain == StateHash::Compute(second), "two worlds built alike hash alike (the control)");
    CHECK_MSG(!PersistOnLoad::Any(first), "no entity is kept: nothing is folded, and the hash is the one of a build that never heard of the tag");

    first.emplace<PersistOnLoadComponent>(firstB);
    CHECK_MSG(PersistOnLoad::Any(first), "one entity is kept");
    const uint64_t kept = StateHash::Compute(first);
    CHECK_MSG(kept != plain, "one entity kept moves the hash: the next switch destroys other things");
    // A pin, because "moves the hash" cannot see the framing: this world of two entities with the second kept hashes to this number on every machine. It holds the domain word and the one byte
    // (a fold that kept the byte and lost the word would still move the hash and would not be this one). Recorded by this card (S19 step 3) from the build that added the tag, GCC 13.3; the Clang 18 tree agreed when it was run at the end of the item.
    std::printf("    the two-entity world with the second kept: %016llx\n", static_cast<unsigned long long>(kept));
    CHECK_MSG(kept == 0x2c3582c9481b1a72ull, "the two-entity world with the second kept is the number this build recorded");

    entt::registry other;
    const auto [otherA, otherB] = build(other);
    (void)otherB;
    other.emplace<PersistOnLoadComponent>(otherA);
    CHECK_MSG(StateHash::Compute(other) != kept, "the tag on the first entity is another world than the tag on the second");
    entt::registry third;
    const auto [thirdA, thirdB] = build(third);
    (void)thirdA;
    third.emplace<PersistOnLoadComponent>(thirdB);
    CHECK_MSG(StateHash::Compute(third) == kept, "two runs that kept the same entity agree");

    first.remove<PersistOnLoadComponent>(firstB);
    CHECK_MSG(StateHash::Compute(first) == plain, "and un-kept it is the hash it was: nothing of the tag remains");
    (void)firstA;
}

// S19, step 4: the globals (core/GlobalState.hpp) are state a tick reads, so they are folded, and only while there are any.
static void testTheGlobalsAreInTheHashOnlyWhileThereAreAnyAndEveryPartOfAnEntryIsFolded() {
    const uint64_t none = hashOfASmallWorld([](entt::registry&) {});
    CHECK_MSG(hashOfASmallWorld([](entt::registry& r) { GlobalState::Of(r); }) == none, "a store that was made and holds nothing folds nothing: the hash of a build that never heard of it");
    CHECK_MSG(hashOfASmallWorld([](entt::registry& r) { GlobalState::Of(r).SetFloat("a", 1.0f); GlobalState::Of(r).Clear(); }) == none, "and one that was cleared is the hash it was");

    const uint64_t score = hashOfASmallWorld([](entt::registry& r) { GlobalState::Of(r).SetFloat("score", 1.0f); });
    CHECK_MSG(score != none, "a number moves the hash: the next level reads it");
    CHECK_MSG(hashOfASmallWorld([](entt::registry& r) { GlobalState::Of(r).SetFloat("score", 2.0f); }) != score, "the value is folded");
    CHECK_MSG(hashOfASmallWorld([](entt::registry& r) { GlobalState::Of(r).SetFloat("scorf", 1.0f); }) != score, "and so is the name");
    CHECK_MSG(hashOfASmallWorld([](entt::registry& r) { GlobalState::Of(r).SetFloat("score", 1.0f); }) == score, "two runs that set the same number agree");

    const uint64_t slot = hashOfASmallWorld([](entt::registry& r) { GlobalState::Of(r).SetString("slot", "B"); });
    CHECK_MSG(slot != none && slot != score, "a string moves it, as another state than a number");
    CHECK_MSG(hashOfASmallWorld([](entt::registry& r) { GlobalState::Of(r).SetString("slot", "C"); }) != slot, "its value is folded");
    CHECK_MSG(hashOfASmallWorld([](entt::registry& r) { GlobalState::Of(r).SetString("slat", "B"); }) != slot, "and its name");
    CHECK_MSG(hashOfASmallWorld([](entt::registry& r) { GlobalState::Of(r).SetString("score", "1"); }) != score, "a string called score is not the number called score");
    CHECK_MSG(hashOfASmallWorld([](entt::registry& r) { GlobalState::Of(r).SetString("slot", ""); }) != none, "an empty string is still an entry");

    const uint64_t both = hashOfASmallWorld([](entt::registry& r) { GlobalState::Of(r).SetFloat("score", 1.0f); GlobalState::Of(r).SetString("slot", "B"); });
    CHECK_MSG(both != score && both != slot, "both are another state than either");
    CHECK_MSG(hashOfASmallWorld([](entt::registry& r) { GlobalState::Of(r).SetString("slot", "B"); GlobalState::Of(r).SetFloat("score", 1.0f); }) == both, "the order they were set in is not state");
    CHECK_MSG(hashOfASmallWorld([](entt::registry& r) {
        GlobalState::Of(r).SetFloat("a", 1.0f);
        GlobalState::Of(r).SetFloat("b", 2.0f);
    }) == hashOfASmallWorld([](entt::registry& r) {
        GlobalState::Of(r).SetFloat("b", 2.0f);
        GlobalState::Of(r).SetFloat("a", 1.0f);
    }), "nor is it for two numbers");
    CHECK_MSG(hashOfASmallWorld([](entt::registry& r) {
        GlobalState::Of(r).SetFloat("a", 1.0f);
        GlobalState::Of(r).SetFloat("b", 2.0f);
    }) != hashOfASmallWorld([](entt::registry& r) {
        GlobalState::Of(r).SetFloat("a", 2.0f);
        GlobalState::Of(r).SetFloat("b", 1.0f);
    }), "but which name holds which value is");

    // THE FOLD ORDER (the contract the random service's comment states): the stream, the audio ledger, THIS, then the game's contributors. Pinned as one world with all of
    // them, so two of the terms trading places moves it. (Recorded by this card from the build that added the term, GCC 13.3, x64 Linux.)
    const auto build = [](entt::registry& r) {
        RandomService::Get(r).Stream("loot").NextU64();
        GlobalState::Of(r).SetFloat("score", 40.0f);
        GlobalState::Of(r).SetString("slot", "B");
    };
    const uint64_t streamOnly = hashOfASmallWorld([](entt::registry& r) { RandomService::Get(r).Stream("loot").NextU64(); });
    const uint64_t streamAndGlobals = hashOfASmallWorld(build);
    CHECK_MSG(streamAndGlobals != streamOnly && streamAndGlobals != hashOfASmallWorld([](entt::registry& r) { GlobalState::Of(r).SetFloat("score", 40.0f); GlobalState::Of(r).SetString("slot", "B"); }),
              "each of the two terms is in the hash of the two together");
    StateHash::ClearContributors();
    StateHash::RegisterContributor("S19Probe", [](const entt::registry&, StateHash::Mixer& out) { out.U64(5); });
    const uint64_t withContributor = hashOfASmallWorld(build);
    StateHash::ClearContributors();
    CHECK_MSG(withContributor != streamAndGlobals, "a contributor registered beside them still moves the hash");
    std::printf("    a stream and two globals: %016llx, and with a contributor: %016llx\n", static_cast<unsigned long long>(streamAndGlobals), static_cast<unsigned long long>(withContributor));
    constexpr uint64_t kStreamAndGlobals = 0xe9a13044f460066full;
    constexpr uint64_t kStreamGlobalsAndContributor = 0xfba606c6024f7e4full;
    CHECK_MSG(streamAndGlobals == kStreamAndGlobals, "a world with a stream and two globals hashes to the number this build recorded");
    CHECK_MSG(withContributor == kStreamGlobalsAndContributor, "and with a contributor it hashes to the number this build recorded");

    // THREE NUMBERS AND TWO STRINGS, pinned (the mutation pass of S19 asked for it): the fold ADDS the entries, and with one entry of a kind a sum and an exclusive or are the same
    // number, so the pin above could not tell them apart; with several they are not. Recorded by this card from the build that added it, GCC 13.3, x64 Linux.
    const uint64_t several = hashOfASmallWorld([](entt::registry& r) {
        GlobalState::Of(r).SetFloat("score", 40.0f);
        GlobalState::Of(r).SetFloat("lives", 3.0f);
        GlobalState::Of(r).SetFloat("door", 7.0f);
        GlobalState::Of(r).SetString("slot", "B");
        GlobalState::Of(r).SetString("last", "level1");
    });
    std::printf("    three numbers and two strings: %016llx\n", static_cast<unsigned long long>(several));
    constexpr uint64_t kSeveralGlobals = 0x00ab9b2bc58bf438ull;
    CHECK_MSG(several == kSeveralGlobals, "three numbers and two strings hash to the number this build recorded");
}

namespace {

// ---- S25, step 1: the procedural terrain is simulation state ----------------------------------------------------------------
//
// The collider's heights used to be `(std::sin(x * 0.2f) + std::cos(z * 0.2f)) * scale`: libm's last bit, on the one path the rule
// says belongs to DetMath. No test held a terrain, so the replay claim had nothing to say about it. These do, with the grid
// that has half-integer coordinates (65 x 65), where glibc 2.39's sinf and cosf differ from DetMath's at the columns and rows
// x, z = +-14.5, so a body that lands there lands on a height of the other platform's last bit if the sine is the platform's.
//
// The constants are what DetMath's expression gives (tools/terrain_ref.py transcribes it in Python and test_heightfield pins the
// heights themselves), recorded on GCC 13.3 and held by Clang 18.1.3.

constexpr int kTerrainTicks = 600;
constexpr int kTerrainEvery = 60;

entt::entity addTerrainField(entt::registry& registry, const glm::vec3& position) {
    const auto terrain = registry.create();
    registry.emplace<TransformComponent>(terrain, position);
    auto& field = registry.emplace<HeightfieldColliderComponent>(terrain);
    field.width = 65;
    field.depth = 65;
    field.heightScale = 0.6f;
    field.thickness = 4.0f;
    return terrain;
}

entt::entity addTerrainBody(entt::registry& registry, const glm::vec3& position) {
    const auto body = registry.create();
    registry.emplace<TransformComponent>(body, position);
    registry.emplace<RigidBodyComponent>(body);
    return body;
}

// A sphere, a box and a capsule dropped over the columns and rows where the libm sine and cosine disagree with DetMath's.
void buildTerrainBodies(entt::registry& registry, const glm::vec3& at) {
    const auto sphere = addTerrainBody(registry, at + glm::vec3(14.5f, 4.0f, 0.5f));
    registry.emplace<SphereColliderComponent>(sphere).radius = 0.5f;
    registry.get<RigidBodyComponent>(sphere).restitution = 0.35f;

    const auto box = addTerrainBody(registry, at + glm::vec3(-14.5f, 5.0f, -7.5f));
    registry.emplace<BoxColliderComponent>(box);

    const auto capsule = addTerrainBody(registry, at + glm::vec3(3.5f, 6.0f, 14.5f));
    registry.emplace<CapsuleColliderComponent>(capsule);

    const auto rolling = addTerrainBody(registry, at + glm::vec3(-8.5f, 4.5f, -14.5f));
    registry.emplace<SphereColliderComponent>(rolling).radius = 0.75f;
    registry.get<RigidBodyComponent>(rolling).velocity = glm::vec3(0.0f, 0.0f, 1.5f);
}

// Rays straight down onto vertices of the grid, where the hit is the vertex's own height. Over the bare terrain: a body that has come to
// rest on one of these vertices would be the nearest hit. What the bits pin is the ray march over a heightfield (no terrain test held
// one before), NOT the height's last place: a ray's point is origin + direction * t with t about ten units long, whose own rounding is
// two orders of magnitude coarser than the one-bit difference between the two sines (the pinned trails and test_heightfield's table
// are what see that).
std::vector<uint32_t> terrainRayBits(const glm::vec3& terrainAt) {
    entt::registry registry;
    addTerrainField(registry, terrainAt);
    auto& clock = registry.ctx().emplace<SimulationClock>();
    clock.fixedDelta = 1.0f / 60.0f;
    ++clock.tick;
    PhysicsSystem::Update(registry, clock.fixedDelta);

    std::vector<uint32_t> bits;
    // Six of the 26 vertices of this grid whose height differs between glibc 2.39's sine and cosine and DetMath's.
    const glm::vec2 columns[] = {{-14.5f, -7.5f}, {14.5f, -7.5f}, {14.5f, 21.5f}, {-14.5f, 18.5f}, {14.5f, -9.5f}, {-14.5f, -25.5f}};
    for (const glm::vec2& column : columns) {
        const auto hit = PhysicsSystem::Raycast(registry, terrainAt + glm::vec3(column.x, 10.0f, column.y), glm::vec3(0.0f, -1.0f, 0.0f), 50.0f);
        CHECK_MSG(hit.hit, "a ray over the grid hits it");
        // On the surface, to the precision of a ray's own arithmetic.
        CHECK_MSG(std::fabs(hit.point.y - (terrainAt.y + TerrainGenerator::SampleHeight(column.x, column.y, 0.6f))) < 1e-5f,
                  "the ray meets the vertex's own height");
        uint32_t value = 0;
        std::memcpy(&value, &hit.point.y, sizeof value);
        bits.push_back(value);
    }
    return bits;
}

std::vector<uint64_t> runATerrainWorld(const glm::vec3& terrainAt) {
    entt::registry registry;
    addTerrainField(registry, terrainAt);
    buildTerrainBodies(registry, terrainAt);
    auto& clock = registry.ctx().emplace<SimulationClock>();
    clock.fixedDelta = 1.0f / 60.0f;

    std::vector<uint64_t> hashes;
    for (int tick = 1; tick <= kTerrainTicks; ++tick) {
        ++clock.tick;
        PhysicsSystem::Update(registry, clock.fixedDelta);
        if (tick % kTerrainEvery == 0) hashes.push_back(StateHash::Compute(registry));
    }
    return hashes;
}

} // namespace

static void testTerrainBodiesAreReproducibleAndPinned() {
    // What DetMath gives. With libm's sine and cosine on glibc 2.39 every one of these ten differed (the first was 18426524271564756142): the commit of S25 step 1 keeps both lists.
    constexpr uint64_t kTerrainTrail[10] = {7101345926145991440ull,
        8826392294627434746ull,
        7858708586693297667ull,
        10662986283797428630ull,
        5594417512243628699ull,
        5907698774033908507ull,
        7272264461489215536ull,
        14558330724597084954ull,
        4226788897917787609ull,
        14376397897773844184ull};
    const std::vector<uint64_t> trail = runATerrainWorld(glm::vec3(0.0f));
    CHECK_EQ(static_cast<int>(trail.size()), 10);
    if (trail.size() != 10) return;
    for (size_t i = 0; i < 10; ++i) {
        CHECK_MSG(trail[i] == kTerrainTrail[i], "after " + std::to_string((i + 1) * kTerrainEvery) + " ticks the terrain world hashed to " +
                                                    std::to_string(trail[i]) + " and this build expects " + std::to_string(kTerrainTrail[i]));
    }
    CHECK_MSG(trail[0] != trail[9], "the bodies move on the terrain from the first checkpoint to the last");
    CHECK_MSG(runATerrainWorld(glm::vec3(0.0f)) == trail, "a second run in the same process agrees at every checkpoint");
}

static void testABodyOverAMovedTerrainIsReproducibleAndItsRaysAreExact() {
    // The same bodies over a terrain that is moved off the origin (its vertices are then at the half-integers plus the offset), and rays onto the grid's vertices.
    constexpr uint64_t kMovedTrail[10] = {15414599851172616321ull,
        9107466022679065186ull,
        16650566192053537929ull,
        15746162237716952714ull,
        4898676545766887841ull,
        10333374656693447586ull,
        7657333347177149129ull,
        17345984389464286291ull,
        22383242908354618ull,
        8709631426678592849ull};
    constexpr uint32_t kRayBits[6] = {3213685016u, 3209716432u, 3213649968u, 3218309672u, 3213259856u, 3211440384u};
    const std::vector<uint32_t> rays = terrainRayBits(glm::vec3(2.0f, -1.0f, 3.0f));
    const std::vector<uint64_t> trail = runATerrainWorld(glm::vec3(2.0f, -1.0f, 3.0f));
    CHECK_EQ(static_cast<int>(trail.size()), 10);
    CHECK_EQ(static_cast<int>(rays.size()), 6);
    if (trail.size() != 10 || rays.size() != 6) return;
    for (size_t i = 0; i < 10; ++i) {
        CHECK_MSG(trail[i] == kMovedTrail[i], "after " + std::to_string((i + 1) * kTerrainEvery) + " ticks the moved terrain world hashed to " +
                                                  std::to_string(trail[i]) + " and this build expects " + std::to_string(kMovedTrail[i]));
    }
    for (size_t i = 0; i < 6; ++i) {
        CHECK_MSG(rays[i] == kRayBits[i], "ray " + std::to_string(i) + " hit the grid at a height whose bits are " + std::to_string(rays[i]) +
                                              " and this build expects " + std::to_string(kRayBits[i]));
    }
    CHECK_MSG(runATerrainWorld(glm::vec3(2.0f, -1.0f, 3.0f)) == trail && terrainRayBits(glm::vec3(2.0f, -1.0f, 3.0f)) == rays,
              "a second run agrees, trail and rays");
}

static void testInterpolationRuleIsPinnedBeforeActivation() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = glm::vec3(0.0f);
    registry.emplace<InterpolatedTransformComponent>(entity);

    tickOnce(registry, glm::vec3(0.0f));
    tickOnce(registry, glm::vec3(10.0f, 0.0f, 0.0f));
    CHECK(registry.get<InterpolatedTransformComponent>(entity).captured);

    // Outside a tick: moved to 50 after the last tick and drawn there. The next BeginTick puts 10 back.
    registry.get<TransformComponent>(entity).position = glm::vec3(50.0f, 0.0f, 0.0f);
    InterpolationSystem::BeginTick(registry);
    CHECK_NEAR(registry.get<TransformComponent>(entity).position.x, 10.0f);
    InterpolationSystem::EndTick(registry);
    CHECK_NEAR(registry.get<InterpolatedTransformComponent>(entity).currentPosition.x, 10.0f);

    // Inside a tick: a write between BeginTick and EndTick is the simulation's and becomes current.
    InterpolationSystem::BeginTick(registry);
    registry.get<TransformComponent>(entity).position = glm::vec3(30.0f, 0.0f, 0.0f);
    InterpolationSystem::EndTick(registry);
    CHECK_NEAR(registry.get<InterpolatedTransformComponent>(entity).currentPosition.x, 30.0f);
    InterpolationSystem::BeginTick(registry);
    CHECK_NEAR(registry.get<TransformComponent>(entity).position.x, 30.0f);
}

// --- a navigation grid in the oracle, and the paths it makes (S24) ------------------------------------------------------------------
//
// A game owns its NavGrid, like PretendMatch above, and a wall written on a different tick in a replay moves no component
// and no body until a unit meets it. NavSystem::RegisterContributor puts the grid's hash in the oracle; the cases here show
// what it buys (the first divergence is the tick the grid changed, where the registry alone sees nothing, or sees it late)
// and that the engine's own search is a pure function of the grid, pinned to a hash that every compiler and every machine
// reproduces.

namespace {

constexpr uint32_t kNavLevelWidth = 24;
constexpr uint32_t kNavLevelHeight = 16;
constexpr uint64_t kNavWallTick = 40;
constexpr size_t kNavTicks = 120;
constexpr float kNavSpeed = 0.3f;

// A level with a long wall and one way round it, and a patch of mud the route avoids.
NavGrid navLevel() {
    NavGrid grid;
    grid.Resize(kNavLevelWidth, kNavLevelHeight);
    for (uint32_t y = 0; y < 12; ++y) grid.SetCost(12, y, NavGrid::kBlocked);
    for (uint32_t y = 5; y < 8; ++y) {
        for (uint32_t x = 6; x < 9; ++x) grid.SetCost(x, y, 3);
    }
    return grid;
}

// A unit that walks its smoothed route at a fixed speed, re-planning when the game writes to the grid. Arithmetic is
// additions, multiplications, a division and a square root, all correctly rounded, so the same run is the same bits.
struct NavRun {
    entt::registry registry;
    NavGrid grid{navLevel()};
    NavBounds bounds;
    entt::entity unit{entt::null};
    NavGrid::Cell goal{21, 3};
    std::vector<glm::vec3> route;
    size_t next{0};

    NavRun() {
        unit = registry.create();
        registry.emplace<TransformComponent>(unit, bounds.CellCenter(2, 2));
        NavSystem::Publish(registry, "Nav", &grid);
        replan();
    }

    void replan() {
        uint32_t x = 0, y = 0;
        const glm::vec3 here = registry.get<TransformComponent>(unit).position;
        if (!bounds.CellAt(here, grid.Width(), grid.Height(), x, y)) { route.clear(); return; }
        const NavGrid::Path path = grid.FindPath(NavGrid::Cell{ x, y }, goal);
        route = bounds.CellCenters(grid.Smooth(path.cells));
        next = route.empty() ? 0 : 1;
    }

    // One tick. `write` is what the game does to the grid on tick kNavWallTick: a wall, or a cost, at a cell.
    void tick(uint64_t number, const NavGrid::Cell& cell, NavGrid::Cost cost, uint64_t writeTick = kNavWallTick) {
        if (number == writeTick) {
            grid.SetCost(cell.x, cell.y, cost);
            replan();
        }
        if (next >= route.size()) return;
        glm::vec3& position = registry.get<TransformComponent>(unit).position;
        const float dx = route[next].x - position.x;
        const float dz = route[next].z - position.z;
        const float length = std::sqrt(dx * dx + dz * dz);
        if (length <= kNavSpeed) {
            position = route[next];
            ++next;
        } else {
            position.x += dx / length * kNavSpeed;
            position.z += dz / length * kNavSpeed;
        }
    }
};

// The state hash after each of the run's ticks.
std::vector<uint64_t> navHashes(const NavGrid::Cell& cell, NavGrid::Cost cost, uint64_t writeTick = kNavWallTick, glm::vec3* endedAt = nullptr) {
    NavRun run;
    std::vector<uint64_t> hashes;
    for (uint64_t tick = 0; tick < kNavTicks; ++tick) {
        run.tick(tick, cell, cost, writeTick);
        hashes.push_back(StateHash::Compute(run.registry));
    }
    if (endedAt) *endedAt = run.registry.get<TransformComponent>(run.unit).position;
    return hashes;
}

// The first tick two runs' hashes differ at, or the run length when they never do.
size_t firstDifference(const std::vector<uint64_t>& a, const std::vector<uint64_t>& b) {
    size_t at = 0;
    while (at < a.size() && at < b.size() && a[at] == b[at]) ++at;
    return at;
}

} // namespace

static void testAGridPublishedToTheOracleDivergesAtTheTickItChanges() {
    StateHash::ClearContributors();
    const NavGrid::Cell farA{ 1, 14 };
    const NavGrid::Cell farB{ 2, 14 };
    constexpr NavGrid::Cost wall = NavGrid::kBlocked;

    // THE BLIND RUN. Without the grid in the oracle two runs that put their wall in different corners of the level, far from
    // the route, hash the same on every tick of the run and end in the same place: a replay of one against the other
    // reproduces, and the maps are not the same map.
    glm::vec3 endA, endB;
    const std::vector<uint64_t> blindA = navHashes(farA, wall, kNavWallTick, &endA);
    const std::vector<uint64_t> blindB = navHashes(farB, wall, kNavWallTick, &endB);
    CHECK_MSG(blindA == blindB, "the registry alone cannot tell two different maps apart");
    CHECK_MSG(endA == endB && endA != glm::vec3(0.0f), "and the unit walked the same walk to the same place, which is why");
    CHECK_MSG(blindA.front() != blindA.back(), "(and the run is not static: the hashes move as the unit walks)");

    // THE SEEING RUN. Registered, the same two runs part on the tick the grid was written and on no tick before it.
    CHECK(NavSystem::RegisterContributor("Nav"));
    const std::vector<uint64_t> a = navHashes(farA, wall);
    const std::vector<uint64_t> b = navHashes(farB, wall);
    CHECK_EQ(firstDifference(a, b), size_t{ kNavWallTick });
    CHECK_MSG(navHashes(farA, wall) == a, "a run is the same run twice");

    // A cost where the other run has a wall; the same cell, a different thing written; the same wall a tick late.
    CHECK_EQ(firstDifference(a, navHashes(farA, 7)), size_t{ kNavWallTick });
    CHECK_EQ(firstDifference(a, navHashes(farA, wall, kNavWallTick + 1)), size_t{ kNavWallTick });
    CHECK_MSG(firstDifference(a, navHashes(farA, wall)) == kNavTicks, "and the same write on the same tick is no difference at all");

    // A wall ON the route: seen by the grid on the tick it is written, by the registry only when the unit walks differently.
    const NavGrid::Cell onTheWay{ 19, 6 };   // on the last diagonal leg of the planned route, past the gap in the wall
    const std::vector<uint64_t> blocked = navHashes(onTheWay, wall);
    CHECK_EQ(firstDifference(a, blocked), size_t{ kNavWallTick });
    StateHash::ClearContributors();
    const std::vector<uint64_t> blindOne = navHashes(farA, wall);
    const std::vector<uint64_t> blindBlocked = navHashes(onTheWay, wall);
    const size_t seenByTheRegistry = firstDifference(blindOne, blindBlocked);
    CHECK_MSG(seenByTheRegistry > kNavWallTick && seenByTheRegistry < kNavTicks,
              "the registry alone sees a wall on the route only when the unit comes to walk it differently, which is later than the tick "
              "it is written and before the run ends: tick " + std::to_string(seenByTheRegistry));
    std::printf("  [S24] a wall on the route: the registry alone first differs at tick %zu, the grid in the oracle at tick %zu\n",
                firstDifference(blindOne, blindBlocked), firstDifference(a, blocked));
}

static void testAPublishedGridIsFoldedByNameAndByNothingElse() {
    StateHash::ClearContributors();
    entt::registry nothing;
    const uint64_t bare = StateHash::Compute(nothing);

    CHECK(NavSystem::RegisterContributor("Nav"));
    CHECK_MSG(!NavSystem::RegisterContributor("Nav"), "a name is claimed once");
    CHECK_EQ(StateHash::ContributorCount(), size_t{ 1 });
    CHECK_MSG(NavSystem::Published(nothing, "Nav") == nullptr, "nothing is published until it is");
    const uint64_t registered = StateHash::Compute(nothing);
    CHECK_MSG(registered != bare, "registering changes every hash from then on, as any contributor does");

    NavGrid grid = navLevel();
    NavSystem::Publish(nothing, "Nav", &grid);
    CHECK_MSG(NavSystem::Published(nothing, "Nav") == &grid, "published under its name");
    const uint64_t withGrid = StateHash::Compute(nothing);
    CHECK_MSG(withGrid != registered, "a published grid is part of the state");

    NavSystem::Publish(nothing, "Elsewhere", &grid);
    CHECK_MSG(StateHash::Compute(nothing) == withGrid, "a grid under another name is not the one the contributor reads");

    grid.SetCost(3, 3, NavGrid::kBlocked);
    CHECK_MSG(StateHash::Compute(nothing) != withGrid, "a wall in it moves the hash");
    grid.SetCost(3, 3, NavGrid::kNormal);
    CHECK_MSG(StateHash::Compute(nothing) == withGrid, "and putting it back restores it: a function of the grid, not of its history");
    grid.SetCost(3, 3, 4);
    CHECK_MSG(StateHash::Compute(nothing) != withGrid, "a cost moves it as well");
    grid.SetCost(3, 3, NavGrid::kNormal);

    grid.Build({ NavGrid::Cell{ 21, 3 } });
    const uint64_t built = StateHash::Compute(nothing);
    CHECK_MSG(built != withGrid, "so does a goal being set");
    grid.SetCost(5, 14, NavGrid::kBlocked);
    CHECK_MSG(StateHash::Compute(nothing) != built, "and a wall written after the field was built, which makes the field stale");

    NavSystem::Publish(nothing, "Nav", nullptr);
    CHECK_MSG(NavSystem::Published(nothing, "Nav") == nullptr && StateHash::Compute(nothing) == registered,
              "withdrawn, it folds nothing and the hash is the registered one");

    // Two registries holding two grids that are equal agree; the grid's address is not state.
    NavGrid twin = navLevel();
    entt::registry other;
    NavGrid copy = navLevel();
    entt::registry first;
    NavSystem::Publish(first, "Nav", &twin);
    NavSystem::Publish(other, "Nav", &copy);
    CHECK_MSG(StateHash::Compute(first) == StateHash::Compute(other), "equal grids at different addresses are one state");

    // Two names are two pieces of state: a ground grid and an air grid, each read by its own contributor, never by the other's.
    CHECK(NavSystem::RegisterContributor("Air"));
    CHECK_EQ(StateHash::ContributorCount(), size_t{ 2 });
    NavGrid ground = navLevel();
    NavGrid air = navLevel();
    air.SetCost(2, 2, 7);
    entt::registry both;
    NavSystem::Publish(both, "Nav", &ground);
    NavSystem::Publish(both, "Air", &air);
    const uint64_t pair = StateHash::Compute(both);
    ground.SetCost(9, 9, NavGrid::kBlocked);
    const uint64_t groundMoved = StateHash::Compute(both);
    CHECK_MSG(groundMoved != pair, "a wall in the grid published as Nav moves the hash");
    ground.SetCost(9, 9, NavGrid::kNormal);
    air.SetCost(9, 9, NavGrid::kBlocked);
    const uint64_t airMoved = StateHash::Compute(both);
    CHECK_MSG(airMoved != pair && airMoved != groundMoved, "and so does one in the grid published as Air, to another number: each contributor reads its own name");
    air.SetCost(9, 9, NavGrid::kNormal);
    NavSystem::Publish(both, "Nav", &air);
    NavSystem::Publish(both, "Air", &ground);
    CHECK_MSG(StateHash::Compute(both) != pair, "the same two grids under swapped names are another state: the name seeds what is folded");

    StateHash::ClearContributors();
}

namespace {

// The paths the pinned hashes are read from: six seeded grids of different shapes and forty pairs of open cells on each.
struct PinSpec { uint64_t seed; uint32_t width, height, wall, mud, mudMax; };
constexpr PinSpec kPinSpecs[] = { { 21, 16, 12, 22, 18, 9 }, { 22, 24, 24, 28, 10, 5 }, { 23, 30, 20, 15, 30, 9 },
                                  { 24, 17, 31, 35, 12, 4 }, { 25, 40, 25, 25, 20, 7 }, { 26, 9, 9, 10, 10, 3 } };

struct PinnedPaths {
    uint64_t cells{0};        // found, cost, the cells, the counts, then the smoothed cells: integers only
    uint64_t waypoints{0};    // the bits of every world waypoint of every smoothed path, off an origin and a cell size that are exact in binary
    uint64_t inexact{0};      // the same, off an origin and a cell size that are NOT: where a fused multiply-add rounds differently
    size_t paths{0};
    size_t found{0};
    size_t smoothed{0};       // paths the smoothing shortened
    size_t cellsFolded{0};
};

PinnedPaths pinnedPaths() {
    PinnedPaths out;
    navfix::Fnv integers;
    navfix::Fnv floats;
    navfix::Fnv inexact;

    // TWO PLACEMENTS OF THE SAME GRID, because the first one cannot see what the second is for. -3.5, 0.25, 12.25 and 0.75 are
    // all exact in binary, so every product and every sum of CellCenter is exact too and a compiler that fuses the multiply and
    // the add (contracts, with -ffp-contract=fast or on a target whose default it is) leaves the same bits: that hash holds the
    // arithmetic of the rule and the layout of the three components, and nothing about rounding. The second origin and cell
    // size (-3.3, 0.7, 12.1 and 0.1) are not exact, so a product is rounded before it is added, and a fused one is not: g++
    // -O3 -march=haswell -ffp-contract=fast measured a different hash (7e8a9efa5b907cd1, where this one is 2c298dbb6ba3e4a8
    // on every build that does not contract). SupersonicCore is built with -ffp-contract=off so that it never does; this is the
    // pin that says so if a build ever stops.
    NavBounds bounds;
    bounds.origin = glm::vec3(-3.5f, 0.25f, 12.25f);
    bounds.cellSize = 0.75f;
    NavBounds rounded;
    rounded.origin = glm::vec3(-3.3f, 0.7f, 12.1f);
    rounded.cellSize = 0.1f;
    const auto foldPlaces = [](navfix::Fnv& into, const std::vector<glm::vec3>& places) {
        for (const glm::vec3& place : places) {
            for (const float component : { place.x, place.y, place.z }) {
                uint32_t bits = 0;
                std::memcpy(&bits, &component, sizeof(bits));
                into.u32(bits);
            }
        }
    };

    for (const PinSpec& spec : kPinSpecs) {
        const NavGrid grid = navfix::RandomGrid(spec.width, spec.height, spec.seed, spec.wall, spec.mud, spec.mudMax);
        std::vector<NavGrid::Cell> open;
        for (const NavGrid::Cell& cell : navfix::AllCells(grid)) {
            if (!grid.Blocked(cell.x, cell.y)) open.push_back(cell);
        }
        navfix::SplitMix64 pick(spec.seed * 17);
        for (int i = 0; i < 40; ++i) {
            const NavGrid::Cell from = open[pick.below(static_cast<uint32_t>(open.size()))];
            const NavGrid::Cell to = open[pick.below(static_cast<uint32_t>(open.size()))];
            const NavGrid::Path path = grid.FindPath(from, to);
            const std::vector<NavGrid::Cell> kept = grid.Smooth(path.cells);

            ++out.paths;
            if (path.found) ++out.found;
            if (kept.size() < path.cells.size()) ++out.smoothed;
            out.cellsFolded += path.cells.size();

            integers.u32(path.found ? 1u : 0u);
            integers.u32(path.cost);
            integers.u32(static_cast<uint32_t>(path.cells.size()));
            for (const NavGrid::Cell& cell : path.cells) {
                integers.u32(cell.x);
                integers.u32(cell.y);
            }
            integers.u32(path.expanded);
            integers.u32(path.generated);
            integers.u32(static_cast<uint32_t>(kept.size()));
            for (const NavGrid::Cell& cell : kept) {
                integers.u32(cell.x);
                integers.u32(cell.y);
            }

            foldPlaces(floats, bounds.CellCenters(kept));
            foldPlaces(inexact, rounded.CellCenters(kept));
        }
    }
    out.cells = integers.hash;
    out.waypoints = floats.hash;
    out.inexact = inexact.hash;
    return out;
}

} // namespace

static void testThePathsOfSeededGridsHashToTheSameNumberOnEveryBuild() {
    // THE PINNED PATH HASHES. 240 searches over six seeded grids, folded as integers (the path, its cost, how many cells the search
    // expanded and generated, the smoothed cells) and, separately, as the bits of the world waypoints twice: off an origin and a
    // cell size that are exact in binary (which holds the rule and the layout, and is the same whatever a compiler does with a
    // multiply and an add) and off ones that are not (which holds the rounding: it moves when a build fuses them). The first two
    // were measured on GCC and on Clang and were the same number; the third, on GCC and on Clang with contraction off. An independent
    // reference in Python (docs/planning/2026-12-21-s24-mutants/tools/nav_reference.py, `hashes`) computes all three from the
    // rules alone, rounding each float operation itself. A hash that moves is a finding: a search that changed its tie-break, a
    // corner rule that changed, a rounding in the smoothing, or a compiler that does float arithmetic another way. It is never a
    // value to re-pin.
    const PinnedPaths pinned = pinnedPaths();
    CHECK_EQ(pinned.paths, size_t{ 240 });
    CHECK_MSG(pinned.found > 150 && pinned.found < 240, "the sample has paths and has pairs with none: " + std::to_string(pinned.found) + " found");
    CHECK_MSG(pinned.smoothed > 100, "and smoothing had something to do: " + std::to_string(pinned.smoothed) + " shortened");

    char text[64];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(pinned.cells));
    CHECK_MSG(pinned.cells == 0xb5d74b8daa6d3242ull, std::string("the integer path hash is ") + text);
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(pinned.waypoints));
    CHECK_MSG(pinned.waypoints == 0x158cb161a9a4d2b1ull, std::string("the waypoint float hash is ") + text);
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(pinned.inexact));
    CHECK_MSG(pinned.inexact == 0x2c298dbb6ba3e4a8ull, std::string("the waypoint float hash off an origin and a cell size that are not exact is ") + text);
    std::printf("  [S24] pinned paths: %zu searches, %zu found, %zu shortened by smoothing, %zu cells folded\n", pinned.paths, pinned.found,
                pinned.smoothed, pinned.cellsFolded);
}

static void runTests() {
    testACameraMovedOnTheTickIsDrawnBetweenTicks();
    testACameraZoomIsDrawnBetweenTicksToo();
    testTheDrawnCameraNeverReachesTheTick();
    testACamerasFirstTickDoesNotSwingInFromNowhere();
    testASnapIsACutAndNotASlide();
    testACutReseedsRotationAndScaleToo();
    testASnapAsksAndWritesNothingTheSimulationCanSee();
    testASnapBetweenTicksCutsTheNextTicksMove();
    testSnapAllCutsEveryInterpolatedEntityAndCameraAndAddsNothing();
    testASnapOfSomethingThatCannotBeSnappedIsHarmless();
    testTeleportDistanceCutsAJumpAndNotAWalk();
    testTeleportDistanceOffNegativeAndNaNNeverCut();
    testACameraSnapAndTeleportDistanceCutLikeAnEntity();
    testARunWithSnapCallsHashesLikeTheRunWithoutThem();
    testTheOldPokesAndTheOldFieldsStillMeanWhatTheyMeant();
    testTheSwitchInterpolatesEveryDynamicBodyAndNothingElse();
    testTheSwitchOffTakesBackOnlyWhatItMadeAndLeavesTheAuthoritativeValue();
    testTheSwitchOffRestoresTheWholePoseNotTheMovementAlone();
    testAPoseSlidesFromWhereTheTickBeganAndEveryTickPutsItBack();
    testACameraSlidesFromWhereTheLastTickLeftItOnTheThirdTick();
    testABodyThatStopsBeingEligibleLosesItsAutomaticComponent();
    testTheSwitchIsOffWithNoSettingsAndChangesNothingTheSimulationHashes();
    testATickThatReadsABodysWorldMatrixReadsTheSameWithTheSwitchOnAtAnyAlpha();
    testABodyThatGainsAChildBetweenTicksIsPutBackOnTheWorldsMatrix();
    testAWriteToASwitchedBodyBetweenTicksIsKeptAndTheSlideStartsFromIt();
    testAWriteToAnAuthoredInterpolatedBodyIsStillPutBack();
    testAWriteToASwitchedBodyIsKeptByAFrameThatRunsNoTick();
    testAWriteIsToldFromThePictureByItsBitsNotItsValue();
    testAWriteBackToAnOlderDrawnPoseIsStillAWrite();
    testAWriteToOneNumberOfTheTransformAdoptsThatNumberOnly();
    testAReparentedBodysMatrixIsNotMadeIntoItsLocalOne();
    testAScrubbedBackSwitchedBodyResumesFromWhereTheScrubberLeftIt();
    testTakingTheComponentBackKeepsAWriteMadeSinceTheFrameWasDrawn();
    testACameraTurnsTheShortWayRound();
    testACameraWithoutTheComponentIsLeftAlone();
    testAFrameIsDrawnBetweenTheLastTwoTicks();
    testTheDrawnValueNeverReachesTheSimulation();
    testAnEntitysFirstTickDoesNotStreakInFromNowhere();
    testAnEntityWithoutTheComponentIsUntouched();
    testARotationTakesTheShortWayRound();
    testOneSecondIsTheSameNumberOfTicksAtAnyFrameRate();
    testAnInexactFrameRateCostsAtMostOneTick();
    testATickRateIsIndependentOfTheFrameRate();
    testTimeTheLoopCannotRunIsCountedRatherThanVanished();
    testTheOverstepFractionIsTheRemainder();
    testTheDefaultRateReproducesTheOldBehaviour();
    testTheSameSceneSteppedTwiceAgreesExactly();
    testTheCanonicalSceneHashesToTheSameNumberOnEveryBuild();
    testTheDefaultPathHashesAsItDidBeforeABodyCouldMoveAfterTheSolve();
    testTheGroundPlaneWorldHashesAsItDidWhenEveryBodyIsFlagged();
    testAFlaggedWorldIsAsReproducibleAsAnyOtherAndIsNotTheSameWorld();
    testAFlaggedBodyThatTouchesNothingLeavesTheRestOfTheWorldAlone();
    testABodyNothingTouchesIsMovedTheSameWhetherOrNotItMovesAfterTheSolve();
    testTheFlagInASceneFileReachesTheSimulationAndIsNotState();
    testTheHashMovesWhenTheSimulationDoes();
    testTheHashDoesNotDependOnEntityCreationOrder();
    testTheSameSceneHashesTheSameHoweverManyLoadsPrecededIt();
    testASceneLoadedTwiceThroughTheSerializerHashesTheSame();
    testAValueOnTheWrongEntityIsADifferentState();
    testAWorldRestoredFromItsOwnSnapshotHashesLikeTheLiveOne();
    testARegistryNeverInUseHashesAndRoundTripsExactlyAsItAlwaysDid();
    testTheAllocatorCounterIsPartOfTheHash();
    testTheExtendedCoverageSeedsIdBearingEntitiesByIdAndTheRestExactlyAsBefore();
    testAServiceWithNoStreamHashesAsNoServiceAtAll();
    testTheOrderStreamsWereCreatedInIsNotState();
    testTheRandomTermAndTheHoldTermFoldIndependently();
    testTheHoldTheEventsAndTheStreamsFoldInTheOrderTheHeaderStates();
    testThePhysicsFreeRandomSoakMatchesThePinnedConstants();
    testLoadingASceneStartsItsClockAtZero();
    testTheRunTickIsNotRestartedByALoadAndEveryKindOfLoadCarriesIt();
    testASceneWithNoAuthoredRateDoesNotInheritTheLastOnes();
    testAnEntityWithNoPlaceInTheWorldIsStillState();
    testWhereAScriptIsCountsAsState();
    testGroupsAreStateAndHowTheyAreSpelledIsNot();
    testTheWorldsGravityIsPartOfTheState();
    testExtendedCoverageIsOptInAndSeesWhatTheDefaultMisses();
    testTheOptInPhysicsSwitchesAreInTheHashOnlyWhenOn();
    testAGamesOwnStateIsInvisibleUntilItRegisters();
    testAnUnregisteredEngineHashesExactlyAsItAlwaysDid();
    testTheOrderContributorsRegisteredInCannotMatter();
    testAContributorNameIsClaimedOnce();
    testSleepStateIsPartOfTheState();
    testTheClockIsDerivedRatherThanAccumulated();
    testNonDefaultSolverSettingsAreInTheHashOnlyWhenSet();
    testIgnoredPairsAreInTheHashOnlyWhenPresent();
    testTheOptInBodyFieldsAreInTheHashOnlyWhenSet();
    testThePersistOnLoadTagIsInTheHashOnlyWhileItIsThere();
    testTheGlobalsAreInTheHashOnlyWhileThereAreAnyAndEveryPartOfAnEntryIsFolded();
    testInterpolationRuleIsPinnedBeforeActivation();
    testAGridPublishedToTheOracleDivergesAtTheTickItChanges();
    testAPublishedGridIsFoldedByNameAndByNothingElse();
    testThePathsOfSeededGridsHashToTheSameNumberOnEveryBuild();
    testTerrainBodiesAreReproducibleAndPinned();
    testABodyOverAMovedTerrainIsReproducibleAndItsRaysAreExact();
}

// S19, step 2: the run tick is carried across every kind of load and is in no hash (fourteen checks): 562; step 3: the tag a Switch keeps is hashed only while it is there (eight checks): 570; step 4: the globals are hashed only while there are any, every part of an entry is folded and the fold order is pinned (nineteen checks): 589; step 6: a world of several numbers and strings is pinned, since with one of a kind a sum and an exclusive or are the same number (one check): 590; S25 step 1: two terrain worlds (a pinned trail of ten checkpoints each, a second run, and six rays onto vertices with their pinned bits and their relation to the surface): 646.
// S24, step 5: a navigation grid in the oracle (the divergence at the tick a wall is written, the registry blind to it, a name and nothing else folding it) and the paths of 240 seeded searches
// pinned as two hashes: 621 (GCC 13.3, Release; nothing in the case depends on the machine, the count is the same in every build that runs them);
// the mutation pass added a second contributor, so that a name that was written into the code and not read from the call fails (five checks): 626;
// the review pass added the waypoint hash off an origin and a cell size that are not exact in binary, the one a fused multiply-add moves (one check): 627.
// Wave 5 integration: the two lanes' counts add (590 + 37 from S24 + 56 from S25 = 683, measured on the merged tree).
// Nothing in this suite depends on the machine.
TEST_MAIN("test_determinism", 683)

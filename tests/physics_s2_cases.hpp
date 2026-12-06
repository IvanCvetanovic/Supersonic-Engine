// S2's Phase A cases of test_physics, in a file of their own and included by it once, after the helpers it shares and before runTests (the S1 file's shape, and for the
// same reason: the file they extend is the one every card of the wave edits, and a header does not move the plan's suite counts).
//
// What they hold, in the order of the card's steps: the body's gravity scale, its two speed limits and the rest thresholds a stronger pull needs; the impulse API (linear,
// at a point, angular, radial) with the inertia held against the SOLVER's, not against a formula this file also wrote; MoveKinematic, to the bit and across substeps; the
// planar preset; and the list of partners the solver will not pair a body with. Each says which line of the old behaviour it would have caught.

#pragma once

#include "core/Activation.hpp"
#include "core/StateHash.hpp"

#include <chrono>

namespace s2 {

constexpr float kStep = 1.0f / 60.0f;

inline bool sameBits(const glm::vec3& a, const glm::vec3& b) { return std::memcmp(&a, &b, sizeof(glm::vec3)) == 0; }

// A static floor whose top face is y = 0.
inline entt::entity floorOf(entt::registry& registry) {
    const auto entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = glm::vec3(0.0f, -0.5f, 0.0f);
    transform.scale = glm::vec3(60.0f, 1.0f, 60.0f);
    registry.emplace<BoxColliderComponent>(entity);
    return entity;
}

inline void setGravity(entt::registry& registry, const glm::vec3& gravity) {
    PhysicsSettings settings;
    settings.gravity = gravity;
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
}

// A body of no collider at all, which the integrate loop still moves.
inline entt::entity freeBody(entt::registry& registry, const glm::vec3& position) {
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    registry.emplace<RigidBodyComponent>(entity);
    return entity;
}

// One game tick as the app runs it: the tick shared out among the solver's steps (SolverSettings::Substeps).
inline void tickOf(entt::registry& registry, float tick, std::vector<PhysicsSystem::Contact>* contacts = nullptr) {
    const SolverSettings::Substep plan = SolverSettings{}.Substeps(tick);
    for (int i = 0; i < plan.count; ++i) PhysicsSystem::Update(registry, plan.step, i == 0 ? contacts : nullptr);
}

// ---- Gravity scale -----------------------------------------------------------------------------------------------------------------------------------------------

inline float fallenIn(float scale, int steps) {
    entt::registry registry;
    const auto body = freeBody(registry, glm::vec3(0.0f, 100.0f, 0.0f));
    registry.get<RigidBodyComponent>(body).gravityScale = scale;
    for (int i = 0; i < steps; ++i) PhysicsSystem::Update(registry, kStep);
    return registry.get<TransformComponent>(body).position.y - 100.0f;
}

// A scale of 0.5 falls half as far in a second, 0 hovers, a negative rises, 3 falls three times as far: the scale multiplies the scene's gravity for ONE body. Before the field
// existed there was nothing to set, so this is a case of the field and of the one line the integrate loop reads it in.
inline void testGravityScaleScalesTheFall() {
    const float full = fallenIn(1.0f, 60);
    CHECK_MSG(full < -4.9f && full > -5.1f, "a second of fall at the scene's gravity is about 5 m (semi-implicit Euler at 60 Hz: 4.99)");
    CHECK_MSG(std::fabs(fallenIn(0.5f, 60) - 0.5f * full) < 1.0e-3f, "a scale of 0.5 falls half as far in a second");
    CHECK_MSG(std::fabs(fallenIn(3.0f, 60) - 3.0f * full) < 1.0e-2f, "a scale of 3 falls three times as far");
    CHECK_MSG(fallenIn(0.0f, 60) == 0.0f, "a scale of 0 hovers, to the bit");
    CHECK_MSG(std::fabs(fallenIn(-1.0f, 60) + full) < 1.0e-3f, "a negative scale rises as far as a scale of 1 falls");

    // The velocity after one step is the scale times what gravity adds, which is what the integrate line computes.
    entt::registry registry;
    const auto body = freeBody(registry, glm::vec3(0.0f));
    registry.get<RigidBodyComponent>(body).gravityScale = 3.0f;
    PhysicsSystem::Update(registry, kStep);
    CHECK_MSG(std::fabs(registry.get<RigidBodyComponent>(body).velocity.y - (-9.81f * kStep * 3.0f)) < 1.0e-5f, "one step at a scale of 3 adds three times g dt");

    // A scene with gravity of its own: the scale multiplies THAT, in whatever direction it points.
    entt::registry sideways;
    setGravity(sideways, glm::vec3(4.0f, 0.0f, 0.0f));
    const auto crate = freeBody(sideways, glm::vec3(0.0f));
    sideways.get<RigidBodyComponent>(crate).gravityScale = 0.25f;
    PhysicsSystem::Update(sideways, kStep);
    CHECK_MSG(std::fabs(sideways.get<RigidBodyComponent>(crate).velocity.x - 4.0f * kStep * 0.25f) < 1.0e-6f, "the scale applies to the scene's own gravity direction");

    // A scale that is not a number is the default: a NaN written by game code must not become the body's velocity.
    entt::registry broken;
    const auto bad = freeBody(broken, glm::vec3(0.0f));
    broken.get<RigidBodyComponent>(bad).gravityScale = std::numeric_limits<float>::quiet_NaN();
    PhysicsSystem::Update(broken, kStep);
    CHECK_MSG(std::fabs(broken.get<RigidBodyComponent>(bad).velocity.y - (-9.81f * kStep)) < 1.0e-6f, "a NaN scale falls as the scene's gravity does");
}

// With gravityScale 3 and the default restitution 0.3, a box lying on a floor presses into it by 3 g dt = 0.49 m/s a step, which is past the bounce threshold the solver has
// always had, 2 |g| dt = 0.327 m/s: restitution then applies on every step, the body hops in place at 0.3 x 0.49 = 0.147 m/s (above the 0.05 sleep speed) and never sleeps. The
// threshold is scaled by the larger gravityScale of the pair when it is above 1, and the ground plane's rest speed with it, and the body settles and sleeps. Dropped from 0.5 mm
// above its support so that nothing about it is an IMPACT: this is the body at rest.
inline void restAndSleep(bool groundPlane, float scale, float& maxUp, int& asleepAtStep, bool bodyFirst = false) {
    entt::registry registry;
    if (bodyFirst) {
        // The floor starts to the right of the body's left face, so the broad phase orders the pair body first: the threshold reads the scale from side a.
        const auto floor = registry.create();
        auto& placed = registry.emplace<TransformComponent>(floor);
        placed.position = glm::vec3(5.2f, -0.5f, 0.0f);
        placed.scale = glm::vec3(10.0f, 1.0f, 60.0f);
        registry.emplace<BoxColliderComponent>(floor);
    } else if (groundPlane) {
        PhysicsSettings settings;
        settings.hasGroundPlane = true;
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
    } else {
        floorOf(registry);
    }
    const auto box = registry.create();
    registry.emplace<TransformComponent>(box).position = glm::vec3(bodyFirst ? 0.5f : 0.0f, 0.5005f, 0.0f);
    registry.emplace<BoxColliderComponent>(box);
    auto& body = registry.emplace<RigidBodyComponent>(box);
    body.gravityScale = scale;
    body.restitution = 0.3f;
    maxUp = 0.0f;
    asleepAtStep = -1;
    for (int step = 0; step < 150; ++step) {
        PhysicsSystem::Update(registry, kStep);
        maxUp = std::max(maxUp, registry.get<RigidBodyComponent>(box).velocity.y);
        if (asleepAtStep < 0 && registry.get<RigidBodyComponent>(box).isSleeping) asleepAtStep = step;
    }
}

inline void testAGravityScaledBodyComesToRestAndSleeps() {
    for (const bool plane : {false, true}) {
        const std::string where = plane ? "on the world ground plane" : "on a floor";
        float maxUp = 0.0f;
        int asleepAt = -1;
        restAndSleep(plane, 3.0f, maxUp, asleepAt);
        CHECK_MSG(maxUp < 0.05f + 1.0e-4f, "gravityScale 3 " + where + ": no upward velocity above 0.05 m/s once it is at rest (it hopped at " + std::to_string(maxUp) + ")");
        CHECK_MSG(asleepAt >= 0 && asleepAt < 90, "gravityScale 3 " + where + ": asleep within 1.5 s (asleep at step " + std::to_string(asleepAt) + ")");
        restAndSleep(plane, 1.0f, maxUp, asleepAt);
        CHECK_MSG(maxUp < 0.05f + 1.0e-4f && asleepAt >= 0 && asleepAt < 90, "gravityScale 1 " + where + ": rests and sleeps as it always did");
        // The scale is real: it pulls the body three times as hard in the step before it rests.
        restAndSleep(plane, 6.0f, maxUp, asleepAt);
        CHECK_MSG(maxUp < 0.05f + 1.0e-4f && asleepAt >= 0 && asleepAt < 90, "gravityScale 6 " + where + ": still rests and sleeps (the threshold grows with the scale)");
    }
    // The same with the body first in the pair (the threshold takes the larger scale of the two sides, and the body is side a here).
    {
        float maxUp = 0.0f;
        int asleepAt = -1;
        restAndSleep(false, 3.0f, maxUp, asleepAt, true);
        CHECK_MSG(maxUp < 0.05f + 1.0e-4f && asleepAt >= 0 && asleepAt < 90, "gravityScale 3, the body first in the pair: rests and sleeps too (hop " + std::to_string(maxUp) + ", asleep at " + std::to_string(asleepAt) + ")");
    }
    // A negative or zero scale leaves the thresholds alone: a body that floats does not rest on anything.
    entt::registry registry;
    floorOf(registry);
    const auto box = registry.create();
    registry.emplace<TransformComponent>(box).position = glm::vec3(0.0f, 0.5005f, 0.0f);
    registry.emplace<BoxColliderComponent>(box);
    registry.emplace<RigidBodyComponent>(box).gravityScale = 0.0f;
    for (int step = 0; step < 30; ++step) PhysicsSystem::Update(registry, kStep);
    CHECK_MSG(registry.get<TransformComponent>(box).position.y > 0.5f, "gravityScale 0 hovers where it was put");
}

// ---- Speed limits ------------------------------------------------------------------------------------------------------------------------------------------------

// maxFallSpeed holds the component along gravity and leaves the sideways speed alone; maxLinearSpeed holds the length of the vector; both are off at 0; a rising body is not clamped
// by the fall limit; both run AFTER gravity in the step (a body that has just been given its pull is held at the limit, not one step above it).
inline void testMaxLinearSpeedAndMaxFallSpeedClampAfterGravity() {
    {
        entt::registry registry;
        const auto body = freeBody(registry, glm::vec3(0.0f, 1000.0f, 0.0f));
        auto& rigid = registry.get<RigidBodyComponent>(body);
        rigid.maxFallSpeed = 12.0f;
        rigid.velocity = glm::vec3(3.0f, 0.0f, 0.0f);
        rigid.angularDamping = 0.0f;
        float fastest = 0.0f;
        for (int i = 0; i < 300; ++i) {
            PhysicsSystem::Update(registry, kStep);
            fastest = std::max(fastest, -registry.get<RigidBodyComponent>(body).velocity.y);
        }
        CHECK_MSG(fastest <= 12.0f + 1.0e-4f, "maxFallSpeed 12: never above 12 m/s along gravity in five seconds of fall");
        CHECK_MSG(fastest >= 12.0f - 1.0e-4f, "and the fall does reach the limit");
        CHECK_MSG(registry.get<RigidBodyComponent>(body).velocity.x == 3.0f, "the sideways speed is untouched, to the bit");
    }
    {
        entt::registry registry;
        const auto body = freeBody(registry, glm::vec3(0.0f));
        auto& rigid = registry.get<RigidBodyComponent>(body);
        rigid.maxLinearSpeed = 5.0f;
        rigid.useGravity = false;
        rigid.velocity = glm::vec3(30.0f, 40.0f, 0.0f);
        PhysicsSystem::Update(registry, kStep);
        const glm::vec3 v = registry.get<RigidBodyComponent>(body).velocity;
        CHECK_MSG(std::fabs(glm::length(v) - 5.0f) < 1.0e-4f, "maxLinearSpeed 5 holds the LENGTH of the vector");
        CHECK_MSG(std::fabs(v.x / v.y - 0.75f) < 1.0e-4f, "and keeps its direction");
        // Below the limit nothing is touched.
        rigid.velocity = glm::vec3(1.0f, 2.0f, 2.0f);
        PhysicsSystem::Update(registry, kStep);
        CHECK_MSG(sameBits(registry.get<RigidBodyComponent>(body).velocity, glm::vec3(1.0f, 2.0f, 2.0f)), "a speed under the limit is not rewritten, to the bit");
    }
    {
        // Off at 0: a body falls on and on.
        entt::registry registry;
        const auto body = freeBody(registry, glm::vec3(0.0f, 1000.0f, 0.0f));
        for (int i = 0; i < 300; ++i) PhysicsSystem::Update(registry, kStep);
        CHECK_MSG(registry.get<RigidBodyComponent>(body).velocity.y < -25.0f, "with both limits at 0 a five second fall is not held");
    }
    {
        // A rising body under a negative scale is not held by the fall limit, which is the component ALONG gravity.
        entt::registry registry;
        const auto body = freeBody(registry, glm::vec3(0.0f));
        auto& rigid = registry.get<RigidBodyComponent>(body);
        rigid.gravityScale = -1.0f;
        rigid.maxFallSpeed = 5.0f;
        for (int i = 0; i < 120; ++i) PhysicsSystem::Update(registry, kStep);
        CHECK_MSG(std::fabs(registry.get<RigidBodyComponent>(body).velocity.y - 19.62f) < 0.05f, "maxFallSpeed does not hold, or touch, a body that is rising: two seconds at a scale of -1 is 19.62 m/s (" + std::to_string(registry.get<RigidBodyComponent>(body).velocity.y) + ")");
    }
    {
        // No gravity, no fall direction: the fall limit has nothing to measure along and clamps nothing.
        entt::registry registry;
        setGravity(registry, glm::vec3(0.0f));
        const auto body = freeBody(registry, glm::vec3(0.0f));
        auto& rigid = registry.get<RigidBodyComponent>(body);
        rigid.maxFallSpeed = 1.0f;
        rigid.velocity = glm::vec3(0.0f, -20.0f, 0.0f);
        PhysicsSystem::Update(registry, kStep);
        CHECK_MSG(registry.get<RigidBodyComponent>(body).velocity.y == -20.0f, "with no gravity there is no fall to limit");
    }
    {
        // Gravity along x: the limit follows the gravity, not the world's y.
        entt::registry registry;
        setGravity(registry, glm::vec3(10.0f, 0.0f, 0.0f));
        const auto body = freeBody(registry, glm::vec3(0.0f));
        auto& rigid = registry.get<RigidBodyComponent>(body);
        rigid.maxFallSpeed = 4.0f;
        rigid.velocity = glm::vec3(0.0f, -9.0f, 0.0f);
        for (int i = 0; i < 120; ++i) PhysicsSystem::Update(registry, kStep);
        CHECK_MSG(std::fabs(registry.get<RigidBodyComponent>(body).velocity.x - 4.0f) < 1.0e-4f, "the fall limit is measured along the scene's gravity (here +x)");
        CHECK_MSG(std::fabs(registry.get<RigidBodyComponent>(body).velocity.y + 9.0f) < 1.0e-4f, "and the speed across it is left alone");
    }
    {
        // A locked axis is applied BEFORE the clamp, so a body locked in y does not spend the limit on a speed it cannot have.
        entt::registry registry;
        const auto body = freeBody(registry, glm::vec3(0.0f));
        auto& rigid = registry.get<RigidBodyComponent>(body);
        rigid.lockPosition = glm::bvec3(false, true, false);
        rigid.maxLinearSpeed = 5.0f;
        rigid.velocity = glm::vec3(4.0f, 100.0f, 0.0f);
        PhysicsSystem::Update(registry, kStep);
        CHECK_MSG(std::fabs(registry.get<RigidBodyComponent>(body).velocity.x - 4.0f) < 1.0e-5f, "the lock takes its axis out first: 4 m/s along x is under a limit of 5");
    }
}

// A body moved AFTER the solve (integrateAfterSolve) is clamped on the velocity the solve left it, Box2D's order, and an ordinary body on the velocity it carries INTO the solve. A body
// that lands at 50 m/s on a floor with a restitution of 0.5 and a limit of 10: unflagged, the approach is held to 10 first and the bounce is 5; flagged, the solve sees 50 and bounces it
// at 25, which the post-solve clamp holds to 10. The same body at the defaults is untouched.
inline void bounceOf(bool afterSolve, float limit, float& peakUp, float& peakAny) {
    entt::registry registry;
    setGravity(registry, glm::vec3(0.0f));
    floorOf(registry);
    const auto ball = registry.create();
    registry.emplace<TransformComponent>(ball).position = glm::vec3(0.0f, 0.55f, 0.0f);
    registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;
    auto& body = registry.emplace<RigidBodyComponent>(ball);
    body.restitution = 0.5f;
    body.integrateAfterSolve = afterSolve;
    body.maxLinearSpeed = limit;
    body.allowSleep = false;
    body.velocity = glm::vec3(0.0f, -50.0f, 0.0f);
    peakUp = 0.0f;
    peakAny = 0.0f;
    for (int i = 0; i < 12; ++i) {
        PhysicsSystem::Update(registry, kStep);
        const glm::vec3 v = registry.get<RigidBodyComponent>(ball).velocity;
        peakUp = std::max(peakUp, v.y);
        peakAny = std::max(peakAny, glm::length(v));
    }
}

inline void testTheClampRunsAfterTheSolveForAnIntegrateAfterSolveBody() {
    float upFlagged = 0.0f, anyFlagged = 0.0f, upPlain = 0.0f, anyPlain = 0.0f, upFree = 0.0f, anyFree = 0.0f;
    bounceOf(true, 10.0f, upFlagged, anyFlagged);
    bounceOf(false, 10.0f, upPlain, anyPlain);
    bounceOf(true, 0.0f, upFree, anyFree);
    CHECK_MSG(anyFlagged <= 10.0f + 1.0e-3f, "a flagged body leaves every step at or under the limit (peak speed " + std::to_string(anyFlagged) + ")");
    CHECK_MSG(upFlagged > 9.9f, "a flagged body's bounce is the solve's 25 m/s held to the limit by the post-solve clamp (peak " + std::to_string(upFlagged) + ")");
    CHECK_MSG(anyPlain <= 10.0f + 1.0e-3f, "an unflagged body is held too");
    CHECK_MSG(upPlain < 7.0f, "but on the speed it carries INTO the solve: the 10 m/s approach bounces at 5, not 10 (peak " + std::to_string(upPlain) + ")");
    CHECK_MSG(upFree > 20.0f, "the same flagged body with the limit at 0 bounces at the solve's 25 m/s (peak " + std::to_string(upFree) + ")");
}

// ---- Impulses ----------------------------------------------------------------------------------------------------------------------------------------------------

inline entt::entity dynamicBox(entt::registry& registry, const glm::vec3& position, float mass = 1.0f) {
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    registry.emplace<BoxColliderComponent>(entity);
    registry.emplace<RigidBodyComponent>(entity).mass = mass;
    return entity;
}

inline void testAddImpulseDividesByMassWakesASleeperAndRespectsLocks() {
    entt::registry registry;
    setGravity(registry, glm::vec3(0.0f));
    const auto crate = dynamicBox(registry, glm::vec3(0.0f), 2.0f);
    CHECK_MSG(PhysicsSystem::AddImpulse(registry, crate, glm::vec3(4.0f, -2.0f, 0.0f)), "an impulse on a dynamic body is accepted");
    CHECK_MSG(sameBits(registry.get<RigidBodyComponent>(crate).velocity, glm::vec3(2.0f, -1.0f, 0.0f)), "dv = J / m, to the bit");
    CHECK_MSG(PhysicsSystem::AddImpulse(registry, crate, glm::vec3(0.0f, 2.0f, 6.0f)), "and again");
    CHECK_MSG(sameBits(registry.get<RigidBodyComponent>(crate).velocity, glm::vec3(2.0f, 0.0f, 3.0f)), "impulses add");

    // Refusals change nothing.
    const glm::vec3 before = registry.get<RigidBodyComponent>(crate).velocity;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    CHECK_MSG(!PhysicsSystem::AddImpulse(registry, crate, glm::vec3(nan, 0.0f, 0.0f)), "a NaN impulse is refused");
    CHECK_MSG(!PhysicsSystem::AddImpulse(registry, crate, glm::vec3(0.0f, inf, 0.0f)), "an infinite impulse is refused");
    CHECK_MSG(!PhysicsSystem::AddImpulse(registry, entt::null, glm::vec3(1.0f)), "no entity is refused");
    const auto bare = registry.create();
    registry.emplace<TransformComponent>(bare);
    CHECK_MSG(!PhysicsSystem::AddImpulse(registry, bare, glm::vec3(1.0f)), "an entity with no body is refused");
    const auto platform = dynamicBox(registry, glm::vec3(10.0f, 0.0f, 0.0f));
    registry.get<RigidBodyComponent>(platform).isKinematic = true;
    CHECK_MSG(!PhysicsSystem::AddImpulse(registry, platform, glm::vec3(1.0f)), "a kinematic body is refused (unlike scriptAddForce, which feeds it a velocity nothing integrates)");
    CHECK_MSG(registry.get<RigidBodyComponent>(platform).velocity == glm::vec3(0.0f), "and keeps its velocity");
    const auto massless = dynamicBox(registry, glm::vec3(20.0f, 0.0f, 0.0f), 0.0f);
    CHECK_MSG(!PhysicsSystem::AddImpulse(registry, massless, glm::vec3(1.0f)), "a body of mass 0 is refused");
    const auto off = dynamicBox(registry, glm::vec3(30.0f, 0.0f, 0.0f));
    Activation::SetActive(registry, off, false);
    CHECK_MSG(!PhysicsSystem::AddImpulse(registry, off, glm::vec3(1.0f)), "a switched-off entity is not in the world: refused");
    CHECK_MSG(sameBits(registry.get<RigidBodyComponent>(crate).velocity, before), "a refusal changed nothing");

    // Locks: a locked axis takes none.
    const auto locked = dynamicBox(registry, glm::vec3(40.0f, 0.0f, 0.0f));
    registry.get<RigidBodyComponent>(locked).lockPosition = glm::bvec3(false, false, true);
    CHECK_MSG(PhysicsSystem::AddImpulse(registry, locked, glm::vec3(1.0f, 1.0f, 1.0f)), "a locked body is still pushed along its free axes");
    CHECK_MSG(sameBits(registry.get<RigidBodyComponent>(locked).velocity, glm::vec3(1.0f, 1.0f, 0.0f)), "the locked axis takes none");

    // A sleeper: put one to sleep on a floor, push it, and the next step has it awake and moving.
    entt::registry resting;
    floorOf(resting);
    const auto sleeper = dynamicBox(resting, glm::vec3(0.0f, 0.5f, 0.0f));
    for (int i = 0; i < 90; ++i) PhysicsSystem::Update(resting, kStep);
    CHECK_MSG(resting.get<RigidBodyComponent>(sleeper).isSleeping, "the control is asleep");
    const float x0 = resting.get<TransformComponent>(sleeper).position.x;
    CHECK_MSG(PhysicsSystem::AddImpulse(resting, sleeper, glm::vec3(3.0f, 0.0f, 0.0f)), "a sleeping body takes an impulse");
    PhysicsSystem::Update(resting, kStep);
    CHECK_MSG(!resting.get<RigidBodyComponent>(sleeper).isSleeping, "and is awake on the next step, through the rule that wakes a body whose velocity was written from outside");
    CHECK_MSG(resting.get<TransformComponent>(sleeper).position.x > x0 + 0.01f, "and moving");
}

// ---- Inertia: held against the solver's ---------------------------------------------------------------------------------------------------------------------------

inline std::string cubeObj() {
    // The unit cube as a hull, in the system's temp directory with a name of this process's own (test_physics's other OBJ is shared between worktrees, and two runs at once collide).
    static std::string path;
    if (path.empty()) {
        const auto tag = std::chrono::steady_clock::now().time_since_epoch().count();
        path = (std::filesystem::temp_directory_path() / ("supersonic_test_physics_s2_cube_" + std::to_string(tag) + ".obj")).string();
        std::ofstream out(path);
        out << prismObj({glm::vec2(-0.5f, -0.5f), glm::vec2(0.5f, -0.5f), glm::vec2(0.5f, 0.5f), glm::vec2(-0.5f, 0.5f)}, 1.0f);
    }
    return path;
}

// What the SOLVER does with a spin. A kinematic sphere (infinite mass, a velocity of its own, no friction, no bounce) is driven into a dynamic body in zero gravity at a point off its
// centre; after one step the body has taken a normal impulse J along the contact normal at that point (v = J n / m exactly, from rest) and the spin the solver's own inverse inertia
// gave it. So spin == inverseInertia * cross(point - centre, m v) is a statement about the SOLVER's tensor, read from outside, and the helper that AddImpulseAtPoint uses must agree with it
// for every kind of body the solver gathers, rotated, and under a rotation lock. The contact's point is a single point (a sphere against anything), so the manifold's centroid is the arm.
struct Strike {
    glm::vec3 v{0.0f};
    glm::vec3 omega{0.0f};
    glm::vec3 point{0.0f};
    glm::mat3 helper{0.0f};
    glm::vec3 helperCentre{0.0f};
    bool helperOk{false};
    float mass{2.0f};
    bool touched{false};
};

inline Strike strike(int kind, const glm::vec3& rotation, const glm::bvec3& lockRotation, const glm::vec3& towardStriker) {
    entt::registry registry;
    setGravity(registry, glm::vec3(0.0f));
    entt::entity body = registry.create();
    registry.emplace<TransformComponent>(body).rotation = rotation;
    switch (kind) {
    case 0: registry.emplace<BoxColliderComponent>(body).size = glm::vec3(1.0f, 1.4f, 0.8f); break;
    case 1: registry.emplace<SphereColliderComponent>(body).radius = 0.5f; break;
    case 2: { auto& capsule = registry.emplace<CapsuleColliderComponent>(body); capsule.radius = 0.4f; capsule.height = 1.6f; break; }
    default: registry.emplace<ConvexHullColliderComponent>(body).sourcePath = cubeObj(); break;
    }
    auto& rigid = registry.emplace<RigidBodyComponent>(body);
    rigid.mass = 2.0f;
    rigid.friction = 0.0f;
    rigid.restitution = 0.0f;
    rigid.allowSleep = false;
    rigid.angularDamping = 0.0f;
    rigid.lockRotation = lockRotation;

    // The striker is put where it overlaps the body by a centimetre, along the direction asked for, found by casting it at the body from afar (the contact is then the surface's, however
    // the body is turned): it is driven at the body's centre line from there.
    const glm::vec3 dir = glm::normalize(towardStriker);
    const entt::entity ball = registry.create();
    registry.emplace<TransformComponent>(ball).position = dir * 4.0f;
    registry.emplace<SphereColliderComponent>(ball).radius = 0.25f;
    QueryFilter nothingElse;
    nothingElse.ignore = ball;
    const ShapeCastHit found = PhysicsSystem::ShapeCast(registry, PhysicsShape::MakeSphere(dir * 4.0f, 0.25f), -dir * 4.0f, nothingElse);
    registry.get<TransformComponent>(ball).position = dir * (4.0f - found.distance - 0.01f);
    auto& hitter = registry.emplace<RigidBodyComponent>(ball);
    hitter.isKinematic = true;
    hitter.friction = 0.0f;
    hitter.restitution = 0.0f;
    hitter.velocity = -dir * 20.0f;

    Strike out;
    out.helperOk = PhysicsSystem::WorldInverseInertia(registry, body, out.helper, out.helperCentre);
    std::vector<PhysicsSystem::Contact> contacts;
    PhysicsSystem::Update(registry, kStep, &contacts);
    for (const auto& contact : contacts) {
        if ((contact.a == body && contact.b == ball) || (contact.a == ball && contact.b == body)) {
            out.point = contact.point;
            out.touched = true;
        }
    }
    out.v = registry.get<RigidBodyComponent>(body).velocity;
    out.omega = registry.get<RigidBodyComponent>(body).angularVelocity;
    return out;
}

inline void testTheImpulseInertiaIsTheSolversOwn() {
    struct Case {
        const char* name;
        int kind;
        glm::vec3 rotation;
        glm::bvec3 locks;
        glm::vec3 striker;
    };
    // The striker comes from the direction named (a sphere is left out: a frictionless contact on a sphere is along its radius and spins it by nothing; its tensor is held by the closed form below).
    const Case cases[] = {
        {"a box", 0, glm::vec3(0.0f), glm::bvec3(false), glm::vec3(-1.0f, 0.35f, 0.2f)},
        {"a box turned about two axes", 0, glm::vec3(0.3f, 0.7f, -0.4f), glm::bvec3(false), glm::vec3(-1.0f, 0.3f, 0.4f)},
        {"a capsule", 2, glm::vec3(0.0f), glm::bvec3(false), glm::vec3(-1.0f, 0.3f, 0.1f)},
        {"a capsule lying down", 2, glm::vec3(0.0f, 0.0f, 1.2f), glm::bvec3(false), glm::vec3(-1.0f, 0.5f, 0.2f)},
        {"a hull", 3, glm::vec3(0.0f), glm::bvec3(false), glm::vec3(-1.0f, 0.3f, 0.2f)},
        {"a box with a rotation lock about z", 0, glm::vec3(0.0f), glm::bvec3(false, false, true), glm::vec3(-1.0f, 0.35f, 0.2f)},
    };
    for (const Case& c : cases) {
        const Strike result = strike(c.kind, c.rotation, c.locks, c.striker);
        const std::string name = c.name;
        CHECK_MSG(result.touched, name + ": the striker touched it");
        CHECK_MSG(result.helperOk, name + ": the inertia helper answers for it");
        if (!result.touched || !result.helperOk) continue;
        CHECK_MSG(glm::length(result.omega) > 0.05f, name + ": the off-centre strike spun it (the case is not vacuous)");
        const glm::vec3 arm = result.point - result.helperCentre;
        const glm::vec3 predicted = result.helper * glm::cross(arm, result.mass * result.v);
        const float scale = std::max(glm::length(result.omega), 0.05f);
        CHECK_MSG(glm::length(predicted - result.omega) < 2.0e-2f * scale,
                  name + ": the spin the solver gave equals inverseInertia x (r x J) (solver " + std::to_string(result.omega.x) + " " + std::to_string(result.omega.y) + " " + std::to_string(result.omega.z) +
                      ", helper " + std::to_string(predicted.x) + " " + std::to_string(predicted.y) + " " + std::to_string(predicted.z) + ")");
        if (c.locks.z) CHECK_MSG(result.omega.z == 0.0f && predicted.z == 0.0f, name + ": no spin about the locked axis, in the solver and in the helper");
    }
}

// AddImpulseAtPoint and AddAngularImpulse: spin from the closed forms of the tensor the solver builds (a box m/12 (y^2 + z^2) and so on, a sphere 2/5 m r^2, a capsule as a cylinder of
// its total height, a hull as the box of its bounds), a frozen or locked rotation takes none, and a SLEEPING body takes the spin the woken body would have.
inline void testAddImpulseAtPointSpinsABodyByTheSolversOwnInertia() {
    entt::registry registry;
    setGravity(registry, glm::vec3(0.0f));

    // A box 1 x 1 x 1 of mass 2: inverse inertia 6 / m = 3 about each axis. An impulse (0, 0, 1) at (1, 0, 0) from the centre: r x J = (0, -1, 0), spin (0, -3, 0).
    const auto box = dynamicBox(registry, glm::vec3(0.0f), 2.0f);
    CHECK(PhysicsSystem::AddImpulseAtPoint(registry, box, glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f)));
    const auto& boxBody = registry.get<RigidBodyComponent>(box);
    CHECK_MSG(std::fabs(boxBody.angularVelocity.y + 3.0f) < 1.0e-4f && std::fabs(boxBody.angularVelocity.x) < 1.0e-5f && std::fabs(boxBody.angularVelocity.z) < 1.0e-5f, "a box: spin = I^-1 (r x J) = (0, -3, 0)");
    CHECK_MSG(sameBits(boxBody.velocity, glm::vec3(0.0f, 0.0f, 0.5f)), "and the linear part is J / m, to the bit");

    // A sphere of radius 0.5, mass 2: I = 0.4 m r^2 = 0.2, inverse 5.
    const auto ball = registry.create();
    registry.emplace<TransformComponent>(ball).position = glm::vec3(10.0f, 0.0f, 0.0f);
    registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;
    registry.emplace<RigidBodyComponent>(ball).mass = 2.0f;
    CHECK(PhysicsSystem::AddImpulseAtPoint(registry, ball, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(10.5f, 0.0f, 0.0f)));
    CHECK_MSG(std::fabs(registry.get<RigidBodyComponent>(ball).angularVelocity.z - 2.5f) < 1.0e-4f, "a sphere: spin = 5 x (r x J) = (0, 0, 2.5)");

    // A capsule of radius 0.4 and total height 1.6, mass 2: a cylinder, about the axis 0.5 m r^2 = 0.16 (inverse 6.25), across it m (3 r^2 + h^2) / 12 = 0.5 (0.48 + 2.56) / 3 = 0.50667.
    const auto capsule = registry.create();
    registry.emplace<TransformComponent>(capsule).position = glm::vec3(20.0f, 0.0f, 0.0f);
    {
        auto& collider = registry.emplace<CapsuleColliderComponent>(capsule);
        collider.radius = 0.4f;
        collider.height = 1.6f;
    }
    registry.emplace<RigidBodyComponent>(capsule).mass = 2.0f;
    CHECK(PhysicsSystem::AddAngularImpulse(registry, capsule, glm::vec3(1.0f, 1.0f, 0.0f)));
    const glm::vec3 spin = registry.get<RigidBodyComponent>(capsule).angularVelocity;
    CHECK_MSG(std::fabs(spin.x - 1.0f / 0.50666667f) < 1.0e-3f && std::fabs(spin.y - 6.25f) < 1.0e-3f && spin.z == 0.0f, "a capsule: across the axis 1 / 0.50667, about it 6.25");
    CHECK_MSG(registry.get<RigidBodyComponent>(capsule).velocity == glm::vec3(0.0f), "an angular impulse moves nothing along");

    // A hull is the box of its bounds.
    const auto hull = registry.create();
    registry.emplace<TransformComponent>(hull).position = glm::vec3(30.0f, 0.0f, 0.0f);
    registry.emplace<ConvexHullColliderComponent>(hull).sourcePath = cubeObj();
    registry.emplace<RigidBodyComponent>(hull).mass = 2.0f;
    CHECK(PhysicsSystem::AddImpulseAtPoint(registry, hull, glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(31.0f, 0.0f, 0.0f)));
    CHECK_MSG(std::fabs(registry.get<RigidBodyComponent>(hull).angularVelocity.y + 3.0f) < 1.0e-3f, "a hull: the inertia of the box that holds it");

    // The arm starts at the COLLIDER's centre (the solver's), not at the transform's origin: a box whose collider is offset by 0.5 along x, pushed at x = 1 from the entity's origin, has an arm of 0.5.
    const auto offset = dynamicBox(registry, glm::vec3(80.0f, 0.0f, 0.0f), 2.0f);
    registry.get<BoxColliderComponent>(offset).center = glm::vec3(0.5f, 0.0f, 0.0f);
    CHECK(PhysicsSystem::AddImpulseAtPoint(registry, offset, glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(81.0f, 0.0f, 0.0f)));
    CHECK_MSG(std::fabs(registry.get<RigidBodyComponent>(offset).angularVelocity.y + 1.5f) < 1.0e-3f, "the arm of a collider with an offset starts at the collider's centre: spin (0, -1.5, 0), not (0, -3, 0)");

    // A frozen rotation takes none, a locked axis takes none about it, and the linear part is unaffected.
    const auto frozen = dynamicBox(registry, glm::vec3(40.0f, 0.0f, 0.0f), 2.0f);
    registry.get<RigidBodyComponent>(frozen).freezeRotation = true;
    CHECK(PhysicsSystem::AddImpulseAtPoint(registry, frozen, glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(41.0f, 0.0f, 0.0f)));
    CHECK_MSG(registry.get<RigidBodyComponent>(frozen).angularVelocity == glm::vec3(0.0f), "a frozen rotation takes no spin");
    CHECK_MSG(registry.get<RigidBodyComponent>(frozen).velocity.z == 0.5f, "and still takes the push");
    const auto planar = dynamicBox(registry, glm::vec3(50.0f, 0.0f, 0.0f), 2.0f);
    RigidBodyComponent::LockToPlane(registry.get<RigidBodyComponent>(planar));
    CHECK(PhysicsSystem::AddImpulseAtPoint(registry, planar, glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(51.0f, 0.5f, 0.0f)));
    CHECK_MSG(registry.get<RigidBodyComponent>(planar).angularVelocity.x == 0.0f && registry.get<RigidBodyComponent>(planar).angularVelocity.y == 0.0f, "a body locked to a plane turns only about the plane's axis");
    CHECK_MSG(registry.get<RigidBodyComponent>(planar).velocity.z == 0.0f, "and takes no push through it");
    CHECK_MSG(!PhysicsSystem::AddAngularImpulse(registry, box, glm::vec3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f)), "a NaN angular impulse is refused");
    const auto kinematic = dynamicBox(registry, glm::vec3(60.0f, 0.0f, 0.0f));
    registry.get<RigidBodyComponent>(kinematic).isKinematic = true;
    CHECK_MSG(!PhysicsSystem::AddAngularImpulse(registry, kinematic, glm::vec3(1.0f)) && !PhysicsSystem::AddImpulseAtPoint(registry, kinematic, glm::vec3(1.0f), glm::vec3(0.0f)), "a kinematic body takes neither");

    // A body with a collider-less rigid body has no inertia to turn it: the linear part only.
    const auto point = freeBody(registry, glm::vec3(70.0f, 0.0f, 0.0f));
    CHECK(PhysicsSystem::AddImpulseAtPoint(registry, point, glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(71.0f, 0.0f, 0.0f)));
    CHECK_MSG(registry.get<RigidBodyComponent>(point).angularVelocity == glm::vec3(0.0f) && registry.get<RigidBodyComponent>(point).velocity.z == 1.0f, "no collider: no inertia, the push only");

    // A SLEEPING box takes the spin an awake twin does, and wakes: the solver stores a sleeper's inertia as zero and recomputes it on the step that wakes the body, so a helper that read
    // the stored value would wake the box and lose the spin.
    entt::registry resting;
    floorOf(resting);
    const auto sleeper = dynamicBox(resting, glm::vec3(0.0f, 0.5f, 0.0f), 2.0f);
    const auto twin = dynamicBox(resting, glm::vec3(10.0f, 0.5f, 0.0f), 2.0f);
    resting.get<RigidBodyComponent>(twin).allowSleep = false;
    for (int i = 0; i < 90; ++i) PhysicsSystem::Update(resting, kStep);
    CHECK_MSG(resting.get<RigidBodyComponent>(sleeper).isSleeping && !resting.get<RigidBodyComponent>(twin).isSleeping, "one asleep and one awake, at rest on the same floor");
    const glm::vec3 sleeperAt = resting.get<TransformComponent>(sleeper).position;
    const glm::vec3 twinAt = resting.get<TransformComponent>(twin).position;
    const glm::vec3 impulse(0.0f, 0.0f, 1.0f);
    CHECK(PhysicsSystem::AddImpulseAtPoint(resting, sleeper, impulse, sleeperAt + glm::vec3(0.4f, 0.1f, 0.0f)));
    CHECK(PhysicsSystem::AddImpulseAtPoint(resting, twin, impulse, twinAt + glm::vec3(0.4f, 0.1f, 0.0f)));
    const glm::vec3 slept = resting.get<RigidBodyComponent>(sleeper).angularVelocity;
    const glm::vec3 awake = resting.get<RigidBodyComponent>(twin).angularVelocity;
    CHECK_MSG(glm::length(awake) > 0.5f, "the awake twin was spun");
    CHECK_MSG(glm::length(slept - awake) < 1.0e-3f && glm::length(slept - glm::vec3(0.3f, -1.2f, 0.0f)) < 1.0e-3f, "the sleeper took the same spin as the awake twin and the closed form I^-1 (r x J) = (0.3, -1.2, 0), not zero (sleeper " + std::to_string(slept.x) + " " + std::to_string(slept.y) + " " + std::to_string(slept.z) + ", awake " +
                                                    std::to_string(awake.x) + " " + std::to_string(awake.y) + " " + std::to_string(awake.z) + ")");
    glm::mat3 inertia(0.0f);
    glm::vec3 centre(0.0f);
    CHECK_MSG(PhysicsSystem::WorldInverseInertia(resting, sleeper, inertia, centre), "the helper answers for a sleeper");
    CHECK_MSG(inertia[1][1] > 0.0f, "with the tensor the woken body will have, not the zero a sleeper stores");
    PhysicsSystem::Update(resting, kStep);
    CHECK_MSG(!resting.get<RigidBodyComponent>(sleeper).isSleeping, "and the sleeper is awake on the next step");
}

inline void testAddRadialImpulsePushesWhatTheSphereOverlapsAndFallsOff() {
    entt::registry registry;
    setGravity(registry, glm::vec3(0.0f));
    const auto near = dynamicBox(registry, glm::vec3(1.0f, 0.0f, 0.0f));
    const auto mid = dynamicBox(registry, glm::vec3(0.0f, 0.0f, 2.0f), 2.0f);
    const auto edge = dynamicBox(registry, glm::vec3(3.2f, 0.0f, 0.0f));
    const auto far = dynamicBox(registry, glm::vec3(0.0f, 4.0f, 0.0f));
    const auto centred = dynamicBox(registry, glm::vec3(0.0f, 0.0f, 0.0f));
    const auto staticOne = registry.create();
    registry.emplace<TransformComponent>(staticOne).position = glm::vec3(-1.0f, 0.0f, 0.0f);
    registry.emplace<BoxColliderComponent>(staticOne);
    const auto kinematic = dynamicBox(registry, glm::vec3(0.0f, -2.0f, 0.0f));
    registry.get<RigidBodyComponent>(kinematic).isKinematic = true;
    const auto otherLayer = dynamicBox(registry, glm::vec3(0.0f, 0.0f, -2.0f));
    registry.get<BoxColliderComponent>(otherLayer).layer = 4u;

    // Constant: the same push everywhere inside. Radius 2.8 reaches the box at 3.2 (its face is at 2.7) and not the one at 4 (3.5).
    const int constant = PhysicsSystem::AddRadialImpulse(registry, glm::vec3(0.0f), 2.8f, 10.0f, 0.0f, 1u);
    CHECK_MSG(constant == 4, "four dynamic bodies on the default layer overlap the sphere: near, mid, edge and the one at the centre (got " + std::to_string(constant) + ")");
    CHECK_MSG(sameBits(registry.get<RigidBodyComponent>(near).velocity, glm::vec3(10.0f, 0.0f, 0.0f)), "away from the centre, impulse / mass");
    CHECK_MSG(sameBits(registry.get<RigidBodyComponent>(mid).velocity, glm::vec3(0.0f, 0.0f, 5.0f)), "a body of mass 2 takes half");
    CHECK_MSG(sameBits(registry.get<RigidBodyComponent>(centred).velocity, glm::vec3(0.0f, 10.0f, 0.0f)), "a body at the centre is pushed up");
    CHECK_MSG(registry.get<RigidBodyComponent>(far).velocity == glm::vec3(0.0f), "outside the radius: nothing");
    CHECK_MSG(registry.get<RigidBodyComponent>(kinematic).velocity == glm::vec3(0.0f), "a kinematic body is not pushed");
    CHECK_MSG(registry.get<RigidBodyComponent>(otherLayer).velocity == glm::vec3(0.0f), "a body on a layer outside the mask is not pushed");

    // Linear: 1 - d / radius. The body at 1 gets 1 - 1/2.8, the one at 2 (mass 2) (1 - 2/2.8) / 2, and the one at 3.2 (past the radius, but its box overlaps) gets none.
    for (const auto entity : {near, mid, edge, centred}) registry.get<RigidBodyComponent>(entity).velocity = glm::vec3(0.0f);
    const int linear = PhysicsSystem::AddRadialImpulse(registry, glm::vec3(0.0f), 2.8f, 10.0f, 1.0f, 1u);
    CHECK_MSG(linear == 3, "the body past the radius has no weight and is not counted (got " + std::to_string(linear) + ")");
    CHECK_MSG(std::fabs(registry.get<RigidBodyComponent>(near).velocity.x - 10.0f * (1.0f - 1.0f / 2.8f)) < 1.0e-4f, "linear falloff: 1 - d / radius");
    CHECK_MSG(std::fabs(registry.get<RigidBodyComponent>(mid).velocity.z - 5.0f * (1.0f - 2.0f / 2.8f)) < 1.0e-4f, "and divided by the mass");
    CHECK_MSG(registry.get<RigidBodyComponent>(edge).velocity == glm::vec3(0.0f), "none past the radius");

    // Nonsense pushes nothing.
    CHECK(PhysicsSystem::AddRadialImpulse(registry, glm::vec3(0.0f), -1.0f, 10.0f, 0.0f) == 0);
    CHECK(PhysicsSystem::AddRadialImpulse(registry, glm::vec3(0.0f), 0.0f, 10.0f, 0.0f) == 0);
    CHECK(PhysicsSystem::AddRadialImpulse(registry, glm::vec3(0.0f), 5.0f, std::numeric_limits<float>::quiet_NaN(), 0.0f) == 0);
    CHECK(PhysicsSystem::AddRadialImpulse(registry, glm::vec3(std::numeric_limits<float>::infinity(), 0.0f, 0.0f), 5.0f, 1.0f, 0.0f) == 0);
}

// ---- MoveKinematic ----------------------------------------------------------------------------------------------------------------------------------------------

inline void testMoveKinematicIsTheHandWrittenExpressionToTheBit() {
    entt::registry registry;
    const auto platform = dynamicBox(registry, glm::vec3(1.0f, 2.0f, -3.0f));
    registry.get<RigidBodyComponent>(platform).isKinematic = true;
    const glm::vec3 position = registry.get<TransformComponent>(platform).position;
    const glm::vec3 target(1.7f, 2.3f, -3.1f);
    const float tick = 1.0f / 20.0f;
    const glm::vec3 expected = (target - position) / tick;   // the expression a game that moves its platforms by hand writes, in the same order
    CHECK(PhysicsSystem::MoveKinematic(registry, platform, target, tick));
    CHECK_MSG(sameBits(registry.get<RigidBodyComponent>(platform).velocity, expected), "velocity = (target - position) / dt, bit for bit");
    CHECK_MSG(sameBits(registry.get<TransformComponent>(platform).position, target), "and the position is the target, bit for bit");

    // The division, not a multiplication by the reciprocal: at a tick of 1/120 and a displacement of 1.5159297 the two differ in the last bit of the velocity.
    {
        const auto hand = dynamicBox(registry, glm::vec3(0.0f));
        registry.get<RigidBodyComponent>(hand).isKinematic = true;
        const glm::vec3 there(1.5159297f, 0.7f, -2.3f);
        const float fine = 1.0f / 120.0f;
        CHECK(PhysicsSystem::MoveKinematic(registry, hand, there, fine));
        CHECK_MSG(sameBits(registry.get<RigidBodyComponent>(hand).velocity, (there - glm::vec3(0.0f)) / fine), "(target - position) / dt at 1/120, bit for bit (not times the reciprocal)");
        CHECK_MSG(registry.get<RigidBodyComponent>(hand).velocity.x != there.x * (1.0f / fine), "the case would tell: the reciprocal gives another bit here");
    }

    // A -0 survives: (-0 - +0) / dt is -0, and the hash reads bytes.
    const auto still = dynamicBox(registry, glm::vec3(0.0f));
    registry.get<RigidBodyComponent>(still).isKinematic = true;
    CHECK(PhysicsSystem::MoveKinematic(registry, still, glm::vec3(-0.0f, 0.0f, 0.0f), tick));
    const glm::vec3 negativeZero = registry.get<RigidBodyComponent>(still).velocity;
    CHECK_MSG(std::signbit(negativeZero.x) && !std::signbit(negativeZero.y), "-0 is preserved on the axis that was -0, and +0 on the others");

    // dt <= 0 writes the zero vector (and still places the body); NaN and non-kinematic are refused.
    for (const float dt : {0.0f, -0.5f}) {
        CHECK(PhysicsSystem::MoveKinematic(registry, platform, glm::vec3(5.0f, 0.0f, 0.0f), dt));
        CHECK_MSG(sameBits(registry.get<RigidBodyComponent>(platform).velocity, glm::vec3(0.0f)), "dt <= 0 writes a zero velocity");
        CHECK_MSG(registry.get<TransformComponent>(platform).position.x == 5.0f, "and places the body");
    }
    const glm::vec3 kept = registry.get<TransformComponent>(platform).position;
    CHECK_MSG(!PhysicsSystem::MoveKinematic(registry, platform, glm::vec3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f), tick), "a NaN target is refused");
    CHECK_MSG(!PhysicsSystem::MoveKinematic(registry, platform, glm::vec3(1.0f), std::numeric_limits<float>::quiet_NaN()), "a NaN dt is refused");
    CHECK_MSG(sameBits(registry.get<TransformComponent>(platform).position, kept), "and nothing moved");
    const auto dynamic = dynamicBox(registry, glm::vec3(0.0f, 9.0f, 0.0f));
    CHECK_MSG(!PhysicsSystem::MoveKinematic(registry, dynamic, glm::vec3(1.0f), tick), "a dynamic body is refused");
    CHECK_MSG(!PhysicsSystem::MoveKinematic(registry, entt::null, glm::vec3(1.0f), tick), "no entity is refused");

    // A parented body: the world delta goes through the parent's matrix, the velocity is the world one.
    entt::registry family;
    const auto parent = family.create();
    {
        auto& t = family.emplace<TransformComponent>(parent);
        t.position = glm::vec3(10.0f, 0.0f, 0.0f);
        t.rotation = glm::vec3(0.0f, 1.5707964f, 0.0f);   // a quarter turn about y: the child's local +x is the world's -z
    }
    const auto child = family.create();
    family.emplace<TransformComponent>(child);
    family.emplace<BoxColliderComponent>(child);
    family.emplace<RigidBodyComponent>(child).isKinematic = true;
    family.emplace<HierarchyComponent>(child).parent = parent;
    TransformSystem::UpdateWorldTransforms(family);
    const glm::vec3 worldBefore = glm::vec3(TransformSystem::GetWorldMatrix(family, child)[3]);
    const glm::vec3 worldTarget = worldBefore + glm::vec3(0.0f, 0.0f, -1.0f);
    CHECK(PhysicsSystem::MoveKinematic(family, child, worldTarget, 0.5f));
    CHECK_MSG(std::fabs(family.get<RigidBodyComponent>(child).velocity.z + 2.0f) < 1.0e-4f && std::fabs(family.get<RigidBodyComponent>(child).velocity.x) < 1.0e-4f, "a parented body has the WORLD velocity (-2 along z)");
    CHECK_MSG(std::fabs(family.get<TransformComponent>(child).position.x - 1.0f) < 1.0e-3f, "and its local position moved by the world delta carried through the parent (+1 along its own x)");
}

// A rider's carry is the platform's displacement PER TICK, whatever number of solver steps the tick runs. A tick of 1/20 runs three steps of 1/60, and a rider takes the kinematic body's
// velocity in each; with velocity = displacement / tick it covers displacement, and with velocity = displacement / step (the first draft of the card) it covers three times that.
inline float riderDrift(float tick, bool giveTheStep, float& ratio) {
    entt::registry registry;
    const auto lift = registry.create();
    {
        auto& t = registry.emplace<TransformComponent>(lift);
        t.position = glm::vec3(0.0f, -0.25f, 0.0f);
        t.scale = glm::vec3(60.0f, 0.5f, 60.0f);
    }
    registry.emplace<BoxColliderComponent>(lift);
    registry.emplace<RigidBodyComponent>(lift).isKinematic = true;
    const auto crate = dynamicBox(registry, glm::vec3(0.0f, 0.5f, 0.0f));
    {
        auto& body = registry.get<RigidBodyComponent>(crate);
        body.friction = 4.0f;
        body.velocity = glm::vec3(2.0f, 0.0f, 0.0f);   // given the platform's velocity
        body.allowSleep = false;
    }
    float offsetLow = 1.0e9f, offsetHigh = -1.0e9f;
    const float crateStart = registry.get<TransformComponent>(crate).position.x;
    const float liftStart = registry.get<TransformComponent>(lift).position.x;
    for (int t = 0; t < 120; ++t) {
        const glm::vec3 target = registry.get<TransformComponent>(lift).position + glm::vec3(2.0f * tick, 0.0f, 0.0f);
        PhysicsSystem::MoveKinematic(registry, lift, target, giveTheStep ? SolverSettings{}.Substeps(tick).step : tick);
        tickOf(registry, tick);
        if (t >= 30) {
            const float offset = registry.get<TransformComponent>(crate).position.x - registry.get<TransformComponent>(lift).position.x;
            offsetLow = std::min(offsetLow, offset);
            offsetHigh = std::max(offsetHigh, offset);
        }
    }
    ratio = (registry.get<TransformComponent>(crate).position.x - crateStart) / (registry.get<TransformComponent>(lift).position.x - liftStart);
    return offsetHigh - offsetLow;
}

inline void testARiderOnALiftIsCarriedByTheTickNotTheSubstep() {
    for (const float tick : {1.0f / 60.0f, 1.0f / 20.0f}) {
        float ratio = 0.0f;
        const float wobble = riderDrift(tick, false, ratio);
        const std::string at = tick > 0.04f ? " at a 20 Hz tick (three solver steps)" : " at a 60 Hz tick (one solver step)";
        CHECK_MSG(wobble < 1.0e-3f, "the rider's offset on the lift is steady within 1e-3 over 90 ticks" + at + " (it moved by " + std::to_string(wobble) + ")");
        CHECK_MSG(std::fabs(ratio - 1.0f) < 5.0e-3f, "and it travelled as far as the lift did" + at + " (ratio " + std::to_string(ratio) + ")");
    }
    // The known-wrong control: the physics step as the dt of a 20 Hz tick carries the rider three times too far.
    float ratio = 0.0f;
    riderDrift(1.0f / 20.0f, true, ratio);
    CHECK_MSG(ratio > 2.0f, "passing the solver step instead of the tick at 20 Hz carries a rider about three times too far (ratio " + std::to_string(ratio) + ")");
}

// ---- The planar preset -------------------------------------------------------------------------------------------------------------------------------------------

inline void testLockToPlaneSetsTheLocksOfASideOnGame() {
    RigidBodyComponent body;
    CHECK(RigidBodyComponent::LockToPlane(body));
    CHECK_MSG(!body.lockPosition.x && !body.lockPosition.y && body.lockPosition.z, "the default plane is z: position locked along z only");
    CHECK_MSG(body.lockRotation.x && body.lockRotation.y && !body.lockRotation.z, "and rotation locked about x and y");
    CHECK(RigidBodyComponent::LockToPlane(body, 1));
    CHECK_MSG(!body.lockPosition.x && body.lockPosition.y && !body.lockPosition.z && body.lockRotation.x && !body.lockRotation.y && body.lockRotation.z, "a top-down plane locks y and turns about y only");
    CHECK_MSG(!RigidBodyComponent::LockToPlane(body, 3) && !RigidBodyComponent::LockToPlane(body, -1), "an axis outside 0..2 is refused");
    CHECK_MSG(body.lockPosition.y && !body.lockRotation.y, "and changes nothing");
}

// ---- What the sweep found the inertia helper and the impulse calls had not been asked ------------------------------------------------------------------------------

inline std::string wideObj() {
    // A hull 2 wide, 1 tall and 1 deep whose bounds are not centred on its origin (x from 0 to 2, y from 0 to 1, z from -0.5 to 0.5): its centre is (1, 0.5, 0).
    static std::string path;
    if (path.empty()) {
        const auto tag = std::chrono::steady_clock::now().time_since_epoch().count();
        path = (std::filesystem::temp_directory_path() / ("supersonic_test_physics_s2_wide_" + std::to_string(tag) + ".obj")).string();
        std::ofstream out(path);
        out << prismObj({glm::vec2(0.0f, 0.0f), glm::vec2(2.0f, 0.0f), glm::vec2(2.0f, 1.0f), glm::vec2(0.0f, 1.0f)}, 1.0f);
    }
    return path;
}

// Every collider the solver gathers has a centre of its own and a size of its own, and the arm of an impulse at a point and the tensor it turns by are those, not the transform's origin
// and a unit box. Closed forms, with a mass of 2 and an impulse of 1 along one axis at a point one metre from the collider's centre along another.
inline void testTheImpulseArmAndTensorAreThoseOfEachKindOfCollider() {
    entt::registry registry;
    setGravity(registry, glm::vec3(0.0f));

    // A capsule whose collider is offset 0.5 along x, radius 0.4, 1.6 tall: the arm is from x = 20.5, the tensor about its axis 0.5 m r^2 = 0.16 (inverse 6.25).
    const auto capsule = registry.create();
    registry.emplace<TransformComponent>(capsule).position = glm::vec3(20.0f, 0.0f, 0.0f);
    {
        auto& collider = registry.emplace<CapsuleColliderComponent>(capsule);
        collider.radius = 0.4f;
        collider.height = 1.6f;
        collider.center = glm::vec3(0.5f, 0.0f, 0.0f);
    }
    registry.emplace<RigidBodyComponent>(capsule).mass = 2.0f;
    CHECK(PhysicsSystem::AddImpulseAtPoint(registry, capsule, glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(21.5f, 0.0f, 0.0f)));
    CHECK_MSG(std::fabs(registry.get<RigidBodyComponent>(capsule).angularVelocity.y + 6.25f) < 1.0e-3f, "a capsule with an offset collider: the arm starts at the collider (spin -6.25 about y, not -9.375)");

    // A sphere of radius 0.7 (not the default 0.5) with its collider offset 0.5 along x, mass 2: 0.4 m r^2 = 0.392, inverse 2.5510.
    const auto sphere = registry.create();
    registry.emplace<TransformComponent>(sphere).position = glm::vec3(30.0f, 0.0f, 0.0f);
    {
        auto& collider = registry.emplace<SphereColliderComponent>(sphere);
        collider.radius = 0.7f;
        collider.center = glm::vec3(0.5f, 0.0f, 0.0f);
    }
    registry.emplace<RigidBodyComponent>(sphere).mass = 2.0f;
    CHECK(PhysicsSystem::AddImpulseAtPoint(registry, sphere, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(31.5f, 0.0f, 0.0f)));
    CHECK_MSG(std::fabs(registry.get<RigidBodyComponent>(sphere).angularVelocity.z - 1.0f / 0.392f) < 1.0e-3f, "a sphere of radius 0.7 with an offset collider: 1 / (0.4 m r^2) = 2.551 about z (not 5, not 3.83)");
    const auto scaled = registry.create();
    registry.emplace<TransformComponent>(scaled).position = glm::vec3(35.0f, 0.0f, 0.0f);
    registry.get<TransformComponent>(scaled).scale = glm::vec3(2.0f);
    registry.emplace<SphereColliderComponent>(scaled).radius = 0.5f;
    registry.emplace<RigidBodyComponent>(scaled).mass = 2.0f;
    CHECK(PhysicsSystem::AddAngularImpulse(registry, scaled, glm::vec3(0.0f, 0.0f, 1.0f)));
    CHECK_MSG(std::fabs(registry.get<RigidBodyComponent>(scaled).angularVelocity.z - 1.0f / 0.8f) < 1.0e-3f, "a sphere of radius 0.5 under a scale of 2 is a sphere of radius 1: 1 / (0.4 m r^2) = 1.25");

    // A hull whose bounds are 2 x 1 x 1 and centred at (1, 0.5, 0) from its origin: the box of its bounds, about its own centre. About y a box of 2 by 1 has m/12 (4 + 1) = 0.8333 (inverse 1.2).
    const auto hull = registry.create();
    registry.emplace<TransformComponent>(hull).position = glm::vec3(100.0f, 0.0f, 0.0f);
    registry.emplace<ConvexHullColliderComponent>(hull).sourcePath = wideObj();
    registry.emplace<RigidBodyComponent>(hull).mass = 2.0f;
    glm::mat3 inverse(0.0f);
    glm::vec3 centre(0.0f);
    CHECK_MSG(PhysicsSystem::WorldInverseInertia(registry, hull, inverse, centre), "the helper answers for the hull");
    CHECK_MSG(glm::length(centre - glm::vec3(101.0f, 0.5f, 0.0f)) < 1.0e-4f, "and its centre is the centre of the hull's bounds, (101, 0.5, 0)");
    CHECK_MSG(std::fabs(inverse[1][1] - 1.2f) < 1.0e-3f && std::fabs(inverse[0][0] - 1.0f / (2.0f / 12.0f * 2.0f)) < 1.0e-3f, "with the tensor of the box of its bounds (1.2 about y, 3 about x)");
    CHECK(PhysicsSystem::AddImpulseAtPoint(registry, hull, glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(102.0f, 0.5f, 0.0f)));
    CHECK_MSG(std::fabs(registry.get<RigidBodyComponent>(hull).angularVelocity.y + 1.2f) < 1.0e-3f, "a push 1 m along x from that centre spins it -1.2 about y");

    // A hull whose file is not there has no collider the solver would gather: no inertia, the push alone.
    const auto lost = registry.create();
    registry.emplace<TransformComponent>(lost).position = glm::vec3(110.0f, 0.0f, 0.0f);
    registry.emplace<ConvexHullColliderComponent>(lost).sourcePath = "no/such/hull.obj";
    registry.emplace<RigidBodyComponent>(lost).mass = 2.0f;
    inverse = glm::mat3(5.0f);
    centre = glm::vec3(5.0f);
    CHECK_MSG(!PhysicsSystem::WorldInverseInertia(registry, lost, inverse, centre), "a hull that did not load has no inertia");
    CHECK_MSG(inverse == glm::mat3(0.0f) && centre == glm::vec3(0.0f), "and the outputs say so, whatever they held");
    CHECK(PhysicsSystem::AddImpulseAtPoint(registry, lost, glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(111.0f, 0.0f, 0.0f)));
    CHECK_MSG(registry.get<RigidBodyComponent>(lost).velocity.z == 0.5f && registry.get<RigidBodyComponent>(lost).angularVelocity == glm::vec3(0.0f), "the push is made and nothing spins");
}

// What is not a body that can take an impulse takes none, says so, and leaves the outputs of the inertia helper zero (not what they held).
inline void testWhatCannotTakeAnImpulseIsRefusedAndTheOutputsAreZero() {
    entt::registry registry;
    setGravity(registry, glm::vec3(0.0f));
    glm::mat3 inverse(5.0f);
    glm::vec3 centre(5.0f);
    const auto zeroed = [&] { return inverse == glm::mat3(0.0f) && centre == glm::vec3(0.0f); };
    const auto garbage = [&] { inverse = glm::mat3(5.0f); centre = glm::vec3(5.0f); };

    CHECK_MSG(!PhysicsSystem::WorldInverseInertia(registry, entt::null, inverse, centre) && zeroed(), "no entity: false, outputs zero");
    const auto gone = registry.create();
    registry.destroy(gone);
    garbage();
    CHECK_MSG(!PhysicsSystem::WorldInverseInertia(registry, gone, inverse, centre) && zeroed(), "a destroyed entity: false, outputs zero");
    CHECK_MSG(!PhysicsSystem::AddImpulse(registry, gone, glm::vec3(1.0f)) && !PhysicsSystem::AddImpulseAtPoint(registry, gone, glm::vec3(1.0f), glm::vec3(0.0f)) &&
                  !PhysicsSystem::AddAngularImpulse(registry, gone, glm::vec3(1.0f)) && !PhysicsSystem::AddImpulse(registry, entt::null, glm::vec3(1.0f)),
              "and none of the three impulses is taken by it");

    // A rigid body with a collider and no transform has no place in the world.
    const auto placeless = registry.create();
    registry.emplace<BoxColliderComponent>(placeless);
    registry.emplace<RigidBodyComponent>(placeless);
    garbage();
    CHECK_MSG(!PhysicsSystem::WorldInverseInertia(registry, placeless, inverse, centre) && zeroed(), "no transform: false, outputs zero");
    CHECK_MSG(!PhysicsSystem::AddImpulse(registry, placeless, glm::vec3(1.0f)) && registry.get<RigidBodyComponent>(placeless).velocity == glm::vec3(0.0f), "and it is not pushed");
    // A collider that is no body.
    const auto scenery = registry.create();
    registry.emplace<TransformComponent>(scenery);
    registry.emplace<BoxColliderComponent>(scenery);
    garbage();
    CHECK_MSG(!PhysicsSystem::WorldInverseInertia(registry, scenery, inverse, centre) && zeroed(), "no rigid body: false, outputs zero");
    // A body with no collider has a place and a mass and no inertia: false for the helper.
    const auto bare = freeBody(registry, glm::vec3(5.0f, 0.0f, 0.0f));
    garbage();
    CHECK_MSG(!PhysicsSystem::WorldInverseInertia(registry, bare, inverse, centre) && zeroed(), "a body with no collider: false, outputs zero");

    // MoveKinematic and the radial impulse take nothing that is not what they ask for.
    CHECK_MSG(!PhysicsSystem::MoveKinematic(registry, entt::null, glm::vec3(1.0f), kStep) && !PhysicsSystem::MoveKinematic(registry, gone, glm::vec3(1.0f), kStep), "MoveKinematic: no entity, a destroyed one: false");
    const auto crate = dynamicBox(registry, glm::vec3(0.0f, 0.0f, 20.0f));
    CHECK_MSG(PhysicsSystem::AddRadialImpulse(registry, glm::vec3(0.0f, 0.0f, 20.0f), std::numeric_limits<float>::infinity(), 10.0f, 0.0f) == 0 && registry.get<RigidBodyComponent>(crate).velocity == glm::vec3(0.0f),
              "a radius that is not finite pushes nothing (it would be everything in the scene)");
    CHECK_MSG(PhysicsSystem::AddRadialImpulse(registry, glm::vec3(0.0f, 0.0f, 20.0f), 3.0f, 10.0f, 0.0f) == 1, "the same crate in a sphere of 3 is pushed (the control)");
    const auto trigger = dynamicBox(registry, glm::vec3(0.0f, 0.0f, 40.0f));
    registry.get<BoxColliderComponent>(trigger).isTrigger = true;
    CHECK_MSG(PhysicsSystem::AddRadialImpulse(registry, glm::vec3(0.0f, 0.0f, 40.0f), 3.0f, 10.0f, 0.0f) == 0 && registry.get<RigidBodyComponent>(trigger).velocity == glm::vec3(0.0f), "a trigger is not pushed by a blast");
}

// The partners list: no entity, no list; a pair of an entity with itself is no partner; a joint with nothing on its other end holds nothing apart.
inline void testIgnoredPartnersOfWhatIsNotThere() {
    entt::registry registry;
    setGravity(registry, glm::vec3(0.0f));
    const auto a = dynamicBox(registry, glm::vec3(0.0f));
    const auto b = dynamicBox(registry, glm::vec3(5.0f, 0.0f, 0.0f));
    std::vector<entt::entity> out{b};
    PhysicsSystem::CollectIgnoredPartners(registry, entt::null, out);
    const auto gone = registry.create();
    registry.destroy(gone);
    PhysicsSystem::CollectIgnoredPartners(registry, gone, out);
    CHECK_MSG(out == std::vector<entt::entity>{b}, "no entity and a destroyed one add nothing (and take nothing away)");

    // An exception that names an entity which is then destroyed: asked about the dead handle, nothing comes back (and the live partner is not told about a ghost).
    const auto doomed = dynamicBox(registry, glm::vec3(9.0f, 0.0f, 0.0f));
    PhysicsSystem::IgnoreCollision(registry, doomed, b);
    out.assign(1, b);
    registry.destroy(doomed);
    PhysicsSystem::CollectIgnoredPartners(registry, doomed, out);
    CHECK_MSG(out == std::vector<entt::entity>{b}, "a destroyed entity has no partners, though an exception still names its handle");
    registry.ctx().get<CollisionExceptions>().pairs.clear();

    // A stale exception of an entity with itself, as a hand-edited context could hold.
    registry.ctx().emplace<CollisionExceptions>().pairs.push_back(CollisionExceptions::KeyFor(a, a));
    out.clear();
    PhysicsSystem::CollectIgnoredPartners(registry, a, out);
    CHECK_MSG(out.empty(), "an entity is not its own partner");

    // A joint to nothing, and to something that is gone.
    auto& joint = registry.emplace<JointComponent>(a);
    joint.connectedBody = entt::null;
    PhysicsSystem::CollectIgnoredPartners(registry, a, out);
    CHECK_MSG(out.empty(), "a joint with no other end holds nothing apart (and the null entity is not a partner)");
    const auto other = registry.create();
    registry.emplace<TransformComponent>(other);
    registry.get<JointComponent>(a).connectedBody = other;
    registry.destroy(other);
    PhysicsSystem::CollectIgnoredPartners(registry, a, out);
    CHECK_MSG(out.empty(), "nor does one to something that has been destroyed");
}

// ---- Who the solver will not pair --------------------------------------------------------------------------------------------------------------------------------

inline void testIgnoredPartnersAreWhatTheSolverDrops() {
    entt::registry registry;
    setGravity(registry, glm::vec3(0.0f));
    const auto a = dynamicBox(registry, glm::vec3(0.0f));
    const auto b = dynamicBox(registry, glm::vec3(0.5f, 0.0f, 0.0f));
    const auto c = dynamicBox(registry, glm::vec3(0.0f, 0.5f, 0.0f));
    // Each question is asked of the same overlapping start: the three boxes put back where they were (a step pushes the overlap out, and a pair asked about twice would not touch the second time).
    const auto touches = [&](entt::entity x, entt::entity y) {
        registry.get<TransformComponent>(a).position = glm::vec3(0.0f);
        registry.get<TransformComponent>(b).position = glm::vec3(0.5f, 0.0f, 0.0f);
        registry.get<TransformComponent>(c).position = glm::vec3(0.0f, 0.5f, 0.0f);
        for (const auto e : {a, b, c}) {
            registry.get<RigidBodyComponent>(e).velocity = glm::vec3(0.0f);
            registry.get<RigidBodyComponent>(e).angularVelocity = glm::vec3(0.0f);
        }
        std::vector<PhysicsSystem::Contact> contacts;
        PhysicsSystem::Update(registry, kStep, &contacts);
        for (const auto& contact : contacts) {
            if ((contact.a == x && contact.b == y) || (contact.a == y && contact.b == x)) return true;
        }
        return false;
    };
    const auto partners = [&](entt::entity of) {
        std::vector<entt::entity> out;
        PhysicsSystem::CollectIgnoredPartners(registry, of, out);
        return out;
    };
    CHECK_MSG(partners(a).empty() && touches(a, b), "nothing ignored: no partners, and the pair touches");
    PhysicsSystem::IgnoreCollision(registry, a, b);
    CHECK_MSG(partners(a) == std::vector<entt::entity>{b} && partners(b) == std::vector<entt::entity>{a}, "an exception names the partner from either side");
    CHECK_MSG(!touches(a, b) && touches(a, c), "and the solver drops that pair and no other");
    PhysicsSystem::IgnoreCollision(registry, a, b, false);
    CHECK_MSG(partners(a).empty() && touches(a, b), "lifted, it is gone from both");

    // A joint holds a pair apart unless it lets the connected bodies collide, and not when it is off, broken or an end is switched off.
    auto& joint = registry.emplace<JointComponent>(c);
    joint.connectedBody = a;
    CHECK_MSG(partners(c) == std::vector<entt::entity>{a} && partners(a) == std::vector<entt::entity>{c}, "a joint holds its two bodies apart, from either end");
    CHECK_MSG(!touches(c, a), "which the solver does not pair");
    registry.get<JointComponent>(c).collideConnected = true;
    CHECK_MSG(partners(c).empty() && touches(c, a), "collideConnected lets them meet");
    registry.get<JointComponent>(c).collideConnected = false;
    registry.get<JointComponent>(c).enabled = false;
    CHECK_MSG(partners(c).empty(), "a disabled joint holds nothing apart");
    registry.get<JointComponent>(c).enabled = true;
    registry.get<JointComponent>(c).broken = true;
    CHECK_MSG(partners(c).empty(), "nor a broken one");
    registry.get<JointComponent>(c).broken = false;
    Activation::SetActive(registry, a, false);
    CHECK_MSG(partners(c).empty(), "nor one whose other end is switched off");
    Activation::SetActive(registry, a, true);

    // Sorted and unique, and APPENDED.
    PhysicsSystem::IgnoreCollision(registry, c, b);
    PhysicsSystem::IgnoreCollision(registry, c, a);   // the joint already names a
    std::vector<entt::entity> out{entt::null};
    PhysicsSystem::CollectIgnoredPartners(registry, c, out);
    CHECK_MSG(out.size() == 3 && out[0] == entt::null, "appended after what was there");
    CHECK_MSG(out[1] < out[2] && (out[1] == a || out[1] == b) && (out[2] == a || out[2] == b), "sorted, and a partner a joint and an exception both name is listed once");
}

inline void runS2PhysicsCases() {
    testGravityScaleScalesTheFall();
    testAGravityScaledBodyComesToRestAndSleeps();
    testMaxLinearSpeedAndMaxFallSpeedClampAfterGravity();
    testTheClampRunsAfterTheSolveForAnIntegrateAfterSolveBody();
    testAddImpulseDividesByMassWakesASleeperAndRespectsLocks();
    testTheImpulseInertiaIsTheSolversOwn();
    testAddImpulseAtPointSpinsABodyByTheSolversOwnInertia();
    testAddRadialImpulsePushesWhatTheSphereOverlapsAndFallsOff();
    testMoveKinematicIsTheHandWrittenExpressionToTheBit();
    testARiderOnALiftIsCarriedByTheTickNotTheSubstep();
    testLockToPlaneSetsTheLocksOfASideOnGame();
    testIgnoredPartnersAreWhatTheSolverDrops();
    testTheImpulseArmAndTensorAreThoseOfEachKindOfCollider();
    testWhatCannotTakeAnImpulseIsRefusedAndTheOutputsAreZero();
    testIgnoredPartnersOfWhatIsNotThere();
    if (!wideObj().empty()) std::remove(wideObj().c_str());
    if (!cubeObj().empty()) std::remove(cubeObj().c_str());
}

} // namespace s2

// The kinematic character controller (S2): CharacterController::Move and TrySetHeight, and the component and hash they ride on.
//
// What this holds, in the order it is written:
//
//  1. Hand scenes, each a closed form or a stated bound: standing on a floor and stopping at a wall (and the gap that is left), a ceiling, a 45 and a 60 degree ramp, an idle walker on a
//     30 degree slope for a thousand ticks (bit-stable), walking down it (floor snap) and jumping off it (not snapped), a step and a step under a low ceiling, a walker at 200 m/s against a
//     thin wall, a walker locked to a plane, a walker depenetrated from a wall it was put in, a crate that is pushed only when asked, and the walker's refusals.
//  2. The platform: a walker carried by a platform that moves, turns about a vertical axis, and ping-pongs (turnarounds included), at a 60 Hz and a 20 Hz tick, held in the platform's own
//     frame to 1e-3; a platform moved after the character, which lags one tick of its travel and no more; a parented floor, which carries nothing and says so once.
//  3. Whom it walks through: a partner the solver was told to ignore, and a body a joint holds apart, are not obstacles to the controller; the queries are unchanged and still see them.
//  4. THE REFERENCE: seeded random scenes of a sphere character, boxes and a random motion, through the controller and through a double-precision collide-and-slide written here from the
//     rules and from an analytic sphere-against-box sweep (nothing in common with the shape-cast layer), compared on the end position; and for capsules and boxes, properties that need no
//     reference (never inside what it walked into, reaches the end of a path that is clear, never goes further than it was asked).
//  5. The hash: the controller's state is state, folded only for an entity that has the component; two runs agree to the bit.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/CharacterController.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/Input.hpp"
#include "core/MovingPlatformSystem.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptRegistry.hpp"
#include "core/SimulationClock.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#include <glm/gtc/constants.hpp>

using namespace Supersonic;

namespace {

constexpr float kTick = 1.0f / 60.0f;

bool closeTo(float a, float b, float eps) { return std::fabs(a - b) <= eps; }
bool nearVec(const glm::vec3& a, const glm::vec3& b, float eps) { return glm::length(a - b) <= eps; }
bool sameBits(const glm::vec3& a, const glm::vec3& b) { return std::memcmp(&a, &b, sizeof(glm::vec3)) == 0; }

std::string str(const glm::vec3& v) {
    char text[96];
    std::snprintf(text, sizeof text, "(%.5f, %.5f, %.5f)", v.x, v.y, v.z);
    return text;
}

// ---- Scenes ---------------------------------------------------------------------------------------------------------------------------------------------------------

// A static box with its top face at y = top, centred on x and z at (cx, cz), size (sx, sy, sz): sy tall.
entt::entity slab(entt::registry& registry, const glm::vec3& centre, const glm::vec3& size, const glm::vec3& rotation = glm::vec3(0.0f)) {
    const entt::entity entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = centre;
    transform.rotation = rotation;
    registry.emplace<BoxColliderComponent>(entity).size = size;
    return entity;
}

// The ground: top face at y = 0.
entt::entity ground(entt::registry& registry) { return slab(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(120.0f, 1.0f, 120.0f)); }

enum class Kind { Capsule, Box, Sphere };

// A character at `position` (the collider's centre): a capsule of radius 0.4 and height 1.8 (0.9 from centre to feet), a box 0.8 x 1.8 x 0.8, or a sphere of radius 0.5.
entt::entity hero(entt::registry& registry, const glm::vec3& position, Kind kind = Kind::Capsule) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    registry.emplace<RigidBodyComponent>(entity).isKinematic = true;
    switch (kind) {
    case Kind::Capsule: {
        auto& capsule = registry.emplace<CapsuleColliderComponent>(entity);
        capsule.radius = 0.4f;
        capsule.height = 1.8f;
        break;
    }
    case Kind::Box: registry.emplace<BoxColliderComponent>(entity).size = glm::vec3(0.8f, 1.8f, 0.8f); break;
    case Kind::Sphere: registry.emplace<SphereColliderComponent>(entity).radius = 0.5f; break;
    }
    registry.emplace<CharacterControllerComponent>(entity);
    return entity;
}

CharacterControllerComponent& controllerOf(entt::registry& registry, entt::entity entity) { return registry.get<CharacterControllerComponent>(entity); }
const glm::vec3& positionOf(entt::registry& registry, entt::entity entity) { return registry.get<TransformComponent>(entity).position; }
bool groundedOf(entt::registry& registry, entt::entity entity) { return registry.get<CharacterControllerComponent>(entity).state.grounded; }

// The game's side of a controller: a velocity it keeps from tick to tick (what Move gives back, Godot's move_and_slide), gravity added each tick, and the horizontal wish written over it.
struct Pilot {
    entt::entity entity{entt::null};
    glm::vec3 velocity{0.0f};
    CharacterMoveResult last;
    float gravity{9.81f};
    bool steered{true};   // false: the horizontal velocity is whatever the controller gave back (a body sliding), and the wish is ignored
};

CharacterMoveResult step(entt::registry& registry, Pilot& pilot, const glm::vec3& wish, float tick = kTick) {
    if (pilot.steered) {
        pilot.velocity.x = wish.x;
        pilot.velocity.z = wish.z;
    }
    pilot.velocity.y -= pilot.gravity * tick;
    pilot.last = CharacterController::Move(registry, pilot.entity, pilot.velocity, tick);
    pilot.velocity = pilot.last.velocity;
    return pilot.last;
}

void settle(entt::registry& registry, Pilot& pilot, int ticks = 60) {
    for (int i = 0; i < ticks; ++i) step(registry, pilot, glm::vec3(0.0f));
}

// How deep the character's REAL collider is in anything it should not be in (the solver's own narrowphase, through the queries; partners it was told to ignore are not asked).
float penetrationOf(entt::registry& registry, entt::entity entity) {
    PhysicsShape shape;
    if (!PhysicsShape::OfEntity(registry, entity, shape)) return 0.0f;
    std::vector<entt::entity> partners;
    PhysicsSystem::CollectIgnoredPartners(registry, entity, partners);
    std::vector<PhysicsSystem::OverlapHit> hits;
    PhysicsSystem::OverlapShapeHits(registry, shape, hits, QueryFilter::ForMover(registry, entity));
    float deepest = 0.0f;
    for (const auto& hit : hits) {
        if (std::binary_search(partners.begin(), partners.end(), hit.entity)) continue;
        deepest = std::max(deepest, hit.depth);
    }
    return deepest;
}

std::vector<std::string> g_tempFiles;

const std::string& processTag() {
    static const std::string tag = std::to_string(static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count()));
    return tag;
}

// A prism of `ring` (xy) extruded `depth` along z, as an OBJ in the system's temp directory under a name of this process's own.
std::string prismObj(const std::vector<glm::vec2>& ring, float depth) {
    const size_t n = ring.size();
    const float half = depth * 0.5f;
    std::string obj = "# a collision prism\n";
    char line[96];
    for (const float z : {half, -half}) {
        for (const glm::vec2& p : ring) {
            std::snprintf(line, sizeof line, "v %.9g %.9g %.9g\n", p.x, p.y, z);
            obj += line;
        }
    }
    const auto face = [&](size_t a, size_t b, size_t c) {
        std::snprintf(line, sizeof line, "f %zu %zu %zu\n", a, b, c);
        obj += line;
    };
    for (size_t i = 1; i + 1 < n; ++i) face(1, 1 + i, 2 + i);
    for (size_t i = 1; i + 1 < n; ++i) face(n + 1, n + 2 + i, n + 1 + i);
    for (size_t i = 0; i < n; ++i) {
        const size_t j = (i + 1) % n;
        face(1 + i, n + 1 + j, 1 + j);
        face(1 + i, n + 1 + i, n + 1 + j);
    }
    return obj;
}

// A right-triangle ramp that rises `degrees` from the ground at x = 0, `run` long and 8 m wide in z: a hull collider whose slanted face is y = x tan(degrees).
entt::entity ramp(entt::registry& registry, float degrees, float run) {
    const float rise = run * std::tan(glm::radians(degrees));
    const std::string path = (std::filesystem::temp_directory_path() / ("supersonic_test_character_" + processTag() + "_ramp" + std::to_string(g_tempFiles.size()) + ".obj")).string();
    {
        std::ofstream out(path);
        out << prismObj({glm::vec2(0.0f, 0.0f), glm::vec2(run, 0.0f), glm::vec2(run, rise)}, 8.0f);
    }
    g_tempFiles.push_back(path);
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<ConvexHullColliderComponent>(entity).sourcePath = path;
    return entity;
}

// ================================================================================================
// 1. Hand scenes
// ================================================================================================

// Standing: grounded, the floor's normal and entity, a skin's gap above it. Walking into a wall: stops with a gap of one skin width, sets onWall with the wall's normal, never penetrates
// by more than a millimetre on any tick, and keeps the along-wall component of a diagonal walk.
void testAWalkerStandsOnAFloorAndStopsAtAWall() {
    entt::registry registry;
    const entt::entity floor = ground(registry);
    slab(registry, glm::vec3(5.0f, 2.0f, 0.0f), glm::vec3(1.0f, 4.0f, 30.0f));   // the wall: its face is x = 4.5
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(0.0f, 1.5f, 0.0f));
    settle(registry, pilot);
    const auto& state = controllerOf(registry, pilot.entity).state;
    CHECK_MSG(state.grounded, "standing on the floor: grounded");
    CHECK_MSG(state.floorEntity == floor, "on the floor it stands on");
    CHECK_MSG(nearVec(state.floorNormal, glm::vec3(0.0f, 1.0f, 0.0f), 1.0e-4f), "with the floor's normal " + str(state.floorNormal));
    CHECK_MSG(state.ticksSinceGrounded == 0u, "0 ticks since it was grounded");
    CHECK_MSG(closeTo(positionOf(registry, pilot.entity).y, 0.9f + 0.02f, 2.0e-3f), "a skin's gap above the floor: " + std::to_string(positionOf(registry, pilot.entity).y));
    CHECK_MSG(!state.onWall && !state.onCeiling, "no wall, no ceiling");

    float deepest = 0.0f;
    bool wallSeen = false;
    for (int i = 0; i < 120; ++i) {
        step(registry, pilot, glm::vec3(4.0f, 0.0f, 0.0f));
        deepest = std::max(deepest, penetrationOf(registry, pilot.entity));
        wallSeen = wallSeen || state.onWall;
    }
    const glm::vec3 at = positionOf(registry, pilot.entity);
    CHECK_MSG(closeTo(at.x, 4.5f - 0.4f - 0.02f, 2.0e-3f), "stopped a skin's width from the wall: x " + std::to_string(at.x));
    CHECK_MSG(wallSeen && state.onWall, "onWall");
    CHECK_MSG(nearVec(state.wallNormal, glm::vec3(-1.0f, 0.0f, 0.0f), 1.0e-3f), "with the wall's normal " + str(state.wallNormal));
    CHECK_MSG(deepest < 1.0e-3f, "never inside it by a millimetre (deepest " + std::to_string(deepest) + ")");
    CHECK_MSG(state.grounded, "and still grounded");
    CHECK_MSG(closeTo(pilot.velocity.x, 0.0f, 1.0e-4f), "the velocity it gives back has lost the part that went into the wall");

    const float z0 = positionOf(registry, pilot.entity).z;
    for (int i = 0; i < 60; ++i) step(registry, pilot, glm::vec3(4.0f, 0.0f, 3.0f));
    CHECK_MSG(closeTo(positionOf(registry, pilot.entity).z - z0, 3.0f, 0.02f), "walking diagonally into it, the along-wall part is kept: 3 m in a second");
    CHECK_MSG(closeTo(positionOf(registry, pilot.entity).x, 4.5f - 0.4f - 0.02f, 2.0e-3f), "and x stays where the wall stopped it");

    // Idle against it, a move that goes nowhere touches nothing: onWall says what THIS Move touched (ARCHITECTURE.md 7p), and grounded is probed so it holds.
    step(registry, pilot, glm::vec3(0.0f));
    CHECK_MSG(!state.onWall && state.grounded, "idle against the wall: onWall is false (nothing was touched), grounded is still true");
}

void testAHeadHitsTheCeilingAndKeepsSliding() {
    entt::registry registry;
    ground(registry);
    slab(registry, glm::vec3(0.0f, 3.5f, 0.0f), glm::vec3(30.0f, 1.0f, 30.0f));   // the ceiling: its underside is y = 3
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
    settle(registry, pilot, 10);
    pilot.velocity.y = 12.0f;
    bool sawCeiling = false;
    float x0 = positionOf(registry, pilot.entity).x;
    float topY = 0.0f;
    for (int i = 0; i < 40; ++i) {
        step(registry, pilot, glm::vec3(2.0f, 0.0f, 0.0f));
        if (controllerOf(registry, pilot.entity).state.onCeiling) {
            sawCeiling = true;
            CHECK_MSG(closeTo(pilot.velocity.y, 0.0f, 1.0e-3f) || pilot.velocity.y < 0.0f, "the upward speed is gone when the head meets it");
        }
        topY = std::max(topY, positionOf(registry, pilot.entity).y + 0.9f);
        CHECK_MSG(penetrationOf(registry, pilot.entity) < 1.0e-3f, "never inside the ceiling");
    }
    CHECK_MSG(sawCeiling, "onCeiling was set");
    CHECK_MSG(closeTo(topY, 3.0f - 0.02f, 3.0e-3f), "the head stopped a skin's width under it: " + std::to_string(topY));
    CHECK_MSG(positionOf(registry, pilot.entity).x - x0 > 0.9f, "and the horizontal motion went on: " + std::to_string(positionOf(registry, pilot.entity).x - x0) + " m in 40 ticks");
}

// A 45 degree hull ramp is walkable at the default limit of 46 and a 60 degree one is a wall.
void testAFortyFiveDegreeTileIsWalkableAtTheDefaultLimit() {
    {
        entt::registry registry;
        ground(registry);
        ramp(registry, 45.0f, 6.0f);   // its slanted face is y = x
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(-3.0f, 0.92f, 0.0f));
        settle(registry, pilot, 20);
        int onSlope = 0, ungrounded = 0;
        float slowest = 1.0e9f, fastest = 0.0f;
        glm::vec3 previous = positionOf(registry, pilot.entity);
        for (int i = 0; i < 150; ++i) {
            step(registry, pilot, glm::vec3(4.0f, 0.0f, 0.0f));
            const glm::vec3 now = positionOf(registry, pilot.entity);
            if (now.x > 1.0f && now.x < 5.0f) {
                ++onSlope;
                if (!groundedOf(registry, pilot.entity)) ++ungrounded;
                const float speed = glm::length(now - previous) / kTick;
                slowest = std::min(slowest, speed);
                fastest = std::max(fastest, speed);
            }
            previous = now;
        }
        CHECK_MSG(onSlope > 20, "the walker was on the ramp for a while (" + std::to_string(onSlope) + " ticks)");
        CHECK_MSG(ungrounded == 0, "grounded on every tick of the climb (" + std::to_string(ungrounded) + " ticks were not)");
        CHECK_MSG(slowest > 3.8f && fastest < 4.2f, "with constantSpeedOnSlope it climbs at the speed it walks on the flat, 4 m/s along the slope: " + std::to_string(slowest) + " to " + std::to_string(fastest));
        CHECK_MSG(positionOf(registry, pilot.entity).y > 3.5f, "and got to the top: y " + std::to_string(positionOf(registry, pilot.entity).y));
    }
    {
        // Without it the horizontal speed is what it is, and the climb is slower by the cosine.
        entt::registry registry;
        ground(registry);
        ramp(registry, 45.0f, 6.0f);
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(-3.0f, 0.92f, 0.0f));
        controllerOf(registry, pilot.entity).constantSpeedOnSlope = false;
        settle(registry, pilot, 20);
        for (int i = 0; i < 120; ++i) step(registry, pilot, glm::vec3(4.0f, 0.0f, 0.0f));
        CHECK_MSG(positionOf(registry, pilot.entity).x < 5.2f && positionOf(registry, pilot.entity).x > 2.0f, "with it off it is on the ramp and slower (x " + std::to_string(positionOf(registry, pilot.entity).x) + ")");
    }
    {
        // 60 degrees: a wall from the floor, and from the face of it a slide.
        entt::registry registry;
        ground(registry);
        ramp(registry, 60.0f, 3.0f);
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(-3.0f, 0.92f, 0.0f));
        settle(registry, pilot, 20);
        for (int i = 0; i < 120; ++i) step(registry, pilot, glm::vec3(4.0f, 0.0f, 0.0f));
        CHECK_MSG(positionOf(registry, pilot.entity).y < 1.2f, "a 60 degree ramp is not climbed (y " + std::to_string(positionOf(registry, pilot.entity).y) + ")");
        CHECK_MSG(controllerOf(registry, pilot.entity).state.onWall, "it is a wall to the walker");
        CHECK_MSG(groundedOf(registry, pilot.entity), "and the floor at its foot is still a floor");

        // Put on its face, the walker slides off: never grounded on it, and it goes down.
        entt::registry onTheFace;
        ground(onTheFace);
        ramp(onTheFace, 60.0f, 3.0f);
        Pilot slider;
        slider.steered = false;
        slider.entity = hero(onTheFace, glm::vec3(1.15f, 2.35f, 0.0f));
        int grounded = 0;
        const float startY = positionOf(onTheFace, slider.entity).y;
        for (int i = 0; i < 40; ++i) {
            step(onTheFace, slider, glm::vec3(0.0f));
            if (groundedOf(onTheFace, slider.entity) && positionOf(onTheFace, slider.entity).y > 1.0f) ++grounded;
        }
        CHECK_MSG(positionOf(onTheFace, slider.entity).y < startY - 0.5f, "put on a 60 degree face it slides down (y " + std::to_string(positionOf(onTheFace, slider.entity).y) + ")");
        CHECK_MSG(grounded == 0, "and is never grounded on it");
        CHECK_MSG(penetrationOf(onTheFace, slider.entity) < 1.0e-3f, "without going into it");
    }
}

// 1000 idle ticks on a 30 degree slope leave the position bit-stable (stopOnSlope), where the same walker with it off creeps; walking down it keeps the walker grounded on every tick (floor
// snap); a jump off it is not snapped back.
void testAnIdleWalkerOnASlopeDoesNotCreepAndSnapsDownAStaircaseOfSlope() {
    const auto onSlope = [](entt::registry& registry, bool stop) {
        ground(registry);
        ramp(registry, 30.0f, 8.0f);   // y = x tan 30
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(3.0f, 3.0f * std::tan(glm::radians(30.0f)) + 1.2f, 0.0f));
        controllerOf(registry, pilot.entity).stopOnSlope = stop;
        return pilot;
    };
    {
        entt::registry registry;
        Pilot pilot = onSlope(registry, true);
        settle(registry, pilot, 30);
        CHECK_MSG(groundedOf(registry, pilot.entity), "the walker is on the slope");
        const glm::vec3 settled = positionOf(registry, pilot.entity);
        bool stable = true;
        for (int i = 0; i < 1000; ++i) {
            step(registry, pilot, glm::vec3(0.0f));
            stable = stable && sameBits(positionOf(registry, pilot.entity), settled) && groundedOf(registry, pilot.entity);
        }
        CHECK_MSG(stable, "1000 idle ticks on 30 degrees: the position is bit-for-bit what it was, grounded on every one");
    }
    {
        entt::registry registry;
        Pilot pilot = onSlope(registry, false);
        settle(registry, pilot, 30);
        const glm::vec3 settled = positionOf(registry, pilot.entity);
        settle(registry, pilot, 120);
        CHECK_MSG(glm::length(positionOf(registry, pilot.entity) - settled) > 0.05f, "the control: with stopOnSlope off the same walker slides (it moved " + std::to_string(glm::length(positionOf(registry, pilot.entity) - settled)) + " m)");
    }
    {
        entt::registry registry;
        Pilot pilot = onSlope(registry, true);
        settle(registry, pilot, 30);
        int airborne = 0;
        for (int i = 0; i < 90; ++i) {
            step(registry, pilot, glm::vec3(-2.5f, 0.0f, 0.0f));
            if (!groundedOf(registry, pilot.entity)) ++airborne;
        }
        CHECK_MSG(airborne == 0, "walking down it stays grounded on every tick (" + std::to_string(airborne) + " ticks were not)");
        CHECK_MSG(positionOf(registry, pilot.entity).x < 3.0f - 1.5f, "and it went down it");
    }
    {
        entt::registry registry;
        Pilot pilot = onSlope(registry, true);
        settle(registry, pilot, 30);
        pilot.velocity.y = 6.0f;
        step(registry, pilot, glm::vec3(0.0f));
        int airborne = 0;
        for (int i = 0; i < 8; ++i) {
            step(registry, pilot, glm::vec3(0.0f));
            if (!groundedOf(registry, pilot.entity)) ++airborne;
        }
        CHECK_MSG(airborne == 8 && controllerOf(registry, pilot.entity).state.ticksSinceGrounded >= 8u, "a jump is not snapped back to the floor: eight airborne ticks, ticksSinceGrounded counts them");
    }
}

// A step of 0.25 m is climbed with stepHeight 0.3 and is a wall with 0.2; with a ceiling that leaves the head no room above the step it is refused, and the same step without the ceiling is climbed.
void testAStepIsClimbedWithinTheOffsetAndRefusedAboveIt() {
    const auto walkAtStep = [](float stepHeight, bool lowCeiling) {
        entt::registry registry;
        ground(registry);
        slab(registry, glm::vec3(6.5f, 0.125f, 0.0f), glm::vec3(7.0f, 0.25f, 20.0f));   // the step: x 3 to 10, top 0.25
        if (lowCeiling) slab(registry, glm::vec3(6.5f, 2.15f, 0.0f), glm::vec3(7.0f, 0.5f, 20.0f));   // its underside is y = 1.9: 1.65 over the step, 1.84 needed (and 1.9 over the floor, where it fits)
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
        controllerOf(registry, pilot.entity).stepHeight = stepHeight;
        settle(registry, pilot, 10);
        for (int i = 0; i < 120; ++i) step(registry, pilot, glm::vec3(3.0f, 0.0f, 0.0f));
        return std::make_pair(positionOf(registry, pilot.entity), controllerOf(registry, pilot.entity).state.onWall);
    };
    const auto climbed = walkAtStep(0.3f, false);
    CHECK_MSG(climbed.first.x > 5.0f && closeTo(climbed.first.y, 0.25f + 0.92f, 3.0e-3f), "stepHeight 0.3 climbs a step of 0.25: at " + str(climbed.first));
    // A round-bottomed capsule meets the step's EDGE before its face: the lower hemisphere (0.42 with the skin, its centre 0.5 above the capsule's centre) touches the corner of a step
    // 0.25 high when its centre is sqrt(0.42^2 - 0.17^2) = 0.384 short of it: x = 2.616.
    const auto refused = walkAtStep(0.2f, false);
    CHECK_MSG(closeTo(refused.first.x, 2.616f, 6.0e-3f) && refused.second && closeTo(refused.first.y, 0.92f, 3.0e-3f), "stepHeight 0.2 meets a step of 0.25 as a wall, at its edge: at " + str(refused.first));
    const auto off = walkAtStep(0.0f, false);
    CHECK_MSG(closeTo(off.first.x, 2.616f, 6.0e-3f) && closeTo(off.first.y, 0.92f, 3.0e-3f), "and with the offset off (the 2D default) it is a wall too: at " + str(off.first));
    const auto ceilinged = walkAtStep(0.3f, true);
    CHECK_MSG(closeTo(ceilinged.first.x, 2.616f, 6.0e-3f) && closeTo(ceilinged.first.y, 0.92f, 3.0e-3f), "with a low ceiling over the step it is refused, and the walker did not end up on it or under it: at " + str(ceilinged.first));
}

void testAFastWalkerCannotTunnelAThinWall() {
    entt::registry registry;
    ground(registry);
    slab(registry, glm::vec3(6.0f, 2.0f, 0.0f), glm::vec3(0.05f, 4.0f, 20.0f));
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
    settle(registry, pilot, 10);
    for (int i = 0; i < 30; ++i) {
        step(registry, pilot, glm::vec3(200.0f, 0.0f, 0.0f));
        CHECK_MSG(positionOf(registry, pilot.entity).x < 6.0f, "tick " + std::to_string(i) + ": still in front of the wall");
    }
    CHECK_MSG(closeTo(positionOf(registry, pilot.entity).x, 6.0f - 0.025f - 0.4f - 0.02f, 2.0e-3f), "200 m/s ends a skin's width in front of a 5 cm wall: " + std::to_string(positionOf(registry, pilot.entity).x));
}

// With lockPosition on z the z coordinate is bit-identical to 0 after 600 ticks of diagonal input past obstacles with slanted faces: the controller applies the lock a kinematic body does not.
void testAPlaneLockedWalkerNeverLeavesItsPlane() {
    entt::registry registry;
    ground(registry);
    slab(registry, glm::vec3(4.0f, 1.0f, 0.0f), glm::vec3(1.0f, 2.0f, 6.0f), glm::vec3(0.0f, 0.5f, 0.0f));   // turned about y: its face has a z component
    slab(registry, glm::vec3(-4.0f, 1.0f, 1.0f), glm::vec3(1.0f, 2.0f, 6.0f), glm::vec3(0.0f, -0.7f, 0.0f));
    ramp(registry, 30.0f, 4.0f);
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(0.0f, 2.0f, 0.0f));
    RigidBodyComponent::LockToPlane(registry.get<RigidBodyComponent>(pilot.entity));
    bool exactlyZero = true;
    uint32_t seed = 12345u;
    const auto next = [&seed]() {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<float>(seed >> 8) / 16777216.0f;
    };
    for (int i = 0; i < 600; ++i) {
        const float wishX = 8.0f * next() - 4.0f;
        const float wishZ = 8.0f * next() - 4.0f;
        const glm::vec3 wish(wishX, 0.0f, wishZ);
        if (i % 90 == 45) pilot.velocity.y = 7.0f;
        step(registry, pilot, wish);
        const float z = positionOf(registry, pilot.entity).z;
        exactlyZero = exactlyZero && z == 0.0f && !std::signbit(z);
    }
    CHECK_MSG(exactlyZero, "z is +0.0f on every one of 600 ticks of diagonal input (it was " + std::to_string(positionOf(registry, pilot.entity).z) + ")");
    CHECK_MSG(std::fabs(positionOf(registry, pilot.entity).x) > 0.1f || std::fabs(positionOf(registry, pilot.entity).y) > 0.1f, "and the walker did move in the plane");
    CHECK_MSG(registry.get<RigidBodyComponent>(pilot.entity).velocity.z == 0.0f, "and the velocity it wrote has no z");
}

// Put 0.1 m inside a wall it is out within a tick or two and never ends on the far side; a walker deeper in is pushed out of the NEARER face, and never more than the bound in a tick.
void testStartingInsideAWallIsDepenetrated() {
    entt::registry registry;
    ground(registry);
    slab(registry, glm::vec3(2.5f, 2.0f, 0.0f), glm::vec3(1.0f, 4.0f, 20.0f));   // x 2 to 3
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(1.7f, 0.92f, 0.0f));   // 0.1 inside the face at x = 2
    pilot.gravity = 0.0f;
    float deepestTrail = penetrationOf(registry, pilot.entity);
    CHECK_MSG(deepestTrail > 0.09f, "the control: it starts 0.1 m inside (" + std::to_string(deepestTrail) + ")");
    step(registry, pilot, glm::vec3(0.0f));
    step(registry, pilot, glm::vec3(0.0f));
    CHECK_MSG(penetrationOf(registry, pilot.entity) < 1.0e-3f, "out within two ticks");
    CHECK_MSG(closeTo(positionOf(registry, pilot.entity).x, 2.0f - 0.4f - 0.02f, 3.0e-3f), "by the way it came in (the face's normal), to a skin's width: x " + std::to_string(positionOf(registry, pilot.entity).x));

    entt::registry deep;
    ground(deep);
    slab(deep, glm::vec3(2.5f, 2.0f, 0.0f), glm::vec3(1.0f, 4.0f, 20.0f));
    Pilot buried;
    buried.entity = hero(deep, glm::vec3(2.3f, 0.92f, 0.0f));   // the centre is 0.3 inside: the nearer face is x = 2
    buried.gravity = 0.0f;
    float biggest = 0.0f;
    float previousX = positionOf(deep, buried.entity).x;
    for (int i = 0; i < 20; ++i) {
        step(deep, buried, glm::vec3(0.0f));
        biggest = std::max(biggest, std::fabs(positionOf(deep, buried.entity).x - previousX));
        previousX = positionOf(deep, buried.entity).x;
    }
    CHECK_MSG(positionOf(deep, buried.entity).x < 2.0f, "a walker whose centre is inside is pushed out of the nearer face and does not cross the wall: x " + std::to_string(positionOf(deep, buried.entity).x));
    CHECK_MSG(biggest <= 0.5f + 1.0e-3f, "and by no more than the bound in a tick (" + std::to_string(biggest) + ")");
    CHECK_MSG(penetrationOf(deep, buried.entity) < 1.0e-3f, "and is out of it");
}

// Put inside a wall and WALKING (a motion that goes on into it): the in-loop way out, bounded just as the idle one is.
void testAWalkerPutInsideAWallIsPushedOutWhileItWalks() {
    entt::registry registry;
    ground(registry);
    slab(registry, glm::vec3(2.5f, 2.0f, 0.0f), glm::vec3(1.0f, 4.0f, 20.0f));
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(2.3f, 0.92f, 0.0f));
    pilot.gravity = 0.0f;
    float biggest = 0.0f;
    float previousX = positionOf(registry, pilot.entity).x;
    for (int i = 0; i < 10; ++i) {
        step(registry, pilot, glm::vec3(3.0f, 0.0f, 0.0f));
        biggest = std::max(biggest, std::fabs(positionOf(registry, pilot.entity).x - previousX));
        previousX = positionOf(registry, pilot.entity).x;
    }
    CHECK_MSG(biggest <= 0.5f + 1.0e-3f, "pushed out by no more than the bound in one tick even with a motion to make (" + std::to_string(biggest) + ")");
    CHECK_MSG(positionOf(registry, pilot.entity).x < 2.0f && penetrationOf(registry, pilot.entity) < 1.0e-3f, "and out of the nearer face, not through the wall: x " + std::to_string(positionOf(registry, pilot.entity).x));
}

// A character that is FALLING and a few centimetres above a floor is not snapped onto it: the snap is for one that was standing. (It would otherwise be pulled down 6 cm in a tick.)
void testAFallingCharacterIsNotSnappedToTheFloorBelowIt() {
    entt::registry registry;
    ground(registry);
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(0.0f, 0.98f, 0.0f));   // 6 cm above where it would stand
    step(registry, pilot, glm::vec3(0.0f));
    CHECK_MSG(positionOf(registry, pilot.entity).y > 0.97f, "one tick of falling moves it by the fall, not by the snap distance (y " + std::to_string(positionOf(registry, pilot.entity).y) + ")");
    CHECK_MSG(!groundedOf(registry, pilot.entity), "and it is not grounded yet");
    for (int i = 0; i < 20; ++i) step(registry, pilot, glm::vec3(0.0f));
    CHECK_MSG(groundedOf(registry, pilot.entity) && closeTo(positionOf(registry, pilot.entity).y, 0.92f, 2.0e-3f), "it lands, and then it stands");
}

// A crate is a plain obstacle with pushImpulse 0; with pushImpulse above 0 it takes pushImpulse x (the speed it is run into at) of impulse along the way the walker is going, once per hit.
void testAWalkerPushesACrateOnlyWhenAsked() {
    const auto run = [](float pushImpulse, float& crateVelocityAtFirstHit, float& crateX, float& heroX) {
        entt::registry registry;
        ground(registry);
        const entt::entity crate = registry.create();
        registry.emplace<TransformComponent>(crate).position = glm::vec3(3.0f, 0.5f, 0.0f);
        registry.emplace<BoxColliderComponent>(crate);
        registry.emplace<RigidBodyComponent>(crate).mass = 2.0f;
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
        controllerOf(registry, pilot.entity).pushImpulse = pushImpulse;
        settle(registry, pilot, 10);
        crateVelocityAtFirstHit = -1.0f;
        for (int i = 0; i < 150; ++i) {
            step(registry, pilot, glm::vec3(3.0f, 0.0f, 0.0f));
            if (crateVelocityAtFirstHit < 0.0f && registry.get<RigidBodyComponent>(crate).velocity.x != 0.0f) crateVelocityAtFirstHit = registry.get<RigidBodyComponent>(crate).velocity.x;
            const SolverSettings::Substep plan = SolverSettings{}.Substeps(kTick);
            for (int s = 0; s < plan.count; ++s) PhysicsSystem::Update(registry, plan.step);
        }
        crateX = registry.get<TransformComponent>(crate).position.x;
        heroX = positionOf(registry, pilot.entity).x;
    };
    float v = 0.0f, crateX = 0.0f, heroX = 0.0f;
    run(0.0f, v, crateX, heroX);
    CHECK_MSG(closeTo(crateX, 3.0f, 2.0e-2f), "pushImpulse 0: the crate stays where it is (x " + std::to_string(crateX) + ")");
    CHECK_MSG(heroX < 3.0f - 0.5f - 0.4f + 0.01f, "and the walker is stopped by it (x " + std::to_string(heroX) + ")");
    run(2.0f, v, crateX, heroX);
    CHECK_MSG(closeTo(v, 3.0f, 0.05f), "pushImpulse 2: the crate's first velocity is 2 kg x 3 m/s / its 2 kg mass = 3 m/s (" + std::to_string(v) + ")");
    CHECK_MSG(crateX > 6.0f, "it is carried well away (x " + std::to_string(crateX) + ")");
    CHECK_MSG(heroX > 3.0f, "and the walker follows it (x " + std::to_string(heroX) + ")");
}

// A character put closer to the floor than its skin is left where it was put: its REAL collider is clear of it, and the cast's own band (the skin plus a millimetre) calls the fattened one
// touching and not overlapping. One put a centimetre INSIDE the floor is pushed out (the depenetration test above). Idle, with gravity off so that nothing but the band decides.
void testACharacterWithinItsSkinOfTheFloorIsLeftWhereItIsPut() {
    entt::registry registry;
    ground(registry);
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(0.0f, 0.9f + 0.01f, 0.0f));   // a gap of 1 cm: half the skin
    pilot.gravity = 0.0f;
    const glm::vec3 put = positionOf(registry, pilot.entity);
    for (int i = 0; i < 5; ++i) step(registry, pilot, glm::vec3(0.0f));
    CHECK_MSG(sameBits(positionOf(registry, pilot.entity), put), "within the skin of the floor and idle: not moved (" + str(positionOf(registry, pilot.entity)) + ")");
    CHECK_MSG(groundedOf(registry, pilot.entity), "and grounded on it");
}

// The floor snap has a dead band: a standing character whose fattened collider is a fraction of a millimetre off the floor (not at the contact exactly) is left where it is, bit for bit, and not
// moved by what is left of a cast's tolerance; one that is a centimetre off (a lip it walked off) is dropped onto it.
void testTheFloorSnapLeavesAFractionOfAMillimetreAlone() {
    {
        entt::registry registry;
        ground(registry);
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.9f + 0.02f + 0.0005f, 0.0f));   // the fattened collider is 0.5 mm above the floor
        pilot.gravity = 0.0f;
        for (int i = 0; i < 3; ++i) step(registry, pilot, glm::vec3(0.0f));
        const glm::vec3 settled = positionOf(registry, pilot.entity);
        CHECK_MSG(groundedOf(registry, pilot.entity) && closeTo(settled.y, 0.9f + 0.02f + 0.0005f, 1.0e-7f), "half a millimetre off the contact: grounded, and left where it is (y " + std::to_string(settled.y) + ")");
    }
    {
        entt::registry registry;
        ground(registry);
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.9f + 0.02f, 0.0f));
        pilot.gravity = 0.0f;
        settle(registry, pilot, 3);
        registry.get<TransformComponent>(pilot.entity).position.y += 0.05f;   // lifted 5 cm by something else (an edit) and then asked to stand
        step(registry, pilot, glm::vec3(0.0f));
        step(registry, pilot, glm::vec3(0.0f));
        CHECK_MSG(closeTo(positionOf(registry, pilot.entity).y, 0.92f, 2.0e-3f), "5 cm up, grounded the tick before, within the snap distance: dropped back onto the floor (y " + std::to_string(positionOf(registry, pilot.entity).y) + ")");
    }
}

// Pushed out of a wall, the character touches it: onWall for the tick; and with its position locked to a plane, the way out is along the plane (a wall turned about y has a normal with a z part).
void testThePushOutIsASurfaceItTouchesAndKeepsThePlane() {
    {
        entt::registry registry;
        ground(registry);
        slab(registry, glm::vec3(2.5f, 2.0f, 0.0f), glm::vec3(1.0f, 4.0f, 20.0f));
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(1.7f, 0.92f, 0.0f));
        pilot.gravity = 0.0f;
        step(registry, pilot, glm::vec3(0.0f));
        CHECK_MSG(controllerOf(registry, pilot.entity).state.onWall && glm::length(controllerOf(registry, pilot.entity).state.wallNormal - glm::vec3(-1.0f, 0.0f, 0.0f)) < 1.0e-4f, "the wall it was pushed out of is a wall it touched");
    }
    {
        entt::registry registry;
        ground(registry);
        slab(registry, glm::vec3(2.5f, 2.0f, 0.0f), glm::vec3(1.0f, 4.0f, 20.0f), glm::vec3(0.0f, 0.5f, 0.0f));   // turned about y: its face has a z part
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(1.8f, 0.92f, 0.0f));
        RigidBodyComponent::LockToPlane(registry.get<RigidBodyComponent>(pilot.entity));
        pilot.gravity = 0.0f;
        const float before = penetrationOf(registry, pilot.entity);
        for (int i = 0; i < 4; ++i) step(registry, pilot, glm::vec3(0.0f));
        CHECK_MSG(before > 0.01f, "the control: it starts inside the turned wall (" + std::to_string(before) + ")");
        CHECK_MSG(positionOf(registry, pilot.entity).z == 0.0f && !std::signbit(positionOf(registry, pilot.entity).z), "and is pushed out along its plane: z is +0");
        CHECK_MSG(penetrationOf(registry, pilot.entity) < before, "(out of it, or on the way)");
    }
}

// ================================================================================================
// 2. The platform
// ================================================================================================

struct Lift {
    entt::entity entity{entt::null};
};

// A kinematic platform, 8 x 0.5 x 8, its top at y = 0.
Lift makeLift(entt::registry& registry, entt::entity hint = entt::null) {
    Lift lift;
    lift.entity = hint == entt::null ? registry.create() : registry.create(hint);
    registry.emplace<TransformComponent>(lift.entity).position = glm::vec3(0.0f, -0.25f, 0.0f);
    registry.emplace<BoxColliderComponent>(lift.entity).size = glm::vec3(8.0f, 0.5f, 8.0f);
    registry.emplace<RigidBodyComponent>(lift.entity).isKinematic = true;
    return lift;
}

// The character's offset in the platform's own frame.
glm::vec3 localOf(entt::registry& registry, const Lift& lift, entt::entity who) {
    const glm::mat4 model = registry.get<TransformComponent>(lift.entity).getModelMatrix();
    return glm::vec3(glm::inverse(model) * glm::vec4(positionOf(registry, who), 1.0f));
}

enum class Motion { Constant, PingPong, Spin };

// One tick of a platform's motion, by MoveKinematic (and, for a spin, by writing the pose the way a game that turns a platform does: there is no RotateKinematic). Returns its velocity.
void movePlatform(entt::registry& registry, Lift& lift, Motion motion, int tickIndex, float tick) {
    auto& transform = registry.get<TransformComponent>(lift.entity);
    switch (motion) {
    case Motion::Constant:
        PhysicsSystem::MoveKinematic(registry, lift.entity, transform.position + glm::vec3(2.0f * tick, 0.0f, 0.0f), tick);
        break;
    case Motion::PingPong: {
        // 2 m/s between x = -3 and x = +3 (a triangle wave: 6 m out, 6 m back), turning at the ends; tick -1 is x = -3.
        const float travelled = std::fmod(2.0f * tick * static_cast<float>(tickIndex + 1), 12.0f);
        const float x = -3.0f + (travelled < 6.0f ? travelled : 12.0f - travelled);
        PhysicsSystem::MoveKinematic(registry, lift.entity, glm::vec3(x, transform.position.y, 0.0f), tick);
        break;
    }
    case Motion::Spin:
        transform.rotation.y += 1.0f * tick;
        registry.get<RigidBodyComponent>(lift.entity).angularVelocity = glm::vec3(0.0f, 1.0f, 0.0f);
        break;
    }
}

// A walker rides the platform, which is moved BEFORE the character's Move in each tick: its offset in the platform's frame stays within 1e-3 of where it began over 300 ticks, whatever the
// platform does and however many solver steps the tick has, and floorVelocity says how the floor moved.
void testAWalkerRidesAMovingAndARotatingPlatform() {
    struct Case {
        const char* name;
        Motion motion;
        float tick;
        glm::vec3 start;
        float liftX;
    };
    const Case cases[] = {
        {"a platform at 2 m/s, 60 Hz", Motion::Constant, 1.0f / 60.0f, glm::vec3(0.0f, 0.92f, 0.0f), 0.0f},
        {"a platform at 2 m/s, 20 Hz", Motion::Constant, 1.0f / 20.0f, glm::vec3(0.0f, 0.92f, 0.0f), 0.0f},
        {"a ping-pong platform with its turnarounds, 60 Hz", Motion::PingPong, 1.0f / 60.0f, glm::vec3(-3.0f, 0.92f, 0.0f), -3.0f},
        {"a platform spinning at 1 rad/s with the walker 3 m from the pivot, 60 Hz", Motion::Spin, 1.0f / 60.0f, glm::vec3(3.0f, 0.92f, 0.0f), 0.0f},
        {"a platform spinning at 1 rad/s with the walker 3 m from the pivot, 20 Hz", Motion::Spin, 1.0f / 20.0f, glm::vec3(3.0f, 0.92f, 0.0f), 0.0f},
    };
    for (const Case& c : cases) {
        entt::registry registry;
        Lift lift = makeLift(registry);
        registry.get<TransformComponent>(lift.entity).position.x = c.liftX;
        Pilot pilot;
        pilot.entity = hero(registry, c.start);
        for (int i = 0; i < 10; ++i) step(registry, pilot, glm::vec3(0.0f), c.tick);
        CHECK_MSG(groundedOf(registry, pilot.entity) && controllerOf(registry, pilot.entity).state.floorEntity == lift.entity, std::string(c.name) + ": it stands on the platform");
        const glm::vec3 local0 = localOf(registry, lift, pilot.entity);
        float worst = 0.0f;
        float velocityError = 0.0f;
        glm::vec3 platformBefore = registry.get<TransformComponent>(lift.entity).position;
        for (int t = 0; t < 300; ++t) {
            platformBefore = registry.get<TransformComponent>(lift.entity).position;
            movePlatform(registry, lift, c.motion, t, c.tick);
            step(registry, pilot, glm::vec3(0.0f), c.tick);
            worst = std::max(worst, glm::length(localOf(registry, lift, pilot.entity) - local0));
            if (c.motion != Motion::Spin) {
                const glm::vec3 expected = (registry.get<TransformComponent>(lift.entity).position - platformBefore) / c.tick;
                velocityError = std::max(velocityError, glm::length(controllerOf(registry, pilot.entity).state.floorVelocity - expected));
            }
            if (!groundedOf(registry, pilot.entity)) { worst = 1.0e9f; break; }
        }
        CHECK_MSG(worst < 1.0e-3f, std::string(c.name) + ": its offset in the platform's frame stays within 1e-3 over 300 ticks (worst " + std::to_string(worst) + ")");
        if (c.motion != Motion::Spin) {
            CHECK_MSG(velocityError < 1.0e-3f, std::string(c.name) + ": floorVelocity is the platform's displacement over the tick / the tick (worst error " + std::to_string(velocityError) + ")");
        }
    }
    // A platform that does not move carries nothing, exactly: the idle walker is bit-stable on it.
    {
        entt::registry registry;
        Lift lift = makeLift(registry);
        (void)lift;
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(1.0f, 0.92f, 1.0f));
        settle(registry, pilot, 20);
        const glm::vec3 settled = positionOf(registry, pilot.entity);
        bool stable = true;
        for (int i = 0; i < 200; ++i) {
            step(registry, pilot, glm::vec3(0.0f));
            stable = stable && sameBits(positionOf(registry, pilot.entity), settled);
        }
        CHECK_MSG(stable, "a platform that stands still carries nothing, to the bit");
        CHECK_MSG(controllerOf(registry, pilot.entity).state.floorVelocity == glm::vec3(0.0f), "and floorVelocity is zero");
    }
    // inheritPlatformVelocity off: it stays where it is and the platform leaves from under it.
    {
        entt::registry registry;
        Lift lift = makeLift(registry);
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
        controllerOf(registry, pilot.entity).inheritPlatformVelocity = false;
        settle(registry, pilot, 10);
        for (int t = 0; t < 120; ++t) {
            movePlatform(registry, lift, Motion::Constant, t, kTick);
            step(registry, pilot, glm::vec3(0.0f));
        }
        CHECK_MSG(closeTo(positionOf(registry, pilot.entity).x, 0.0f, 1.0e-3f), "with inheritPlatformVelocity off the walker is left behind (x " + std::to_string(positionOf(registry, pilot.entity).x) + ")");
    }
}

// A character moved by something else between two ticks (a teleport) is not carried back to the floor point it remembers: the carry applies only to a character found where the last Move left it.
void testATeleportedRiderIsNotPulledBackToItsFloorPoint() {
    entt::registry registry;
    Lift lift = makeLift(registry);
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
    for (int i = 0; i < 10; ++i) step(registry, pilot, glm::vec3(0.0f));
    for (int t = 0; t < 5; ++t) {
        movePlatform(registry, lift, Motion::Constant, t, kTick);
        step(registry, pilot, glm::vec3(0.0f));
    }
    registry.get<TransformComponent>(pilot.entity).position.x += 2.0f;   // moved by the game, between ticks
    const float put = positionOf(registry, pilot.entity).x;
    movePlatform(registry, lift, Motion::Constant, 5, kTick);
    step(registry, pilot, glm::vec3(0.0f));
    CHECK_MSG(positionOf(registry, pilot.entity).x > put - 0.01f && positionOf(registry, pilot.entity).x < put + 0.01f, "the teleported rider stays where it was put (x " + std::to_string(positionOf(registry, pilot.entity).x) + " from " + std::to_string(put) + ")");
    movePlatform(registry, lift, Motion::Constant, 6, kTick);
    step(registry, pilot, glm::vec3(0.0f));
    CHECK_MSG(closeTo(positionOf(registry, pilot.entity).x, put + 2.0f * kTick, 5.0e-3f), "and is carried again from the next tick: the platform's move is the rider's");
}

// A platform moved AFTER the character's Move in a tick is followed one tick late: the offset deviates by at most one platform move (v x dt, 0.033 m at 2 m/s and 60 Hz) and never accumulates.
void testAPlatformMovedAfterTheCharacterLagsOneTickAndNoMore() {
    entt::registry registry;
    Lift lift = makeLift(registry);
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
    for (int i = 0; i < 10; ++i) step(registry, pilot, glm::vec3(0.0f));
    const glm::vec3 local0 = localOf(registry, lift, pilot.entity);
    float worst = 0.0f;
    for (int t = 0; t < 300; ++t) {
        step(registry, pilot, glm::vec3(0.0f));                       // the character first,
        movePlatform(registry, lift, Motion::Constant, t, kTick);    // then the platform
        worst = std::max(worst, glm::length(localOf(registry, lift, pilot.entity) - local0));
    }
    CHECK_MSG(worst <= 2.0f * kTick + 1.0e-3f, "the lag is at most one platform move: worst " + std::to_string(worst) + " against " + std::to_string(2.0f * kTick));
    CHECK_MSG(worst > 0.5f * 2.0f * kTick, "and it is there (the case would pass for a controller that carried exactly): worst " + std::to_string(worst));
    CHECK_MSG(glm::length(localOf(registry, lift, pilot.entity) - local0) <= 2.0f * kTick + 1.0e-3f, "and at the end it has not accumulated");
}

// A PARENTED floor is not carried (its world matrix is a per-frame cache, a parent's one step stale) and the controller says so once; a parented CHARACTER is refused.
void testAParentedFloorIsNotCarriedAndSaysSoOnce() {
    entt::registry registry;
    const entt::entity parent = registry.create();
    registry.emplace<TransformComponent>(parent);
    Lift lift = makeLift(registry, static_cast<entt::entity>(70002));   // a number no other case of this process has used: the log remembers numbers
    registry.emplace<HierarchyComponent>(lift.entity).parent = parent;
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
    const int atStart = CharacterController::LoggedWarnings();
    for (int i = 0; i < 10; ++i) step(registry, pilot, glm::vec3(0.0f));
    const int before = CharacterController::LoggedWarnings();
    CHECK_MSG(before - atStart == 1, "standing on a parented floor logs one line, when it is first found (" + std::to_string(before - atStart) + ")");
    CHECK_MSG(groundedOf(registry, pilot.entity), "it is grounded on the parented platform (the floor is a floor)");
    CHECK_MSG(controllerOf(registry, pilot.entity).state.floorEntity == entt::null, "but it does not track it");
    for (int t = 0; t < 60; ++t) {
        PhysicsSystem::MoveKinematic(registry, lift.entity, registry.get<TransformComponent>(lift.entity).position + glm::vec3(2.0f * kTick, 0.0f, 0.0f), kTick);
        step(registry, pilot, glm::vec3(0.0f));
    }
    CHECK_MSG(closeTo(positionOf(registry, pilot.entity).x, 0.0f, 1.0e-3f), "so the platform leaves from under it");
    CHECK_MSG(CharacterController::LoggedWarnings() == before, "and not again, however many ticks it stands there");

    entt::registry family;
    const entt::entity mother = family.create();
    family.emplace<TransformComponent>(mother);
    ground(family);
    const entt::entity child = hero(family, glm::vec3(0.0f, 0.92f, 0.0f));
    family.emplace<HierarchyComponent>(child).parent = mother;
    const CharacterMoveResult refused = CharacterController::Move(family, child, glm::vec3(1.0f, 0.0f, 0.0f), kTick);
    CHECK_MSG(refused.refused, "a parented character is refused");
    CHECK_MSG(positionOf(family, child) == glm::vec3(0.0f, 0.92f, 0.0f), "and not moved");
    const int logged = CharacterController::LoggedWarnings();
    CharacterController::Move(family, child, glm::vec3(1.0f, 0.0f, 0.0f), kTick);
    CHECK_MSG(CharacterController::LoggedWarnings() == logged, "and the second refusal logs nothing");
}

// ================================================================================================
// 3. Whom it walks through
// ================================================================================================

// THE DECISION (known limit 1 of the card): the solver does not pair two bodies S1's IgnoreCollision names, nor two a joint holds apart, and no query reads either. The controller does not
// stop at one: the one thing in the scene that stopped at a crate the game said to ignore would be the character. The queries are unchanged, which is held here as well: the same crate
// is still found by OverlapShape and by a shape cast while the controller walks through it.
void testTheControllerWalksThroughWhatTheSolverIsToldToIgnore() {
    const auto walk = [](entt::registry& registry, entt::entity who) {
        Pilot pilot;
        pilot.entity = who;
        for (int i = 0; i < 90; ++i) step(registry, pilot, glm::vec3(3.0f, 0.0f, 0.0f));
        return positionOf(registry, who).x;
    };
    const auto build = [](entt::registry& registry, entt::entity& crate, entt::entity& who) {
        ground(registry);
        crate = registry.create();
        registry.emplace<TransformComponent>(crate).position = glm::vec3(3.0f, 0.5f, 0.0f);
        registry.emplace<BoxColliderComponent>(crate);
        registry.emplace<RigidBodyComponent>(crate).isKinematic = true;
        who = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
    };
    {
        entt::registry registry;
        entt::entity crate, who;
        build(registry, crate, who);
        CHECK_MSG(walk(registry, who) < 3.0f - 0.5f - 0.4f + 0.01f, "the control: an ordinary crate stops the walker");
    }
    {
        entt::registry registry;
        entt::entity crate, who;
        build(registry, crate, who);
        PhysicsSystem::IgnoreCollision(registry, who, crate);
        CHECK_MSG(walk(registry, who) > 4.0f, "a crate the game told the solver to ignore is walked through");
        // The queries are unchanged: the same crate is still found.
        PhysicsShape shape;
        PhysicsShape::OfEntity(registry, who, shape);
        std::vector<entt::entity> found;
        QueryFilter filter = QueryFilter::ForMover(registry, who);
        shape.centre = glm::vec3(3.0f, 0.92f, 0.0f);
        PhysicsSystem::OverlapShape(registry, shape, found, filter);
        CHECK_MSG(std::find(found.begin(), found.end(), crate) != found.end(), "OverlapShape still finds it (the queries do not read the exceptions)");
        const ShapeCastHit hit = PhysicsSystem::ShapeCast(registry, PhysicsShape::MakeSphere(glm::vec3(0.0f, 0.5f, 0.0f), 0.3f), glm::vec3(6.0f, 0.0f, 0.0f), filter);
        CHECK_MSG(hit.hit && hit.entity == crate, "and so does a shape cast");
    }
    {
        entt::registry registry;
        entt::entity crate, who;
        build(registry, crate, who);
        PhysicsSystem::IgnoreCollision(registry, who, crate);
        PhysicsSystem::IgnoreCollision(registry, who, crate, false);
        CHECK_MSG(walk(registry, who) < 3.0f - 0.5f - 0.4f + 0.01f, "lifted, the exception stops the walker again");
    }
    {
        entt::registry registry;
        entt::entity crate, who;
        build(registry, crate, who);
        auto& joint = registry.emplace<JointComponent>(crate);
        joint.connectedBody = who;
        CHECK_MSG(walk(registry, who) > 4.0f, "a body a joint holds apart from the walker is walked through");
        registry.get<JointComponent>(crate).collideConnected = true;
        registry.get<CharacterControllerComponent>(who).state = CharacterControllerComponent::State{};
        registry.get<TransformComponent>(who).position = glm::vec3(0.0f, 0.92f, 0.0f);
        CHECK_MSG(walk(registry, who) < 3.0f - 0.5f - 0.4f + 0.01f, "and one whose joint lets the connected bodies collide is an obstacle");
    }
}

// ================================================================================================
// 4. Refusals and the small things
// ================================================================================================

void testWhatIsNotACharacterIsRefusedAndNothingChanges() {
    entt::registry registry;
    ground(registry);
    const glm::vec3 start(0.0f, 0.92f, 0.0f);
    const auto refusal = [&](entt::entity who, const glm::vec3& velocity, float dt, const std::string& why) {
        const glm::vec3 before = registry.valid(who) && registry.all_of<TransformComponent>(who) ? positionOf(registry, who) : glm::vec3(0.0f);
        const CharacterMoveResult result = CharacterController::Move(registry, who, velocity, dt);
        CHECK_MSG(result.refused, why + ": refused");
        if (registry.valid(who) && registry.all_of<TransformComponent>(who)) CHECK_MSG(sameBits(positionOf(registry, who), before), why + ": and nothing moved");
        CHECK_MSG(result.moved == glm::vec3(0.0f), why + ": moved is zero");
    };
    refusal(entt::null, glm::vec3(1.0f, 0.0f, 0.0f), kTick, "no entity");
    const entt::entity good = hero(registry, start);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    refusal(good, glm::vec3(nan, 0.0f, 0.0f), kTick, "a NaN velocity");
    refusal(good, glm::vec3(1.0f, 0.0f, 0.0f), nan, "a NaN tick");
    refusal(good, glm::vec3(std::numeric_limits<float>::infinity(), 0.0f, 0.0f), kTick, "an infinite velocity");

    const entt::entity noBody = hero(registry, start + glm::vec3(10.0f, 0.0f, 0.0f));
    registry.remove<RigidBodyComponent>(noBody);
    refusal(noBody, glm::vec3(1.0f, 0.0f, 0.0f), kTick, "no rigid body");
    const entt::entity dynamic = hero(registry, start + glm::vec3(20.0f, 0.0f, 0.0f));
    registry.get<RigidBodyComponent>(dynamic).isKinematic = false;
    refusal(dynamic, glm::vec3(1.0f, 0.0f, 0.0f), kTick, "a dynamic body");
    const entt::entity noController = hero(registry, start + glm::vec3(30.0f, 0.0f, 0.0f));
    registry.remove<CharacterControllerComponent>(noController);
    refusal(noController, glm::vec3(1.0f, 0.0f, 0.0f), kTick, "no controller");
    const entt::entity noCollider = hero(registry, start + glm::vec3(40.0f, 0.0f, 0.0f));
    registry.remove<CapsuleColliderComponent>(noCollider);
    refusal(noCollider, glm::vec3(1.0f, 0.0f, 0.0f), kTick, "no collider");
    const entt::entity off = hero(registry, start + glm::vec3(50.0f, 0.0f, 0.0f));
    Activation::SetActive(registry, off, false);
    refusal(off, glm::vec3(1.0f, 0.0f, 0.0f), kTick, "a switched-off entity");
    const entt::entity noTransform = registry.create();
    registry.emplace<RigidBodyComponent>(noTransform).isKinematic = true;
    registry.emplace<CapsuleColliderComponent>(noTransform);
    registry.emplace<CharacterControllerComponent>(noTransform);
    refusal(noTransform, glm::vec3(1.0f, 0.0f, 0.0f), kTick, "no transform");

    // A hull is a collider the controller does not stand on its own: refused with a log line (the character's collider is a capsule, a box or a sphere).
    const entt::entity hulled = registry.create();
    registry.emplace<TransformComponent>(hulled);
    registry.emplace<RigidBodyComponent>(hulled).isKinematic = true;
    registry.emplace<ConvexHullColliderComponent>(hulled);
    registry.emplace<CharacterControllerComponent>(hulled);
    refusal(hulled, glm::vec3(1.0f, 0.0f, 0.0f), kTick, "a hull collider");

    // dt <= 0 is a call that moves nothing and zeroes the body's velocity; the good character is still a character.
    registry.get<RigidBodyComponent>(good).velocity = glm::vec3(5.0f, 0.0f, 0.0f);
    const CharacterMoveResult still = CharacterController::Move(registry, good, glm::vec3(3.0f, 0.0f, 0.0f), 0.0f);
    CHECK_MSG(!still.refused && still.moved == glm::vec3(0.0f) && registry.get<RigidBodyComponent>(good).velocity == glm::vec3(0.0f), "a tick of 0 moves nothing and writes a zero velocity");
    CHECK_MSG(!CharacterController::Move(registry, good, glm::vec3(0.0f), kTick).refused, "and the character is a character");

    // The log: a refusal for a reason that is a mistake of the game's is logged once per entity and reason, not on every tick. The entity is one no other case of this process has used (the
    // log remembers an entity's number, and a fresh registry hands the low numbers out again), so that the count is exactly the lines this entity is owed.
    const entt::entity unlucky = registry.create(static_cast<entt::entity>(70001));
    registry.emplace<TransformComponent>(unlucky);
    registry.emplace<RigidBodyComponent>(unlucky).isKinematic = true;
    registry.emplace<CharacterControllerComponent>(unlucky);
    const int logged = CharacterController::LoggedWarnings();
    for (int i = 0; i < 20; ++i) CharacterController::Move(registry, unlucky, glm::vec3(1.0f, 0.0f, 0.0f), kTick);
    CHECK_MSG(CharacterController::LoggedWarnings() - logged == 1, "twenty refusals of one entity, for having no collider, log one line");
    const entt::entity mother = registry.create();
    registry.emplace<TransformComponent>(mother);
    registry.emplace<HierarchyComponent>(unlucky).parent = mother;
    for (int i = 0; i < 20; ++i) CharacterController::Move(registry, unlucky, glm::vec3(1.0f, 0.0f, 0.0f), kTick);
    CHECK_MSG(CharacterController::LoggedWarnings() - logged == 2, "and a second reason for the same entity is a second line (the reason is part of what is remembered)");
}

// "Up" is the controller's own: a character whose up is +z, in a world laid on its back, stands on a slab whose top is z = 0 and stops at a wall across x, and an up that is not a unit
// vector is the same direction (the length is taken out); one that is zero or not finite is the world's +y (the field says so), and the ordinary scene is then the same scene.
void testTheUpOfACharacterIsItsOwn() {
    entt::registry registry;
    slab(registry, glm::vec3(0.0f, 0.0f, -0.5f), glm::vec3(60.0f, 60.0f, 1.0f));   // a floor, its top at z = 0
    slab(registry, glm::vec3(6.0f, 0.0f, 3.0f), glm::vec3(1.0f, 60.0f, 8.0f));     // a wall, its face at x = 5.5
    const entt::entity who = hero(registry, glm::vec3(0.0f, 0.0f, 3.0f), Kind::Sphere);
    controllerOf(registry, who).up = glm::vec3(0.0f, 0.0f, 2.0f);
    glm::vec3 velocity(0.0f);
    const auto tick = [&](float walk) {
        velocity.x = walk;
        velocity.z -= 9.81f * kTick;
        const CharacterMoveResult result = CharacterController::Move(registry, who, velocity, kTick);
        velocity = result.velocity;
    };
    for (int i = 0; i < 60; ++i) tick(0.0f);
    CHECK_MSG(groundedOf(registry, who) && closeTo(positionOf(registry, who).z, 0.5f + 0.02f, 3.0e-3f), "up (0, 0, 2): it lands on the slab under it and stands a skin's width above it: at " + str(positionOf(registry, who)));
    CHECK_MSG(nearVec(controllerOf(registry, who).state.floorNormal, glm::vec3(0.0f, 0.0f, 1.0f), 1.0e-4f), "and the floor it stands on is the slab, whose normal is +z");
    for (int i = 0; i < 120; ++i) tick(4.0f);
    CHECK_MSG(controllerOf(registry, who).state.onWall && closeTo(positionOf(registry, who).x, 5.5f - 0.5f - 0.02f, 3.0e-3f), "it walks to the wall and stops a skin's width from it: at " + str(positionOf(registry, who)));
    CHECK_MSG(nearVec(controllerOf(registry, who).state.wallNormal, glm::vec3(-1.0f, 0.0f, 0.0f), 1.0e-4f) && groundedOf(registry, who), "the wall's normal is -x, and the floor is still under it");

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float infinity = std::numeric_limits<float>::infinity();
    for (const glm::vec3& degenerate : {glm::vec3(0.0f), glm::vec3(nan, 1.0f, 0.0f), glm::vec3(infinity, 0.0f, 0.0f), glm::vec3(0.0f, 5.0e-7f, 0.0f)}) {
        entt::registry open;
        ground(open);
        Pilot pilot;
        pilot.entity = hero(open, glm::vec3(0.0f, 0.92f, 0.0f));
        controllerOf(open, pilot.entity).up = degenerate;
        settle(open, pilot, 20);
        CHECK_MSG(groundedOf(open, pilot.entity) && closeTo(positionOf(open, pilot.entity).y, 0.92f, 2.0e-3f), "an up of " + str(degenerate) + " is the world's +y: the walker stands on the ground at " + str(positionOf(open, pilot.entity)));
        CHECK_MSG(CharacterController::TrySetHeight(open, pilot.entity, 1.0f) && closeTo(positionOf(open, pilot.entity).y, 0.52f, 2.0e-3f) && closeTo(positionOf(open, pilot.entity).x, 0.0f, 1.0e-6f),
                  "and a crouch keeps its feet where they were along it (" + str(positionOf(open, pilot.entity)) + ")");
    }
}

// A box has a flat bottom and no round edge to ride up on, so it meets a step with its face and the climb is the controller's own: a step within the offset is climbed, one a little above
// it and one a metre high are walls, and the box stops a skin's width from the face (the half of its width, 0.4, and the skin).
void testABoxClimbsTheStepsWithinTheOffsetAndNoOther() {
    for (const float height : {0.25f, 0.35f, 1.0f}) {
        entt::registry registry;
        ground(registry);
        slab(registry, glm::vec3(6.5f, height * 0.5f, 0.0f), glm::vec3(7.0f, height, 20.0f));   // the step: its face at x = 3
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f), Kind::Box);
        controllerOf(registry, pilot.entity).stepHeight = 0.3f;
        settle(registry, pilot, 10);
        for (int i = 0; i < 120; ++i) step(registry, pilot, glm::vec3(3.0f, 0.0f, 0.0f));
        const glm::vec3 at = positionOf(registry, pilot.entity);
        if (height < 0.3f) {
            CHECK_MSG(at.x > 5.0f && closeTo(at.y, height + 0.92f, 3.0e-3f), "a box climbs a step of " + std::to_string(height) + " with stepHeight 0.3: at " + str(at));
        } else {
            CHECK_MSG(closeTo(at.x, 3.0f - 0.4f - 0.02f, 4.0e-3f) && closeTo(at.y, 0.92f, 3.0e-3f) && controllerOf(registry, pilot.entity).state.onWall,
                      "a box meets a step of " + std::to_string(height) + " as a wall, a skin's width from its face: at " + str(at));
        }
    }
}

// The kinds of character: a box and a sphere stand, walk and stop at walls as the capsule does.
void testABoxAndASphereAreCharactersToo() {
    for (const Kind kind : {Kind::Box, Kind::Sphere}) {
        entt::registry registry;
        ground(registry);
        slab(registry, glm::vec3(5.0f, 2.0f, 0.0f), glm::vec3(1.0f, 4.0f, 30.0f));
        Pilot pilot;
        const float half = kind == Kind::Box ? 0.9f : 0.5f;
        const float reach = kind == Kind::Box ? 0.4f : 0.5f;
        pilot.entity = hero(registry, glm::vec3(0.0f, 1.5f, 0.0f), kind);
        settle(registry, pilot, 60);
        const std::string name = kind == Kind::Box ? "a box" : "a sphere";
        CHECK_MSG(groundedOf(registry, pilot.entity) && closeTo(positionOf(registry, pilot.entity).y, half + 0.02f, 2.0e-3f), name + " stands a skin's width above the floor: " + std::to_string(positionOf(registry, pilot.entity).y));
        for (int i = 0; i < 120; ++i) step(registry, pilot, glm::vec3(4.0f, 0.0f, 0.0f));
        CHECK_MSG(closeTo(positionOf(registry, pilot.entity).x, 4.5f - reach - 0.02f, 2.0e-3f), name + " stops a skin's width from the wall: " + std::to_string(positionOf(registry, pilot.entity).x));
        CHECK_MSG(penetrationOf(registry, pilot.entity) < 1.0e-3f, name + " is never inside it");
    }
}

// The crouch: shrinking always works and keeps the feet where they are; growing is refused under a low ceiling and accepted where there is room.
void testTrySetHeightKeepsTheFeetAndRefusesWhereThereIsNoRoom() {
    entt::registry registry;
    ground(registry);
    slab(registry, glm::vec3(10.0f, 1.9f, 0.0f), glm::vec3(6.0f, 0.4f, 6.0f));   // a low roof from x = 7 to 13, underside y = 1.7
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
    settle(registry, pilot, 10);
    const float feet = positionOf(registry, pilot.entity).y - 0.9f;
    CHECK_MSG(CharacterController::TrySetHeight(registry, pilot.entity, 1.0f), "crouching to 1.0 succeeds");
    CHECK_MSG(closeTo(registry.get<CapsuleColliderComponent>(pilot.entity).height, 1.0f, 1.0e-6f), "the capsule is 1.0 tall");
    CHECK_MSG(closeTo(positionOf(registry, pilot.entity).y - 0.5f, feet, 1.0e-4f), "with its feet where they were");
    step(registry, pilot, glm::vec3(0.0f));
    CHECK_MSG(groundedOf(registry, pilot.entity), "and it is still grounded");
    for (int i = 0; i < 150; ++i) step(registry, pilot, glm::vec3(3.0f, 0.0f, 0.0f));
    CHECK_MSG(positionOf(registry, pilot.entity).x > 7.45f, "it walks in under the roof, whose edge is at x = 7 (x " + std::to_string(positionOf(registry, pilot.entity).x) + ")");
    CHECK_MSG(!CharacterController::TrySetHeight(registry, pilot.entity, 1.8f), "standing up under a roof 1.7 above the floor, with a body 1.8 tall, is refused");
    CHECK_MSG(closeTo(registry.get<CapsuleColliderComponent>(pilot.entity).height, 1.0f, 1.0e-6f), "and nothing changed");
    for (int i = 0; i < 150; ++i) step(registry, pilot, glm::vec3(-3.0f, 0.0f, 0.0f));
    CHECK_MSG(CharacterController::TrySetHeight(registry, pilot.entity, 1.8f), "out in the open it stands up");
    CHECK_MSG(closeTo(positionOf(registry, pilot.entity).y - 0.9f, feet, 1.0e-4f), "with its feet where they were");
    CHECK_MSG(!CharacterController::TrySetHeight(registry, pilot.entity, std::numeric_limits<float>::quiet_NaN()) && !CharacterController::TrySetHeight(registry, pilot.entity, 0.5f), "NaN and a height under twice the radius are refused");
    CHECK_MSG(!CharacterController::TrySetHeight(registry, entt::null, 1.0f), "and so is no entity");
    const entt::entity box = hero(registry, glm::vec3(30.0f, 0.92f, 0.0f), Kind::Box);
    CHECK_MSG(!CharacterController::TrySetHeight(registry, box, 1.0f), "only a capsule has a height to set");
}

// A seeded generator of numbers the same on every compiler, for the scenes made by seed.
struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(seed * 6364136223846793005ull + 1442695040888963407ull) { next(); next(); }
    uint32_t next() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<uint32_t>(state >> 33);
    }
    double unit() { return static_cast<double>(next()) / 2147483648.0; }
    double range(double lo, double hi) { return lo + (hi - lo) * unit(); }
    int integer(int lo, int hi) { return lo + static_cast<int>(next() % static_cast<uint32_t>(hi - lo + 1)); }
    // Three draws in a fixed order. The arguments of a call are evaluated in whatever order the compiler likes (GCC from the right, Clang from the left), so a generator that draws inside one
    // would make other scenes on another compiler: the numbers a run prints would not be the numbers of the machine next to it.
    glm::vec3 vector(double lo, double hi) {
        const float x = static_cast<float>(range(lo, hi));
        const float y = static_cast<float>(range(lo, hi));
        const float z = static_cast<float>(range(lo, hi));
        return glm::vec3(x, y, z);
    }
};

// ================================================================================================
// 4b. What the statement-deletion sweep found nobody had asked (ARCHITECTURE.md 7p; docs/planning/2026-12-06-s2-mutants)
// ================================================================================================

// What is not an entity at all is refused and logs nothing (it is no mistake of the game's that can be told from the call); what is an entity and not a character logs one line, however often.
void testWhatIsNoEntityIsRefusedWithoutALogLine() {
    entt::registry registry;
    const int logged = CharacterController::LoggedWarnings();
    CHECK_MSG(CharacterController::Move(registry, entt::null, glm::vec3(1.0f, 0.0f, 0.0f), kTick).refused, "no entity is refused");
    const entt::entity gone = registry.create();
    registry.destroy(gone);
    CHECK_MSG(CharacterController::Move(registry, gone, glm::vec3(1.0f, 0.0f, 0.0f), kTick).refused, "a destroyed entity is refused");
    CHECK_MSG(!CharacterController::TrySetHeight(registry, gone, 1.0f), "and has no height");
    CHECK_MSG(CharacterController::LoggedWarnings() == logged, "and neither is a line in the log");
    const entt::entity plain = registry.create(static_cast<entt::entity>(70010));
    registry.emplace<TransformComponent>(plain);
    for (int i = 0; i < 5; ++i) CHECK_MSG(CharacterController::Move(registry, plain, glm::vec3(1.0f, 0.0f, 0.0f), kTick).refused, "an entity that is not a character is refused every time");
    CHECK_MSG(CharacterController::LoggedWarnings() - logged == 1, "and says so once (" + std::to_string(CharacterController::LoggedWarnings() - logged) + " lines)");
}

// A tick of 0 is a call that moves nothing: the velocity comes back exactly as it went in (no surface is taken out of it), and what the last real Move found is left as it was.
void testATickOfNothingChangesNothingAndHandsTheVelocityBack() {
    entt::registry registry;
    ground(registry);
    slab(registry, glm::vec3(5.0f, 2.0f, 0.0f), glm::vec3(1.0f, 4.0f, 30.0f));
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(3.0f, 0.92f, 0.0f));
    settle(registry, pilot, 5);
    for (int i = 0; i < 30; ++i) step(registry, pilot, glm::vec3(4.0f, 0.0f, 0.0f));
    const CharacterControllerComponent::State before = controllerOf(registry, pilot.entity).state;
    CHECK_MSG(before.onWall && before.grounded, "against the wall on the floor");
    const glm::vec3 at = positionOf(registry, pilot.entity);
    const glm::vec3 asked(3.0f, -5.0f, 0.25f);
    const CharacterMoveResult nothing = CharacterController::Move(registry, pilot.entity, asked, 0.0f);
    CHECK_MSG(!nothing.refused && nothing.slides == 0 && nothing.moved == glm::vec3(0.0f), "a tick of 0 is not refused, moves nothing and slides nowhere");
    CHECK_MSG(sameBits(nothing.velocity, asked), "and hands the velocity back exactly as it was asked (the wall and the floor take none of it out)");
    const CharacterControllerComponent::State after = controllerOf(registry, pilot.entity).state;
    CHECK_MSG(after.onWall == before.onWall && after.grounded == before.grounded && sameBits(after.wallNormal, before.wallNormal) && sameBits(after.floorNormal, before.floorNormal) &&
                  after.ticksSinceGrounded == before.ticksSinceGrounded && sameBits(after.lastPosition, before.lastPosition) && positionOf(registry, pilot.entity) == at,
              "and what it knew of the world is what it was");

    entt::registry air;
    const entt::entity flyer = hero(air, glm::vec3(0.0f, 10.0f, 0.0f));
    for (int i = 0; i < 3; ++i) CharacterController::Move(air, flyer, glm::vec3(0.0f, -1.0f, 0.0f), kTick);
    CHECK_MSG(controllerOf(air, flyer).state.ticksSinceGrounded == 3u, "three ticks in the air");
    CharacterController::Move(air, flyer, glm::vec3(0.0f, -1.0f, 0.0f), 0.0f);
    CHECK_MSG(controllerOf(air, flyer).state.ticksSinceGrounded == 3u, "a tick of 0 is not one of them");
}

// A position lock on x or y holds that axis as one on z does (the plane-locked walker of 2D games is z; a top-down game locks y).
void testALockedAxisIsNotMovedOnAnyOfTheThree() {
    for (int axis = 0; axis < 3; ++axis) {
        entt::registry registry;
        const entt::entity who = hero(registry, glm::vec3(0.0f, 10.0f, 0.0f));
        registry.get<RigidBodyComponent>(who).lockPosition[axis] = true;
        for (int i = 0; i < 12; ++i) CharacterController::Move(registry, who, glm::vec3(3.0f, 2.0f, 1.0f), kTick);
        const glm::vec3 at = positionOf(registry, who);
        const glm::vec3 started(0.0f, 10.0f, 0.0f);
        const std::string name = std::string("lock on ") + "xyz"[axis];
        CHECK_MSG(at[axis] == started[axis], name + ": that axis is where it was, to the bit (" + str(at) + ")");
        CHECK_MSG(registry.get<RigidBodyComponent>(who).velocity[axis] == 0.0f, name + ": and the body has no velocity along it");
        for (int other = 0; other < 3; ++other) {
            if (other == axis) continue;
            CHECK_MSG(std::fabs(at[other] - started[other]) > 0.02f, name + ": the others move (" + str(at) + ")");
        }
    }
}

// The controller's own band, not the scene's: a collider 5 mm off the floor has a collider fattened by the skin that is 15 mm into it, which is the character standing a skin's width
// above the floor (rounded a little), not an overlap to be pushed out of, though the scene's own band for a cast is 12 mm.
void testTheSkinIsAContactNotAnOverlapForAnyGapUpToTheSkin() {
    for (const float gap : {0.020f, 0.012f, 0.005f}) {
        entt::registry registry;
        ground(registry);
        const entt::entity who = hero(registry, glm::vec3(0.0f, 0.9f + gap, 0.0f));
        const glm::vec3 at = positionOf(registry, who);
        const CharacterMoveResult idle = CharacterController::Move(registry, who, glm::vec3(0.0f), kTick);
        CHECK_MSG(!idle.refused && positionOf(registry, who) == at && idle.moved == glm::vec3(0.0f), "a gap of " + std::to_string(gap * 1000.0f) + " mm: idle, it is left where it is (" + str(positionOf(registry, who)) + ")");
        CHECK_MSG(groundedOf(registry, who), "and it is grounded");
    }
}

// The hook a game gives Move (S35's one-way platforms are this): it is asked about every candidate after the controller's own filter, with the user pointer it was given, and a hit it
// rejects is walked through. The wall at 4.5 is rejected here and the one at 8 is not.
struct RejectOne {
    entt::entity entity{entt::null};
    int asked{0};
};
bool rejectOne(void* user, const ShapeCastHit& candidate) {
    auto* reject = static_cast<RejectOne*>(user);
    ++reject->asked;
    return candidate.entity != reject->entity;
}

void testTheGamesOwnHookDecidesWhatIsAnObstacle() {
    entt::registry registry;
    ground(registry);
    const entt::entity first = slab(registry, glm::vec3(5.0f, 2.0f, 0.0f), glm::vec3(1.0f, 4.0f, 30.0f));
    slab(registry, glm::vec3(8.5f, 2.0f, 0.0f), glm::vec3(1.0f, 4.0f, 30.0f));
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
    settle(registry, pilot, 10);
    RejectOne reject;
    reject.entity = first;
    CharacterMoveOptions options;
    options.accept = &rejectOne;
    options.acceptUser = &reject;
    for (int i = 0; i < 180; ++i) {
        pilot.velocity.x = 4.0f;
        pilot.velocity.y -= pilot.gravity * kTick;
        pilot.last = CharacterController::Move(registry, pilot.entity, pilot.velocity, kTick, options);
        pilot.velocity = pilot.last.velocity;
    }
    CHECK_MSG(reject.asked > 0, "the hook was asked");
    CHECK_MSG(closeTo(positionOf(registry, pilot.entity).x, 8.0f - 0.4f - 0.02f, 3.0e-3f), "the wall it rejected is walked through and the next one stops it: x " + std::to_string(positionOf(registry, pilot.entity).x));
    CHECK_MSG(groundedOf(registry, pilot.entity), "and it is standing");
}

// Two walls in one Move: the one reported is the most vertical, and of two equally vertical walls the one with the lower entity index, whichever was met first.
void testTheWallItReportsIsTheMostVerticalThenTheLowerEntity() {
    for (const bool xWallFirst : {true, false}) {
        entt::registry registry;
        ground(registry);
        entt::entity xWall = entt::null, zWall = entt::null;
        const auto makeX = [&] { xWall = slab(registry, glm::vec3(3.5f, 3.0f, 0.0f), glm::vec3(1.0f, 6.0f, 40.0f)); };   // its face at x = 3
        const auto makeZ = [&] { zWall = slab(registry, glm::vec3(0.0f, 3.0f, 3.5f), glm::vec3(40.0f, 6.0f, 1.0f)); };   // its face at z = 3
        if (xWallFirst) { makeX(); makeZ(); } else { makeZ(); makeX(); }
        const entt::entity who = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
        const glm::vec3 start = positionOf(registry, who);
        // One long Move (a second of it at 6 m/s along x and 3 along z): it meets the wall across x at x = 2.58 with z at 1.3, slides along it, and meets the wall across z.
        const CharacterMoveResult result = CharacterController::Move(registry, who, glm::vec3(6.0f, 0.0f, 3.0f), 1.0f);
        const auto& state = controllerOf(registry, who).state;
        const std::string name = xWallFirst ? "the lower entity is the one met first" : "the lower entity is the one met second";
        CHECK_MSG(result.slides == 2, name + ": it slid twice (" + std::to_string(result.slides) + ")");
        CHECK_MSG(sameBits(result.moved, positionOf(registry, who) - start), name + ": and moved is what the position moved by");
        CHECK_MSG(closeTo(positionOf(registry, who).x, 3.0f - 0.4f - 0.02f, 3.0e-3f) && closeTo(positionOf(registry, who).z, 3.0f - 0.4f - 0.02f, 3.0e-3f), name + ": in the corner of the two: " + str(positionOf(registry, who)));
        const glm::vec3 expected = xWallFirst ? glm::vec3(-1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 0.0f, -1.0f);
        CHECK_MSG(state.onWall && nearVec(state.wallNormal, expected, 1.0e-3f), name + ": the wall it reports is the lower one's, " + str(expected) + " (" + str(state.wallNormal) + ")");
    }
    // A leaning wall is less vertical than a straight one: met after the straight one it does not take its place. The straight wall's face is at x = 3; the leaning one, across z, leans away
    // over the floor by 0.6 rad (its normal looks up by 0.565, under the limit's 0.69, so it is a wall of 56 degrees), with its face at z = 3 at a height of 1.
    entt::registry registry;
    ground(registry);
    slab(registry, glm::vec3(3.5f, 3.0f, 0.0f), glm::vec3(1.0f, 6.0f, 40.0f));
    slab(registry, glm::vec3(0.0f, 3.0f, 4.976f), glm::vec3(40.0f, 6.0f, 1.0f), glm::vec3(0.6f, 0.0f, 0.0f));
    const entt::entity who = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
    const CharacterMoveResult result = CharacterController::Move(registry, who, glm::vec3(6.0f, 0.0f, 3.0f), 1.0f);
    const auto& state = controllerOf(registry, who).state;
    CHECK_MSG(result.slides >= 2 && closeTo(positionOf(registry, who).x, 3.0f - 0.4f - 0.02f, 3.0e-3f) && positionOf(registry, who).z > 2.0f, "it met both: " + str(positionOf(registry, who)) + ", " + std::to_string(result.slides) + " slides");
    CHECK_MSG(state.onWall && nearVec(state.wallNormal, glm::vec3(-1.0f, 0.0f, 0.0f), 1.0e-3f), "the wall reported is the straight one it met first, not the leaning one it met after (" + str(state.wallNormal) + ")");
}

// What a character is put into more than it can be pushed out of in one Move: 0.5 m of it is pushed out (and no more), and what is left is a hit at distance 0 that the Move reports as a
// surface it slid on. And several colliders at once, the shallowest of the lowest index: the deepest is pushed out of first, which gets the character out of all of them in one pass.
void testWhatIsTooDeepIsPushedOutByHalfAMetrePerMove() {
    entt::registry registry;
    slab(registry, glm::vec3(20.0f, 0.0f, 0.0f), glm::vec3(40.0f, 10.0f, 40.0f));   // a block of rock, x from 0 to 40
    const entt::entity who = hero(registry, glm::vec3(1.0f, 0.0f, 0.0f));
    const CharacterMoveResult first = CharacterController::Move(registry, who, glm::vec3(0.0f, 0.0f, 6.0f), kTick);
    CHECK_MSG(closeTo(positionOf(registry, who).x, 0.5f, 2.0e-3f), "half a metre out in one Move, no more: x " + std::to_string(positionOf(registry, who).x));
    CHECK_MSG(first.slides >= 1 && controllerOf(registry, who).state.onWall, "and what is left of it is a surface it is against, not a silent giving up");
    CharacterController::Move(registry, who, glm::vec3(0.0f), kTick);
    CHECK_MSG(closeTo(positionOf(registry, who).x, 0.0f, 2.0e-3f), "another half metre in the next: x " + std::to_string(positionOf(registry, who).x));
    CharacterController::Move(registry, who, glm::vec3(0.0f), kTick);
    CHECK_MSG(closeTo(positionOf(registry, who).x, -0.42f, 2.0e-3f) && penetrationOf(registry, who) < 1.0e-3f, "and the third takes it the rest of the way, a skin's width from the rock: x " + std::to_string(positionOf(registry, who).x));

    // Asked to walk INTO the rock from deep inside it: the bound is spent, what is left is a surface the motion goes into, the motion is taken out of it, and the end is a place, not a NaN.
    entt::registry deeper;
    slab(deeper, glm::vec3(20.0f, 0.0f, 0.0f), glm::vec3(40.0f, 10.0f, 40.0f));
    const entt::entity pushed = hero(deeper, glm::vec3(1.0f, 0.0f, 0.0f));
    const CharacterMoveResult into = CharacterController::Move(deeper, pushed, glm::vec3(6.0f, 0.0f, 0.0f), kTick);
    const glm::vec3 where = positionOf(deeper, pushed);
    CHECK_MSG(!into.refused && std::isfinite(where.x) && std::isfinite(where.y) && std::isfinite(where.z) && closeTo(where.x, 0.5f, 2.0e-3f), "walking into the rock from deep inside it: pushed out by the bound and not further in, at " + str(where));
    CHECK_MSG(std::isfinite(into.velocity.x) && into.velocity.x <= 1.0e-4f, "and none of the walk is left in the velocity it is given back (" + str(into.velocity) + ")");
}

void testTheDeepestOfSeveralOverlapsIsLeftFirst() {
    // Six boxes whose faces across x are 4 to 14 cm into a sphere's fattened collider at the origin (radius 0.5 and the skin 0.02). The casts list what ties in the walk's order, which is the
    // LAST entity made first, so the deepest is made first of them: if the deepest were not chosen the shallowest of the overlaps would be, and it takes a pass to leave each.
    entt::registry registry;
    for (int i = 0; i < 6; ++i) {
        const float depth = 0.14f - 0.02f * static_cast<float>(i);
        slab(registry, glm::vec3(0.52f - depth + 5.0f, 0.0f, 0.0f), glm::vec3(10.0f, 10.0f, 10.0f));
    }
    const entt::entity who = hero(registry, glm::vec3(0.0f), Kind::Sphere);
    CharacterController::Move(registry, who, glm::vec3(0.0f), kTick);
    CHECK_MSG(closeTo(positionOf(registry, who).x, -0.14f, 1.5e-3f), "pushed out of the deepest of them (14 cm), which is out of all six: x " + std::to_string(positionOf(registry, who).x));
    CHECK_MSG(penetrationOf(registry, who) < 1.0e-3f, "and outside every one of them");
}

// What the character is inside comes before what it only touches, whichever the walk meets first: a wall made first (met last) with a floor made after it (met first) at the same distance 0.
void testWhatItIsInsideComesBeforeWhatItOnlyTouches() {
    entt::registry registry;
    slab(registry, glm::vec3(0.35f + 0.5f, 3.0f, 0.0f), glm::vec3(1.0f, 6.0f, 20.0f));   // the wall, its face at x = 0.35: a capsule of radius 0.4 at the origin is 5 cm into it, and 7 with its skin
    ground(registry);
    const entt::entity who = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
    CharacterController::Move(registry, who, glm::vec3(0.0f), kTick);
    CHECK_MSG(closeTo(positionOf(registry, who).x, -0.07f, 3.0e-3f) && penetrationOf(registry, who) < 1.0e-3f, "idle, standing on the floor, it is pushed out of the wall it is in: x " + std::to_string(positionOf(registry, who).x));
}

// A dynamic body is pushed once per Move however many times the slide meets it. A wedge of a turned wall and a turned crate sends a capsule that is walking into both back and forth between
// them, so that it meets the crate again after the wall (found by a search over seeded scenes: 36 of 1056 met a crate twice in one Move, and this is the smallest of them, written out
// by hand). The expected velocity is the one push of the first meeting, 5 kg given pushImpulse 10 times the speed it closed at, and is a number this build recorded: a second push of
// the same crate in the same Move would make it 4.57 m/s and not 3.65.
void testACrateIsPushedOncePerMoveHoweverOftenItIsMet() {
    entt::registry registry;
    ground(registry);
    slab(registry, glm::vec3(-0.94f, 1.0f, 0.389f), glm::vec3(0.717f, 1.284f, 0.810f), glm::vec3(0.0f, -0.645f, -0.045f));
    const entt::entity crate = slab(registry, glm::vec3(-0.496f, 0.5f, -0.813f), glm::vec3(0.6f, 0.6f, 0.6f), glm::vec3(0.0f, 0.4f, 0.0f));
    registry.emplace<RigidBodyComponent>(crate).mass = 5.0f;
    const entt::entity who = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
    controllerOf(registry, who).pushImpulse = 10.0f;
    const CharacterMoveResult result = CharacterController::Move(registry, who, glm::vec3(-1.92f, 0.0f, -0.96f), 1.0f);
    const glm::vec3 pushed = registry.get<RigidBodyComponent>(crate).velocity;
    CHECK_MSG(result.slides >= 3, "the Move slid three times or more, between the wall and the crate (" + std::to_string(result.slides) + ")");
    CHECK_MSG(closeTo(pushed.x, -1.42233f, 3.0e-3f) && closeTo(pushed.z, -3.36412f, 3.0e-3f) && pushed.y == 0.0f, "the crate took one push: " + str(pushed));
}

// A clutter of overlaps (three to seven turned boxes through the origin, a character in the middle of them) is left in four passes, not in as many as it takes: the passes are bounded, and
// what is left of the clutter after them is what the next Move deals with. Found by a search over seeded scenes (33 of 5974 end elsewhere with the bound removed, by 3 to 9 cm); two of them
// are written out here by their seed and their end is a number this build recorded.
void testAClutterOfOverlapsIsLeftInFourPasses() {
    struct Case {
        int scene;
        glm::vec3 expected;
    };
    for (const Case& c : {Case{305, glm::vec3(-0.12475f, -0.12101f, -0.03049f)}, Case{326, glm::vec3(-0.13281f, 0.04876f, 0.05008f)}}) {
        Rng rng(static_cast<uint64_t>(c.scene) * 7777u + 11u);
        entt::registry registry;
        const int boxes = rng.integer(3, 7);
        for (int i = 0; i < boxes; ++i) {
            const glm::vec3 centre = rng.vector(-0.9, 0.9);
            const glm::vec3 size = rng.vector(0.3, 1.5);
            const glm::vec3 rotation = rng.vector(-1.5, 1.5);
            slab(registry, centre, size, rotation);
        }
        const entt::entity who = hero(registry, glm::vec3(0.0f), c.scene % 2 == 0 ? Kind::Sphere : Kind::Capsule);
        CHECK_MSG(penetrationOf(registry, who) > 0.03f, "scene " + std::to_string(c.scene) + ": it starts inside the clutter");
        CharacterController::Move(registry, who, glm::vec3(0.0f), kTick);
        CHECK_MSG(nearVec(positionOf(registry, who), c.expected, 3.0e-3f), "scene " + std::to_string(c.scene) + ": four passes and no more leave it at " + str(c.expected) + " (" + str(positionOf(registry, who)) + ")");
    }
}

// A step counts as a slide (it is one of the times a Move re-aimed its motion), and with a single slide allowed the step is the last thing the Move does. A box climbs it in one Move.
void testAStepIsASlideAndTheLastOneWhenOnlyOneIsAllowed() {
    for (const int allowed : {4, 1}) {
        entt::registry registry;
        ground(registry);
        slab(registry, glm::vec3(6.5f, 0.125f, 0.0f), glm::vec3(7.0f, 0.25f, 20.0f));   // the step: its face at x = 3, top 0.25
        Pilot walker;
        walker.gravity = 0.0f;   // a floor under a falling character is a slide of its own: with one allowed, a walker pressed into it by gravity would never get a slide to walk with
        walker.entity = hero(registry, glm::vec3(2.0f, 0.92f, 0.0f), Kind::Box);
        controllerOf(registry, walker.entity).stepHeight = 0.3f;
        controllerOf(registry, walker.entity).maxSlides = allowed;
        settle(registry, walker, 10);
        int climbs = 0, withoutASlide = 0, most = 0;
        for (int i = 0; i < 60; ++i) {
            const float y = positionOf(registry, walker.entity).y;
            const CharacterMoveResult result = step(registry, walker, glm::vec3(3.0f, 0.0f, 0.0f));
            most = std::max(most, result.slides);
            if (positionOf(registry, walker.entity).y > y + 0.2f) {
                ++climbs;
                if (result.slides < 1) ++withoutASlide;
            }
        }
        const std::string name = "with " + std::to_string(allowed) + " slides allowed";
        CHECK_MSG(climbs == 1 && withoutASlide == 0, name + ": the Move that climbed the step re-aimed its motion (" + std::to_string(climbs) + " climbs, " + std::to_string(withoutASlide) + " without a slide)");
        CHECK_MSG(most == 1 && closeTo(positionOf(registry, walker.entity).y, 0.25f + 0.92f, 3.0e-3f), name + ": the climb is one slide and nothing else slid (" + std::to_string(most) + "), and it is up on the step");
    }
    // A step with a wall 0.25 m behind its edge, taken at 30 m/s (half a metre a tick): the Move that climbs has more motion left than the step has room for, and with one slide allowed the
    // step is the slide it was given and the wall is not a second one.
    entt::registry walled;
    ground(walled);
    slab(walled, glm::vec3(6.5f, 0.125f, 0.0f), glm::vec3(7.0f, 0.25f, 20.0f));
    slab(walled, glm::vec3(3.75f, 1.5f, 0.0f), glm::vec3(1.0f, 2.0f, 20.0f));   // its face at x = 3.25, 0.25 m past the step's edge
    Pilot sprinter;
    sprinter.gravity = 0.0f;
    sprinter.entity = hero(walled, glm::vec3(2.0f, 0.92f, 0.0f), Kind::Box);
    controllerOf(walled, sprinter.entity).stepHeight = 0.3f;
    controllerOf(walled, sprinter.entity).maxSlides = 1;
    settle(walled, sprinter, 5);
    int stepped = 0, mostSlides = 0;
    for (int i = 0; i < 10; ++i) {
        const float y = positionOf(walled, sprinter.entity).y;
        const CharacterMoveResult result = step(walled, sprinter, glm::vec3(30.0f, 0.0f, 0.0f));
        mostSlides = std::max(mostSlides, result.slides);
        if (positionOf(walled, sprinter.entity).y > y + 0.2f) ++stepped;
    }
    CHECK_MSG(stepped == 1 && mostSlides == 1, "with one slide allowed and a wall behind the step it climbs once and no Move slides twice (" + std::to_string(stepped) + " climbs, at most " + std::to_string(mostSlides) + " slides)");
    CHECK_MSG(closeTo(positionOf(walled, sprinter.entity).x, 3.25f - 0.4f - 0.02f, 4.0e-3f) && closeTo(positionOf(walled, sprinter.entity).y, 0.25f + 0.92f, 3.0e-3f), "and it ends on the step against the wall: " + str(positionOf(walled, sprinter.entity)));
}

// Leaving the floor takes what it knew of it: no floor, no velocity of a floor, and a floor that is not moving gives nothing, not a rounding error.
void testTheFloorIsForgottenInTheAirAndAFloorThatStaysCarriesNothing() {
    entt::registry registry;
    Lift lift = makeLift(registry);
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
    for (int t = 0; t < 30; ++t) {
        PhysicsSystem::MoveKinematic(registry, lift.entity, registry.get<TransformComponent>(lift.entity).position + glm::vec3(2.0f * kTick, 0.0f, 0.0f), kTick);
        step(registry, pilot, glm::vec3(0.0f));
    }
    CHECK_MSG(controllerOf(registry, pilot.entity).state.floorEntity == lift.entity && closeTo(controllerOf(registry, pilot.entity).state.floorVelocity.x, 2.0f, 0.05f), "riding the lift: it is the floor and it moves at 2 m/s");
    pilot.velocity.y = 7.0f;
    step(registry, pilot, glm::vec3(0.0f));
    CHECK_MSG(!groundedOf(registry, pilot.entity), "a jump leaves it");
    CHECK_MSG(controllerOf(registry, pilot.entity).state.floorEntity == entt::null && controllerOf(registry, pilot.entity).state.floorVelocity == glm::vec3(0.0f), "and in the air there is no floor and no velocity of one");

    // A floor that has been turned and is now still: the character on it is carried by nothing, to the bit, for as long as it stays.
    entt::registry still;
    Lift turned = makeLift(still);
    still.get<TransformComponent>(turned.entity).rotation = glm::vec3(0.0f, 0.7f, 0.0f);
    Pilot rider;
    rider.entity = hero(still, glm::vec3(1.3f, 0.92f, 0.4f));
    settle(still, rider, 20);
    const glm::vec3 where = positionOf(still, rider.entity);
    bool exact = true;
    for (int i = 0; i < 120; ++i) {
        step(still, rider, glm::vec3(0.0f));
        exact = exact && sameBits(positionOf(still, rider.entity), where) && controllerOf(still, rider.entity).state.floorVelocity == glm::vec3(0.0f);
    }
    CHECK_MSG(controllerOf(still, rider.entity).state.floorEntity == turned.entity, "it stands on the turned floor");
    CHECK_MSG(exact, "and 120 ticks later it is exactly where it was: a floor that does not move carries nothing, a turn of it included");
}

// TrySetHeight: an ignored partner is not in the way of standing up, and a refusal gives the position back.
void testStandingUpIgnoresTheIgnoredAndARefusalChangesNothing() {
    entt::registry registry;
    ground(registry);
    const entt::entity roof = slab(registry, glm::vec3(0.0f, 1.9f, 0.0f), glm::vec3(4.0f, 0.4f, 4.0f));   // underside y = 1.7
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
    settle(registry, pilot, 10);
    CHECK(CharacterController::TrySetHeight(registry, pilot.entity, 1.0f));
    const glm::vec3 crouched = positionOf(registry, pilot.entity);
    CHECK_MSG(!CharacterController::TrySetHeight(registry, pilot.entity, 1.8f), "under the roof it cannot stand up");
    CHECK_MSG(sameBits(positionOf(registry, pilot.entity), crouched) && closeTo(registry.get<CapsuleColliderComponent>(pilot.entity).height, 1.0f, 1.0e-7f), "and the refusal left the position and the height as they were, to the bit");
    PhysicsSystem::IgnoreCollision(registry, pilot.entity, roof);
    CHECK_MSG(CharacterController::TrySetHeight(registry, pilot.entity, 1.8f), "a roof the game told the solver to ignore is not in the way");
    CHECK_MSG(CharacterController::TrySetHeight(registry, pilot.entity, 1.8f), "and standing at the height it already has is a success");
    registry.get<TransformComponent>(pilot.entity).position.x = -0.0f;
    const glm::vec3 before = positionOf(registry, pilot.entity);
    CHECK_MSG(CharacterController::TrySetHeight(registry, pilot.entity, 1.8f) && sameBits(positionOf(registry, pilot.entity), before), "and it changes nothing, to the bit (a hash folds the sign of a zero)");
}

// ================================================================================================
// 5. The reference
// ================================================================================================

namespace ref {

struct D3 {
    double x{0}, y{0}, z{0};
};
D3 operator+(D3 a, D3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
D3 operator-(D3 a, D3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
D3 operator*(D3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot(D3 a, D3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double length(D3 a) { return std::sqrt(dot(a, a)); }
D3 toD(const glm::vec3& v) { return {v.x, v.y, v.z}; }

// An oriented box: centre, three unit axes and half extents.
struct Obb {
    D3 centre;
    D3 axis[3];
    D3 half;
    entt::entity entity{entt::null};
};

// The point of the box nearest to p.
D3 closest(const Obb& box, D3 p) {
    const D3 d = p - box.centre;
    const double h[3] = {box.half.x, box.half.y, box.half.z};
    D3 result = box.centre;
    for (int i = 0; i < 3; ++i) {
        const double along = std::clamp(dot(d, box.axis[i]), -h[i], h[i]);
        result = result + box.axis[i] * along;
    }
    return result;
}

double distanceTo(const Obb& box, D3 p) { return length(p - closest(box, p)); }

// The first time along `dir` (unit) in [0, length] that a sphere of radius R at p is touching the box, by the convexity of distance-to-a-convex-set along a line: ternary search for the bottom
// of the bowl, then bisection for the first root. `n` is the unit normal from the box toward the sphere at that time. A start that is already touching (within a millimetre) hits at 0 only when
// the motion goes INTO the surface, as a cast does.
bool firstContact(const Obb& box, D3 p, D3 dir, double length, double R, double& time, D3& n) {
    const auto f = [&](double t) { return distanceTo(box, p + dir * t) - R; };
    const auto normalAt = [&](double t) {
        const D3 q = p + dir * t;
        const D3 c = closest(box, q);
        D3 v = q - c;
        const double l = ref::length(v);
        return l > 1.0e-12 ? v * (1.0 / l) : D3{0.0, 1.0, 0.0};
    };
    if (f(0.0) <= 1.0e-3) {
        const D3 start = normalAt(0.0);
        if (dot(dir, start) < -1.0e-4) {
            time = 0.0;
            n = start;
            return true;
        }
        if (f(0.0) <= 0.0) return false;   // inside or on it and not going into it: nothing to hit from here
    }
    double lo = 0.0, hi = length;
    for (int i = 0; i < 200; ++i) {
        const double a = lo + (hi - lo) / 3.0, b = hi - (hi - lo) / 3.0;
        if (f(a) < f(b)) hi = b; else lo = a;
    }
    const double bottom = 0.5 * (lo + hi);
    if (f(bottom) > 0.0) return false;
    double a = 0.0, b = bottom;
    if (f(a) <= 0.0) return false;
    for (int i = 0; i < 200; ++i) {
        const double mid = 0.5 * (a + b);
        if (f(mid) > 0.0) a = mid; else b = mid;
    }
    time = 0.5 * (a + b);
    n = normalAt(time);
    return dot(dir, n) < 0.0;
}

// The controller's rules, written out again in double precision against analytic geometry: advance to the contact of the sphere fattened by the skin, take the into-surface part of what
// is left out, never climb a wall while on a floor, stop when the slide would turn back against the motion, at most maxSlides hits.
struct Outcome {
    D3 position;
    bool degenerate{false};   // a hit so grazing that float noise decides it, or a corner whose answer is a tie
    int hits{0};
};

Outcome collideAndSlide(D3 position, D3 motion, double R, const std::vector<Obb>& boxes, D3 up, double cosSlope, int maxSlides) {
    Outcome outcome;
    D3 remaining = motion;
    const D3 original = motion;
    bool floorTouched = false;
    for (int slide = 0; slide < maxSlides; ++slide) {
        const double length = ref::length(remaining);
        if (length < 1.0e-6) break;
        const D3 dir = remaining * (1.0 / length);
        double best = 1.0e300;
        D3 bestNormal;
        double secondBest = 1.0e300;
        for (const Obb& box : boxes) {
            double t = 0.0;
            D3 n;
            if (!firstContact(box, position, dir, length, R, t, n)) continue;
            if (t < best) { secondBest = best; best = t; bestNormal = n; }
            else secondBest = std::min(secondBest, t);
        }
        if (best > 1.0e299) {
            position = position + remaining;
            outcome.position = position;
            return outcome;
        }
        if (secondBest - best < 2.0e-3) outcome.degenerate = true;
        if (std::fabs(dot(dir, bestNormal)) < 0.1) outcome.degenerate = true;
        position = position + dir * best;
        remaining = dir * (length - best);
        ++outcome.hits;
        const double upDot = dot(bestNormal, up);
        const bool isFloor = upDot >= cosSlope;
        const bool isCeiling = upDot <= -cosSlope;
        if (isFloor) floorTouched = true;
        remaining = remaining - bestNormal * dot(remaining, bestNormal);
        if (!isFloor && !isCeiling && floorTouched && dot(remaining, up) > 0.0) remaining = remaining - up * dot(remaining, up);
        if (dot(remaining, original) <= 0.0) break;
        if (std::fabs(upDot - cosSlope) < 5.0e-3 || std::fabs(upDot + cosSlope) < 5.0e-3) outcome.degenerate = true;   // a face at the slope limit: which kind it is is a coin toss
    }
    outcome.position = position;
    return outcome;
}

} // namespace ref

ref::Obb obbOfEntity(entt::registry& registry, entt::entity entity) {
    ref::Obb box;
    PhysicsShape shape;
    PhysicsShape::OfEntity(registry, entity, shape);
    box.centre = ref::toD(shape.centre);
    for (int i = 0; i < 3; ++i) box.axis[i] = ref::toD(shape.orientation[i]);
    box.half = ref::toD(shape.halfExtent);
    box.entity = entity;
    return box;
}

// The generated scenes: a random motion of 0.3 to 8 m from the origin and 2 to 6 random boxes (random size, turned about three axes) placed ALONG that path, each near a random point of it, so
// that most scenes hit something and many hit two or three things (a corner, a floor and a wall).
struct GeneratedScene {
    glm::vec3 direction{1.0f, 0.0f, 0.0f};
    float distance{1.0f};
    std::vector<ref::Obb> boxes;
};

GeneratedScene generate(entt::registry& registry, Rng& rng, bool keepOffThePath = false) {
    GeneratedScene scene;
    glm::vec3 direction = rng.vector(-1.0, 1.0);
    if (glm::length(direction) < 0.1f) direction = glm::vec3(1.0f, 0.0f, 0.0f);
    scene.direction = glm::normalize(direction);
    scene.distance = static_cast<float>(rng.range(0.3, 8.0));
    const int count = rng.integer(2, 6);
    for (int i = 0; i < count; ++i) {
        const float along = static_cast<float>(rng.range(0.2, 1.1)) * scene.distance;
        glm::vec3 lateral = rng.vector(-1.6, 1.6);
        // Some scenes keep every box well off the path (3 to 5 m to one side), so that there are clear paths among the blocked ones.
        if (keepOffThePath) {
            const float sideX = static_cast<float>(rng.range(-1.0, 1.0));
            const float sideZ = static_cast<float>(rng.range(-1.0, 1.0));
            const float away = static_cast<float>(rng.range(3.0, 5.0));
            lateral = glm::normalize(glm::cross(scene.direction, glm::vec3(sideX, 1.0f, sideZ))) * away;
        }
        const glm::vec3 centre = scene.direction * along + lateral;
        const glm::vec3 size = rng.vector(0.2, 3.0);
        const glm::vec3 rotation = rng.vector(-1.5, 1.5);
        scene.boxes.push_back(obbOfEntity(registry, slab(registry, centre, size, rotation)));
    }
    return scene;
}

// The sphere of radius 0.5 at the origin through the controller and through the reference. A scene whose start is within 5 cm of a box is skipped (the reference and the controller are
// asked about a free start).
void testTheControllerAgreesWithAnIndependentReferenceOnRandomScenes() {
    int compared = 0, degenerate = 0, skipped = 0, blocked = 0, slid = 0;
    double worst = 0.0;
    std::string worstWhat;
    for (int scene = 0; scene < 600; ++scene) {
        Rng rng(static_cast<uint64_t>(scene) * 7919u + 17u);
        entt::registry registry;
        const GeneratedScene generated = generate(registry, rng);
        const std::vector<ref::Obb>& boxes = generated.boxes;
        const entt::entity who = hero(registry, glm::vec3(0.0f), Kind::Sphere);
        const double R = 0.5 + 0.02;
        bool free = true;
        for (const ref::Obb& box : boxes) free = free && ref::distanceTo(box, {0, 0, 0}) > R + 0.05;
        if (!free) { ++skipped; continue; }
        const glm::vec3 direction = generated.direction;
        const float distance = generated.distance;
        const glm::vec3 velocity = direction * distance / kTick;

        const double cosSlope = static_cast<double>(DetMath::cos(glm::radians(46.0f)));
        const ref::Outcome expected = ref::collideAndSlide({0, 0, 0}, ref::toD(direction) * static_cast<double>(distance), R, boxes, {0, 1, 0}, cosSlope, 4);
        const CharacterMoveResult result = CharacterController::Move(registry, who, velocity, kTick);
        CHECK_MSG(!result.refused, "a sphere in the open is a character");
        const glm::vec3 got = positionOf(registry, who);

        if (expected.degenerate) { ++degenerate; continue; }
        ++compared;
        if (expected.hits > 0) ++blocked;
        if (expected.hits > 1) ++slid;
        const double error = ref::length(ref::toD(got) - expected.position);
        if (error > worst) {
            worst = error;
            worstWhat = "scene " + std::to_string(scene);
        }
        CHECK_MSG(error < 4.0e-3, "scene " + std::to_string(scene) + ": the controller ends within 4 mm of the reference (it is " + std::to_string(error) + " away; reference hits " + std::to_string(expected.hits) + ")");
    }
    std::printf("    the reference: %d scenes compared (%d with a hit, %d with a slide), %d skipped as degenerate, %d started too near a box; largest difference %.6f m (%s)\n",
                compared, blocked, slid, degenerate, skipped, worst, worstWhat.c_str());
    CHECK_MSG(compared >= 250, "enough scenes were compared for the case to mean something (" + std::to_string(compared) + ")");
    CHECK_MSG(blocked >= 150 && slid >= 50, "and enough of them hit something and slid (" + std::to_string(blocked) + ", " + std::to_string(slid) + ")");
}

// For capsules and boxes there is no analytic reference here, and the properties that need none are held over random scenes: the real collider is not in anything it walked into, it does not end
// further from where it started than the motion it was asked for, and a motion the straight path of which is clear (the real collider, fattened by the skin and a margin, sampled finely
// along it overlaps nothing) is made in full.
void testCapsulesAndBoxesNeverEndInsideAndReachTheEndOfAClearPath() {
    int clear = 0, blocked = 0, total = 0;
    float deepest = 0.0f;
    for (int scene = 0; scene < 400; ++scene) {
        Rng rng(static_cast<uint64_t>(scene) * 104729u + 5u);
        entt::registry registry;
        const GeneratedScene generated = generate(registry, rng, scene % 3 == 0);
        const Kind kind = scene % 2 == 0 ? Kind::Capsule : Kind::Box;
        const entt::entity who = hero(registry, glm::vec3(0.0f), kind);
        if (penetrationOf(registry, who) > 0.0f) continue;
        // The collider fattened by the skin and a margin must also be free at the start (as the controller sees it).
        PhysicsShape fat;
        PhysicsShape::OfEntity(registry, who, fat);
        const float margin = 0.02f + 0.005f;
        const auto fatten = [&](PhysicsShape shape) {
            if (shape.kind == PhysicsShape::Kind::Capsule) { shape.radius += margin; shape.height += 2.0f * margin; }
            else shape.halfExtent += glm::vec3(margin);
            return shape;
        };
        std::vector<entt::entity> found;
        PhysicsSystem::OverlapShape(registry, fatten(fat), found, QueryFilter::ForMover(registry, who));
        if (!found.empty()) continue;
        ++total;

        const glm::vec3 direction = generated.direction;
        const float distance = generated.distance;

        // Is the straight path clear? Sampled every 5 mm with the fattened collider.
        bool pathClear = true;
        const int samples = static_cast<int>(distance / 0.005f) + 1;
        for (int i = 1; i <= samples && pathClear; ++i) {
            PhysicsShape at = fatten(fat);
            at.centre = fat.centre + direction * (distance * static_cast<float>(i) / static_cast<float>(samples));
            std::vector<entt::entity> there;
            PhysicsSystem::OverlapShape(registry, at, there, QueryFilter::ForMover(registry, who));
            pathClear = there.empty();
        }

        const CharacterMoveResult result = CharacterController::Move(registry, who, direction * distance / kTick, kTick);
        CHECK_MSG(!result.refused, "a capsule or a box in the open is a character");
        const float depth = penetrationOf(registry, who);
        deepest = std::max(deepest, depth);
        CHECK_MSG(depth < 1.0e-3f, "scene " + std::to_string(scene) + ": the collider is not inside what it walked into (" + std::to_string(depth) + ")");
        CHECK_MSG(glm::length(result.moved) <= distance + 1.0e-3f, "scene " + std::to_string(scene) + ": it went no further than it was asked (" + std::to_string(glm::length(result.moved)) + " of " + std::to_string(distance) + ")");
        if (pathClear) {
            ++clear;
            CHECK_MSG(nearVec(positionOf(registry, who), direction * distance, 2.0e-4f), "scene " + std::to_string(scene) + ": a clear path is walked in full");
        } else {
            ++blocked;
        }
    }
    std::printf("    capsules and boxes: %d scenes (%d with a clear path, %d blocked), deepest real overlap afterwards %.6f m\n", total, clear, blocked, deepest);
    CHECK_MSG(clear >= 40 && blocked >= 100, "both kinds of scene are there (" + std::to_string(clear) + " clear, " + std::to_string(blocked) + " blocked)");
}

// ================================================================================================
// 6. The hash
// ================================================================================================

// The controller's state is state: folded only for an entity that carries the component (so a world without one hashes as it always did, and adding and removing the component restores the exact
// number), and every field of the state moves the hash.
void testTheControllersStateIsInTheHashOnlyForAnEntityThatHasIt() {
    entt::registry registry;
    ground(registry);
    const entt::entity who = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
    registry.remove<CharacterControllerComponent>(who);
    const uint64_t without = StateHash::Compute(registry);
    registry.emplace<CharacterControllerComponent>(who);
    const uint64_t with = StateHash::Compute(registry);
    CHECK_MSG(with != without, "an entity that has the component hashes differently from one that has not");
    registry.remove<CharacterControllerComponent>(who);
    CHECK_MSG(StateHash::Compute(registry) == without, "and without it again the hash is exactly the old number");

    registry.emplace<CharacterControllerComponent>(who);
    uint64_t previous = StateHash::Compute(registry);
    const auto moves = [&](const char* what, auto change) {
        change(registry.get<CharacterControllerComponent>(who).state);
        const uint64_t now = StateHash::Compute(registry);
        CHECK_MSG(now != previous, std::string(what) + " moves the hash");
        previous = now;
    };
    moves("grounded", [](CharacterControllerComponent::State& s) { s.grounded = true; });
    moves("onWall", [](CharacterControllerComponent::State& s) { s.onWall = true; });
    moves("onCeiling", [](CharacterControllerComponent::State& s) { s.onCeiling = true; });
    moves("floorNormal", [](CharacterControllerComponent::State& s) { s.floorNormal = glm::vec3(0.0f, 1.0f, 0.0f); });
    moves("wallNormal", [](CharacterControllerComponent::State& s) { s.wallNormal = glm::vec3(1.0f, 0.0f, 0.0f); });
    moves("floorVelocity", [](CharacterControllerComponent::State& s) { s.floorVelocity = glm::vec3(0.0f, 0.0f, 2.0f); });
    moves("floorEntity", [&](CharacterControllerComponent::State& s) { s.floorEntity = who; });
    moves("floorLocalPoint", [](CharacterControllerComponent::State& s) { s.floorLocalPoint = glm::vec3(1.0f, 2.0f, 3.0f); });
    moves("the floor's recorded pose (position)", [](CharacterControllerComponent::State& s) { s.floorPosition = glm::vec3(1.0f, 0.0f, 0.0f); });
    moves("the floor's recorded pose (rotation)", [](CharacterControllerComponent::State& s) { s.floorRotation = glm::vec3(0.0f, 0.3f, 0.0f); });
    moves("the floor's recorded pose (scale)", [](CharacterControllerComponent::State& s) { s.floorScale = glm::vec3(2.0f, 1.0f, 1.0f); });
    moves("the position at the end of the last move", [](CharacterControllerComponent::State& s) { s.lastPosition = glm::vec3(0.0f, 5.0f, 0.0f); });
    moves("ticksSinceGrounded", [](CharacterControllerComponent::State& s) { s.ticksSinceGrounded = 7u; });

    // The authored half is not state: editing a field does not move the hash.
    const uint64_t before = StateHash::Compute(registry);
    registry.get<CharacterControllerComponent>(who).skinWidth = 0.05f;
    registry.get<CharacterControllerComponent>(who).maxSlopeDegrees = 30.0f;
    registry.get<CharacterControllerComponent>(who).stepHeight = 0.4f;
    CHECK_MSG(StateHash::Compute(registry) == before, "authored fields (skin, slope limit, step height) are not state and do not move the hash");

    // The floor is named by an entity, which an entity index is not: a floor that is another entity is another state.
    const entt::entity otherFloor = ground(registry);
    registry.get<CharacterControllerComponent>(who).state.floorEntity = otherFloor;
    CHECK_MSG(StateHash::Compute(registry) != previous, "a different floor entity is a different state");
}

// Two runs of the same scene with the same scripted input agree to the bit, tick by tick, and the hash is not blind to what the controller did.
uint64_t runWalkScene(std::vector<uint64_t>* trail) {
    entt::registry registry;
    ground(registry);
    ramp(registry, 30.0f, 6.0f);
    slab(registry, glm::vec3(10.0f, 1.0f, 0.0f), glm::vec3(1.0f, 2.0f, 12.0f));
    slab(registry, glm::vec3(6.0f, 0.125f, 0.0f), glm::vec3(3.0f, 0.25f, 12.0f));
    Lift lift = makeLift(registry);
    registry.get<TransformComponent>(lift.entity).position = glm::vec3(-6.0f, -0.25f, 0.0f);
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(-6.0f, 1.0f, 0.0f));
    controllerOf(registry, pilot.entity).stepHeight = 0.3f;
    uint32_t seed = 7u;
    for (int t = 0; t < 600; ++t) {
        seed = seed * 1664525u + 1013904223u;
        const float wishX = t < 200 ? 0.0f : (t < 450 ? 3.5f : -2.0f);
        const float wishZ = ((seed >> 20) & 7u) == 0u ? 1.5f : 0.0f;
        if (t % 140 == 100 && groundedOf(registry, pilot.entity)) pilot.velocity.y = 6.5f;
        movePlatform(registry, lift, Motion::PingPong, t, kTick);
        step(registry, pilot, glm::vec3(wishX, 0.0f, wishZ));
        if (trail != nullptr && t % 100 == 99) trail->push_back(StateHash::Compute(registry));
    }
    return StateHash::Compute(registry);
}

void testTwoRunsOfTheSameWalkAgreeToTheBitAndTheHashIsNotBlind() {
    std::vector<uint64_t> a, b;
    const uint64_t first = runWalkScene(&a);
    const uint64_t second = runWalkScene(&b);
    CHECK_MSG(first == second && a == b, "two 600-tick runs with the same scripted input hash the same at every hundredth tick and at the end");
    CHECK_MSG(a.size() == 6 && a[0] != a[5] && a[1] != a[2], "and the hash moves as the walker does");
    std::printf("    the walk's hash trail: ");
    for (const uint64_t h : a) std::printf("%016llx ", static_cast<unsigned long long>(h));
    std::printf("\n");
}

// ---- The demo scene ------------------------------------------------------------------------------------------------------------------------------------------------------

// The scripts of assets/scenes/PlatformerDemo.scene are the sample plugin's (PlatformerCharacter, PlatformLiftScript), which this suite does not load (test_scripts does). These are the same two
// functions, line for line, registered under the same names, so that the demo scene runs here with no library: a change to one is a change to the other, and test_scripts holds the real one to
// its own claims.
void demoCharacter(SupersonicScriptContext* ctx) {
    const SupersonicScriptInput* input = ctx->input;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicEntity self = ctx->entityId;
    const float speed = data->param(data->opaque, self, "speed", 6.0f);
    const float jumpSpeed = data->param(data->opaque, self, "jumpSpeed", 11.0f);
    const float gravity = data->param(data->opaque, self, "gravity", 30.0f);
    const float maxFall = data->param(data->opaque, self, "maxFall", 24.0f);
    const float coyoteTicks = data->param(data->opaque, self, "coyoteTicks", 6.0f);
    const float bufferTicks = data->param(data->opaque, self, "bufferTicks", 6.0f);
    const float cut = data->param(data->opaque, self, "cut", 0.5f);
    float vy = data->getState(data->opaque, self, "vy", 0.0f);
    float coyote = data->getState(data->opaque, self, "coyote", 0.0f);
    float buffer = data->getState(data->opaque, self, "buffer", 0.0f);
    const bool grounded = data->getState(data->opaque, self, "grounded", 0.0f) > 0.5f;
    if (input->wasPressed(input->opaque, "Jump")) buffer = bufferTicks;
    else if (buffer > 0.0f) buffer -= 1.0f;
    if (grounded) coyote = coyoteTicks;
    else if (coyote > 0.0f) coyote -= 1.0f;
    if (buffer > 0.0f && coyote > 0.0f) { vy = jumpSpeed; buffer = 0.0f; coyote = 0.0f; }
    if (input->wasReleased(input->opaque, "Jump") && vy > 0.0f) vy *= cut;
    vy -= gravity * ctx->deltaTime;
    if (vy < -maxFall) vy = -maxFall;
    const float velocity[3] = {input->axis(input->opaque, "MoveX") * speed, vy, 0.0f};
    SupersonicCharacterState state;
    if (ctx->character->move(ctx->character->opaque, self, velocity, ctx->deltaTime, &state)) {
        vy = state.velocity[1];
        data->setState(data->opaque, self, "grounded", state.grounded ? 1.0f : 0.0f);
    }
    data->setState(data->opaque, self, "vy", vy);
    data->setState(data->opaque, self, "coyote", coyote);
    data->setState(data->opaque, self, "buffer", buffer);
}

void demoLift(SupersonicScriptContext* ctx) {
    const SupersonicScriptData* data = ctx->data;
    const SupersonicEntity self = ctx->entityId;
    if (data->getState(data->opaque, self, "started", 0.0f) < 0.5f) {
        data->setState(data->opaque, self, "started", 1.0f);
        data->setState(data->opaque, self, "homeX", ctx->position[0]);
        data->setState(data->opaque, self, "homeY", ctx->position[1]);
        data->setState(data->opaque, self, "homeZ", ctx->position[2]);
    }
    const float amplitude = data->param(data->opaque, self, "amplitude", 3.0f);
    const int axis = static_cast<int>(data->param(data->opaque, self, "axis", 1.0f));
    const float speed = data->param(data->opaque, self, "speed", 1.2f);
    const float travelled = std::fmod(speed * ctx->elapsed, 2.0f * amplitude);
    const float offset = travelled < amplitude ? travelled : 2.0f * amplitude - travelled;
    float target[3] = {data->getState(data->opaque, self, "homeX", 0.0f), data->getState(data->opaque, self, "homeY", 0.0f), data->getState(data->opaque, self, "homeZ", 0.0f)};
    if (axis >= 0 && axis < 3) target[axis] += offset;
    ctx->character->moveKinematic(ctx->character->opaque, self, target, ctx->deltaTime);
}

// 600 ticks of the demo scene driven by scripted input (the character walks right with a jump now and then, then back left), the way test_replay feeds a recording: through Input::BeginReplayedTick.
// The solver runs first in each tick (the crate is a dynamic body), then the scripts, as the app orders them.
struct DemoRun {
    uint64_t hash{0};
    std::vector<uint64_t> trail;
    glm::vec3 heroAt{0.0f};
    glm::vec3 liftAt{0.0f};
    float crateAt{0.0f};
    float liftHighest{-1.0e9f};
    uint64_t hashAtTamper{0};
    int groundedTicks{0};
    bool loaded{false};
    bool hadController{false};
};

DemoRun runDemo(bool tamperAtTick300 = false) {
    DemoRun run;
    ScriptRegistry::Get().Register("PlatformerCharacter", &demoCharacter, ScriptRegistry::Origin::Plugin);
    ScriptRegistry::Get().Register("PlatformLiftScript", &demoLift, ScriptRegistry::Origin::Plugin);
    entt::registry registry;
    run.loaded = SceneSerializer::Deserialize(registry, "assets/scenes/PlatformerDemo.scene").ok;
    SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
    entt::entity heroEntity = entt::null, lift = entt::null, crate = entt::null;
    for (const auto entity : registry.view<TagComponent>()) {
        const std::string& tag = registry.get<TagComponent>(entity).tag;
        if (tag == "Character") heroEntity = entity;
        if (tag == "Lift") lift = entity;
        if (tag == "Crate") crate = entity;
    }
    run.hadController = heroEntity != entt::null && registry.all_of<CharacterControllerComponent>(heroEntity);
    if (run.loaded && heroEntity != entt::null) {
        for (int t = 0; t < 600; ++t) {
            clock.tick = static_cast<uint64_t>(t);
            Input::TickInput input;
            const bool walkRight = t >= 60 && t < 420;
            const bool walkLeft = t >= 420;
            input.axes = {{"MoveX", walkRight ? 1.0f : (walkLeft ? -1.0f : 0.0f)}};
            const bool jumpNow = t >= 60 && (t - 60) % 80 == 10;
            const bool holding = t >= 60 && ((t - 60) % 80 >= 10 && (t - 60) % 80 < 30);
            const bool releaseNow = t >= 60 && (t - 60) % 80 == 30;
            if (holding || jumpNow) input.down = {"Jump"};
            if (jumpNow) input.pressed = {"Jump"};
            if (releaseNow) input.released = {"Jump"};
            Input::BeginReplayedTick(input);
            const SolverSettings::Substep plan = SolverSettings{}.Substeps(kTick);
            for (int s = 0; s < plan.count; ++s) PhysicsSystem::Update(registry, plan.step);
            ScriptEngine::Update(registry, kTick);
            ScriptEngine::ApplyPendingCommands(registry);
            Input::EndReplayedTick();
            if (auto* controller = registry.try_get<CharacterControllerComponent>(heroEntity)) {
                if (controller->state.grounded) ++run.groundedTicks;
                if (tamperAtTick300 && t == 300) controller->state.ticksSinceGrounded += 3u;
            }
            if (lift != entt::null) run.liftHighest = std::max(run.liftHighest, registry.get<TransformComponent>(lift).position.y);
            if (t == 300) run.hashAtTamper = StateHash::Compute(registry);
            if (t % 100 == 99) run.trail.push_back(StateHash::Compute(registry));
        }
        run.heroAt = registry.get<TransformComponent>(heroEntity).position;
        if (lift != entt::null) run.liftAt = registry.get<TransformComponent>(lift).position;
        if (crate != entt::null) run.crateAt = registry.get<TransformComponent>(crate).position.x;
    }
    run.hash = StateHash::Compute(registry);
    ScriptRegistry::Get().UnregisterPluginScripts();
    return run;
}

// THE DEMO SCENE, TWICE: the same hash at every hundredth tick and at the end, the same hash as a constant measured on this build (a number to compare on the owner's machines: the controller's
// arithmetic is -ffp-contract=off, sqrt, DetMath and glm only, and the scene is data), and it is not blind: the hero got somewhere, the lift moved, and a change of the controller's state
// moves the hash.
void testTwoRunsOfTheDemoSceneAgreeToTheBit() {
    const DemoRun first = runDemo();
    const DemoRun second = runDemo();
    CHECK_MSG(first.loaded && first.hadController, "the demo scene loads and its character has a controller");
    CHECK_MSG(first.hash == second.hash && first.trail == second.trail && first.trail.size() == 6, "two 600-tick runs hash the same at every hundredth tick and at the end");
    if (first.trail.size() != 6) return;   // the scene did not load (the suite is run from the repository root): nothing below is a number, and indexing it is not an assertion
    CHECK_MSG(sameBits(first.heroAt, second.heroAt) && sameBits(first.liftAt, second.liftAt), "and the hero and the lift are where they were, to the bit");
    CHECK_MSG(first.groundedTicks > 300, "the hero stood on something for most of it (" + std::to_string(first.groundedTicks) + " of 600 ticks)");
    CHECK_MSG(std::fabs(first.heroAt.x) > 1.0f || first.heroAt.y > 1.0f, "and went somewhere: " + str(first.heroAt));
    CHECK_MSG(first.heroAt.z == 0.0f, "in its plane");
    CHECK_MSG(first.liftHighest > 2.0f, "the lift rose (to " + std::to_string(first.liftHighest) + " from 0.25)");
    CHECK_MSG(first.trail[0] != first.trail[5] && first.trail[2] != first.trail[3], "the hash moves as the run does");
    const DemoRun tampered = runDemo(true);
    CHECK_MSG(tampered.hashAtTamper != first.hashAtTamper, "and a change of the controller's state alone (ticksSinceGrounded, at tick 300) is another hash in that tick: the hash is not blind to it");
    // The number to compare on another machine, printed, and held to on this one.
    // The card's own pin (made by S2, never merged): fc66785622e987b2 until the review pass's fix of the speed on a slope, which the demo's walk crosses, moved it to this; UPGRADING.md ("S2, review
    // pass") has the old and the new. The hero's and the lift's end positions printed above are what they were to five places.
    constexpr uint64_t kDemoRunHash = 0xe03d10ca9062094cull;
    std::printf("    the demo scene's hash after 600 ticks: %016llx (hero %s, lift %s, crate x %.4f)\n", static_cast<unsigned long long>(first.hash), str(first.heroAt).c_str(), str(first.liftAt).c_str(), first.crateAt);
    CHECK_MSG(first.hash == kDemoRunHash, "and it is the number this build recorded");
}

// ================================================================================================
// 6. The review pass of S2
// ================================================================================================

// An entity of `registry` that carries a stable id, as a scene load would give it.
entt::entity withId(entt::registry& registry, entt::entity entity, uint64_t id) {
    registry.emplace<IdComponent>(entity).value = id;
    return entity;
}

uint64_t idOf(entt::registry& registry, entt::entity entity) { return entity == entt::null ? 0u : EntityIds::Of(registry, entity); }

// THE SAME WORLD IN TWO REGISTRIES (same stable ids, same data, the colliders created in the other order, so in the other slots) is the same state. StateHash seeds an entity by its id for exactly
// this reason (an index is a slot, slots are reused), and the controller broke ties by the index: a character on the seam of two floors at equal height chose the floor of the lower slot, and
// floorEntity, floorLocalPoint and floorPosition are hashed. A save resumed in another process, a rollback, a registry rebuilt in another order: each would disagree from that tick on.
void testATieBetweenTwoFloorsIsBrokenByStableIdNotBySlot() {
    struct Outcome {
        uint64_t floorId{0};
        uint64_t hash{0};
        std::vector<uint64_t> trail;
    };
    const auto run = [](bool leftFirst, bool exactTie) {
        entt::registry registry;
        const auto makeLeft = [&] { return withId(registry, slab(registry, glm::vec3(-1.0f, -0.5f, 0.0f), glm::vec3(2.0f, 1.0f, 4.0f)), 101u); };
        const auto makeRight = [&] { return withId(registry, slab(registry, glm::vec3(1.0f, -0.5f, 0.0f), glm::vec3(2.0f, 1.0f, 4.0f)), 102u); };
        if (leftFirst) { makeLeft(); makeRight(); } else { makeRight(); makeLeft(); }
        const entt::entity who = withId(registry, hero(registry, glm::vec3(exactTie ? 0.0f : -1.5f, 0.915f, 0.0f)), 7u);
        Outcome outcome;
        const int ticks = exactTie ? 1 : 120;
        for (int t = 0; t < ticks; ++t) {
            // Across the seam, pressed into the floor: one Move per tick, as a game steps it.
            CharacterController::Move(registry, who, exactTie ? glm::vec3(0.0f, -1.0f, 0.0f) : glm::vec3(3.0f, -2.0f, 0.0f), kTick);
            outcome.trail.push_back(StateHash::Compute(registry));
        }
        outcome.floorId = idOf(registry, controllerOf(registry, who).state.floorEntity);
        outcome.hash = outcome.trail.back();
        return outcome;
    };
    // A character standing exactly over the seam: the two floors are at the same distance to the last bit.
    const Outcome leftFirst = run(true, true);
    const Outcome rightFirst = run(false, true);
    CHECK_MSG(leftFirst.floorId == 101u && rightFirst.floorId == 101u, "over the seam of two floors it stands on the lower id whichever was created first (" + std::to_string(leftFirst.floorId) + " and " + std::to_string(rightFirst.floorId) + ")");
    CHECK_MSG(leftFirst.hash == rightFirst.hash, "and the two registries hash the same");
    // A walk across it, hashed at every tick.
    const Outcome walkA = run(true, false);
    const Outcome walkB = run(false, false);
    CHECK_MSG(walkA.trail == walkB.trail, "walking across the seam, the hash agrees at every one of 120 ticks in both creation orders");
}

// Two equally vertical walls: the lower id's normal is the wall the Move reports, in either creation order.
void testTwoEquallyVerticalWallsAreOrderedByStableIdNotBySlot() {
    for (const bool xWallFirst : {true, false}) {
        entt::registry registry;
        ground(registry);
        const auto makeX = [&] { withId(registry, slab(registry, glm::vec3(3.5f, 3.0f, 0.0f), glm::vec3(1.0f, 6.0f, 40.0f)), 5u); };
        const auto makeZ = [&] { withId(registry, slab(registry, glm::vec3(0.0f, 3.0f, 3.5f), glm::vec3(40.0f, 6.0f, 1.0f)), 9u); };
        if (xWallFirst) { makeX(); makeZ(); } else { makeZ(); makeX(); }
        const entt::entity who = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
        CharacterController::Move(registry, who, glm::vec3(6.0f, 0.0f, 3.0f), 1.0f);
        const auto& state = controllerOf(registry, who).state;
        CHECK_MSG(state.onWall && nearVec(state.wallNormal, glm::vec3(-1.0f, 0.0f, 0.0f), 1.0e-3f),
                  std::string(xWallFirst ? "x wall created first" : "z wall created first") + ": the wall reported is the one with the lower id, the x wall's (" + str(state.wallNormal) + ")");
    }
}

// MORE THAN EIGHT HITS AT ONE DISTANCE. The controller asks the cast for its nearest eight and breaks a tie among them, and the eight are cut in the order the walk gathered the colliders (the
// pool's, which is creation history): a ninth collider at the same distance, the one with the lowest id, could be cut, and then the lowest id of the eight was chosen instead.
void testMoreThanEightTiedHitsAreAllConsideredBeforeTheLowestIdIsChosen() {
    for (const bool lowestCreatedLast : {true, false}) {
        entt::registry registry;
        // Twelve coincident floors, 1 m of them under the character, created with ids 12..1 or 1..12.
        for (int i = 0; i < 12; ++i) {
            const uint64_t id = lowestCreatedLast ? static_cast<uint64_t>(12 - i) : static_cast<uint64_t>(1 + i);
            withId(registry, slab(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(8.0f, 1.0f, 8.0f)), id);
        }
        const entt::entity who = hero(registry, glm::vec3(0.0f, 0.915f, 0.0f));
        CharacterController::Move(registry, who, glm::vec3(0.0f, -1.0f, 0.0f), kTick);
        const uint64_t chosen = idOf(registry, controllerOf(registry, who).state.floorEntity);
        CHECK_MSG(chosen == 1u, std::string(lowestCreatedLast ? "the lowest id created last" : "the lowest id created first") + ": of twelve floors at one distance the lowest id is the floor (chose " + std::to_string(chosen) + ")");
    }
}

// How far below its centre the world capsule of `entity` reaches along -y, and where its lowest point is: the feet.
float feetOf(entt::registry& registry, entt::entity entity) {
    PhysicsShape shape;
    CHECK(PhysicsShape::OfEntity(registry, entity, shape));
    const float halfSegment = std::max(shape.height * 0.5f - shape.radius, 0.0f);
    return shape.centre.y - (shape.radius + halfSegment * std::fabs(shape.orientation[1].y));
}

// TrySetHeight keeps the FEET where they are, whatever the entity's scale or tilt: the first version moved the centre by half the change in the collider's own units, and the capsule's world
// height changes by that times the scale, so a character scaled 1.8 (the one the editor's Create menu makes) floated 0.16 m above the floor after crouching to 0.6 and then could not stand up
// (the feet sank into the floor and the overlap test refused). The refusal of a height too short for the radius is the world capsule's too (a capsule shorter than it is wide is a sphere).
void testTrySetHeightKeepsTheFeetUnderAScaleAndATilt() {
    struct Case {
        const char* name;
        glm::vec3 scale;
        glm::vec3 rotation;
    };
    const Case cases[] = {
        {"unit scale", glm::vec3(1.0f), glm::vec3(0.0f)},
        {"scale 1.8 in y", glm::vec3(1.0f, 1.8f, 1.0f), glm::vec3(0.0f)},
        {"the editor's character, 0.8 x 1.8 x 0.8", glm::vec3(0.8f, 1.8f, 0.8f), glm::vec3(0.0f)},
        {"uniform scale 2", glm::vec3(2.0f), glm::vec3(0.0f)},
        {"tilted 0.3 rad about z", glm::vec3(1.0f), glm::vec3(0.0f, 0.0f, 0.3f)},
    };
    for (const Case& c : cases) {
        entt::registry registry;
        ground(registry);
        const entt::entity who = registry.create();
        auto& transform = registry.emplace<TransformComponent>(who);
        transform.scale = c.scale;
        transform.rotation = c.rotation;
        transform.position = glm::vec3(0.0f, 3.0f, 0.0f);
        registry.emplace<RigidBodyComponent>(who).isKinematic = true;
        auto& capsule = registry.emplace<CapsuleColliderComponent>(who);
        capsule.radius = 0.25f;
        capsule.height = 1.0f;
        registry.emplace<CharacterControllerComponent>(who);
        Pilot pilot;
        pilot.entity = who;
        settle(registry, pilot, 90);   // dropped onto the floor
        const std::string name = c.name;
        CHECK_MSG(groundedOf(registry, who), name + ": it stands on the floor");
        const float feet = feetOf(registry, who);
        CHECK_MSG(CharacterController::TrySetHeight(registry, who, 0.6f), name + ": crouching to 0.6 succeeds");
        CHECK_MSG(closeTo(feetOf(registry, who), feet, 1.0e-5f), name + ": with its feet where they were (" + std::to_string(feetOf(registry, who)) + " from " + std::to_string(feet) + ")");
        settle(registry, pilot, 20);
        CHECK_MSG(groundedOf(registry, who) && closeTo(feetOf(registry, who), feet, 1.0e-3f), name + ": and it stays on the floor, a skin above it (feet " + std::to_string(feetOf(registry, who)) + ")");
        CHECK_MSG(CharacterController::TrySetHeight(registry, who, 1.0f), name + ": and stands up again in the open");
        CHECK_MSG(closeTo(feetOf(registry, who), feet, 1.0e-3f), name + ": with its feet where they were (" + std::to_string(feetOf(registry, who)) + " from " + std::to_string(feet) + ")");
    }
    // The height a capsule can have is the WORLD capsule's: radius 0.5 under the editor's scale is 0.4 wide and, at a height of 0.5, 0.45 half-tall, which is a capsule; at 0.4 it is not.
    {
        entt::registry registry;
        ground(registry);
        const entt::entity who = registry.create();
        auto& transform = registry.emplace<TransformComponent>(who);
        transform.scale = glm::vec3(0.8f, 1.8f, 0.8f);
        transform.position = glm::vec3(0.0f, 0.9f, 0.0f);
        registry.emplace<RigidBodyComponent>(who).isKinematic = true;
        auto& capsule = registry.emplace<CapsuleColliderComponent>(who);
        capsule.radius = 0.5f;
        capsule.height = 1.0f;
        registry.emplace<CharacterControllerComponent>(who);
        Pilot pilot;
        pilot.entity = who;
        settle(registry, pilot, 30);
        CHECK_MSG(CharacterController::TrySetHeight(registry, who, 0.8f), "the editor's character, whose collider is as tall as it is wide in its own units, can crouch to 0.8");
        CHECK_MSG(!CharacterController::TrySetHeight(registry, who, 0.4f), "but not to a height whose world capsule is shorter than it is wide (0.4 x 1.8 / 2 = 0.36 under a radius of 0.4)");
        CHECK_MSG(closeTo(registry.get<CapsuleColliderComponent>(who).height, 0.8f, 1.0e-6f), "and a refusal changes nothing");
        CHECK_MSG(CharacterController::TrySetHeight(registry, who, 1.2f), "and it stands up past the height it had");
    }
    // A PARENTED capsule is not a character (Move refuses it, v1): nothing is changed.
    {
        entt::registry registry;
        const entt::entity parent = registry.create();
        registry.emplace<TransformComponent>(parent);
        const entt::entity who = hero(registry, glm::vec3(0.0f, 5.0f, 0.0f));
        registry.emplace<HierarchyComponent>(who).parent = parent;
        const float before = registry.get<CapsuleColliderComponent>(who).height;
        CHECK_MSG(!CharacterController::TrySetHeight(registry, who, 1.0f) && registry.get<CapsuleColliderComponent>(who).height == before, "a parented capsule is refused, and nothing changes");
    }
}

// A crouch on a platform that is TURNED and SCALED: the floor point the carry starts from is moved in the floor's own frame as the last Move left it, which takes its rotation and its scale
// (a displacement along world up is 1 / scale of a displacement in a frame scaled 2 along y, and turned with the platform); and a NaN scale is no capsule to resize.
void testACrouchOnATurnedAndScaledPlatformKeepsTheRidersPlaceAndANaNScaleIsRefused() {
    entt::registry registry;
    const entt::entity platform = registry.create();
    auto& transform = registry.emplace<TransformComponent>(platform);
    transform.position = glm::vec3(0.0f, -0.25f, 0.0f);
    transform.rotation = glm::vec3(0.0f, 0.0f, 0.3f);
    transform.scale = glm::vec3(1.0f, 2.0f, 1.0f);
    registry.emplace<BoxColliderComponent>(platform).size = glm::vec3(40.0f, 0.25f, 8.0f);
    registry.emplace<RigidBodyComponent>(platform).isKinematic = true;
    const entt::entity who = registry.create();
    registry.emplace<TransformComponent>(who).position = glm::vec3(0.0f, 1.2f, 0.0f);
    registry.emplace<RigidBodyComponent>(who).isKinematic = true;
    auto& capsule = registry.emplace<CapsuleColliderComponent>(who);
    capsule.radius = 0.25f;
    capsule.height = 1.0f;
    registry.emplace<CharacterControllerComponent>(who);
    Pilot pilot;
    pilot.entity = who;
    for (int i = 0; i < 40; ++i) step(registry, pilot, glm::vec3(0.0f));
    CHECK_MSG(groundedOf(registry, who) && controllerOf(registry, who).state.floorEntity == platform, "it stands on the turned, scaled platform");
    // The rider's FEET in the platform's frame (a crouch moves the centre, and not the feet).
    const auto local = [&] {
        const glm::vec3 feet(positionOf(registry, who).x, feetOf(registry, who), positionOf(registry, who).z);
        return glm::vec3(glm::inverse(registry.get<TransformComponent>(platform).getModelMatrix()) * glm::vec4(feet, 1.0f));
    };
    const glm::vec3 local0 = local();
    float worst = 0.0f;
    for (int t = 0; t < 12; ++t) {
        PhysicsSystem::MoveKinematic(registry, platform, registry.get<TransformComponent>(platform).position + glm::vec3(2.0f * kTick, 0.0f, 0.0f), kTick);
        if (t == 4) CHECK(CharacterController::TrySetHeight(registry, who, 0.7f));
        if (t == 8) CHECK(CharacterController::TrySetHeight(registry, who, 1.0f));
        step(registry, pilot, glm::vec3(0.0f));
        worst = std::max(worst, glm::length(local() - local0));
    }
    CHECK_MSG(worst < 2.0e-3f && groundedOf(registry, who), "crouching and standing between a turned, scaled platform's move and the rider's keeps its place on it (worst " + std::to_string(worst) + ")");
    registry.get<TransformComponent>(who).scale = glm::vec3(std::numeric_limits<float>::quiet_NaN());
    const float before = registry.get<CapsuleColliderComponent>(who).height;
    CHECK_MSG(!CharacterController::TrySetHeight(registry, who, 0.8f) && registry.get<CapsuleColliderComponent>(who).height == before, "a capsule under a scale that is not a number is not resized");
}

// THE UP OF THE WORLD IS ITS OWN, for the edge of the floor too: a box in a world laid on its back (up = +z) walks across the seams of tiles whose tops are the plane z = 0. The rule reads
// `up` of the controller (the first version of the review pass read the default), and with the wrong one the lowest plane is the wrong plane and the box stops dead at every seam.
void testABoxInAZUpWorldCrossesTheSeamsOfTiles() {
    for (const float drop : {1.0f, 2.0f, 3.0f}) {
        entt::registry registry;
        for (int i = -2; i < 30; ++i) slab(registry, glm::vec3(static_cast<float>(i) + 0.5f, 0.0f, -0.5f), glm::vec3(1.0f, 4.0f, 1.0f));   // tiles, their tops in the plane z = 0
        const entt::entity who = registry.create();
        registry.emplace<TransformComponent>(who).position = glm::vec3(0.2f, 0.0f, drop);
        registry.emplace<RigidBodyComponent>(who).isKinematic = true;
        registry.emplace<BoxColliderComponent>(who).size = glm::vec3(0.8f, 0.8f, 1.8f);
        auto& controller = registry.emplace<CharacterControllerComponent>(who);
        controller.up = glm::vec3(0.0f, 0.0f, 1.0f);
        glm::vec3 velocity(0.0f);
        const auto stepZ = [&](float wishX) {
            velocity.x = wishX;
            velocity.z -= 9.81f * kTick;
            velocity = CharacterController::Move(registry, who, velocity, kTick).velocity;
        };
        for (int i = 0; i < 90; ++i) stepZ(0.0f);
        const float x0 = positionOf(registry, who).x;
        for (int i = 0; i < 180; ++i) stepZ(4.0f);
        CHECK_MSG(positionOf(registry, who).x - x0 > 11.9f, "a box in a world with up = +z, dropped from " + std::to_string(drop) + ", walks 12 m over the tiles (" + std::to_string(positionOf(registry, who).x - x0) + ")");
    }
}

// The crouch is the controller's own edit and not a teleport: a rider that crouches between two ticks is still carried by the tick's move of its platform.
void testACrouchOnAMovingPlatformDoesNotLoseThePlatformsMove() {
    entt::registry registry;
    Lift lift = makeLift(registry);
    registry.get<BoxColliderComponent>(lift.entity).size = glm::vec3(40.0f, 0.5f, 4.0f);
    const entt::entity who = registry.create();
    registry.emplace<TransformComponent>(who).position = glm::vec3(0.0f, 0.52f, 0.0f);
    registry.emplace<RigidBodyComponent>(who).isKinematic = true;
    auto& capsule = registry.emplace<CapsuleColliderComponent>(who);
    capsule.radius = 0.25f;
    capsule.height = 1.0f;
    registry.emplace<CharacterControllerComponent>(who);
    Pilot pilot;
    pilot.entity = who;
    for (int i = 0; i < 30; ++i) step(registry, pilot, glm::vec3(0.0f));
    const glm::vec3 local0 = localOf(registry, lift, who);
    float worst = 0.0f;
    for (int t = 0; t < 12; ++t) {
        movePlatform(registry, lift, Motion::Constant, t, kTick);
        if (t == 4) CHECK(CharacterController::TrySetHeight(registry, who, 0.7f));   // between the platform's move and the character's
        if (t == 8) CHECK(CharacterController::TrySetHeight(registry, who, 1.0f));
        step(registry, pilot, glm::vec3(0.0f));
        const glm::vec3 local = localOf(registry, lift, who);
        worst = std::max(worst, std::fabs(local.x - local0.x));
    }
    CHECK_MSG(worst < 1.0e-3f, "crouching and standing between two ticks of a platform moving 2 m/s leaves the rider where it was on it, along the platform (worst " + std::to_string(worst) + " m, a lost tick is 0.033)");
}

// A velocity, a tick, a position or a collider whose arithmetic overflows (or is not a number) is no motion: the call is REFUSED before it changes anything. The first version checked the
// velocity and the tick but not what they make: 1e20 m/s over a tick squares past the largest float inside the length of the motion, the cast got a NaN, and Move returned a NaN velocity
// with `refused` false, which a game that feeds `result.velocity` back (the sample script does for its vertical speed) is then refused on every later tick; a NaN scale or radius was not
// refused at all, and the character walked through every wall and floor.
void testAnOverflowingOrNonFiniteMoveIsRefusedAndChangesNothing() {
    struct Ask {
        const char* name;
        glm::vec3 velocity;
        float tick;
    };
    const Ask asks[] = {
        {"3e38 m/s over a second", glm::vec3(3.0e38f, 0.0f, 0.0f), 1.0f},
        {"1e20 m/s over a tick", glm::vec3(1.0e20f, 0.0f, 0.0f), kTick},
        {"1e30 m/s over a tick", glm::vec3(1.0e30f, 0.0f, 0.0f), kTick},
        {"1 m/s over 3e38 seconds", glm::vec3(1.0f, 0.0f, 0.0f), 3.0e38f},
        {"a velocity whose length overflows with a tiny tick", glm::vec3(3.0e38f, 3.0e38f, 0.0f), 1.0e-30f},
    };
    for (const Ask& ask : asks) {
        entt::registry registry;
        ground(registry);
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
        settle(registry, pilot, 10);
        const uint64_t before = StateHash::Compute(registry);
        const glm::vec3 where = positionOf(registry, pilot.entity);
        const CharacterMoveResult refused = CharacterController::Move(registry, pilot.entity, ask.velocity, ask.tick);
        const std::string name = ask.name;
        CHECK_MSG(refused.refused, name + ": refused (not moved by an arithmetic that overflowed)");
        CHECK_MSG(sameBits(positionOf(registry, pilot.entity), where) && StateHash::Compute(registry) == before, name + ": and nothing changed, to the bit, the state hash included");
        CHECK_MSG(std::isfinite(refused.velocity.x) && std::isfinite(refused.moved.x), name + ": and what it gives back is a number");
        CHECK_MSG(!CharacterController::Move(registry, pilot.entity, glm::vec3(1.0f, 0.0f, 0.0f), kTick).refused, name + ": the next, sane Move is not refused (nothing was poisoned)");
    }
    // A platform teleported so far that the carry's LENGTH overflows (1e30 m is a finite number; its square is not): refused, nothing changed, and the next sane Move is not poisoned.
    {
        entt::registry registry;
        registry.ctx().emplace<SceneGeneration>().value = 9101;
        Lift lift = makeLift(registry);
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
        for (int i = 0; i < 10; ++i) step(registry, pilot, glm::vec3(0.0f));
        registry.get<TransformComponent>(lift.entity).position.x = 1.0e30f;
        const uint64_t before = StateHash::Compute(registry);
        const CharacterMoveResult refused = CharacterController::Move(registry, pilot.entity, glm::vec3(0.0f), kTick);
        CHECK_MSG(refused.refused && StateHash::Compute(registry) == before && std::isfinite(refused.velocity.x), "a carry whose length overflows is refused, and changes nothing");
        registry.get<TransformComponent>(lift.entity).position.x = 0.0f;
        CHECK_MSG(!CharacterController::Move(registry, pilot.entity, glm::vec3(0.0f), kTick).refused, "and the platform back, the rider is a rider again");
    }
    // A collider or a position that is not a number: refused, said once. (A scene of its own: the log remembers an entity's number per scene, and a fresh registry hands the low numbers out again.)
    {
        entt::registry registry;
        registry.ctx().emplace<SceneGeneration>().value = 9100;
        ground(registry);
        const entt::entity nanScale = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
        registry.get<TransformComponent>(nanScale).scale = glm::vec3(std::numeric_limits<float>::quiet_NaN());
        const entt::entity nanRadius = hero(registry, glm::vec3(10.0f, 0.92f, 0.0f));
        registry.get<CapsuleColliderComponent>(nanRadius).radius = std::numeric_limits<float>::infinity();
        const entt::entity nanPosition = hero(registry, glm::vec3(20.0f, 0.92f, 0.0f));
        registry.get<TransformComponent>(nanPosition).position.y = std::numeric_limits<float>::quiet_NaN();
        const entt::entity farAway = hero(registry, glm::vec3(1.0e30f, 0.92f, 0.0f));   // a finite number whose length (the square inside it) is not
        const entt::entity nanTurn = hero(registry, glm::vec3(30.0f, 0.92f, 0.0f));
        registry.get<TransformComponent>(nanTurn).rotation.y = std::numeric_limits<float>::quiet_NaN();   // the collider's axes are then not numbers, its centre is
        const int logged = CharacterController::LoggedWarnings();
        for (const entt::entity who : {nanScale, nanRadius, nanPosition, farAway, nanTurn}) {
            const glm::vec3 where = positionOf(registry, who);
            for (int i = 0; i < 5; ++i) {
                const CharacterMoveResult result = CharacterController::Move(registry, who, glm::vec3(3.0f, -2.0f, 0.0f), kTick);
                CHECK_MSG(result.refused, "a character whose scale, radius or position is not a number (or is 1e30 m from the origin) is refused");
            }
            CHECK_MSG(std::memcmp(&where, &registry.get<TransformComponent>(who).position, sizeof(glm::vec3)) == 0, "and not moved");
        }
        CHECK_MSG(CharacterController::LoggedWarnings() - logged == 5, "each said once, however often it is asked (" + std::to_string(CharacterController::LoggedWarnings() - logged) + " lines)");
    }
}

// The log of a refusal is once per entity, reason AND SCENE: a handle is reused by the next load of the same scene, so a second Play of a scene with the same mistake logged nothing and a
// parented character just stopped moving without a word. And the memory is bounded: past 64 distinct (entity, reason, scene) the oldest are forgotten and say it again.
void testTheWarningsAreOncePerSceneAndTheMemoryOfThemIsBounded() {
    CharacterController::ForgetWarnings();   // the memory is the process's: start from an empty one, so that the bound is counted from 0
    entt::registry registry;
    SceneGeneration& generation = registry.ctx().emplace<SceneGeneration>();
    generation.value = 9000;
    const entt::entity mother = registry.create();
    registry.emplace<TransformComponent>(mother);
    ground(registry);
    const entt::entity who = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
    registry.emplace<HierarchyComponent>(who).parent = mother;
    const int start = CharacterController::LoggedWarnings();
    for (int i = 0; i < 5; ++i) CharacterController::Move(registry, who, glm::vec3(1.0f, 0.0f, 0.0f), kTick);
    CHECK_MSG(CharacterController::LoggedWarnings() - start == 1, "a parented character says so once");
    generation.value = 9001;   // the scene was loaded again (Stop, undo, a load): the same handle, another scene
    for (int i = 0; i < 5; ++i) CharacterController::Move(registry, who, glm::vec3(1.0f, 0.0f, 0.0f), kTick);
    CHECK_MSG(CharacterController::LoggedWarnings() - start == 2, "and says so again in the next scene, once");
    // The bound: the memory holds 64 (entity, reason, scene) keys. Sixty-four parented characters of one scene say it once each and are all remembered; the sixty-fifth empties the memory
    // (a repeat is better than silence, and a set that never shrinks is a leak), so the first of them says it again and the newest does not.
    generation.value = 9002;
    CharacterController::ForgetWarnings();
    std::vector<entt::entity> crowd;
    for (int i = 0; i < 65; ++i) {
        crowd.push_back(hero(registry, glm::vec3(static_cast<float>(i) * 3.0f, 0.92f, 10.0f)));
        registry.emplace<HierarchyComponent>(crowd.back()).parent = mother;
    }
    const int crowded = CharacterController::LoggedWarnings();
    for (int i = 0; i < 64; ++i) CharacterController::Move(registry, crowd[static_cast<size_t>(i)], glm::vec3(1.0f, 0.0f, 0.0f), kTick);
    CHECK_MSG(CharacterController::LoggedWarnings() - crowded == 64, "sixty-four characters, sixty-four lines");
    CharacterController::Move(registry, crowd.front(), glm::vec3(1.0f, 0.0f, 0.0f), kTick);
    CHECK_MSG(CharacterController::LoggedWarnings() - crowded == 64, "and all sixty-four are remembered (the first says nothing again)");
    CharacterController::Move(registry, crowd.back(), glm::vec3(1.0f, 0.0f, 0.0f), kTick);
    CHECK_MSG(CharacterController::LoggedWarnings() - crowded == 65, "the sixty-fifth is a line of its own, and empties the memory");
    CharacterController::Move(registry, crowd.back(), glm::vec3(1.0f, 0.0f, 0.0f), kTick);
    CHECK_MSG(CharacterController::LoggedWarnings() - crowded == 65, "the newest is remembered");
    CharacterController::Move(registry, crowd.front(), glm::vec3(1.0f, 0.0f, 0.0f), kTick);
    CHECK_MSG(CharacterController::LoggedWarnings() - crowded == 66, "and the oldest was forgotten, and says it again (the memory does not grow without limit)");
}

// THE CARRY IS A MOTION OF ITS OWN. A platform that RISES into its rider by more than the skin and a millimetre in a tick had that rider's start reported as an overlap, pushed out by the full
// penetration, and THEN carried by the platform's move on top of it: the rider overshot by one tick of the platform's rise and was snapped back the next, so its height above the platform
// alternated by the platform's rise per tick (0.025 m at 1.5 m/s, 0.06 at 3.6, 0.1 at 6; lost altogether at 20 Hz and 3.6 m/s). The carry is now cast on its own, ignoring the floor it is
// carried by (the carried pose is a rest pose on it, by construction), and the character's own motion is cast from there against everything.
void testARiderOnALiftThatRisesOrFallsIsCarriedExactlyAtAnySpeed() {
    struct Case {
        float speed;
        float tick;
    };
    const Case cases[] = {{0.5f, 1.0f / 60.0f}, {1.2f, 1.0f / 60.0f}, {1.5f, 1.0f / 60.0f}, {3.6f, 1.0f / 60.0f}, {6.0f, 1.0f / 60.0f}, {-1.5f, 1.0f / 60.0f}, {-6.0f, 1.0f / 60.0f},
                          {1.5f, 1.0f / 20.0f}, {3.6f, 1.0f / 20.0f}, {-3.6f, 1.0f / 20.0f}};
    for (const Case& c : cases) {
        entt::registry registry;
        Lift lift = makeLift(registry);
        registry.get<TransformComponent>(lift.entity).position.y = 100.0f - 0.25f;   // far from the ground, so a fall is a fall (the rider lands and the lift then rises or falls from y = 100)
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 100.92f, 0.0f));
        for (int i = 0; i < 20; ++i) step(registry, pilot, glm::vec3(0.0f), c.tick);
        const float top0 = registry.get<TransformComponent>(lift.entity).position.y + 0.25f;
        const float above0 = positionOf(registry, pilot.entity).y - top0;
        float lowest = 1.0e9f, highest = -1.0e9f;
        int lost = 0;
        for (int t = 0; t < 100; ++t) {
            const glm::vec3 at = registry.get<TransformComponent>(lift.entity).position;
            PhysicsSystem::MoveKinematic(registry, lift.entity, at + glm::vec3(0.0f, c.speed * c.tick, 0.0f), c.tick);
            step(registry, pilot, glm::vec3(0.0f), c.tick);
            const float above = positionOf(registry, pilot.entity).y - (registry.get<TransformComponent>(lift.entity).position.y + 0.25f);
            lowest = std::min(lowest, above);
            highest = std::max(highest, above);
            if (!groundedOf(registry, pilot.entity)) ++lost;
        }
        const std::string name = "a lift at " + std::to_string(c.speed) + " m/s, tick " + std::to_string(c.tick);
        CHECK_MSG(lost == 0, name + ": the rider is on it on every tick (" + std::to_string(lost) + " ticks not)");
        CHECK_MSG(highest - lowest < 1.0e-3f && closeTo(lowest, above0, 1.0e-3f), name + ": and its height above the platform does not move: " + std::to_string(lowest) + " to " + std::to_string(highest) + " from " + std::to_string(above0));
    }
}

// What the carry may not do: carry a rider THROUGH something. The carry is cast against everything but the floor it comes from, and stops at a contact. (A rider squeezed between a rising
// platform and a ceiling is a crush, which has no answer: the platform's push-out takes it into the ceiling, bounded to what the platform rose, and the game decides what a crush is.)
void testAPlatformCannotCarryItsRiderThroughAWall() {
    {
        entt::registry registry;
        Lift lift = makeLift(registry);
        registry.get<BoxColliderComponent>(lift.entity).size = glm::vec3(60.0f, 0.5f, 8.0f);
        slab(registry, glm::vec3(5.0f, 3.0f, 0.0f), glm::vec3(1.0f, 6.0f, 20.0f));   // a wall, its face at x = 4.5, above the platform
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
        for (int i = 0; i < 10; ++i) step(registry, pilot, glm::vec3(0.0f));
        bool crossed = false;
        float deepest = 0.0f;
        for (int t = 0; t < 240; ++t) {
            movePlatform(registry, lift, Motion::Constant, t, kTick);
            step(registry, pilot, glm::vec3(0.0f));
            crossed = crossed || positionOf(registry, pilot.entity).x > 4.5f - 0.4f + 0.005f;
            deepest = std::max(deepest, penetrationOf(registry, pilot.entity));
        }
        CHECK_MSG(!crossed && closeTo(positionOf(registry, pilot.entity).x, 4.5f - 0.4f - 0.02f, 3.0e-3f), "a platform moving into a wall stops its rider at the wall's face, a skin away (x " + std::to_string(positionOf(registry, pilot.entity).x) + ")");
        CHECK_MSG(deepest < 2.0e-3f, "and never puts it into the wall (deepest " + std::to_string(deepest) + ")");
        CHECK_MSG(controllerOf(registry, pilot.entity).state.onWall, "and it reports the wall");
    }
}

// A carry that is a big move cannot tunnel a thin wall: it is cast, and stops at the wall's face (the push-out alone, which the mutant of the review pass left in its place, takes a rider
// that has already gone through a 10 cm wall out of its far side). And a TILTED platform moved sideways: the rider's start is not a rest pose on the platform in its new place, the
// carry is cast without the floor it comes from and lands it in the rest pose, where a carry cast against the floor itself meets it first and stops short (the rider slides back).
void testABigCarryDoesNotTunnelAThinWallAndATiltedPlatformCarriesItsRiderExactly() {
    {
        entt::registry registry;
        Lift lift = makeLift(registry);
        registry.get<BoxColliderComponent>(lift.entity).size = glm::vec3(40.0f, 0.5f, 8.0f);
        slab(registry, glm::vec3(2.5f, 3.0f, 0.0f), glm::vec3(0.1f, 6.0f, 20.0f));   // a thin wall, its near face at x = 2.45
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
        for (int i = 0; i < 10; ++i) step(registry, pilot, glm::vec3(0.0f));
        PhysicsSystem::MoveKinematic(registry, lift.entity, registry.get<TransformComponent>(lift.entity).position + glm::vec3(6.0f, 0.0f, 0.0f), kTick);   // 6 m in one tick
        step(registry, pilot, glm::vec3(0.0f));
        CHECK_MSG(closeTo(positionOf(registry, pilot.entity).x, 2.45f - 0.4f - 0.02f, 3.0e-3f), "a platform that jumps 6 m through a 10 cm wall carries its rider up to the wall and not through it (x " + std::to_string(positionOf(registry, pilot.entity).x) + ")");
    }
    {
        entt::registry registry;
        const entt::entity platform = registry.create();
        auto& transform = registry.emplace<TransformComponent>(platform);
        transform.position = glm::vec3(0.0f, -0.25f, 0.0f);
        transform.rotation = glm::vec3(0.0f, 0.0f, -0.35f);   // tilted 20 degrees about z, falling towards +x, inside the walkable limit: moved towards +x its surface comes UP under the rider
        registry.emplace<BoxColliderComponent>(platform).size = glm::vec3(40.0f, 0.5f, 8.0f);
        registry.emplace<RigidBodyComponent>(platform).isKinematic = true;
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 1.2f, 0.0f));
        for (int i = 0; i < 30; ++i) step(registry, pilot, glm::vec3(0.0f));
        const auto local = [&] { return glm::vec3(glm::inverse(registry.get<TransformComponent>(platform).getModelMatrix()) * glm::vec4(positionOf(registry, pilot.entity), 1.0f)); };
        CHECK_MSG(groundedOf(registry, pilot.entity) && controllerOf(registry, pilot.entity).state.floorEntity == platform, "it stands on the tilted platform");
        const glm::vec3 local0 = local();
        float worst = 0.0f;
        for (int t = 0; t < 60; ++t) {   // 3 m/s: the rider's old pose is within the skin's band of the platform in its new place
            PhysicsSystem::MoveKinematic(registry, platform, registry.get<TransformComponent>(platform).position + glm::vec3(3.0f * kTick, 0.0f, 0.0f), kTick);
            step(registry, pilot, glm::vec3(0.0f));
            worst = std::max(worst, glm::length(local() - local0));
        }
        for (int t = 0; t < 60; ++t) {   // 8 m/s: it is DEEPER than the band (0.133 m x sin 20 degrees = 4.5 cm), so a carry cast against the platform itself starts overlapping it and is dropped
            PhysicsSystem::MoveKinematic(registry, platform, registry.get<TransformComponent>(platform).position + glm::vec3(8.0f * kTick, 0.0f, 0.0f), kTick);
            step(registry, pilot, glm::vec3(0.0f));
            worst = std::max(worst, glm::length(local() - local0));
        }
        CHECK_MSG(worst < 2.0e-3f && groundedOf(registry, pilot.entity), "carried sideways on a 20 degree platform at 3 and at 8 m/s the rider keeps its place on it to 2 mm over 120 ticks (worst " + std::to_string(worst) + ")");
    }
}

// THE TICK IT LEAVES THE FLOOR: the carry of that tick has been applied, so floorVelocity says how the floor moved (it was zero, and that is the tick a game that gives a jump the platform's
// speed reads it), while floorEntity is already null.
void testFloorVelocityIsTheCarryOnTheTickTheCharacterLeavesTheFloor() {
    entt::registry registry;
    Lift lift = makeLift(registry);
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
    for (int i = 0; i < 10; ++i) step(registry, pilot, glm::vec3(0.0f));
    for (int t = 0; t < 6; ++t) {
        movePlatform(registry, lift, Motion::Constant, t, kTick);
        step(registry, pilot, glm::vec3(0.0f));
    }
    CHECK_MSG(nearVec(controllerOf(registry, pilot.entity).state.floorVelocity, glm::vec3(2.0f, 0.0f, 0.0f), 1.0e-3f), "riding: floorVelocity is the platform's 2 m/s");
    movePlatform(registry, lift, Motion::Constant, 6, kTick);
    pilot.velocity.y = 8.0f;   // a jump
    const CharacterMoveResult jump = step(registry, pilot, glm::vec3(0.0f));
    const auto& state = controllerOf(registry, pilot.entity).state;
    CHECK_MSG(!state.grounded && state.floorEntity == entt::null, "the tick it jumps it is off the floor and tracks none");
    CHECK_MSG(jump.moved.x > 2.0f * kTick - 1.0e-3f, "it was carried by the platform's move of the tick (" + std::to_string(jump.moved.x) + ")");
    CHECK_MSG(nearVec(state.floorVelocity, glm::vec3(2.0f, 0.0f, 0.0f), 1.0e-3f), "and floorVelocity says the floor moved 2 m/s under it on that tick: " + str(state.floorVelocity));
    movePlatform(registry, lift, Motion::Constant, 7, kTick);
    step(registry, pilot, glm::vec3(0.0f));
    CHECK_MSG(state.floorVelocity == glm::vec3(0.0f), "and the tick after, in the air, it is zero again");
}

// constantSpeedOnSlope HOLDS the speed a character walks at, up a slope and down it, for a game that does what the contract tells it and the sample script does: carry the velocity Move gives
// back (its vertical part is the game's vertical speed next tick), add gravity, set the horizontal wish. The first version projected the horizontal wish into the floor's plane and then
// ADDED the vertical speed of the game on top of it, so the slope-following fall that came back as the next tick's vertical speed was counted twice: on a 30 degree hull ramp a wish of 6 m/s
// walked at 8.3 m/s downhill, at 12.6 on 45 degrees (1 / cos^2 of the slope), and uphill the gravity of the game bit 0.25 m/s off it (5.75).
void testConstantSpeedOnASlopeIsTheWalkingSpeedUpAndDownForAGameThatCarriesTheReturnedVelocity() {
    for (const float degrees : {15.0f, 30.0f, 40.0f, 45.0f}) {
        for (const float direction : {1.0f, -1.0f}) {
            entt::registry registry;
            ground(registry);
            const float run = 14.0f;
            ramp(registry, degrees, run);   // y = x tan(degrees) from x = 0 to x = run
            const float slope = std::tan(glm::radians(degrees));
            const float startX = direction > 0.0f ? -2.0f : run - 1.0f;
            const float startY = direction > 0.0f ? 0.92f : slope * startX + 0.92f / std::cos(glm::radians(degrees)) + 0.05f;
            Pilot pilot;
            pilot.entity = hero(registry, glm::vec3(startX, startY, 0.0f));
            pilot.gravity = 30.0f;
            controllerOf(registry, pilot.entity).stepHeight = 0.3f;
            for (int i = 0; i < 20; ++i) step(registry, pilot, glm::vec3(0.0f));
            float total = 0.0f, fastest = 0.0f;
            int counted = 0, lost = 0;
            glm::vec3 previous = positionOf(registry, pilot.entity);
            for (int i = 0; i < 90; ++i) {
                step(registry, pilot, glm::vec3(6.0f * direction, 0.0f, 0.0f));
                const glm::vec3 now = positionOf(registry, pilot.entity);
                const float speed = glm::length(now - previous) / kTick;
                previous = now;
                if (now.x > 0.5f && now.x < run - 0.5f) {
                    total += speed;
                    fastest = std::max(fastest, speed);
                    ++counted;
                    if (!groundedOf(registry, pilot.entity)) ++lost;
                }
            }
            const std::string name = std::to_string(static_cast<int>(degrees)) + " degrees " + (direction > 0.0f ? "uphill" : "downhill");
            CHECK_MSG(counted > 40 && lost == 0, name + ": it was on the slope and grounded for a while (" + std::to_string(counted) + " ticks, " + std::to_string(lost) + " not grounded)");
            CHECK_MSG(counted > 0 && closeTo(total / static_cast<float>(std::max(counted, 1)), 6.0f, 0.05f) && fastest < 6.1f, name + ": the ground speed is the wish, 6 m/s (mean " + std::to_string(total / static_cast<float>(std::max(counted, 1))) + ", fastest " + std::to_string(fastest) + ")");
        }
    }
}

// A SOLID CHILD OF THE CHARACTER (a hitbox, a held item, a hat) is part of the character and not an obstacle to it: the cast ignored only the mover's own collider, so a child that
// overlapped the capsule was pushed out of every tick (a child at the centre shoved the character along at 30 m/s; one 1 m above it, overlapping the head region, froze it where it stood).
void testASolidChildOfTheCharacterIsNotInItsWay() {
    for (const float offset : {0.0f, 0.5f, 1.0f}) {
        entt::registry registry;
        ground(registry);
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
        const entt::entity child = registry.create();
        registry.emplace<TransformComponent>(child).position = glm::vec3(0.0f, offset, 0.0f);   // local to the character
        registry.emplace<BoxColliderComponent>(child).size = glm::vec3(0.3f);
        registry.emplace<HierarchyComponent>(child).parent = pilot.entity;
        const entt::entity grandchild = registry.create();   // and a grandchild of it is the character's too
        registry.emplace<TransformComponent>(grandchild).position = glm::vec3(0.1f, 0.0f, 0.0f);
        registry.emplace<BoxColliderComponent>(grandchild).size = glm::vec3(0.3f);
        registry.emplace<HierarchyComponent>(grandchild).parent = child;
        TransformSystem::UpdateWorldTransforms(registry);
        for (int i = 0; i < 20; ++i) {
            step(registry, pilot, glm::vec3(0.0f));
            TransformSystem::UpdateWorldTransforms(registry);
        }
        const float x0 = positionOf(registry, pilot.entity).x;
        for (int i = 0; i < 120; ++i) {
            step(registry, pilot, glm::vec3(3.0f, 0.0f, 0.0f));
            TransformSystem::UpdateWorldTransforms(registry);
        }
        const float walked = positionOf(registry, pilot.entity).x - x0;
        const std::string name = "a solid child " + std::to_string(offset) + " m above the centre";
        CHECK_MSG(closeTo(walked, 6.0f, 0.05f), name + ": the character walks 6 m in 2 s (" + std::to_string(walked) + ")");
        CHECK_MSG(groundedOf(registry, pilot.entity) && closeTo(positionOf(registry, pilot.entity).y, 0.92f, 5.0e-3f), name + ": and stands on the floor");
    }
    // The child is still a collider for everyone else: another character walks into it.
    {
        entt::registry registry;
        ground(registry);
        const entt::entity owner = hero(registry, glm::vec3(10.0f, 0.92f, 0.0f));
        const entt::entity hat = registry.create();
        registry.emplace<TransformComponent>(hat).position = glm::vec3(0.0f, 0.0f, 0.0f);
        registry.emplace<BoxColliderComponent>(hat).size = glm::vec3(0.6f, 1.8f, 0.6f);
        registry.emplace<HierarchyComponent>(hat).parent = owner;
        TransformSystem::UpdateWorldTransforms(registry);
        Pilot walker;
        walker.entity = hero(registry, glm::vec3(5.0f, 0.92f, 0.0f));
        settle(registry, walker, 10);
        for (int i = 0; i < 240; ++i) step(registry, walker, glm::vec3(3.0f, 0.0f, 0.0f));
        CHECK_MSG(positionOf(registry, walker.entity).x < 10.0f - 0.3f - 0.4f + 0.01f, "a collider under another character is that character's body to everyone else (the walker stopped at x " + std::to_string(positionOf(registry, walker.entity).x) + ")");
    }
    // And standing up is not refused by the character's own hat.
    {
        entt::registry registry;
        ground(registry);
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
        const entt::entity hat = registry.create();
        registry.emplace<TransformComponent>(hat).position = glm::vec3(0.0f, 1.0f, 0.0f);   // local: above the head of the crouched capsule, inside the standing one
        registry.emplace<BoxColliderComponent>(hat).size = glm::vec3(0.5f);
        registry.emplace<HierarchyComponent>(hat).parent = pilot.entity;
        TransformSystem::UpdateWorldTransforms(registry);
        settle(registry, pilot, 10);
        CHECK(CharacterController::TrySetHeight(registry, pilot.entity, 1.0f));
        settle(registry, pilot, 10);
        TransformSystem::UpdateWorldTransforms(registry);
        CHECK_MSG(CharacterController::TrySetHeight(registry, pilot.entity, 1.8f), "a solid child of the character is not in the way of its standing up");
    }
}

// A character whose position is LOCKED on an axis `up` points along (a top-down plane lock on y with the default up) cannot step: the step lifts it along `up`, and a lock is not the
// step's to break. The first version lifted, moved forward and dropped without the lock: 88 of 120 ticks of a walk into a 0.2 m step ended with y off its locked value (1.0055 for 1).
// A lock on an axis that is not along `up` (the 2D character, z) steps as before.
void testAStepIsNotTakenAlongALockedAxisAndIsTakenAlongAnyOther() {
    for (const int lockedAxis : {1, 2, 0}) {
        entt::registry registry;
        ground(registry);
        slab(registry, glm::vec3(3.0f, 0.1f, 0.0f), glm::vec3(2.0f, 0.2f, 8.0f));   // a step of 0.2 m, its face at x = 2
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
        auto& body = registry.get<RigidBodyComponent>(pilot.entity);
        body.lockPosition = glm::bvec3(lockedAxis == 0, lockedAxis == 1, lockedAxis == 2);
        controllerOf(registry, pilot.entity).stepHeight = 0.3f;
        pilot.gravity = lockedAxis == 1 ? 0.0f : 9.81f;
        const float y0 = positionOf(registry, pilot.entity).y;
        int broken = 0;
        float climbedTo = y0;
        for (int i = 0; i < 120; ++i) {
            step(registry, pilot, glm::vec3(lockedAxis == 0 ? 0.0f : 3.0f, 0.0f, 0.0f));
            if (lockedAxis == 1 && positionOf(registry, pilot.entity).y != y0) ++broken;
            if (lockedAxis == 0 && positionOf(registry, pilot.entity).x != 0.0f) ++broken;
            climbedTo = std::max(climbedTo, positionOf(registry, pilot.entity).y);
        }
        const std::string name = lockedAxis == 1 ? "locked on y (along up)" : (lockedAxis == 2 ? "locked on z (the 2D character)" : "locked on x");
        if (lockedAxis == 1) {
            CHECK_MSG(broken == 0, name + ": the position never leaves its locked value, to the bit (" + std::to_string(broken) + " ticks did)");
            // The capsule's round bottom meets the step's EDGE, 0.2 up, 0.358 m from its centre in x (the fattened radius is 0.42): 1.642.
            CHECK_MSG(closeTo(positionOf(registry, pilot.entity).x, 1.642f, 0.01f), name + ": and the step is a wall to it, met at its edge (x " + std::to_string(positionOf(registry, pilot.entity).x) + ")");
        } else if (lockedAxis == 2) {
            CHECK_MSG(closeTo(climbedTo, y0 + 0.2f, 0.01f) && positionOf(registry, pilot.entity).z == 0.0f, name + ": it climbs the step and stays in its plane (top y " + std::to_string(climbedTo) + ")");
        } else {
            CHECK_MSG(broken == 0, name + ": it is held where it is");
        }
    }
}

// A FLOOR MADE OF TILES. The collider is cast fattened by the skin, so a character resting on its floor has the bottom plane of its FAT collider exactly in the floor's plane (to 1e-7), and
// the edge where the next tile begins lies in it: the cast reports that edge as a hit at distance 0 with a horizontal normal (the tile's side face, 1e-7 below the fat box's bottom, within
// the cast's tolerance), which is classified as a wall. A capsule or a sphere never meets that edge with a horizontal normal; a BOX did, at every seam, whether it stalled depending on one
// ulp of the height it came to rest at (a drop from 1.0 walked, from 3.0 stopped dead at x = 1.38). A contact with a vertical face at the very bottom of the shape is the floor's own edge.
void testABoxAndACapsuleWalkAcrossTheSeamsOfATiledFloorWhateverHeightTheyCameToRestAt() {
    int boxStalls = 0, capsuleStalls = 0, boxRuns = 0, capsuleRuns = 0;
    float worst = 12.0f;
    for (const Kind kind : {Kind::Box, Kind::Capsule}) {
        for (const float drop : {1.0f, 1.2f, 1.5f, 2.0f, 3.0f, 3.7f, 5.0f}) {
            for (const float skin : {0.005f, 0.02f, 0.05f}) {
                for (const float stepHeight : {0.0f, 0.3f}) {
                    entt::registry registry;
                    for (int i = -2; i < 30; ++i) slab(registry, glm::vec3(static_cast<float>(i) + 0.5f, -0.5f, 0.0f), glm::vec3(1.0f, 1.0f, 4.0f));   // 1 m tiles, their tops in one plane
                    Pilot pilot;
                    pilot.entity = hero(registry, glm::vec3(0.2f, drop, 0.0f), kind);
                    controllerOf(registry, pilot.entity).skinWidth = skin;
                    controllerOf(registry, pilot.entity).stepHeight = stepHeight;
                    settle(registry, pilot, 90);
                    const float x0 = positionOf(registry, pilot.entity).x;
                    for (int i = 0; i < 180; ++i) step(registry, pilot, glm::vec3(4.0f, 0.0f, 0.0f));
                    const float walked = positionOf(registry, pilot.entity).x - x0;
                    const bool stalled = walked < 11.9f;
                    (kind == Kind::Box ? boxRuns : capsuleRuns) += 1;
                    (kind == Kind::Box ? boxStalls : capsuleStalls) += stalled ? 1 : 0;
                    if (stalled) worst = std::min(worst, walked);
                }
            }
        }
    }
    CHECK_MSG(capsuleStalls == 0, "a capsule walks 12 m over the tiles in all " + std::to_string(capsuleRuns) + " settings (" + std::to_string(capsuleStalls) + " stalled)");
    CHECK_MSG(boxStalls == 0, "and so does a box, in every one of " + std::to_string(boxRuns) + " settings of skin, step height and the height it came to rest at (" + std::to_string(boxStalls) + " stalled, the worst after " + std::to_string(worst) + " m)");
    // Sliding along a wall built of the same tiles: a box pressed into it at 45 degrees slides along it the whole way.
    for (const Kind kind : {Kind::Box, Kind::Capsule}) {
        entt::registry registry;
        ground(registry);
        for (int i = -4; i < 30; ++i) slab(registry, glm::vec3(5.5f, 3.0f, static_cast<float>(i) + 0.5f), glm::vec3(1.0f, 6.0f, 1.0f));   // a wall of 1 m boxes, its face at x = 5
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f), kind);
        settle(registry, pilot, 30);
        for (int i = 0; i < 180; ++i) step(registry, pilot, glm::vec3(3.0f, 0.0f, 3.0f));
        CHECK_MSG(positionOf(registry, pilot.entity).z > 8.5f, std::string(kind == Kind::Box ? "a box" : "a capsule") + " pressed into a wall of tiles slides along it the whole way (z " + std::to_string(positionOf(registry, pilot.entity).z) + " of 9)");
    }
}

// THE LIMIT THAT IS LEFT (measured by the review pass of S2, written in ARCHITECTURE.md 7p): a ramp whose foot edge lies EXACTLY in the floor's plane. A capsule walks it at every angle; a
// BOX with stepHeight 0 meets the foot as a tie between its own front face and the ramp's, which the cast decides for the face at some angles (10 degrees here: it stops with its face at the
// foot), and walks it with a step height of a few centimetres or with the foot 0.5 mm under the floor. That is held here as what works, not as what stops.
void testAFlushRampIsWalkedByACapsuleAtEveryAngleAndByABoxWithAStepHeight() {
    for (const Kind kind : {Kind::Capsule, Kind::Box}) {
        for (const float degrees : {10.0f, 15.0f, 20.0f, 25.0f, 30.0f, 35.0f, 40.0f, 45.0f}) {
            entt::registry registry;
            ground(registry);
            const float a = glm::radians(degrees), length = 30.0f;
            const glm::vec3 along(std::cos(a), std::sin(a), 0.0f), normal(-std::sin(a), std::cos(a), 0.0f);
            slab(registry, along * (length * 0.5f) - normal * 0.5f, glm::vec3(length, 1.0f, 8.0f), glm::vec3(0.0f, 0.0f, a));   // its top face passes through (0, 0): the foot is flush
            Pilot pilot;
            pilot.entity = hero(registry, glm::vec3(-2.0f, 0.92f, 0.0f), kind);
            controllerOf(registry, pilot.entity).stepHeight = kind == Kind::Box ? 0.3f : 0.0f;
            settle(registry, pilot, 30);
            for (int i = 0; i < 150; ++i) step(registry, pilot, glm::vec3(4.0f, 0.0f, 0.0f));
            CHECK_MSG(positionOf(registry, pilot.entity).x > 5.0f && groundedOf(registry, pilot.entity),
                      std::string(kind == Kind::Box ? "a box with a step height" : "a capsule") + " walks a ramp of " + std::to_string(static_cast<int>(degrees)) + " degrees whose foot is flush with the floor (x " + std::to_string(positionOf(registry, pilot.entity).x) + ")");
        }
    }
}

// THE ORDER OF THE DEMO'S TWO SCRIPTS. ScriptEngine::Update walks view<ScriptComponent>, and EnTT walks a view NEWEST FIRST, so of two scripts the one whose component was added LATER runs first
// (a scene file creates its entities in file order: the one later in the file runs first). The sample lift moves itself by moveKinematic, and the character reads the floor's live transform in
// its own script, so the carry is exact only when the lift's script runs before the character's: the lift is the LATER entity of the scene. The first version of the demo scene had them the
// other way round (and four sentences saying that the earlier entity runs first), which carried its rider one tick late: the rider sank 2 cm into the lift rising and floated 2 cm above it
// falling. test_scripts (with the real plugin) holds the consequence; this holds the scene.
void testTheDemoScenesLiftScriptRunsBeforeTheCharactersScript() {
    entt::registry registry;
    CHECK(SceneSerializer::Deserialize(registry, "assets/scenes/PlatformerDemo.scene").ok);
    std::vector<std::string> order;
    for (const entt::entity entity : registry.view<ScriptComponent>()) order.push_back(registry.get<TagComponent>(entity).tag);
    CHECK_MSG(order.size() == 2 && order[0] == "Lift" && order[1] == "Character", "in the demo scene the lift's script is walked before the character's (the later entity of the file runs first: " + (order.empty() ? std::string("none") : order[0]) + " then " + (order.size() > 1 ? order[1] : std::string("none")) + ")");
}

// THE TRANSCRIPTIONS ARE THE PLUGIN'S. The demo run above registers two functions written out in this file under the plugin's names, because this suite loads no library, and its pin
// (and the determinism claim) is a claim about THEM: nothing tied them to the plugin's own, whose copy has one more guard line. Held here by their text: the two bodies of the plugin, read
// from the source, less their comments, their whitespace and the guard (a null block), are the two bodies of this file, character for character.
std::string readWholeFile(const char* path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// The text between the braces of the function whose signature starts at `signature`, with line comments, whitespace and the given guard statement removed.
std::string bodyOf(const std::string& text, const std::string& signature, const std::string& guard) {
    const size_t at = text.find(signature);
    if (at == std::string::npos) return "(no such function: " + signature + ")";
    size_t open = text.find('{', at);
    int depth = 0;
    size_t i = open;
    std::string body;
    for (; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '/') {
            while (i < text.size() && text[i] != '\n') ++i;
            continue;
        }
        if (c == '{') { if (depth++ == 0) continue; }
        if (c == '}') { if (--depth == 0) break; }
        if (c != ' ' && c != '\n' && c != '\r' && c != '\t') body += c;
    }
    std::string stripped;
    std::string compactGuard;
    for (const char c : guard) { if (c != ' ') compactGuard += c; }
    const size_t where = compactGuard.empty() ? std::string::npos : body.find(compactGuard);
    if (where != std::string::npos) body.erase(where, compactGuard.size());
    return body;
}

void testTheDemoRunsTranscriptionsAreTheSamplePluginsOwnScripts() {
    const std::string plugin = readWholeFile("plugins/sample_scripts/SampleScripts.cpp");
    const std::string mine = readWholeFile("tests/test_character.cpp");
    CHECK_MSG(!plugin.empty() && !mine.empty(), "the plugin's source and this suite's are read from the repository root");
    const std::string pluginCharacter = bodyOf(plugin, "void platformerCharacterScript(SupersonicScriptContext* ctx)", "if (!ctx->input || !ctx->character || !ctx->data) return;");
    const std::string myCharacter = bodyOf(mine, "void demoCharacter(SupersonicScriptContext* ctx)", "");
    CHECK_MSG(pluginCharacter.size() > 500 && pluginCharacter == myCharacter, "demoCharacter is platformerCharacterScript, less its comments and its guard (" + std::to_string(pluginCharacter.size()) + " and " + std::to_string(myCharacter.size()) + " characters)");
    const std::string pluginLift = bodyOf(plugin, "void platformLiftScript(SupersonicScriptContext* ctx)", "if (!ctx->character || !ctx->data) return;");
    const std::string myLift = bodyOf(mine, "void demoLift(SupersonicScriptContext* ctx)", "");
    CHECK_MSG(pluginLift.size() > 400 && pluginLift == myLift, "demoLift is platformLiftScript, less its comments and its guard (" + std::to_string(pluginLift.size()) + " and " + std::to_string(myLift.size()) + " characters)");
}

// maxSlides: "the floor is one of the slides: a walker whose velocity presses it into the floor every tick (gravity added by the game) spends one on the floor each Move, so 1 leaves it none for
// a wall and 2 is the least that walks" is written at the field and was held by nothing. It holds with constantSpeedOnSlope OFF (the vertical wish is the game's, and the floor takes
// it every tick); with it ON (the default) a grounded walker does not press into its floor any more (the downward wish is not part of the walk: the slope-speed fix of this pass), so 1 walks
// there, a tick late. The saturated numbers a scene can say (1e10, -1e10) are held to 1..16 by Move.
void testMaxSlidesIsHeldToOneToSixteenAndTheFloorTakesOneOfThem() {
    const auto walkedWith = [](int maxSlides, bool constantSpeed) {
        entt::registry registry;
        ground(registry);
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
        controllerOf(registry, pilot.entity).maxSlides = maxSlides;
        controllerOf(registry, pilot.entity).constantSpeedOnSlope = constantSpeed;
        for (int i = 0; i < 60; ++i) step(registry, pilot, glm::vec3(3.0f, 0.0f, 0.0f));
        return positionOf(registry, pilot.entity).x;
    };
    CHECK_MSG(closeTo(walkedWith(1, false), 0.0f, 1.0e-3f), "with constantSpeedOnSlope off, maxSlides 1 walks nowhere under gravity: the floor takes the only slide (x " + std::to_string(walkedWith(1, false)) + ")");
    CHECK_MSG(closeTo(walkedWith(2, false), 3.0f, 1.0e-2f) && closeTo(walkedWith(4, false), 3.0f, 1.0e-2f), "2 is the least that walks, and the default 4 walks as well (" + std::to_string(walkedWith(2, false)) + ", " + std::to_string(walkedWith(4, false)) + ")");
    CHECK_MSG(closeTo(walkedWith(1, true), 2.95f, 1.0e-2f), "with it on, 1 walks and loses the first tick, which settles it onto the floor (x " + std::to_string(walkedWith(1, true)) + ")");
    for (const bool constantSpeed : {false, true}) {
        CHECK_MSG(walkedWith(std::numeric_limits<int>::max(), constantSpeed) == walkedWith(16, constantSpeed) && walkedWith(std::numeric_limits<int>::min(), constantSpeed) == walkedWith(1, constantSpeed) &&
                      walkedWith(0, constantSpeed) == walkedWith(1, constantSpeed) && walkedWith(-7, constantSpeed) == walkedWith(1, constantSpeed),
                  "a number of slides past 16 is 16, and one under 1 is 1 (what a scene saying 1e10 or -1e10 reads as)");
    }
}

// WHAT IS LEFT OF A DEEP EMBEDDING (a limit, written in ARCHITECTURE.md 7p, held here as what it IS, not as what it was said to be). A character put 1 m inside a thick wall that stands
// on the floor is NOT walked out of the nearer face over a few ticks, as the first account said: the narrowphase's push-out direction for a capsule buried that deep is chosen by the nearest
// face to the capsule's CENTRE, which here is the wall's bottom, so the controller is pushed down into the floor, the floor pushes it back up, and it goes on swinging by half a metre a
// Move (the cap) without ever leaving. What the controller guarantees is what is held: no Move goes further than the cap, it never ends on the far side of the wall, it never produces a
// number that is not one. (Shallow embeddings, 0.2 to 0.8 m, are out in one or two ticks: testStartingInsideAWallIsDepenetrated.) A game that puts a character that deep teleports it.
void testADeepEmbeddingInAWallOnTheFloorStaysBoundedAndNeverCrossesTheWall() {
    for (const float depth : {1.0f, 1.5f, 1.8f}) {
        entt::registry registry;
        ground(registry);
        slab(registry, glm::vec3(8.0f, 2.0f, 0.0f), glm::vec3(4.0f, 4.0f, 10.0f));   // x from 6 to 10, standing on the floor, 4 m tall
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(6.0f + depth, 0.92f, 0.0f));
        glm::vec3 previous = positionOf(registry, pilot.entity);
        float longest = 0.0f;
        bool crossed = false, finite = true;
        for (int i = 0; i < 60; ++i) {
            step(registry, pilot, glm::vec3(0.0f));
            const glm::vec3 now = positionOf(registry, pilot.entity);
            longest = std::max(longest, glm::length(now - previous));
            previous = now;
            crossed = crossed || now.x > 10.0f || now.x < 5.0f;
            finite = finite && std::isfinite(now.x) && std::isfinite(now.y) && std::isfinite(now.z);
        }
        const std::string name = "buried " + std::to_string(depth) + " m in a wall on the floor";
        CHECK_MSG(longest <= 0.5f + 1.0e-3f, name + ": no Move goes further than the cap of half a metre (longest " + std::to_string(longest) + ")");
        CHECK_MSG(!crossed && finite, name + ": it never ends on the far side of the wall, and every number is a number");
    }
}

// ---- Tile maps, one-way platforms and a moving platform under a walker (S35) ------------------------------------------------------------------------------------

// A map from rows of characters, the top row first: '.' empty, '#' Solid (atlas index 0), '=' OneWayTop (1), '/' a slope that rises to the right (2). The collider's table says what the indices are.
entt::entity tileMap(entt::registry& registry, const std::vector<std::string>& rows, const glm::vec3& position) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    auto& map = registry.emplace<TilemapComponent>(entity);
    map.atlasColumns = 3;
    uint32_t width = 0;
    for (const std::string& row : rows) width = std::max<uint32_t>(width, static_cast<uint32_t>(row.size()));
    map.Resize(width, static_cast<uint32_t>(rows.size()));
    for (uint32_t row = 0; row < rows.size(); ++row) {
        for (uint32_t column = 0; column < rows[row].size(); ++column) {
            const char c = rows[row][column];
            map.Set(column, row, c == '#' ? TilemapComponent::MakeCell(0) : c == '=' ? TilemapComponent::MakeCell(1) : c == '/' ? TilemapComponent::MakeCell(2) : TilemapComponent::kEmpty);
        }
    }
    auto& collider = registry.emplace<TilemapColliderComponent>(entity);
    collider.shapes = {static_cast<uint8_t>(TileShape::Solid), static_cast<uint8_t>(TileShape::OneWayTop), static_cast<uint8_t>(TileShape::Slope45)};
    return entity;
}

// The controller walks a floor of tiles without catching a seam, climbs a 45 degree slope tile by tile, stops at a wall and is not shaken for a thousand idle ticks; and what is under it
// moves: a MovingPlatform, moved before it by the system the tick runs, carries it to within a millimetre of its steady place at a 60 Hz and a 20 Hz tick.
void testAWalkerOnATileMapAndAMovingPlatform() {
    // A floor of twelve cells (top at y = 0), a hero walking along it at 3 m/s across eleven seams, a wall of cells at the end.
    {
        entt::registry registry;
        tileMap(registry, {"..........#", "..........#", "############"}, glm::vec3(0.0f, 2.0f, 0.0f));
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.5f, 0.92f, 0.0f));
        settle(registry, pilot, 30);
        const float standing = positionOf(registry, pilot.entity).y;
        CHECK_MSG(groundedOf(registry, pilot.entity) && closeTo(standing, 0.92f, 0.01f), "a walker stands on a tile floor, a skin above it: y = " + std::to_string(standing));
        float lowest = 100.0f, highest = -100.0f;
        for (int i = 0; i < 240; ++i) {
            step(registry, pilot, glm::vec3(3.0f, 0.0f, 0.0f));
            lowest = std::min(lowest, positionOf(registry, pilot.entity).y);
            highest = std::max(highest, positionOf(registry, pilot.entity).y);
            if (positionOf(registry, pilot.entity).x > 9.0f) break;
        }
        CHECK_MSG(highest - lowest < 2.0e-3f, "across eleven seams it neither rises nor sinks: from " + std::to_string(lowest) + " to " + std::to_string(highest));
        CHECK_MSG(groundedOf(registry, pilot.entity) && positionOf(registry, pilot.entity).x > 8.5f, "and it is grounded and well along: x = " + std::to_string(positionOf(registry, pilot.entity).x));
        for (int i = 0; i < 60; ++i) step(registry, pilot, glm::vec3(3.0f, 0.0f, 0.0f));
        CHECK_MSG(positionOf(registry, pilot.entity).x > 10.0f - 0.4f - 0.05f && positionOf(registry, pilot.entity).x < 10.0f - 0.4f + 0.01f,
                  "it stops at the wall, a skin from it: x = " + std::to_string(positionOf(registry, pilot.entity).x));
        CHECK_MSG(controllerOf(registry, pilot.entity).state.onWall, "and says it is on a wall");

        // A thousand idle ticks: nothing moves.
        for (int i = 0; i < 200; ++i) step(registry, pilot, glm::vec3(0.0f));
        const glm::vec3 rest = positionOf(registry, pilot.entity);
        float drift = 0.0f;
        for (int i = 0; i < 1000; ++i) {
            step(registry, pilot, glm::vec3(0.0f));
            drift = std::max(drift, glm::length(positionOf(registry, pilot.entity) - rest));
        }
        CHECK_MSG(drift < 1.0e-4f, "no jitter over 1000 idle ticks on tiles: " + std::to_string(drift));
    }

    // A slope: six 45 degree cells, the line y = x - 10 from the floor at x = 4. The walker climbs it at 3 m/s and stays on its surface.
    {
        entt::registry registry;
        std::vector<std::string> rows;
        for (int row = 0; row < 6; ++row) {
            std::string line(10, '.');
            line[static_cast<size_t>(9 - row)] = '/';
            rows.push_back(line);
        }
        rows.push_back(std::string(10, '#'));
        tileMap(registry, rows, glm::vec3(0.0f, 6.0f, 0.0f));   // the floor's top is y = 0, the ramp rises from (4, 0) to (10, 6)
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(1.0f, 0.92f, 0.0f));
        settle(registry, pilot, 30);
        for (int i = 0; i < 400; ++i) {
            step(registry, pilot, glm::vec3(3.0f, 0.0f, 0.0f));
            if (positionOf(registry, pilot.entity).x > 8.0f) break;
        }
        const glm::vec3 p = positionOf(registry, pilot.entity);
        const glm::vec3 normal(-1.0f / std::sqrt(2.0f), 1.0f / std::sqrt(2.0f), 0.0f);
        const float distance = glm::dot(p - glm::vec3(4.0f, 0.0f, 0.0f), normal);
        CHECK_MSG(groundedOf(registry, pilot.entity) && p.x > 7.5f, "the walker climbs the slope tiles and is grounded on them: x = " + std::to_string(p.x));
        CHECK_MSG(p.y > 3.0f, "it has gone up: y = " + std::to_string(p.y));
        // The capsule's lower sphere (radius 0.4, centre 0.5 above the feet) rests a skin from the line: its centre is that far plus the radius from it.
        CHECK_MSG(closeTo(distance - 0.5f * normal.y, 0.4f + 0.02f, 0.012f), "and stays on the surface, a skin from it: " + std::to_string(distance - 0.5f * normal.y));
    }

    // A platform that moves: a MovingPlatform along +x at 2 m/s, a walker standing on it. The system runs before the controller in the tick, as the driver runs it.
    for (const float tick : {1.0f / 60.0f, 1.0f / 20.0f}) {
        entt::registry registry;
        const entt::entity platform = registry.create();
        registry.emplace<TransformComponent>(platform).position = glm::vec3(0.0f, -0.25f, 0.0f);
        registry.emplace<RigidBodyComponent>(platform).isKinematic = true;
        registry.emplace<BoxColliderComponent>(platform).size = glm::vec3(8.0f, 0.5f, 8.0f);
        auto& path = registry.emplace<MovingPlatformComponent>(platform);
        path.waypoints = {glm::vec3(0.0f, -0.25f, 0.0f), glm::vec3(40.0f, -0.25f, 0.0f)};
        path.speed = 2.0f;
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
        const auto oneTick = [&]() {
            MovingPlatformSystem::Update(registry, tick);
            return step(registry, pilot, glm::vec3(0.0f), tick);
        };
        const int perSecond = static_cast<int>(std::lround(1.0f / tick));
        for (int i = 0; i < perSecond; ++i) oneTick();
        const float offset = positionOf(registry, pilot.entity).x - positionOf(registry, platform).x;
        float worst = 0.0f;
        for (int i = 0; i < 4 * perSecond; ++i) {
            oneTick();
            worst = std::max(worst, std::fabs((positionOf(registry, pilot.entity).x - positionOf(registry, platform).x) - offset));
        }
        const std::string which = tick > 0.03f ? " (20 Hz)" : " (60 Hz)";
        CHECK_MSG(groundedOf(registry, pilot.entity), "a walker rides a MovingPlatform and is grounded on it" + which);
        CHECK_MSG(worst < 1.0e-3f, "moved before the walker in the tick, the platform carries it to within a millimetre of its place: " + std::to_string(worst) + which);
        CHECK_MSG(positionOf(registry, platform).x > 9.0f, "and it went somewhere: x = " + std::to_string(positionOf(registry, platform).x) + which);
        CHECK_MSG(closeTo(controllerOf(registry, pilot.entity).state.floorVelocity.x, 2.0f, 0.01f), "its floor velocity is the platform's" + which);
    }
}

// A one-way tile row and a one-way component: the walker lands on them from above, rises through them from below and from inside, and falls through when asked to.
void testAWalkerJumpsThroughAOneWayAndDropsThroughItOnRequest() {
    for (const bool tiles : {true, false}) {
        entt::registry registry;
        // The ground at y = 0 and a one-way surface at y = 2.5 above it, eight cells wide.
        slab(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
        if (tiles) {
            // Row 0 hangs from the origin, so the slab's top (the cell's top) is at y = 2.5 with the map at y = 2.5.
            tileMap(registry, {"========"}, glm::vec3(-4.0f, 2.5f, 0.0f));
        } else {
            const entt::entity ledge = slab(registry, glm::vec3(0.0f, 2.25f, 0.0f), glm::vec3(8.0f, 0.5f, 4.0f));
            registry.emplace<OneWayPlatformComponent>(ledge);
        }
        const std::string which = tiles ? " (OneWayTop tiles)" : " (an OneWayPlatformComponent)";

        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
        settle(registry, pilot, 30);
        CHECK_MSG(groundedOf(registry, pilot.entity) && positionOf(registry, pilot.entity).y < 1.0f, "the walker starts on the ground under the platform" + which);

        // Jump: 8 m/s up. It rises through the platform (the surface is 2.5 up, its head 1.8 above the centre), comes down on it and stands on it.
        pilot.velocity.y = 8.0f;
        float highest = 0.0f;
        for (int i = 0; i < 120; ++i) {
            step(registry, pilot, glm::vec3(0.0f));
            highest = std::max(highest, positionOf(registry, pilot.entity).y);
        }
        CHECK_MSG(highest > 3.5f, "rising from below, a one-way platform is passed: highest y = " + std::to_string(highest) + which);
        CHECK_MSG(groundedOf(registry, pilot.entity) && closeTo(positionOf(registry, pilot.entity).y, 2.5f + 0.92f, 0.03f),
                  "and it lands on top of it and stands there: y = " + std::to_string(positionOf(registry, pilot.entity).y) + which);

        // Standing there for a while changes nothing.
        const glm::vec3 rest = positionOf(registry, pilot.entity);
        settle(registry, pilot, 120);
        CHECK_MSG(glm::length(positionOf(registry, pilot.entity) - rest) < 1.0e-4f, "no jitter on a one-way platform" + which);

        // Walking off the edge sideways is no obstacle either: a walk along it at 3 m/s from x = -3 to x = 3 stays on it.
        for (int i = 0; i < 60; ++i) step(registry, pilot, glm::vec3(2.0f, 0.0f, 0.0f));
        CHECK_MSG(groundedOf(registry, pilot.entity) && closeTo(positionOf(registry, pilot.entity).y, 2.5f + 0.92f, 0.03f), "walking along it is walking on a floor" + which);

        // Asked to drop through, it falls to the ground.
        CharacterMoveOptions drop;
        drop.dropThrough = true;
        pilot.velocity = glm::vec3(0.0f);
        for (int i = 0; i < 90; ++i) {
            pilot.velocity.y -= pilot.gravity * kTick;
            pilot.last = CharacterController::Move(registry, pilot.entity, pilot.velocity, kTick, i < 8 ? drop : CharacterMoveOptions{});
            pilot.velocity = pilot.last.velocity;
        }
        CHECK_MSG(groundedOf(registry, pilot.entity) && positionOf(registry, pilot.entity).y < 1.0f, "dropped through on request, it ends on the ground: y = " + std::to_string(positionOf(registry, pilot.entity).y) + which);
    }
}

// The card's known limit (1), for a map: the controller does not stop at a partner the solver was told to ignore, and a tile map is one such partner, whole. The queries still see it.
void testTheControllerWalksThroughATileMapTheSolverIsToldToIgnore() {
    entt::registry registry;
    const entt::entity map = tileMap(registry, {"##########"}, glm::vec3(0.0f, 0.0f, 0.0f));
    Pilot pilot;
    pilot.entity = hero(registry, glm::vec3(5.0f, -0.08f, 0.0f));   // standing on the cells (their top is y = 0): the hero's feet are 0.9 below its centre
    registry.get<TransformComponent>(pilot.entity).position.y = 0.92f;
    settle(registry, pilot, 30);
    CHECK_MSG(groundedOf(registry, pilot.entity) && closeTo(positionOf(registry, pilot.entity).y, 0.92f, 0.01f), "it stands on the map");
    PhysicsSystem::IgnoreCollision(registry, pilot.entity, map, true);
    settle(registry, pilot, 90);
    CHECK_MSG(positionOf(registry, pilot.entity).y < -3.0f, "told to ignore the map it falls through it: y = " + std::to_string(positionOf(registry, pilot.entity).y));
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapSphere(registry, glm::vec3(5.5f, 0.2f, 0.0f), 0.5f, found);
    CHECK_MSG(found.size() == 1 && found[0] == map, "while the queries are not told, and still find it");
}

// A one-way platform turned upside down by its PARENT (its normal is a LOCAL direction, carried to the world by the world matrix): the platform's own transform is not turned, its world matrix is (a
// one-way platform's side is the world's, whatever put it there). It is solid to a walker rising into it from below, as a ceiling, and a walker falling onto it from above passes through.
void testAOneWayPlatformUnderATurnedParentIsSolidFromItsWorldSideOnly() {
    for (const bool rising : {true, false}) {
        entt::registry registry;
        const entt::entity parent = registry.create();
        registry.emplace<TransformComponent>(parent).position = glm::vec3(0.0f, 3.0f, 0.0f);
        registry.get<TransformComponent>(parent).rotation = glm::vec3(0.0f, 0.0f, glm::pi<float>());
        const entt::entity ledge = slab(registry, glm::vec3(0.0f), glm::vec3(8.0f, 0.5f, 4.0f));
        registry.emplace<HierarchyComponent>(ledge).parent = parent;
        registry.emplace<OneWayPlatformComponent>(ledge);   // local up, which the parent's half turn makes the world's down
        slab(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
        TransformSystem::UpdateWorldTransforms(registry);
        Pilot pilot;
        pilot.entity = hero(registry, rising ? glm::vec3(0.0f, 0.92f, 0.0f) : glm::vec3(0.0f, 6.0f, 0.0f));
        if (rising) {
            settle(registry, pilot, 20);
            pilot.velocity.y = 12.0f;
        }
        float highest = -100.0f;
        for (int i = 0; i < 60; ++i) {
            step(registry, pilot, glm::vec3(0.0f));
            highest = std::max(highest, positionOf(registry, pilot.entity).y);
        }
        if (rising) CHECK_MSG(highest < 3.0f - 0.25f - 0.9f + 0.05f, "rising into a platform that a turned parent made solid from above only, the head is stopped by it: highest y = " + std::to_string(highest));
        else CHECK_MSG(positionOf(registry, pilot.entity).y < 1.5f, "falling onto it from above, it passes and lands on the ground: y = " + std::to_string(positionOf(registry, pilot.entity).y));
    }
}

// A one-way platform turned upside down by its OWN rotation: solid to a walker rising into it from below (a ceiling), and a walker falling onto it from above passes through.
void testATurnedOneWayPlatformIsSolidFromItsOwnSideOnly() {
    for (const bool rising : {true, false}) {
        entt::registry registry;
        const entt::entity ledge = slab(registry, glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(8.0f, 0.5f, 4.0f), glm::vec3(0.0f, 0.0f, glm::pi<float>()));
        registry.emplace<OneWayPlatformComponent>(ledge);   // local up, which the half turn makes the world's down
        slab(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
        Pilot pilot;
        pilot.entity = hero(registry, rising ? glm::vec3(0.0f, 0.92f, 0.0f) : glm::vec3(0.0f, 6.0f, 0.0f));
        if (rising) {
            settle(registry, pilot, 20);
            pilot.velocity.y = 12.0f;
        }
        float highest = -100.0f;
        for (int i = 0; i < 60; ++i) {
            step(registry, pilot, glm::vec3(0.0f));
            highest = std::max(highest, positionOf(registry, pilot.entity).y);
        }
        if (rising) CHECK_MSG(highest < 3.0f - 0.25f - 0.9f + 0.05f, "rising into a turned one-way platform from below, the walker's head is stopped by it: highest y = " + std::to_string(highest));
        else CHECK_MSG(positionOf(registry, pilot.entity).y < 1.5f, "falling onto a turned one-way platform from above, it passes and lands on the ground: y = " + std::to_string(positionOf(registry, pilot.entity).y));
    }
}

// A one-way cell is a part of a MAP, and the map is what a cast reports: ONE hit per target, its nearest cell. A cast whose nearest cell was a one-way slab the walker
// passes (a ledge's side, an underside it rises into) was refused as a whole, and every other cell of the map along the cast with it: a level of one map (the way a Tiled
// import makes one) with a one-way platform and solid cells let a walker through the walls and ceilings that were behind the platform (the review pass: a jump through a
// one-way row directly under a solid ceiling of the same map went on to head y = 12.06; the ceiling as a map of its own stops it at 8.98).
void testAOneWayCellDoesNotHideTheSolidCellsOfItsMap() {
    // 1. RISING THROUGH a one-way row into a ceiling, the two as one map and as two maps (the control).
    for (const bool oneMap : {true, false}) {
        entt::registry registry;
        slab(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
        if (oneMap) {
            // Row 0 solid (underside at y = 9), a one-way row two rows below it (its top at y = 8).
            tileMap(registry, {"########", "........", "========"}, glm::vec3(-4.0f, 10.0f, 0.0f));
        } else {
            tileMap(registry, {"########"}, glm::vec3(-4.0f, 10.0f, 0.0f));
            tileMap(registry, {"........", "........", "========"}, glm::vec3(-4.0f, 10.0f, 0.0f));
        }
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.0f, 0.92f, 0.0f));
        settle(registry, pilot, 30);
        pilot.velocity.y = 14.0f;
        float highest = 0.0f;
        for (int i = 0; i < 120; ++i) {
            step(registry, pilot, glm::vec3(0.0f));
            highest = std::max(highest, positionOf(registry, pilot.entity).y);
        }
        const std::string which = oneMap ? " (one map)" : " (two maps)";
        CHECK_MSG(highest > 7.0f, "the walker rose through the one-way row" + which + ": highest y = " + std::to_string(highest));
        CHECK_MSG(highest < 9.0f - 0.9f + 0.05f, "and its head was stopped by the solid ceiling above it" + which + ": highest y = " + std::to_string(highest));
    }

    // 2. WALKING along a floor past the side of a one-way ledge into a wall of the same map: the ledge's side is no obstacle, and the wall behind it is.
    for (const bool oneMap : {true, false}) {
        entt::registry registry;
        if (oneMap) {
            // The floor's top is y = 0 (row 3 hangs from y = 3). A one-way cell in row 2 at column 7, whose slab is at the height of the walker's body and right against the
            // wall of three cells at column 8: the walker is inside the slab (an overlap, which the slab is passed through) when the wall comes within its reach.
            tileMap(registry, {"........#", "........#", ".......=#", "#########"}, glm::vec3(0.0f, 3.0f, 0.0f));
        } else {
            tileMap(registry, {"........#", "........#", "........#", "#########"}, glm::vec3(0.0f, 3.0f, 0.0f));
            tileMap(registry, {".........", ".........", ".......=.", "........."}, glm::vec3(0.0f, 3.0f, 0.0f));
        }
        Pilot pilot;
        pilot.entity = hero(registry, glm::vec3(0.5f, 0.92f, 0.0f));
        settle(registry, pilot, 30);
        float farthest = 0.0f;
        for (int i = 0; i < 240; ++i) {
            step(registry, pilot, glm::vec3(3.0f, 0.0f, 0.0f));
            farthest = std::max(farthest, positionOf(registry, pilot.entity).x);
        }
        const std::string which = oneMap ? " (one map)" : " (two maps)";
        CHECK_MSG(farthest > 7.0f, "the walker went past the one-way ledge" + which + ": x = " + std::to_string(farthest));
        CHECK_MSG(farthest < 8.0f - 0.4f + 0.01f, "and is stopped by the wall behind it, a skin from it" + which + ": x = " + std::to_string(farthest));
    }
}

// The same for a ROW OF ONE-WAY TILES turned upside down by the map's own rotation: the tile's solid side is the map's local up, which the half turn makes the world's down, so a walker rising into
// it from below is stopped by it and one falling onto it from above passes (the controller took the tile's side as the world's up whatever the map's rotation).
void testATurnedOneWayTileMapIsSolidFromItsOwnSideOnly() {
    for (const bool rising : {true, false}) {
        entt::registry registry;
        slab(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
        // The map hangs from its origin along -y; turned a half turn about z it hangs up from y = 3 (row 0 is the slab at the top of the cell: y 3 to 3.25 in the world) and runs along -x.
        const entt::entity map = tileMap(registry, {"========"}, glm::vec3(4.0f, 3.0f, 0.0f));
        registry.get<TransformComponent>(map).rotation = glm::vec3(0.0f, 0.0f, glm::pi<float>());
        Pilot pilot;
        pilot.entity = hero(registry, rising ? glm::vec3(0.0f, 0.92f, 0.0f) : glm::vec3(0.0f, 6.0f, 0.0f));
        if (rising) {
            settle(registry, pilot, 20);
            pilot.velocity.y = 12.0f;
        }
        float highest = -100.0f;
        for (int i = 0; i < 60; ++i) {
            step(registry, pilot, glm::vec3(0.0f));
            highest = std::max(highest, positionOf(registry, pilot.entity).y);
        }
        if (rising) CHECK_MSG(highest < 3.0f - 0.9f + 0.05f, "rising into a turned one-way tile row from below, the walker's head is stopped by it: highest y = " + std::to_string(highest));
        else CHECK_MSG(positionOf(registry, pilot.entity).y < 1.5f, "falling onto a turned one-way tile row from above, it passes and lands on the ground: y = " + std::to_string(positionOf(registry, pilot.entity).y));
    }
}

void runTests() {
    testACrouchOnATurnedAndScaledPlatformKeepsTheRidersPlaceAndANaNScaleIsRefused();
    testABoxInAZUpWorldCrossesTheSeamsOfTiles();
    testABigCarryDoesNotTunnelAThinWallAndATiltedPlatformCarriesItsRiderExactly();
    testADeepEmbeddingInAWallOnTheFloorStaysBoundedAndNeverCrossesTheWall();
    testTheDemoRunsTranscriptionsAreTheSamplePluginsOwnScripts();
    testAWalkerOnATileMapAndAMovingPlatform();
    testAWalkerJumpsThroughAOneWayAndDropsThroughItOnRequest();
    testTheControllerWalksThroughATileMapTheSolverIsToldToIgnore();
    testATurnedOneWayPlatformIsSolidFromItsOwnSideOnly();
    testAOneWayPlatformUnderATurnedParentIsSolidFromItsWorldSideOnly();
    testATurnedOneWayTileMapIsSolidFromItsOwnSideOnly();
    testAOneWayCellDoesNotHideTheSolidCellsOfItsMap();
    testMaxSlidesIsHeldToOneToSixteenAndTheFloorTakesOneOfThem();
    testTheDemoScenesLiftScriptRunsBeforeTheCharactersScript();
    testAFlushRampIsWalkedByACapsuleAtEveryAngleAndByABoxWithAStepHeight();
    testABoxAndACapsuleWalkAcrossTheSeamsOfATiledFloorWhateverHeightTheyCameToRestAt();
    testAStepIsNotTakenAlongALockedAxisAndIsTakenAlongAnyOther();
    testASolidChildOfTheCharacterIsNotInItsWay();
    testConstantSpeedOnASlopeIsTheWalkingSpeedUpAndDownForAGameThatCarriesTheReturnedVelocity();
    testARiderOnALiftThatRisesOrFallsIsCarriedExactlyAtAnySpeed();
    testAPlatformCannotCarryItsRiderThroughAWall();
    testFloorVelocityIsTheCarryOnTheTickTheCharacterLeavesTheFloor();
    testAnOverflowingOrNonFiniteMoveIsRefusedAndChangesNothing();
    testTheWarningsAreOncePerSceneAndTheMemoryOfThemIsBounded();
    testTrySetHeightKeepsTheFeetUnderAScaleAndATilt();
    testACrouchOnAMovingPlatformDoesNotLoseThePlatformsMove();
    testATieBetweenTwoFloorsIsBrokenByStableIdNotBySlot();
    testTwoEquallyVerticalWallsAreOrderedByStableIdNotBySlot();
    testMoreThanEightTiedHitsAreAllConsideredBeforeTheLowestIdIsChosen();
    testAWalkerStandsOnAFloorAndStopsAtAWall();
    testAHeadHitsTheCeilingAndKeepsSliding();
    testAFortyFiveDegreeTileIsWalkableAtTheDefaultLimit();
    testAnIdleWalkerOnASlopeDoesNotCreepAndSnapsDownAStaircaseOfSlope();
    testAStepIsClimbedWithinTheOffsetAndRefusedAboveIt();
    testAFastWalkerCannotTunnelAThinWall();
    testAPlaneLockedWalkerNeverLeavesItsPlane();
    testStartingInsideAWallIsDepenetrated();
    testACharacterWithinItsSkinOfTheFloorIsLeftWhereItIsPut();
    testTheFloorSnapLeavesAFractionOfAMillimetreAlone();
    testThePushOutIsASurfaceItTouchesAndKeepsThePlane();
    testAWalkerPutInsideAWallIsPushedOutWhileItWalks();
    testAFallingCharacterIsNotSnappedToTheFloorBelowIt();
    testAWalkerPushesACrateOnlyWhenAsked();
    testAWalkerRidesAMovingAndARotatingPlatform();
    testAPlatformMovedAfterTheCharacterLagsOneTickAndNoMore();
    testATeleportedRiderIsNotPulledBackToItsFloorPoint();
    testAParentedFloorIsNotCarriedAndSaysSoOnce();
    testTheControllerWalksThroughWhatTheSolverIsToldToIgnore();
    testWhatIsNotACharacterIsRefusedAndNothingChanges();
    testTheUpOfACharacterIsItsOwn();
    testABoxClimbsTheStepsWithinTheOffsetAndNoOther();
    testABoxAndASphereAreCharactersToo();
    testTrySetHeightKeepsTheFeetAndRefusesWhereThereIsNoRoom();
    testWhatIsNoEntityIsRefusedWithoutALogLine();
    testATickOfNothingChangesNothingAndHandsTheVelocityBack();
    testALockedAxisIsNotMovedOnAnyOfTheThree();
    testTheSkinIsAContactNotAnOverlapForAnyGapUpToTheSkin();
    testTheGamesOwnHookDecidesWhatIsAnObstacle();
    testTheWallItReportsIsTheMostVerticalThenTheLowerEntity();
    testWhatIsTooDeepIsPushedOutByHalfAMetrePerMove();
    testTheDeepestOfSeveralOverlapsIsLeftFirst();
    testWhatItIsInsideComesBeforeWhatItOnlyTouches();
    testAClutterOfOverlapsIsLeftInFourPasses();
    testACrateIsPushedOncePerMoveHoweverOftenItIsMet();
    testAStepIsASlideAndTheLastOneWhenOnlyOneIsAllowed();
    testTheFloorIsForgottenInTheAirAndAFloorThatStaysCarriesNothing();
    testStandingUpIgnoresTheIgnoredAndARefusalChangesNothing();
    testTheControllerAgreesWithAnIndependentReferenceOnRandomScenes();
    testCapsulesAndBoxesNeverEndInsideAndReachTheEndOfAClearPath();
    testTheControllersStateIsInTheHashOnlyForAnEntityThatHasIt();
    testTwoRunsOfTheSameWalkAgreeToTheBitAndTheHashIsNotBlind();
    testTwoRunsOfTheDemoSceneAgreeToTheBit();
    for (const std::string& path : g_tempFiles) std::remove(path.c_str());
}

} // namespace

TEST_MAIN("test_character", 2152)

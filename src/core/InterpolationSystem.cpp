#include "core/InterpolationSystem.hpp"

#include "core/CameraRig3D.hpp"
#include "core/Components.hpp"
#include "core/EventQueue.hpp"
#include "core/PhysicsSettings.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_set>
#include <vector>

namespace Supersonic {

namespace {

constexpr float kTau = 6.28318530717958647692f;

// The shortest way round from `from` to `to`, in radians.
//
// Rotations are stored as EULER ANGLES here, so a straight lerp is wrong at the
// wrap: a turret at 179 degrees turning to -179 has moved two degrees, and a
// naive lerp takes it three hundred and fifty-eight the other way. That is not
// a subtle artefact - it is a tank turret spinning all the way round between
// two ticks, once per lap, for one frame.
//
// Per axis, and honestly less than a slerp: three independent shortest arcs are
// not the same path a quaternion would take between two orientations. It is the
// right trade for a component that stores Euler angles - converting to
// quaternions and back would have to invent an Euler decomposition on the way
// out, and there are several, none of which is the one the author typed.
//
// The limit worth knowing: a rotation of MORE than half a turn within one tick
// interpolates the short way, which is the wrong way. Anything spinning that
// fast is a frame from aliasing regardless.
float shortestAngleDelta(float from, float to) {
    float delta = std::fmod(to - from, kTau);
    if (delta > kTau * 0.5f) delta -= kTau;
    if (delta < -kTau * 0.5f) delta += kTau;
    return delta;
}

// The same, in DEGREES, which is what CameraComponent keeps its yaw in. A
// camera yawed from 179 to -179 has turned two degrees, and a straight lerp
// would swing the whole view round through zero for a frame.
float shortestDegreesDelta(float from, float to) {
    float delta = std::fmod(to - from, 360.0f);
    if (delta > 180.0f) delta -= 360.0f;
    if (delta < -180.0f) delta += 360.0f;
    return delta;
}

glm::vec3 lerpEuler(const glm::vec3& from, const glm::vec3& to, float alpha) {
    return glm::vec3(from.x + shortestAngleDelta(from.x, to.x) * alpha,
                     from.y + shortestAngleDelta(from.y, to.y) * alpha,
                     from.z + shortestAngleDelta(from.z, to.z) * alpha);
}

InterpolatedCameraComponent::Pose poseOf(const CameraComponent& camera) {
    InterpolatedCameraComponent::Pose pose;
    pose.position = camera.position;
    pose.yaw = camera.yaw;
    pose.pitch = camera.pitch;
    pose.fov = camera.fov;
    pose.orthoHeight = camera.orthoHeight;
    return pose;
}

// Writes a pose back AND rebuilds the basis. The renderer's view matrix is
// built from position and `front`, not from yaw and pitch, so a pose written
// without updateCameraVectors would move the camera and leave it looking the
// way it looked before.
void applyPose(const entt::registry& registry, entt::entity entity, CameraComponent& camera, const InterpolatedCameraComponent::Pose& pose) {
    camera.position = pose.position;
    camera.yaw = pose.yaw;
    camera.pitch = pose.pitch;
    camera.fov = pose.fov;
    camera.orthoHeight = pose.orthoHeight;
    // A camera a 3D rig drives (HU18) keeps the DetMath basis the tick gave it, so that a layer reading it at the start of the next tick reads the same bits; every other
    // camera is built as it always was.
    if (registry.all_of<RiggedCameraComponent>(entity)) {
        CameraRig3D::SetBasis(camera);
    } else {
        camera.updateCameraVectors();
    }
}

// The bits of two numbers, not their values: a -0.0 or a NaN somebody wrote is a different number from the one that was drawn.
bool sameBits(float a, float b) {
    return std::memcmp(&a, &b, sizeof(float)) == 0;
}

// One part of the transform (a position, a turn or a size), put back a number at a time, for a component the engine made and drew (`engineMade`): a number that no longer
// equals the one Apply drew is a WRITE (the world's value, adopted as the one the slide ends at); one that does is the picture, and the world's number is put back over it.
// A number at a time and not the transform as one thing, because a gizmo that only turns a body must not also take the drawn position as the world's: that pose depends on
// the frame's alpha, which is what the switch exists to keep out of the simulation. A component made by hand is never engineMade: everything is put back, as it always was.
void putPartBack(glm::vec3& live, glm::vec3& current, const glm::vec3& drawn, bool engineMade) {
    for (int k = 0; k < 3; ++k) {
        if (engineMade && !sameBits(live[k], drawn[k])) current[k] = live[k];
        else live[k] = current[k];
    }
}

// The same split for a frame that runs NO tick, where Apply would otherwise draw the slide over a write: a number written since the last draw is kept, and the slide
// starts from it, at rest; every other number is drawn. `slide` is what the numbers would be drawn as.
void drawPart(glm::vec3& live, glm::vec3& previous, glm::vec3& current, const glm::vec3& drawn, bool engineMade, const glm::vec3& slide) {
    for (int k = 0; k < 3; ++k) {
        if (engineMade && !sameBits(live[k], drawn[k])) previous[k] = current[k] = live[k];
        else live[k] = slide[k];
    }
}

// Puts the world's pose back over the drawn one at the start of a tick (or when the switch lets go of a body), the way BeginTick always has, with one
// difference for the components the SWITCH made (card S17, review pass): they are presentation and nothing else, so they must neither lose a write nor let a
// tick read the picture.
//
//  - A write made since Apply drew the frame (a number of the transform that no longer equals what was drawn) is the world's value, exactly as it is with the switch
//    off: it is kept, and becomes the end of the slide. The inspector's nudges, the gizmo, a reparent and the time-travel debugger's rewind all write this way.
//  - A drawn pose nobody touched is put back, and then the body's cached world matrix is made what the world's pose resolves to. The cache is the one thing a
//    tick can read that holds the picture: SetParent, SetWorldMatrix and a layer's own reads take it, and the child they place is hashed, so the hash would
//    depend on the frame's alpha. Written only on the first tick after a frame was drawn: the cache a later tick of the same frame reads is, with the switch
//    off, the one the frame resolved, and it is left alone. A body that has a parent is left alone too (its matrix is a world composed from the parent, which
//    nothing here knows), and so is one with no matrix yet.
//
// A component made by hand restores whatever the frame left, unchanged, so a game that has one is as it was.
void putTheWorldsPoseBack(entt::registry& registry, entt::entity entity, InterpolatedTransformComponent& interp, TransformComponent& transform) {
    const bool engineMade = interp.automatic && interp.drawn;
    interp.drawn = false;
    if (!interp.captured) return;

    putPartBack(transform.position, interp.currentPosition, interp.drawnPosition, engineMade);
    putPartBack(transform.rotation, interp.currentRotation, interp.drawnRotation, engineMade);
    putPartBack(transform.scale, interp.currentScale, interp.drawnScale, engineMade);

    if (engineMade && !registry.all_of<HierarchyComponent>(entity)) {
        if (auto* world = registry.try_get<WorldTransformComponent>(entity)) world->matrix = transform.getModelMatrix();
    }
}

// PhysicsSettings::interpolateDynamicBodies (card S17, step 4): which bodies the switch interpolates, and the components it made.
//
// Eligible: a non-kinematic body with a transform, no parent and no children. A parent's transform is local (the drawn pose of a child is
// not the drawn pose of the body it hangs from), and a CHILD of an interpolated body reads its parent's world matrix from the previous
// frame's resolve, which for an interpolated parent holds the DRAWN pose: the simulation would then depend on the frame's alpha (H1 x H3,
// pinned as K12). A body with children is therefore left to be authored by hand, where that is a decision somebody made.
//
// Run at the top of every tick, before anything reads the world: the components it makes are `captured = false`, so a new one restores
// nothing (the transform IS the authority until it has ticked once) and the first EndTick seeds it. One it takes back (the switch went
// off, or the body stopped being eligible) is first given the authoritative value back over the drawn one.
bool eligibleForTheSwitch(const entt::registry& registry, entt::entity entity, const std::unordered_set<entt::entity>& parents) {
    const auto* body = registry.try_get<RigidBodyComponent>(entity);
    return body && !body->isKinematic && registry.all_of<TransformComponent>(entity) && !registry.all_of<HierarchyComponent>(entity) &&
           parents.find(entity) == parents.end();
}

void syncAutomaticComponents(entt::registry& registry) {
    const PhysicsSettings* physics = registry.ctx().find<const PhysicsSettings>();
    const bool wanted = physics && physics->interpolateDynamicBodies;

    // Cheap exit for the common case: nothing wanted and nothing of the engine's to take back.
    bool anyAutomatic = false;
    for (auto entity : registry.view<InterpolatedTransformComponent>()) {
        if (registry.get<InterpolatedTransformComponent>(entity).automatic) { anyAutomatic = true; break; }
    }
    if (!wanted && !anyAutomatic) return;

    std::unordered_set<entt::entity> parents;
    for (auto entity : registry.view<HierarchyComponent>()) parents.insert(registry.get<HierarchyComponent>(entity).parent);

    std::vector<entt::entity> remove;
    for (auto entity : registry.view<InterpolatedTransformComponent>()) {
        if (registry.get<InterpolatedTransformComponent>(entity).automatic && !(wanted && eligibleForTheSwitch(registry, entity, parents))) {
            remove.push_back(entity);
        }
    }
    for (const entt::entity entity : remove) {
        auto& interp = registry.get<InterpolatedTransformComponent>(entity);
        if (auto* transform = registry.try_get<TransformComponent>(entity)) putTheWorldsPoseBack(registry, entity, interp, *transform);
        registry.remove<InterpolatedTransformComponent>(entity);
    }

    if (!wanted) return;
    std::vector<entt::entity> add;
    for (auto entity : registry.view<RigidBodyComponent, TransformComponent>(entt::exclude<InterpolatedTransformComponent>)) {
        if (eligibleForTheSwitch(registry, entity, parents)) add.push_back(entity);
    }
    for (const entt::entity entity : add) registry.emplace<InterpolatedTransformComponent>(entity).automatic = true;
}

} // namespace

void InterpolationSystem::BeginTick(entt::registry& registry) {
    syncAutomaticComponents(registry);

    for (auto entity : registry.view<InterpolatedTransformComponent, TransformComponent>()) {
        auto& interp = registry.get<InterpolatedTransformComponent>(entity);
        auto& transform = registry.get<TransformComponent>(entity);

        // Put the simulated value back over whatever the last frame drew, so
        // this tick reads the world rather than the picture of it. Skipped on
        // the first tick an entity ever runs, when there is nothing to restore
        // and the transform IS the authority.
        putTheWorldsPoseBack(registry, entity, interp, transform);

        interp.previousPosition = transform.position;
        interp.previousRotation = transform.rotation;
        interp.previousScale = transform.scale;
    }

    // The camera, by the same rule: a tick that moves the camera starts from
    // where the last TICK left it, not from wherever the last frame drew it.
    for (auto entity : registry.view<InterpolatedCameraComponent, CameraComponent>()) {
        auto& interp = registry.get<InterpolatedCameraComponent>(entity);
        auto& camera = registry.get<CameraComponent>(entity);
        if (interp.captured) applyPose(registry, entity, camera, interp.current);
        interp.previous = poseOf(camera);
    }
}

void InterpolationSystem::EndTick(entt::registry& registry) {
    for (auto entity : registry.view<InterpolatedTransformComponent, TransformComponent>()) {
        auto& interp = registry.get<InterpolatedTransformComponent>(entity);
        const auto& transform = registry.get<TransformComponent>(entity);

        interp.currentPosition = transform.position;
        interp.currentRotation = transform.rotation;
        interp.currentScale = transform.scale;

        // On the very first tick the two ends are the same, so the frame drawn
        // after it sits still rather than sliding in from wherever the
        // uninitialised previous value happened to be - which for an entity
        // spawned far from the origin is a visible streak across the map.
        //
        // The same rule makes a CUT (card S17): a Snap asked for since the last tick, or a move longer than teleportDistance (BeginTick
        // set `previous` to where this tick began, so the distance is this tick's own move). A limit of zero or less is off, and a NaN
        // limit or distance makes `>` false, so neither ever cuts.
        bool cut = !interp.captured || interp.snapPending;
        if (!cut && interp.teleportDistance > 0.0f) {
            cut = glm::distance(interp.currentPosition, interp.previousPosition) > interp.teleportDistance;
        }
        if (cut) {
            interp.previousPosition = transform.position;
            interp.previousRotation = transform.rotation;
            interp.previousScale = transform.scale;
            interp.captured = true;
            interp.snapPending = false;
        }
    }

    for (auto entity : registry.view<InterpolatedCameraComponent, CameraComponent>()) {
        auto& interp = registry.get<InterpolatedCameraComponent>(entity);
        interp.current = poseOf(registry.get<CameraComponent>(entity));
        bool cut = !interp.captured || interp.snapPending;
        if (!cut && interp.teleportDistance > 0.0f) {
            cut = glm::distance(interp.current.position, interp.previous.position) > interp.teleportDistance;
        }
        if (cut) {
            interp.previous = interp.current;
            interp.captured = true;
            interp.snapPending = false;
        }
    }
}

void InterpolationSystem::Snap(entt::registry& registry, entt::entity entity) {
    // A request, not a write: the cut is made by EndTick, once the tick has said where the entity ended up. Nothing is added to an
    // entity that is not interpolated, and a handle that is gone (or null) is ignored.
    if (entity == entt::null || !registry.valid(entity)) return;
    if (auto* transform = registry.try_get<InterpolatedTransformComponent>(entity)) transform->snapPending = true;
    if (auto* camera = registry.try_get<InterpolatedCameraComponent>(entity)) camera->snapPending = true;
}

void InterpolationSystem::SnapAll(entt::registry& registry) {
    for (auto entity : registry.view<InterpolatedTransformComponent>()) {
        registry.get<InterpolatedTransformComponent>(entity).snapPending = true;
    }
    for (auto entity : registry.view<InterpolatedCameraComponent>()) {
        registry.get<InterpolatedCameraComponent>(entity).snapPending = true;
    }
}

void InterpolationSystem::PutWorldPoseBack(entt::registry& registry, entt::entity entity) {
    if (entity == entt::null || !registry.valid(entity)) return;
    auto* interp = registry.try_get<InterpolatedTransformComponent>(entity);
    auto* transform = registry.try_get<TransformComponent>(entity);
    if (interp == nullptr || transform == nullptr) return;
    putTheWorldsPoseBack(registry, entity, *interp, *transform);
}

void InterpolationSystem::AdoptPose(entt::registry& registry, entt::entity entity) {
    if (entity == entt::null || !registry.valid(entity)) return;
    auto* interp = registry.try_get<InterpolatedTransformComponent>(entity);
    auto* transform = registry.try_get<TransformComponent>(entity);
    if (interp == nullptr || transform == nullptr) return;
    interp->currentPosition = interp->previousPosition = transform->position;
    interp->currentRotation = interp->previousRotation = transform->rotation;
    interp->currentScale = interp->previousScale = transform->scale;
    interp->drawn = false;
}

struct InterpolationSystem::WorldPoseScope::State {
    struct Body {
        entt::entity entity;
        TransformComponent transform;
        InterpolatedTransformComponent interp;
        bool hasWorld;
        WorldTransformComponent world;
    };
    struct Camera {
        entt::entity entity;
        CameraComponent camera;
    };
    std::vector<Body> bodies;
    std::vector<Camera> cameras;
};

InterpolationSystem::WorldPoseScope::WorldPoseScope(entt::registry& registry) : m_registry(registry) {
    // Inside a tick the live transforms are the simulation's (see the header); nothing to take and nothing to give back.
    if (EventQueue::InTick(registry)) return;
    m_state = std::make_unique<State>();

    for (const entt::entity entity : registry.view<InterpolatedTransformComponent, TransformComponent>()) {
        auto& interp = registry.get<InterpolatedTransformComponent>(entity);
        if (!interp.captured) continue;   // it has not run a whole tick: its transform IS the world's pose
        auto& transform = registry.get<TransformComponent>(entity);
        State::Body saved{entity, transform, interp, false, {}};
        if (const auto* world = registry.try_get<WorldTransformComponent>(entity)) {
            saved.hasWorld = true;
            saved.world = *world;
        }
        m_state->bodies.push_back(std::move(saved));
        putTheWorldsPoseBack(registry, entity, interp, transform);
    }
    for (const entt::entity entity : registry.view<InterpolatedCameraComponent, CameraComponent>()) {
        const auto& interp = registry.get<InterpolatedCameraComponent>(entity);
        if (!interp.captured) continue;
        auto& camera = registry.get<CameraComponent>(entity);
        m_state->cameras.push_back({entity, camera});
        applyPose(registry, entity, camera, interp.current);
    }
}

InterpolationSystem::WorldPoseScope::~WorldPoseScope() {
    if (!m_state) return;
    for (State::Body& saved : m_state->bodies) {
        if (!m_registry.valid(saved.entity)) continue;
        if (auto* transform = m_registry.try_get<TransformComponent>(saved.entity)) *transform = saved.transform;
        if (auto* interp = m_registry.try_get<InterpolatedTransformComponent>(saved.entity)) *interp = saved.interp;
        if (saved.hasWorld) {
            if (auto* world = m_registry.try_get<WorldTransformComponent>(saved.entity)) *world = saved.world;
        }
    }
    for (State::Camera& saved : m_state->cameras) {
        if (!m_registry.valid(saved.entity)) continue;
        if (auto* camera = m_registry.try_get<CameraComponent>(saved.entity)) *camera = saved.camera;
    }
}

void InterpolationSystem::Apply(entt::registry& registry, float alpha) {
    const float t = std::clamp(alpha, 0.0f, 1.0f);

    for (auto entity : registry.view<InterpolatedTransformComponent, TransformComponent>()) {
        auto& interp = registry.get<InterpolatedTransformComponent>(entity);
        if (!interp.captured) continue;

        auto& transform = registry.get<TransformComponent>(entity);

        // A number written since the last draw, with no tick run to take it up (BeginTick does), is the world's value as it is with the switch off: this frame is one of the
        // ones that run none, nothing is drawn over it and its slide starts from it, at rest. Only the engine's own components ask (a hand-made one is drawn over whatever
        // the frame left, as it always was).
        const bool engineMade = interp.automatic && interp.drawn;
        drawPart(transform.position, interp.previousPosition, interp.currentPosition, interp.drawnPosition, engineMade,
                 interp.previousPosition + (interp.currentPosition - interp.previousPosition) * t);
        drawPart(transform.rotation, interp.previousRotation, interp.currentRotation, interp.drawnRotation, engineMade,
                 lerpEuler(interp.previousRotation, interp.currentRotation, t));
        drawPart(transform.scale, interp.previousScale, interp.currentScale, interp.drawnScale, engineMade,
                 interp.previousScale + (interp.currentScale - interp.previousScale) * t);

        // What was just drawn, for the next BeginTick (or the next frame with no tick) to tell the picture from a write made after it (the engine's own components only).
        if (interp.automatic) {
            interp.drawnPosition = transform.position;
            interp.drawnRotation = transform.rotation;
            interp.drawnScale = transform.scale;
            interp.drawn = true;
        }
    }

    for (auto entity : registry.view<InterpolatedCameraComponent, CameraComponent>()) {
        const auto& interp = registry.get<InterpolatedCameraComponent>(entity);
        if (!interp.captured) continue;

        const InterpolatedCameraComponent::Pose& from = interp.previous;
        const InterpolatedCameraComponent::Pose& to = interp.current;
        InterpolatedCameraComponent::Pose drawn;
        drawn.position = from.position + (to.position - from.position) * t;
        drawn.yaw = from.yaw + shortestDegreesDelta(from.yaw, to.yaw) * t;
        // Pitch is clamped short of straight up and down, so it never wraps
        // and a straight lerp is the short way.
        drawn.pitch = from.pitch + (to.pitch - from.pitch) * t;
        drawn.fov = from.fov + (to.fov - from.fov) * t;
        drawn.orthoHeight = from.orthoHeight + (to.orthoHeight - from.orthoHeight) * t;
        // A first-person rig leaves the angles to HP10 (RiggedCameraComponent::aimAngles): the newest are drawn.
        if (const auto* rigged = registry.try_get<RiggedCameraComponent>(entity); rigged != nullptr && rigged->aimAngles) {
            drawn.yaw = to.yaw;
            drawn.pitch = to.pitch;
        }
        applyPose(registry, entity, registry.get<CameraComponent>(entity), drawn);
    }
}

} // namespace Supersonic

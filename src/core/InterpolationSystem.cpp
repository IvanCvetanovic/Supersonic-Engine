#include "core/InterpolationSystem.hpp"

#include "core/Components.hpp"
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
void applyPose(CameraComponent& camera, const InterpolatedCameraComponent::Pose& pose) {
    camera.position = pose.position;
    camera.yaw = pose.yaw;
    camera.pitch = pose.pitch;
    camera.fov = pose.fov;
    camera.orthoHeight = pose.orthoHeight;
    camera.updateCameraVectors();
}

// The bits of two poses, not their values: a -0.0 or a NaN somebody wrote is a different pose from the one that was drawn.
bool sameBits(const glm::vec3& a, const glm::vec3& b) {
    return std::memcmp(&a, &b, sizeof(glm::vec3)) == 0;
}

// Has anything written the transform of an engine-made component since Apply drew it? (A component made by hand never says: it restores over whatever the frame left.)
bool writtenSinceDrawn(const InterpolatedTransformComponent& interp, const TransformComponent& transform) {
    return interp.automatic && interp.drawn &&
           !(sameBits(transform.position, interp.drawnPosition) && sameBits(transform.rotation, interp.drawnRotation) && sameBits(transform.scale, interp.drawnScale));
}

// Puts the world's pose back over the drawn one at the start of a tick (or when the switch lets go of a body), the way BeginTick always has, with one
// difference for the components the SWITCH made (card S17, review pass): they are presentation and nothing else, so they must neither lose a write nor let a
// tick read the picture.
//
//  - A write made since Apply drew the frame (the transform no longer equals what was drawn) is the world's value, exactly as it is with the switch off: it is
//    kept, and becomes the pose the slide starts from. The inspector's nudges, the gizmo, a reparent and the time-travel debugger's rewind all write this way.
//  - A drawn pose nobody touched is put back, and then the body's cached world matrix is made what the world's pose resolves to. The cache is the one thing a
//    tick can read that holds the picture: SetParent, SetWorldMatrix and a layer's own reads take it, and the child they place is hashed, so the hash would
//    depend on the frame's alpha. Written only on the first tick after a frame was drawn: the cache a later tick of the same frame reads is, with the switch
//    off, the one the frame resolved, and it is left alone. A body that has a parent is left alone too (its matrix is a world composed from the parent, which
//    nothing here knows), and so is one with no matrix yet.
//
// A component made by hand restores whatever the frame left, unchanged, so a game that has one is as it was.
void putTheWorldsPoseBack(entt::registry& registry, entt::entity entity, InterpolatedTransformComponent& interp, TransformComponent& transform) {
    const bool wasDrawn = interp.drawn;
    const bool written = writtenSinceDrawn(interp, transform);
    interp.drawn = false;
    if (!interp.captured) return;

    if (written) {
        interp.currentPosition = transform.position;
        interp.currentRotation = transform.rotation;
        interp.currentScale = transform.scale;
        return;
    }

    transform.position = interp.currentPosition;
    transform.rotation = interp.currentRotation;
    transform.scale = interp.currentScale;

    if (interp.automatic && wasDrawn && !registry.all_of<HierarchyComponent>(entity)) {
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
        if (interp.captured) applyPose(camera, interp.current);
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

void InterpolationSystem::Apply(entt::registry& registry, float alpha) {
    const float t = std::clamp(alpha, 0.0f, 1.0f);

    for (auto entity : registry.view<InterpolatedTransformComponent, TransformComponent>()) {
        auto& interp = registry.get<InterpolatedTransformComponent>(entity);
        if (!interp.captured) continue;

        auto& transform = registry.get<TransformComponent>(entity);

        // Something wrote the transform since the last draw, and no tick has run to take it up (BeginTick does): this frame is one of the ones that run none. The write is the
        // world's value, as it is with the switch off, so nothing is drawn over it and the slide starts from it, at rest. Only the engine's own components ask (a hand-made one
        // is drawn over whatever the frame left, as it always was).
        if (writtenSinceDrawn(interp, transform)) {
            interp.currentPosition = interp.previousPosition = transform.position;
            interp.currentRotation = interp.previousRotation = transform.rotation;
            interp.currentScale = interp.previousScale = transform.scale;
            interp.drawnPosition = transform.position;
            interp.drawnRotation = transform.rotation;
            interp.drawnScale = transform.scale;
            continue;
        }

        transform.position = interp.previousPosition
                           + (interp.currentPosition - interp.previousPosition) * t;
        transform.rotation = lerpEuler(interp.previousRotation, interp.currentRotation, t);
        transform.scale = interp.previousScale
                        + (interp.currentScale - interp.previousScale) * t;

        // What was just drawn, for the next BeginTick to tell the picture from a write made after it (the engine's own components only).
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
        applyPose(registry.get<CameraComponent>(entity), drawn);
    }
}

} // namespace Supersonic

#include "core/CameraRig3DSystem.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/Activation.hpp"
#include "core/CameraFollow.hpp"
#include "core/CameraRig3D.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EcsUtils.hpp"
#include "core/EntityIds.hpp"
#include "core/Input.hpp"
#include "core/PathFollowerSystem.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/PlayerAim.hpp"
#include "core/RagdollSystem.hpp"
#include "core/TransformSystem.hpp"
#include "core/ViewportInfo.hpp"

namespace Supersonic {

namespace {

constexpr float kHalfPi = 1.5707963267948966f;

bool finite(float v) { return std::isfinite(v); }
bool finite(const glm::vec3& v) { return finite(v.x) && finite(v.y) && finite(v.z); }
bool finite(const CameraRigPose& p) { return finite(p.position) && finite(p.yaw) && finite(p.pitch) && finite(p.fov) && finite(p.orthoHeight); }

// What the rig looks at: its `target` reference, else its own entity unless that is the camera it drives.
entt::entity targetOf(const entt::registry& registry, entt::entity rigEntity, const CameraRig3DComponent& rig, entt::entity camera) {
    const entt::entity target = rig.target.id != EntityIds::kNone ? rig.target.Resolve(registry) : rigEntity;
    if (target == entt::null || !registry.valid(target) || target == camera || !registry.all_of<TransformComponent>(target)) return entt::null;
    return target;
}

// The world matrix of `entity`, false when its place is not a number.
bool worldOf(const entt::registry& registry, entt::entity entity, glm::mat4& out) {
    out = TransformSystem::CurrentWorldMatrix(registry, entity);
    return finite(glm::vec3(out[3]));
}

// The way the entity faces on the ground, in a camera's yaw convention (radians): its local -Z, or -Z of the world when that is straight up or down.
// A target faces its local +Z: as a path follower turns a walking unit (PathFacing::Yaw) and as a glTF model is authored. (A camera looks along -Z; a target is not one.)
float headingOf(const glm::mat4& world) {
    const glm::vec3 forward = glm::vec3(world[2]);
    if (!finite(forward) || !(forward.x * forward.x + forward.z * forward.z > 1e-12f)) return -kHalfPi;
    return DetMath::atan2(forward.z, forward.x);
}

// `local` (x right, y up, z back) as seen by something facing `heading`.
glm::vec3 inHeading(const glm::vec3& local, float heading) {
    float sine = 0.0f, cosine = 1.0f;
    DetMath::sincos(heading, sine, cosine);
    const glm::vec3 right(-sine, 0.0f, cosine);
    const glm::vec3 forward(cosine, 0.0f, sine);
    return glm::vec3(right.x * local.x - forward.x * local.z, local.y, right.z * local.x - forward.z * local.z);
}

CameraRigPose poseOf(const CameraComponent& camera) {
    CameraRigPose pose;
    pose.position = camera.position;
    pose.yaw = camera.yaw;
    pose.pitch = camera.pitch;
    pose.fov = camera.fov;
    pose.orthoHeight = camera.orthoHeight;
    return pose;
}

// What a mode's step is handed.
struct Scene {
    entt::registry& registry;
    entt::entity rigEntity;
    entt::entity cameraEntity;
    const CameraComponent& camera;
    const RiggedCameraComponent& lens;   // the authored lens of the camera
    float dt;
};

void dampTo(glm::vec3& value, glm::vec3& velocity, const glm::vec3& goal, float time, float dt) {
    for (int axis = 0; axis < 3; ++axis) {
        value[axis] = CameraFollow::SmoothStep(CameraFollowComponent::Model::Damped, value[axis], goal[axis], velocity[axis], time, dt);
    }
}

// The pivot eased toward `goal`: at it the first time and with no damping.
void movePivot(CameraRigState& state, const glm::vec3& goal, float damping, float dt) {
    if (!state.initialised) {
        state.pivot = goal;
        state.pivotVelocity = glm::vec3(0.0f);
        state.initialised = true;
        return;
    }
    dampTo(state.pivot, state.pivotVelocity, goal, damping, dt);
}

// ---- push-in: a sphere cast from the pivot to where the camera wants to be ----------------------------------------------------------

// What the cast goes through, and the direction it goes.
struct PassThrough {
    std::vector<entt::entity> entities;   // sorted: the target, the camera and everything under them, the rig, the character the target is part of and their ragdoll bones
    glm::vec3 motion{0.0f};
    entt::entity only{entt::null};        // when set, a cast against that collider alone
};

// A shape the sphere starts inside and is leaving.
bool passed(const PassThrough& pass, const ShapeCastHit& candidate) { return candidate.startsOverlapping && glm::dot(candidate.normal, pass.motion) > 0.0f; }

bool acceptWhole(void* user, const ShapeCastHit& candidate) {
    const PassThrough& pass = *static_cast<const PassThrough*>(user);
    if (pass.only != entt::null) return candidate.entity == pass.only;
    return !std::binary_search(pass.entities.begin(), pass.entities.end(), candidate.entity);
}

// A tile map and a mesh are many surfaces: the cell or triangle that is being left is out, and the rest of the map is still an obstacle.
bool acceptPartOfMap(void* user, const ShapeCastHit& candidate) { return !passed(*static_cast<const PassThrough*>(user), candidate); }

// How much smaller than the gap to a surface the sphere of a second cast is, and the smallest it gets.
constexpr float kProbeSkin = 0.005f;
constexpr float kLeastProbe = 0.01f;

// How far along the boom the camera may go past a collider its sphere starts inside (the sphere is wider than the gap the pivot has to it). A sphere that fits in the gap is cast
// against that collider alone, so a wall beside the boom does not stop it and ground that rises further on does. A pivot on or under the surface is stopped when the boom goes into
// it; when the boom leaves it, the sphere starts just outside.
float fromInside(const Scene& s, const CameraRig3DComponent& rig, const glm::vec3& pivot, const glm::vec3& motion, PassThrough& pass, const QueryFilter& filter,
                 const ShapeCastOptions& options, const ShapeCastHit& hit) {
    const float gap = rig.collisionRadius - hit.penetration;   // from the pivot to the surface; less than 0 inside
    const float least = std::min(kLeastProbe, rig.collisionRadius);
    float radius = gap - kProbeSkin;
    glm::vec3 from = pivot;
    if (radius < least) {
        const float away = glm::dot(hit.normal, motion);
        if (!(away > 0.0f || (away == 0.0f && gap > 0.0f))) return 0.0f;
        radius = least;
        from = pivot + hit.normal * (least + kProbeSkin - gap);
    }
    pass.only = hit.entity;
    const ShapeCastHit again = PhysicsSystem::ShapeCast(s.registry, PhysicsShape::MakeSphere(from, radius), motion, filter, options);
    pass.only = entt::null;
    if (!again.hit || !finite(again.fraction)) return 1.0f;
    if (again.startsOverlapping) return glm::dot(again.normal, motion) > 0.0f ? 1.0f : 0.0f;
    return std::clamp(again.fraction, 0.0f, 1.0f);
}

// Pulls `position` in along the line from `pivot` until the camera's sphere is clear of the world: at once going in, with the rig's half-life going back out.
void pushIn(const Scene& s, CameraRig3DComponent& rig, const glm::vec3& pivot, glm::vec3& position) {
    CameraRigState& state = rig.state;
    const glm::vec3 motion = position - pivot;
    if (!rig.collision || !(rig.collisionRadius > 0.0f) || !finite(motion)) {
        state.boom = 1.0f;
        return;
    }
    PassThrough pass;
    pass.motion = motion;
    const entt::entity target = targetOf(s.registry, s.rigEntity, rig, s.cameraEntity);
    if (target != entt::null) {
        TransformSystem::CollectSubtree(s.registry, target, pass.entities);
        // The character the target is a part of (a head on a body): the nearest ancestor with a controller, and everything under it.
        const auto* hierarchy = s.registry.try_get<HierarchyComponent>(target);
        for (int depth = 0; hierarchy != nullptr && hierarchy->parent != entt::null && s.registry.valid(hierarchy->parent) && depth < 4096; ++depth) {
            const entt::entity parent = hierarchy->parent;
            if (s.registry.all_of<CharacterControllerComponent>(parent)) {
                std::vector<entt::entity> character;
                TransformSystem::CollectSubtree(s.registry, parent, character);
                pass.entities.insert(pass.entities.end(), character.begin(), character.end());
                break;
            }
            hierarchy = s.registry.try_get<HierarchyComponent>(parent);
        }
    }
    std::vector<entt::entity> under;
    TransformSystem::CollectSubtree(s.registry, s.cameraEntity, under);
    pass.entities.insert(pass.entities.end(), under.begin(), under.end());
    pass.entities.push_back(s.rigEntity);
    std::sort(pass.entities.begin(), pass.entities.end());
    // The bones of a ragdoll (HP8) are no part of the hierarchy: those of anything above, or of a character the target hangs from, are the same body and not a wall.
    std::vector<entt::entity> bones;
    for (const auto [bone, part] : s.registry.view<const RagdollBoneComponent>().each()) {
        if (std::binary_search(pass.entities.begin(), pass.entities.end(), part.owner) ||
            (target != entt::null && s.registry.valid(part.owner) && TransformSystem::IsDescendantOf(s.registry, target, part.owner))) {
            bones.push_back(bone);
        }
    }
    pass.entities.insert(pass.entities.end(), bones.begin(), bones.end());
    std::sort(pass.entities.begin(), pass.entities.end());

    QueryFilter filter;
    filter.layerMask = rig.collisionMask;
    filter.ignore = target;
    filter.includeTriggers = false;
    ShapeCastOptions options;
    options.accept = &acceptWhole;
    options.acceptPart = &acceptPartOfMap;
    options.acceptUser = &pass;
    std::vector<ShapeCastHit> hits;   // nearest first: what the sphere starts inside comes first, at 0
    PhysicsSystem::ShapeCastAll(s.registry, PhysicsShape::MakeSphere(pivot, rig.collisionRadius), motion, filter, options, hits);
    float allowed = 1.0f;
    for (const ShapeCastHit& hit : hits) {
        if (!finite(hit.fraction)) continue;
        if (!hit.startsOverlapping) {
            allowed = std::min(allowed, std::clamp(hit.fraction, 0.0f, 1.0f));
            break;
        }
        // A collider of something the target hangs from that holds the pivot is the target's own body.
        if (target != entt::null && !(hit.penetration < rig.collisionRadius) && TransformSystem::IsDescendantOf(s.registry, target, hit.entity)) continue;
        allowed = std::min(allowed, fromInside(s, rig, pivot, motion, pass, filter, options, hit));
    }
    if (allowed < state.boom) {
        state.boom = allowed;
    } else {
        float unused = 0.0f;
        state.boom = CameraFollow::SmoothStep(CameraFollowComponent::Model::Lag, state.boom, allowed, unused, rig.recoverTime, s.dt);
    }
    position = pivot + motion * state.boom;
}

// ---- follow ------------------------------------------------------------------------------------------------------------------------

bool followGoal(const Scene& s, CameraRig3DComponent& rig, CameraRigPose& goal) {
    const entt::entity target = targetOf(s.registry, s.rigEntity, rig, s.cameraEntity);
    glm::mat4 world(1.0f);
    if (target == entt::null || !worldOf(s.registry, target, world)) return false;
    const glm::vec3 pivotGoal = glm::vec3(world[3]) + rig.lookOffset;
    if (!finite(pivotGoal)) return false;
    movePivot(rig.state, pivotGoal, rig.damping, s.dt);
    const glm::vec3 offset = rig.followYaw ? inHeading(rig.offset, headingOf(world)) : rig.offset;
    goal.position = rig.state.pivot + offset;
    CameraRig3D::LookAngles(goal.position, rig.state.pivot, goal.yaw, goal.pitch);
    pushIn(s, rig, rig.state.pivot, goal.position);   // along the line of sight, so the angles stand
    return true;
}

// ---- orbit and RTS: the tick's input ------------------------------------------------------------------------------------------------

// Degrees short of straight up or down a rig may look.
constexpr float kPitchCeiling = 89.0f;

float axisOf(const char* name) {
    const float value = Input::GetAxis(name);
    return finite(value) ? value : 0.0f;
}

float heldIn(float value, float a, float b) { return std::clamp(value, std::min(a, b), std::max(a, b)); }

float pitchIn(const CameraRig3DComponent& rig, float pitch) {
    return std::clamp(heldIn(pitch, rig.minPitch, rig.maxPitch), -kPitchCeiling, kPitchCeiling);
}

float distanceIn(const CameraRig3DComponent& rig, float distance) { return std::max(0.0f, heldIn(distance, rig.minDistance, rig.maxDistance)); }

// The authored angles and distance start the run-time ones, once: a rig switched back to keeps where it was left.
void startAngles(CameraRig3DComponent& rig) {
    CameraRigState& state = rig.state;
    if (state.anglesSet) return;
    state.yaw = CameraRig3D::ShortestDegrees(0.0f, finite(rig.yaw) ? rig.yaw : -90.0f);
    state.pitch = pitchIn(rig, finite(rig.pitch) ? rig.pitch : 0.0f);
    state.distance = distanceIn(rig, finite(rig.distance) ? rig.distance : 0.0f);
    state.anglesSet = true;
}

// Degrees to the right and up, the yaw kept within half a turn.
void turn(CameraRig3DComponent& rig, float right, float up) {
    CameraRigState& state = rig.state;
    if (right != 0.0f && finite(right)) state.yaw = CameraRig3D::ShortestDegrees(0.0f, state.yaw + right);
    if (up != 0.0f && finite(up)) state.pitch = pitchIn(rig, state.pitch + up);
}

void zoom(CameraRig3DComponent& rig, float closer) {
    if (closer != 0.0f && finite(closer)) rig.state.distance = distanceIn(rig, rig.state.distance - closer);
}

// The mouse turns a camera only while the alternative fire button is held: the pointer is the player's the rest of the time.
glm::vec2 dragged() {
    if (!Input::IsDown("AltFire")) return glm::vec2(0.0f);
    const glm::vec2 mouse = Input::TickMouseDelta();
    return finite(mouse.x) && finite(mouse.y) ? mouse : glm::vec2(0.0f);
}

// The camera stands `distance` behind `about`, along the way it looks.
void lookFrom(const Scene& s, const CameraRig3DComponent& rig, const glm::vec3& about, CameraRigPose& goal) {
    goal.yaw = rig.state.yaw;
    goal.pitch = rig.state.pitch;
    goal.position = about - CameraRig3D::Forward(rig.state.yaw, rig.state.pitch) * rig.state.distance;
    // Zooming an orthographic camera is scaling what it sees with the distance. A rig may zoom in to nothing (minDistance 0) and no projection is of nothing.
    constexpr float kLeastOrthoHeight = 0.01f;
    goal.orthoHeight = rig.distance > 0.0f && finite(rig.distance)
                           ? std::max(s.lens.orthoHeight * (rig.state.distance / rig.distance), std::min(s.lens.orthoHeight, kLeastOrthoHeight))
                           : s.lens.orthoHeight;
}

bool orbitGoal(const Scene& s, CameraRig3DComponent& rig, CameraRigPose& goal) {
    const entt::entity target = targetOf(s.registry, s.rigEntity, rig, s.cameraEntity);
    glm::mat4 world(1.0f);
    if (target == entt::null || !worldOf(s.registry, target, world)) return false;
    const glm::vec3 pivotGoal = glm::vec3(world[3]) + rig.lookOffset;
    if (!finite(pivotGoal)) return false;
    movePivot(rig.state, pivotGoal, rig.damping, s.dt);
    startAngles(rig);
    if (rig.readsInput) {
        const float rate = rig.turnSpeed * s.dt;
        const glm::vec2 mouse = dragged() * rig.mouseSensitivity;
        turn(rig, axisOf("LookX") * rate + mouse.x, axisOf("LookY") * rate - mouse.y);
        zoom(rig, Input::TickScroll() * rig.zoomStep);
    }
    lookFrom(s, rig, rig.state.pivot, goal);
    pushIn(s, rig, rig.state.pivot, goal.position);
    return true;
}

// Where an RTS focus starts: at the target, else the rig's own place (when it is not the camera's), else the origin.
glm::vec3 startFocus(const Scene& s, const CameraRig3DComponent& rig) {
    glm::mat4 world(1.0f);
    const entt::entity target = targetOf(s.registry, s.rigEntity, rig, s.cameraEntity);
    if (target != entt::null && worldOf(s.registry, target, world)) return glm::vec3(world[3]) + rig.lookOffset;
    if (s.rigEntity != s.cameraEntity && s.registry.all_of<TransformComponent>(s.rigEntity) && worldOf(s.registry, s.rigEntity, world)) {
        return glm::vec3(world[3]) + rig.lookOffset;
    }
    return rig.lookOffset;
}

// The pan this tick, in the view's ground axes (x right, y forward), no longer than 1.
glm::vec2 panOf(const Scene& s, const CameraRig3DComponent& rig) {
    glm::vec2 pan(axisOf("MoveX"), axisOf("MoveY"));
    const auto* viewport = s.registry.ctx().find<ViewportInfo>();
    if (rig.edgePan && viewport != nullptr && viewport->pointerOverGame) {
        const glm::vec2 pointer = Input::MousePosition();
        if (viewport->Contains(pointer)) pan += CameraRig3D::EdgePan(viewport->ToLocal(pointer), viewport->Size(), rig.edgeMargin);
    }
    const float squared = pan.x * pan.x + pan.y * pan.y;
    if (squared > 1.0f) pan /= std::sqrt(squared);
    return pan;
}

bool rtsGoal(const Scene& s, CameraRig3DComponent& rig, CameraRigPose& goal) {
    CameraRigState& state = rig.state;
    if (!state.initialised) {
        state.pivot = startFocus(s, rig);
        state.pivotVelocity = glm::vec3(0.0f);
        state.initialised = true;
    }
    startAngles(rig);
    if (rig.readsInput) {
        const float rate = rig.turnSpeed * s.dt;
        turn(rig, axisOf("LookX") * rate + dragged().x * rig.mouseSensitivity, 0.0f);
        zoom(rig, Input::TickScroll() * rig.zoomStep + axisOf("LookY") * rig.panSpeed * s.dt);
        const glm::vec2 pan = panOf(s, rig) * (rig.panSpeed * s.dt);
        state.pivot += CameraRig3D::GroundPan(state.yaw, pan);
    }
    if (rig.useBounds) state.pivot = CameraRig3D::ClampFocus(state.pivot, rig.boundsMin, rig.boundsMax);
    if (!finite(state.pivot)) return false;
    lookFrom(s, rig, state.pivot, goal);
    pushIn(s, rig, state.pivot, goal.position);
    return true;
}

// ---- first person: the eye on the target, the angles HP10's when it drives them ------------------------------------------------------

// Whether HP10 decides where `camera` looks.
bool aimDrives(const entt::registry& registry, entt::entity camera) {
    const auto* aim = registry.try_get<PlayerAimComponent>(camera);
    return aim != nullptr && aim->driveCamera;
}

bool firstPersonGoal(const Scene& s, CameraRig3DComponent& rig, CameraRigPose& goal) {
    const entt::entity target = targetOf(s.registry, s.rigEntity, rig, s.cameraEntity);
    glm::mat4 world(1.0f);
    if (target == entt::null || !worldOf(s.registry, target, world)) return false;
    const float heading = headingOf(world);
    goal.position = glm::vec3(world[3]) + inHeading(rig.lookOffset, heading);
    // An aim that drives this camera has already written where it looks this tick, and `goal` starts from the camera's own angles.
    if (!aimDrives(s.registry, s.cameraEntity)) {
        goal.yaw = CameraRig3D::ShortestDegrees(0.0f, glm::degrees(heading));
        goal.pitch = std::clamp(finite(rig.pitch) ? rig.pitch : 0.0f, -kPitchCeiling, kPitchCeiling);
    }
    return true;
}

// ---- rail: an HU8 curve --------------------------------------------------------------------------------------------------------------

bool railGoal(const Scene& s, CameraRig3DComponent& rig, CameraRigPose& goal) {
    const entt::entity rail = rig.rail.Resolve(s.registry);
    if (rail == entt::null) return false;
    const SplinePath path = PathFollowerSystem::SplineInWorld(s.registry, rail);
    if (path.Empty()) return false;
    CameraRigState& state = rig.state;

    // What it looks at, eased: a rail camera looks at its target, or along the way with none.
    const entt::entity target = targetOf(s.registry, s.rigEntity, rig, s.cameraEntity);
    glm::mat4 world(1.0f);
    const bool seen = target != entt::null && worldOf(s.registry, target, world);
    if (seen) {
        const glm::vec3 pivotGoal = glm::vec3(world[3]) + rig.lookOffset;
        if (!finite(pivotGoal)) return false;
        movePivot(state, pivotGoal, rig.damping, s.dt);
    } else {
        state.initialised = true;
    }

    const float length = path.Length();
    if (seen && rig.railTracksTarget) {
        state.railDistance = path.ClosestPoint(state.pivot).distance;
    } else {
        state.railDistance += rig.railSpeed * s.dt;
        if (!(length > 0.0f) || !finite(state.railDistance)) {
            state.railDistance = 0.0f;
        } else if (path.Closed()) {
            state.railDistance = std::fmod(state.railDistance, length);
            if (state.railDistance < 0.0f) state.railDistance += length;
        } else {
            state.railDistance = std::clamp(state.railDistance, 0.0f, length);
        }
    }
    goal.position = path.SampleByDistance(state.railDistance);
    const glm::vec3 at = seen ? state.pivot : goal.position + path.TangentByDistance(state.railDistance);
    CameraRig3D::LookAngles(goal.position, at, goal.yaw, goal.pitch);
    return true;
}

// ---- the step ------------------------------------------------------------------------------------------------------------------------

bool modeGoal(const Scene& s, CameraRig3DComponent& rig, CameraRigPose& goal) {
    switch (rig.mode) {
    case CameraRigMode::Follow: return followGoal(s, rig, goal);
    case CameraRigMode::Orbit: return orbitGoal(s, rig, goal);
    case CameraRigMode::Rts: return rtsGoal(s, rig, goal);
    case CameraRigMode::FirstPerson: return firstPersonGoal(s, rig, goal);
    case CameraRigMode::Rail: return railGoal(s, rig, goal);
    }
    return false;
}

// Writes the pose the tick decided: the camera, a root camera's transform and, for the drawn picture, the interpolation.
void write(entt::registry& registry, entt::entity cameraEntity, entt::entity target, const CameraRigPose& pose, bool aimAngles, bool cut) {
    CameraComponent& camera = registry.get<CameraComponent>(cameraEntity);
    camera.position = pose.position;
    camera.fov = pose.fov;
    camera.orthoHeight = pose.orthoHeight;
    if (!aimAngles) {
        camera.yaw = pose.yaw;
        camera.pitch = pose.pitch;
        CameraRig3D::SetBasis(camera);
    }
    RiggedCameraComponent& rigged = registry.get<RiggedCameraComponent>(cameraEntity);
    rigged.aimAngles = aimAngles;
    rigged.drivenFov = pose.fov;
    rigged.drivenOrthoHeight = pose.orthoHeight;

    // A root camera's transform says where the camera is, for whatever hangs off it or reads it (as S16's does), unless the target hangs off it: that would move what it looks at.
    if (auto* transform = registry.try_get<TransformComponent>(cameraEntity)) {
        const auto* hierarchy = registry.try_get<HierarchyComponent>(cameraEntity);
        const bool root = hierarchy == nullptr || hierarchy->parent == entt::null;
        if (root && (target == entt::null || !TransformSystem::IsDescendantOf(registry, target, cameraEntity))) transform->position = pose.position;
    }
    if (!registry.all_of<InterpolatedCameraComponent>(cameraEntity)) registry.emplace<InterpolatedCameraComponent>(cameraEntity);
    if (cut) registry.get<InterpolatedCameraComponent>(cameraEntity).captured = false;
}

void stepRig(entt::registry& registry, entt::entity rigEntity, entt::entity cameraEntity, const std::vector<entt::entity>& rigs, float dt) {
    CameraRig3DComponent& rig = registry.get<CameraRig3DComponent>(rigEntity);
    CameraRigState& state = rig.state;
    const bool first = !registry.all_of<RiggedCameraComponent>(cameraEntity);
    bool takingOver = !state.live || first;
    for (const entt::entity other : rigs) {
        if (other != rigEntity && registry.get<CameraRig3DComponent>(other).state.live) takingOver = true;
    }
    if (takingOver) {
        if (rig.mode != CameraRigMode::Rts) state.initialised = false;
        state.railDistance = 0.0f;   // a rail rig that takes a camera over starts its fly-through; a cut (which only unsets `initialised`) does not
        state.boom = 1.0f;   // a camera taken over starts from the whole boom and is pulled in at once if it must
    }

    const CameraComponent before = registry.get<CameraComponent>(cameraEntity);
    const RiggedCameraComponent lens = first ? RiggedCameraComponent{before.fov, before.orthoHeight} : registry.get<RiggedCameraComponent>(cameraEntity);

    CameraRigPose goal = poseOf(before);
    goal.fov = rig.fov > 0.0f ? rig.fov : lens.fov;
    goal.orthoHeight = lens.orthoHeight;
    const Scene scene{registry, rigEntity, cameraEntity, before, lens, dt};
    // A rig that cannot make a pose (its target is gone, or not a number) neither takes the camera nor moves it. The one that has the camera (this one, or the one it is kept
    // from taking over from) still shakes less with time.
    if (!modeGoal(scene, rig, goal) || !finite(goal)) {
        for (const entt::entity other : rigs) {
            CameraRig3DComponent& holder = registry.get<CameraRig3DComponent>(other);
            if (holder.state.live) holder.state.trauma = CameraFollow::DecayTrauma(holder.state.trauma, holder.traumaDecay, dt);
        }
        return;
    }

    if (first) registry.emplace<RiggedCameraComponent>(cameraEntity, lens);
    const bool cutAsked = lens.cutNext;
    bool cut = false;
    if (takingOver) {
        // An RTS rig may ask for the pointer to stay in the window; the rig that takes over from it gives it back.
        bool confined = false;
        for (const entt::entity other : rigs) {
            if (other == rigEntity) continue;
            const CameraRig3DComponent& was = registry.get<CameraRig3DComponent>(other);
            confined = confined || (was.state.live && was.mode == CameraRigMode::Rts && was.confinePointer);
        }
        if (rig.mode == CameraRigMode::Rts && rig.confinePointer) {
            Input::SetCursorMode(CursorMode::Confined);
        } else if (confined) {
            Input::SetCursorMode(CursorMode::Normal);
        }
        for (const entt::entity other : rigs) {
            if (other == rigEntity) continue;
            CameraRigState& old = registry.get<CameraRig3DComponent>(other).state;
            if (!old.live) continue;
            state.trauma = std::max(state.trauma, old.trauma);
            old.trauma = 0.0f;
            old.live = false;
        }
        state.blendTick = 0;
        state.blendTicks = first || cutAsked ? 0u : rig.blendTicks;
        state.blendFrom = poseOf(before);
        state.live = true;
        cut = state.blendTicks == 0;
    }
    state.trauma = CameraFollow::DecayTrauma(state.trauma, rig.traumaDecay, dt);

    const bool aimAngles = rig.mode == CameraRigMode::FirstPerson && aimDrives(registry, cameraEntity);
    CameraRigPose pose = goal;
    if (state.blendTick < state.blendTicks) {
        state.blendTurn = state.blendTick == 0 ? CameraRig3D::ShortestDegrees(state.blendFrom.yaw, goal.yaw)
                                               : CameraRig3D::ContinueTurn(state.blendFrom.yaw, goal.yaw, state.blendTurn);
        ++state.blendTick;
        pose = CameraRig3D::Blend(state.blendFrom, goal, CameraRig3D::BlendWeight(state.blendTick, state.blendTicks, rig.blendEase), state.blendTurn);
    }
    if (aimAngles) {
        pose.yaw = before.yaw;
        pose.pitch = before.pitch;
    }
    if (!finite(pose)) return;
    if (cutAsked) {
        state.blendTick = state.blendTicks;
        cut = true;
        registry.get<RiggedCameraComponent>(cameraEntity).cutNext = false;
    }
    state.pose = pose;
    write(registry, cameraEntity, targetOf(registry, rigEntity, rig, cameraEntity), pose, aimAngles, cut);
}

// The rigs of every camera that has one, both in stable id order.
struct Group {
    entt::entity camera;
    std::vector<entt::entity> rigs;
};

std::vector<Group> groups(entt::registry& registry) {
    std::vector<entt::entity> rigs;
    for (const entt::entity entity : registry.view<CameraRig3DComponent>()) rigs.push_back(entity);
    std::sort(rigs.begin(), rigs.end(), [&registry](entt::entity a, entt::entity b) { return EntityIds::Before(registry, a, b); });
    std::vector<Group> out;
    for (const entt::entity rig : rigs) {
        const entt::entity camera = CameraRig3DSystem::CameraOf(registry, rig);
        if (camera == entt::null) {
            registry.get<CameraRig3DComponent>(rig).state.live = false;
            continue;
        }
        auto found = std::find_if(out.begin(), out.end(), [camera](const Group& g) { return g.camera == camera; });
        if (found == out.end()) found = out.insert(out.end(), Group{camera, {}});
        found->rigs.push_back(rig);
    }
    std::sort(out.begin(), out.end(), [&registry](const Group& a, const Group& b) { return EntityIds::Before(registry, a.camera, b.camera); });
    return out;
}

// The highest priority active rig, the first (lowest stable id) on a tie.
entt::entity winnerOf(const entt::registry& registry, const std::vector<entt::entity>& rigs) {
    const bool anyInactive = Activation::Any(registry);
    entt::entity winner = entt::null;
    int32_t best = 0;
    for (const entt::entity rig : rigs) {
        if (anyInactive && !Activation::IsActive(registry, rig)) continue;
        const int32_t priority = registry.get<CameraRig3DComponent>(rig).priority;
        if (winner == entt::null || priority > best) {
            winner = rig;
            best = priority;
        }
    }
    return winner;
}

// A camera whose rigs are all switched off has none: the one that was driving it lets go, so that its shake ends and it gives the pointer back.
void release(entt::registry& registry, entt::entity camera, const std::vector<entt::entity>& rigs) {
    if (auto* rigged = registry.try_get<RiggedCameraComponent>(camera)) rigged->cutNext = false;
    for (const entt::entity entity : rigs) {
        CameraRig3DComponent& rig = registry.get<CameraRig3DComponent>(entity);
        if (!rig.state.live) continue;
        if (rig.mode == CameraRigMode::Rts && rig.confinePointer) Input::SetCursorMode(CursorMode::Normal);
        rig.state.live = false;
        rig.state.trauma = 0.0f;
    }
}

// The rig to hand a request for `camera` to: the one driving it, else the one that would.
entt::entity rigFor(entt::registry& registry, entt::entity camera) {
    if (const entt::entity live = CameraRig3DSystem::LiveRig(registry, camera); live != entt::null) return live;
    for (const Group& group : groups(registry)) {
        if (group.camera == camera) return winnerOf(registry, group.rigs);
    }
    return entt::null;
}

} // namespace

entt::entity CameraRig3DSystem::CameraOf(const entt::registry& registry, entt::entity rig) {
    if (rig == entt::null || !registry.valid(rig)) return entt::null;
    const auto* component = registry.try_get<CameraRig3DComponent>(rig);
    if (component == nullptr) return entt::null;
    if (component->camera.id != EntityIds::kNone) {
        const entt::entity camera = component->camera.Resolve(registry);
        return camera != entt::null && registry.all_of<CameraComponent>(camera) ? camera : entt::null;
    }
    if (registry.all_of<CameraComponent>(rig)) return rig;
    return FindPrimaryCamera(registry);
}

entt::entity CameraRig3DSystem::LiveRig(const entt::registry& registry, entt::entity camera) {
    if (camera == entt::null) return entt::null;
    for (const entt::entity entity : registry.view<const CameraRig3DComponent>()) {
        if (registry.get<CameraRig3DComponent>(entity).state.live && CameraOf(registry, entity) == camera) return entity;
    }
    return entt::null;
}

void CameraRig3DSystem::Update(entt::registry& registry, float dt) {
    if (!(dt > 0.0f) || !std::isfinite(dt) || registry.view<CameraRig3DComponent>().size() == 0) return;
    const bool anyInactive = Activation::Any(registry);
    for (const Group& group : groups(registry)) {
        if (anyInactive && !Activation::IsActive(registry, group.camera)) continue;
        const entt::entity winner = winnerOf(registry, group.rigs);
        if (winner != entt::null) {
            stepRig(registry, winner, group.camera, group.rigs, dt);
        } else {
            release(registry, group.camera, group.rigs);
        }
    }
}

bool CameraRig3DSystem::AddTrauma(entt::registry& registry, entt::entity camera, float amount) {
    const entt::entity rig = rigFor(registry, camera);
    if (rig == entt::null) return false;
    CameraRigState& state = registry.get<CameraRig3DComponent>(rig).state;
    state.trauma = CameraFollow::AddTrauma(state.trauma, amount);
    return true;
}

bool CameraRig3DSystem::Cut(entt::registry& registry, entt::entity camera) {
    const entt::entity rig = rigFor(registry, camera);
    if (rig == entt::null) return false;
    CameraRig3DComponent& component = registry.get<CameraRig3DComponent>(rig);
    CameraRigState& state = component.state;
    if (component.mode != CameraRigMode::Rts) state.initialised = false;
    state.blendTick = state.blendTicks;
    state.boom = 1.0f;
    if (auto* rigged = registry.try_get<RiggedCameraComponent>(camera)) rigged->cutNext = true;
    if (auto* interpolated = registry.try_get<InterpolatedCameraComponent>(camera)) interpolated->captured = false;
    return true;
}

bool CameraRig3DSystem::Focus(entt::registry& registry, entt::entity rig, const glm::vec3& point) {
    if (rig == entt::null || !registry.valid(rig) || !finite(point)) return false;
    auto* component = registry.try_get<CameraRig3DComponent>(rig);
    if (component == nullptr || component->mode != CameraRigMode::Rts) return false;
    component->state.pivot = point;
    component->state.initialised = true;
    return true;
}

void CameraRig3DSystem::RestoreCameras(entt::registry& registry) {
    for (const entt::entity entity : registry.view<RiggedCameraComponent, CameraComponent>()) {
        // Where the aim decides the look, its own restore has built the vectors the way it builds them (PlayerAimSystem::RestoreCamera).
        if (!registry.get<RiggedCameraComponent>(entity).aimAngles) CameraRig3D::SetBasis(registry.get<CameraComponent>(entity));
    }
    // The pointer a strategy rig keeps in the window is the process's request and in no checkpoint: it asks again, or a run restored into a new process has it loose.
    for (const entt::entity entity : registry.view<const CameraRig3DComponent>()) {
        const auto& rig = registry.get<CameraRig3DComponent>(entity);
        if (rig.state.live && rig.mode == CameraRigMode::Rts && rig.confinePointer) Input::SetCursorMode(CursorMode::Confined);
    }
}

} // namespace Supersonic

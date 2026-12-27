// The editor's Collider tool without any UI (card S22b): the world description of a collider, the handles on it, what a drag turns
// into, the projection to the screen and its clipping at the camera, the outline, Fit to mesh bounds - and the one claim that matters
// more than the rest, that the OUTLINE IS THE SHAPE THE SOLVER COLLIDES WITH, asked of the solver itself.
//
// A tool nobody can drive from a script is held by what is arithmetic in it: every case here puts a number on something the tool does
// (a face moves by the distance the mouse moved and the opposite face does not move, in a rotated, non-uniformly scaled, parented
// box, through a perspective and an orthographic camera) rather than by "it draws something". The ImGui layer's own cases are in the
// second half of the file.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/ColliderGeometry.hpp"
#include "core/Components.hpp"
#include "core/DebugDraw.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/Raycast.hpp"
#include "core/TransformSystem.hpp"
#include "core/WorldShapes.hpp"
#include "editor/ColliderEdit.hpp"
#include "editor/ColliderGizmo.hpp"
#include "editor/EditHistory.hpp"
#include "editor/Theme.hpp"
#include "editor/ViewportTool.hpp"

#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>

#include "ImGuizmo.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace Supersonic;
using ColliderGeometry::Kind;

namespace {

// The value of an environment variable, or empty. getenv is what MSVC calls unsafe (C4996, an error under /WX), so the Windows branch asks the
// CRT for a copy, as tests/DeviceFixture.hpp does for its switches.
std::string envText(const char* name) {
#ifdef _WIN32
    std::string out;
    char* text = nullptr;
    size_t length = 0;
    if (_dupenv_s(&text, &length, name) == 0 && text != nullptr) out = text;
    std::free(text);
    return out;
#else
    const char* text = std::getenv(name);
    return text != nullptr ? text : "";
#endif
}

// ---- A world to build things in ----

const glm::vec2 kViewPos(100.0f, 50.0f);
const glm::vec2 kViewSize(800.0f, 600.0f);

float degrees(float radians) { return radians * 57.29577951308232f; }

entt::entity addTransformed(entt::registry& registry, const glm::vec3& position, const glm::vec3& rotation = glm::vec3(0.0f),
                            const glm::vec3& scale = glm::vec3(1.0f), entt::entity parent = entt::null) {
    const entt::entity entity = registry.create();
    TransformComponent& transform = registry.emplace<TransformComponent>(entity);
    transform.position = position;
    transform.rotation = rotation;
    transform.scale = scale;
    if (parent != entt::null) registry.emplace<HierarchyComponent>(entity).parent = parent;
    return entity;
}

void freeSpace(entt::registry& registry) {
    PhysicsSettings settings;
    settings.gravity = glm::vec3(0.0f);
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
}

// A camera at `position` looking at `target`, perspective or orthographic, for the viewport above.
CameraComponent cameraAt(const glm::vec3& position, const glm::vec3& target, bool orthographic) {
    CameraComponent camera;
    camera.position = position;
    const glm::vec3 front = glm::normalize(target - position);
    camera.yaw = degrees(std::atan2(front.z, front.x));
    camera.pitch = degrees(std::asin(front.y));
    camera.aspect = kViewSize.x / kViewSize.y;
    camera.fov = 50.0f;
    camera.nearPlane = 0.1f;
    camera.farPlane = 200.0f;
    if (orthographic) {
        camera.projection = CameraComponent::Projection::Orthographic;
        camera.orthoHeight = 14.0f;
    }
    camera.updateCameraVectors();
    return camera;
}

glm::mat4 viewProjOf(const CameraComponent& camera) { return camera.getProjectionMatrix() * camera.getViewMatrix(); }

glm::vec2 screenOf(const CameraComponent& camera, const glm::vec3& point) {
    glm::vec2 out(-1.0f);
    const bool ok = ColliderEdit::ProjectPoint(viewProjOf(camera), kViewPos, kViewSize, point, out);
    CHECK_MSG(ok, "a point in front of the camera projects");
    return out;
}

Ray rayAtScreen(const CameraComponent& camera, const glm::vec2& screen) {
    return Raycast::ScreenPointToRay(screen - kViewPos, kViewSize, camera);
}

// The ray the mouse makes when it is over `point`.
Ray rayThrough(const CameraComponent& camera, const glm::vec3& point) { return rayAtScreen(camera, screenOf(camera, point)); }

bool isFinite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool near3(const glm::vec3& a, const glm::vec3& b, float eps = 1e-4f) { return glm::length(a - b) <= eps; }

bool sameBits(float a, float b) { return std::memcmp(&a, &b, sizeof(float)) == 0; }

ColliderGeometry::World describe(const entt::registry& registry, entt::entity entity) {
    ColliderGeometry::World world;
    const bool ok = ColliderGeometry::DescribeEffective(registry, entity, world);
    CHECK_MSG(ok, "the entity has a collider the world description covers");
    return world;
}

glm::vec3 facePoint(const ColliderGeometry::World& shape, int axis, int sign) {
    return shape.centre + shape.axes[axis] * (static_cast<float>(sign) * shape.halfExtent[axis]);
}

const ColliderEdit::Handle* findHandle(const std::vector<ColliderEdit::Handle>& handles, ColliderEdit::Handle::Role role, int axis,
                                       int sign) {
    for (const ColliderEdit::Handle& handle : handles) {
        if (handle.role == role && handle.axis == axis && handle.sign == sign) return &handle;
    }
    return nullptr;
}

const ColliderEdit::Handle* findRadius(const std::vector<ColliderEdit::Handle>& handles) {
    for (const ColliderEdit::Handle& handle : handles) {
        if (handle.role == ColliderEdit::Handle::Role::Radius) return &handle;
    }
    return nullptr;
}

// A deterministic stream of numbers (the suite must give the same answer on every machine).
struct Lcg {
    uint32_t state{12345u};
    float next() {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>((state >> 8) & 0xFFFFFFu) / 16777216.0f;
    }
    float range(float low, float high) { return low + (high - low) * next(); }
    // Three draws IN ORDER, x then y then z: C++ leaves the order of a call's arguments unspecified (GCC takes them right to left and Clang left to
    // right), so `glm::vec3(rng.range(..), rng.range(..), rng.range(..))` is a different stream on each compiler.
    glm::vec3 vec3(float lowX, float highX, float lowY, float highY, float lowZ, float highZ) {
        const float x = range(lowX, highX);
        const float y = range(lowY, highY);
        const float z = range(lowZ, highZ);
        return glm::vec3(x, y, z);
    }
    glm::vec3 vec3(float low, float high) { return vec3(low, high, low, high, low, high); }
};

// ---- Asking the solver ----

constexpr float kProbeRadius = 0.05f;

// How many contacts of ONE real physics step involve `target`, with a small dynamic TRIGGER sphere at `centre`. The probe has a
// rigid body (mass 1, no gravity in this world, not kinematic) because two immovable proxies are skipped by the broad phase and a
// bodiless sphere would never report; and it is itself a trigger so that nothing is resolved. One Update, so nothing has time to
// fall asleep, and at rest the pair margin is zero: an overlap of 0.01 is a contact and a gap of 0.01 is not.
int probeContacts(entt::registry& registry, entt::entity target, const glm::vec3& centre) {
    const entt::entity probe = registry.create();
    registry.emplace<TransformComponent>(probe).position = centre;
    registry.emplace<RigidBodyComponent>(probe).mass = 1.0f;
    SphereColliderComponent& ball = registry.emplace<SphereColliderComponent>(probe);
    ball.radius = kProbeRadius;
    ball.isTrigger = true;

    std::vector<PhysicsSystem::Contact> contacts;
    PhysicsSystem::Update(registry, 1.0f / 60.0f, &contacts);
    int touching = 0;
    for (const PhysicsSystem::Contact& contact : contacts) {
        if ((contact.a == probe && contact.b == target) || (contact.a == target && contact.b == probe)) ++touching;
    }
    registry.destroy(probe);
    return touching;
}

// The outward normal of the shape at a point ON its surface (the sum of the faces' normals on an edge or a corner), or false when the
// point is not on the surface: the check that the outline lies on the surface it claims to be the outline of.
bool surfaceNormal(const ColliderGeometry::World& shape, const glm::vec3& x, glm::vec3& normal) {
    constexpr float kOn = 2e-3f;
    switch (shape.kind) {
    case Kind::Box: {
        glm::vec3 sum(0.0f);
        bool any = false;
        for (int axis = 0; axis < 3; ++axis) {
            const float along = glm::dot(x - shape.centre, shape.axes[axis]);
            if (std::fabs(along) > shape.halfExtent[axis] + kOn) return false;
            if (std::fabs(std::fabs(along) - shape.halfExtent[axis]) <= kOn) {
                sum += shape.axes[axis] * (along > 0.0f ? 1.0f : -1.0f);
                any = true;
            }
        }
        if (!any) return false;
        normal = glm::normalize(sum);
        return true;
    }
    case Kind::Sphere: {
        if (std::fabs(glm::length(x - shape.centre) - shape.radius) > kOn) return false;
        normal = glm::normalize(x - shape.centre);
        return true;
    }
    case Kind::Capsule: {
        const glm::vec3 low = shape.centre - shape.axes[1] * shape.halfSegment;
        const float along = glm::clamp(glm::dot(x - low, shape.axes[1]), 0.0f, 2.0f * shape.halfSegment);
        const glm::vec3 nearest = low + shape.axes[1] * along;
        if (std::fabs(glm::length(x - nearest) - shape.radius) > kOn) return false;
        normal = glm::normalize(x - nearest);
        return true;
    }
    default:
        return false;
    }
}

// A probe 0.01 clear of a surface point whose outward normal is `normal` touches nothing, and one 0.01 into it touches.
void holdSurfacePointToTheSolver(entt::registry& registry, entt::entity target, const glm::vec3& at, const glm::vec3& normal,
                                 const std::string& what) {
    const glm::vec3 n = glm::normalize(normal);
    const int outside = probeContacts(registry, target, at + n * (kProbeRadius + 0.01f));
    const int inside = probeContacts(registry, target, at + n * (kProbeRadius - 0.01f));
    CHECK_MSG(outside == 0, what + ": a probe 0.01 outside the outline touches the collider (" + std::to_string(outside) + " contacts)");
    CHECK_MSG(inside >= 1, what + ": a probe 0.01 inside the outline does not touch the collider");
}

// ---- Projection ----

void testProjectionRoundTripsWithScreenPointToRay() {
    // ProjectPoint followed by ScreenPointToRay: the ray passes through the point. It is the guard on the Y sign the comment in
    // Raycast.cpp is about (a projection that took the OpenGL convention would mirror every handle about the horizontal centreline).
    Lcg rng;
    int perspectiveChecked = 0;
    int orthographicChecked = 0;
    for (const bool orthographic : {false, true}) {
        // The tilted orthographic camera is the editor's 2D view with the yaw and pitch it was left at.
        const CameraComponent camera = cameraAt(glm::vec3(3.0f, 4.0f, 11.0f), glm::vec3(0.5f, 0.0f, 0.0f), orthographic);
        for (int i = 0; i < 200; ++i) {
            const glm::vec3 point = rng.vec3(-4.0f, 4.0f, -3.0f, 3.0f, -4.0f, 4.0f);
            glm::vec2 screen(0.0f);
            if (!ColliderEdit::ProjectPoint(viewProjOf(camera), kViewPos, kViewSize, point, screen)) continue;
            const Ray ray = rayAtScreen(camera, screen);
            const glm::vec3 toPoint = point - ray.origin;
            const float along = glm::dot(toPoint, ray.direction);
            const float missBy = glm::length(toPoint - ray.direction * along);
            CHECK_MSG(missBy < 1e-3f, std::string(orthographic ? "orthographic" : "perspective") + ": the ray through the projected point passes " +
                                          std::to_string(missBy) + " from it");
            (orthographic ? orthographicChecked : perspectiveChecked)++;
        }
    }
    CHECK_MSG(perspectiveChecked > 150 && orthographicChecked > 150, "the cases were not vacuous");

    // Up is up: a point above the view's centre lands nearer the top of the viewport (a smaller y), left is left.
    const CameraComponent camera = cameraAt(glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f), false);
    const glm::vec2 centre = screenOf(camera, glm::vec3(0.0f));
    CHECK_MSG(near3(glm::vec3(centre, 0.0f), glm::vec3(kViewPos + kViewSize * 0.5f, 0.0f), 0.01f), "the target is the viewport's middle");
    CHECK_MSG(screenOf(camera, glm::vec3(0.0f, 1.0f, 0.0f)).y < centre.y, "a point above projects above");
    CHECK_MSG(screenOf(camera, glm::vec3(1.0f, 0.0f, 0.0f)).x > centre.x, "a point to the right projects to the right");
}

void testSegmentsAreClippedAtTheNearPlane() {
    // A camera inside a large box (a trigger that contains the camera): every edge of the outline either projects to a segment
    // whose endpoints are finite and are where the part of the edge in front of the eye projects to, or is not drawn.
    entt::registry registry;
    const entt::entity box = addTransformed(registry, glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f), glm::vec3(1.0f));
    BoxColliderComponent& collider = registry.emplace<BoxColliderComponent>(box);
    collider.size = glm::vec3(30.0f, 20.0f, 40.0f);
    collider.isTrigger = true;
    TransformSystem::UpdateWorldTransforms(registry);

    const CameraComponent camera = cameraAt(glm::vec3(1.0f, 0.5f, 2.0f), glm::vec3(0.0f, 0.0f, -10.0f), false);
    const glm::mat4 viewProj = viewProjOf(camera);
    const glm::vec3 centre = camera.position;

    std::vector<ColliderEdit::Segment> outline;
    CHECK(ColliderEdit::Outline(registry, box, Kind::Box, outline));
    CHECK_EQ(static_cast<int>(outline.size()), 12);

    // The clip-space w of a point is its distance in front of the eye along the view direction.
    const auto depthOf = [&](const glm::vec3& p) { return glm::dot(p - centre, camera.front); };
    // The projection computed here, independently of ProjectPoint, for a point known to be in front.
    const auto expectedScreen = [&](const glm::vec3& p) {
        const glm::vec4 clip = viewProj * glm::vec4(p, 1.0f);
        const glm::vec2 ndc(clip.x / clip.w, clip.y / clip.w);
        return kViewPos + (ndc * 0.5f + 0.5f) * kViewSize;
    };

    // The ends are compared at a clip w of a quarter of a unit: at the default 1e-3 the world-space arithmetic done here and the clip-space
    // interpolation ProjectSegment does differ by the float error of a sum of terms of size 20, which is 0.4 percent of that w.
    constexpr float kClipAt = 0.25f;
    int drawn = 0;
    int straddling = 0;
    int dropped = 0;
    for (const ColliderEdit::Segment& edge : outline) {
        glm::vec2 outA(0.0f);
        glm::vec2 outB(0.0f);
        const bool visible = ColliderEdit::ProjectSegment(viewProj, kViewPos, kViewSize, edge.a, edge.b, outA, outB, kClipAt);
        const float depthA = depthOf(edge.a);
        const float depthB = depthOf(edge.b);
        const bool anyInFront = depthA > kClipAt || depthB > kClipAt;
        CHECK_MSG(visible == anyInFront, "a segment is drawn exactly when part of it is in front of the clip plane");
        if (!visible) {
            ++dropped;
            continue;
        }
        ++drawn;
        CHECK_MSG(std::isfinite(outA.x) && std::isfinite(outA.y) && std::isfinite(outB.x) && std::isfinite(outB.y), "finite endpoints");

        // Each end is the projection of the point of the segment at that end, or of the point where it crosses the clip plane.
        const auto keptEnd = [&](const glm::vec3& own, float ownDepth, const glm::vec3& other, float otherDepth) {
            if (ownDepth > kClipAt) return expectedScreen(own);
            const float t = (kClipAt - ownDepth) / (otherDepth - ownDepth);
            return expectedScreen(own + (other - own) * t);
        };
        const glm::vec2 wantA = keptEnd(edge.a, depthA, edge.b, depthB);
        const glm::vec2 wantB = keptEnd(edge.b, depthB, edge.a, depthA);
        const float scale = std::max({1.0f, std::fabs(wantA.x), std::fabs(wantA.y), std::fabs(wantB.x), std::fabs(wantB.y)});
        CHECK_MSG(glm::length(outA - wantA) < 1e-3f * scale && glm::length(outB - wantB) < 1e-3f * scale,
                  "the ends are where the part in front projects to, not a mirrored image");
        if (depthA <= kClipAt || depthB <= kClipAt) ++straddling;
    }
    CHECK_MSG(drawn > 0 && straddling > 0 && dropped > 0, "the box has edges in front, edges that cross the eye's plane and edges wholly behind: " +
                                                              std::to_string(drawn) + " drawn, " + std::to_string(straddling) + " straddling, " +
                                                              std::to_string(dropped) + " dropped");

    // The same edge the other way round gives the same picture (the clip is made at whichever end is behind the eye).
    for (const ColliderEdit::Segment& edge : outline) {
        glm::vec2 forwardA(0.0f);
        glm::vec2 forwardB(0.0f);
        glm::vec2 backwardA(0.0f);
        glm::vec2 backwardB(0.0f);
        const bool forward = ColliderEdit::ProjectSegment(viewProj, kViewPos, kViewSize, edge.a, edge.b, forwardA, forwardB, kClipAt);
        const bool backward = ColliderEdit::ProjectSegment(viewProj, kViewPos, kViewSize, edge.b, edge.a, backwardA, backwardB, kClipAt);
        CHECK_MSG(forward == backward, "an edge is drawn or not whichever end it is given from");
        if (forward && backward) {
            const float scale = std::max({1.0f, std::fabs(forwardA.x), std::fabs(forwardA.y), std::fabs(forwardB.x), std::fabs(forwardB.y)});
            CHECK_MSG(glm::length(forwardA - backwardB) < 1e-3f * scale && glm::length(forwardB - backwardA) < 1e-3f * scale,
                      "and its two ends are the same two points");
        }
    }

    // At the default clip every edge is still either finite or not drawn, and it is drawn exactly when part of it is in front.
    for (const ColliderEdit::Segment& edge : outline) {
        glm::vec2 outA(0.0f);
        glm::vec2 outB(0.0f);
        const bool visible = ColliderEdit::ProjectSegment(viewProj, kViewPos, kViewSize, edge.a, edge.b, outA, outB);
        CHECK_MSG(visible == (depthOf(edge.a) > ColliderEdit::kMinW || depthOf(edge.b) > ColliderEdit::kMinW), "the default clip decides the same way");
        if (visible) CHECK_MSG(std::isfinite(outA.x) && std::isfinite(outA.y) && std::isfinite(outB.x) && std::isfinite(outB.y), "and is finite");
    }

    // A segment from in front of the eye to behind it is shortened to the part in front: the far end of what is kept is the clip
    // point, not the endpoint (which would project mirrored).
    glm::vec2 a(0.0f);
    glm::vec2 b(0.0f);
    const glm::vec3 inFront = centre + camera.front * 5.0f;
    const glm::vec3 behind = centre - camera.front * 5.0f + camera.right * 2.0f;
    CHECK(ColliderEdit::ProjectSegment(viewProj, kViewPos, kViewSize, inFront, behind, a, b));
    CHECK_MSG(near3(glm::vec3(a, 0.0f), glm::vec3(screenOf(camera, inFront), 0.0f), 1e-2f), "the end that is in front is where it was");
    glm::vec2 plain(0.0f);
    CHECK_MSG(!ColliderEdit::ProjectPoint(viewProj, kViewPos, kViewSize, behind, plain), "the point behind the eye does not project");
    CHECK_MSG(std::fabs(b.x) < 1e6f && std::fabs(b.y) < 1e6f, "and the clipped end is a finite place on the screen");

    // A segment wholly behind the eye is not drawn.
    CHECK_MSG(!ColliderEdit::ProjectSegment(viewProj, kViewPos, kViewSize, centre - camera.front * 2.0f, centre - camera.front * 7.0f + camera.right,
                                            a, b),
              "a segment wholly behind returns false");

    // An orthographic view has no eye: the same point behind the camera projects (w = 1), and so does the segment.
    const CameraComponent ortho = cameraAt(glm::vec3(1.0f, 0.5f, 2.0f), glm::vec3(0.0f, 0.0f, -10.0f), true);
    glm::vec2 orthoOut(0.0f);
    CHECK_MSG(ColliderEdit::ProjectPoint(viewProjOf(ortho), kViewPos, kViewSize, behind, orthoOut) && std::isfinite(orthoOut.x),
              "orthographic: the point behind the camera projects");
    CHECK_MSG(ColliderEdit::ProjectSegment(viewProjOf(ortho), kViewPos, kViewSize, inFront, behind, a, b), "orthographic: and so does the segment");
}

void testHandlesBehindTheCameraAreDropped() {
    // A box behind the eye: every handle is behind it. The directions are not along the view, so it is the position that drops them.
    entt::registry registry;
    const entt::entity behind = addTransformed(registry, glm::vec3(0.0f, 0.0f, 6.0f));
    registry.emplace<BoxColliderComponent>(behind).size = glm::vec3(2.0f);
    // A box in front, the control: its faces seen from the side are all offered but the two that point down the view.
    const entt::entity front = addTransformed(registry, glm::vec3(0.0f, 0.0f, -6.0f));
    registry.emplace<BoxColliderComponent>(front).size = glm::vec3(2.0f);
    TransformSystem::UpdateWorldTransforms(registry);

    const CameraComponent camera = cameraAt(glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, -1.0f), false);
    CHECK_MSG(ColliderEdit::HandlesFor(registry, behind, camera, false).empty(), "a box behind the camera has no handles");
    const std::vector<ColliderEdit::Handle> ahead = ColliderEdit::HandlesFor(registry, front, camera, false);
    CHECK_MSG(ahead.size() == 4 && findHandle(ahead, ColliderEdit::Handle::Role::Face, 0, 1) != nullptr &&
                  findHandle(ahead, ColliderEdit::Handle::Role::Face, 2, 1) == nullptr,
              "the control: the box in front keeps its four side faces and drops the two along the view (" + std::to_string(ahead.size()) + ")");

    // A box the camera is inside, big enough that a face is behind the eye: that face's handle is gone and the others stay.
    const entt::entity around = addTransformed(registry, glm::vec3(0.0f, 0.0f, 0.0f));
    registry.emplace<BoxColliderComponent>(around).size = glm::vec3(8.0f, 8.0f, 8.0f);
    TransformSystem::UpdateWorldTransforms(registry);
    const CameraComponent inside = cameraAt(glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(2.0f, 0.0f, -3.0f), false);
    for (const ColliderEdit::Handle& handle : ColliderEdit::HandlesFor(registry, around, inside, false)) {
        CHECK_MSG(glm::dot(handle.position - inside.position, inside.front) > inside.nearPlane, "every handle offered is in front of the near plane");
    }
}

// ---- Which collider ----

void testEffectiveColliderFollowsTheSolversPriority() {
    entt::registry registry;
    freeSpace(registry);

    const auto make = [&](bool box, bool capsule, bool sphere, bool hull, bool field) {
        const entt::entity entity = addTransformed(registry, glm::vec3(0.0f));
        if (box) registry.emplace<BoxColliderComponent>(entity).size = glm::vec3(1.0f);
        if (capsule) registry.emplace<CapsuleColliderComponent>(entity);
        if (sphere) registry.emplace<SphereColliderComponent>(entity).radius = 3.0f;
        if (hull) registry.emplace<ConvexHullColliderComponent>(entity).sourcePath = "assets/models/monument.gltf";
        if (field) registry.emplace<HeightfieldColliderComponent>(entity);
        return entity;
    };

    CHECK(ColliderEdit::Effective(registry, make(false, false, false, false, false)) == Kind::None);
    CHECK(ColliderEdit::Effective(registry, make(true, true, true, true, true)) == Kind::Box);
    CHECK(ColliderEdit::Effective(registry, make(false, true, true, true, true)) == Kind::Capsule);
    CHECK(ColliderEdit::Effective(registry, make(false, false, true, true, true)) == Kind::Sphere);
    // A hull is skipped by a heightfield (and by the three above), a heightfield by the three above only: with both, the field.
    CHECK(ColliderEdit::Effective(registry, make(false, false, false, true, true)) == Kind::Heightfield);
    CHECK(ColliderEdit::Effective(registry, make(false, false, false, true, false)) == Kind::Hull);
    CHECK(ColliderEdit::Effective(registry, make(false, false, false, false, true)) == Kind::Heightfield);

    CHECK(ColliderEdit::Editable(Kind::Box) && ColliderEdit::Editable(Kind::Capsule) && ColliderEdit::Editable(Kind::Sphere));
    CHECK(!ColliderEdit::Editable(Kind::Hull) && !ColliderEdit::Editable(Kind::Heightfield) && !ColliderEdit::Editable(Kind::None));

    // The shadowed ones, in the solver's order: every collider the entity carries that it does not collide as.
    const entt::entity all = make(true, true, true, true, true);
    const std::vector<Kind> shadowed = ColliderEdit::Shadowed(registry, all);
    CHECK_MSG(shadowed.size() == 4 && shadowed[0] == Kind::Capsule && shadowed[1] == Kind::Sphere && shadowed[2] == Kind::Hull &&
                  shadowed[3] == Kind::Heightfield,
              "a box shadows the other four");
    CHECK(ColliderEdit::Shadowed(registry, make(false, false, false, true, true)).size() == 1);   // the hull, under the field
    CHECK(ColliderEdit::Shadowed(registry, make(true, false, false, false, false)).empty());
    CHECK_MSG(ColliderEdit::Shadowed(registry, make(false, true, false, false, false)).empty() && ColliderEdit::Shadowed(registry, make(false, false, true, false, false)).empty(),
              "an entity with one collider has nothing shadowed, whatever the collider is");
    CHECK_MSG(ColliderEdit::Shadowed(registry, make(false, true, true, false, false)) == std::vector<Kind>{Kind::Sphere}, "a sphere under a capsule is shadowed");
    CHECK(ColliderEdit::Shadowed(registry, make(false, false, false, false, false)).empty());

    // A hull or a field alone: a kind for the outline, no handles, and no world description.
    const CameraComponent camera = cameraAt(glm::vec3(0.0f, 1.0f, 8.0f), glm::vec3(0.0f), false);
    TransformSystem::UpdateWorldTransforms(registry);
    const entt::entity hull = make(false, false, false, true, false);
    const entt::entity field = make(false, false, false, false, true);
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK(ColliderEdit::HandlesFor(registry, hull, camera, false).empty() && ColliderEdit::HandlesFor(registry, field, camera, false).empty());
    ColliderGeometry::World unused;
    CHECK(!ColliderGeometry::DescribeEffective(registry, hull, unused) && !ColliderGeometry::DescribeEffective(registry, field, unused));

    // The solver agrees with the order: a box 1 across with a sphere of 3 beside it collides as the box. A probe 1.2 from the centre
    // touches nothing (it is outside the box and inside the sphere that is not collided), and one 0.3 from the centre touches. A world
    // of its own, so that the other entities above do not overlap it.
    entt::registry alone;
    freeSpace(alone);
    const entt::entity both = addTransformed(alone, glm::vec3(0.0f));
    alone.emplace<BoxColliderComponent>(both).size = glm::vec3(1.0f);
    alone.emplace<SphereColliderComponent>(both).radius = 3.0f;
    TransformSystem::UpdateWorldTransforms(alone);
    CHECK_MSG(probeContacts(alone, both, glm::vec3(1.2f, 0.0f, 0.0f)) == 0, "the solver collides it as the box: a probe at 1.2 touches nothing");
    CHECK_MSG(probeContacts(alone, both, glm::vec3(0.3f, 0.0f, 0.0f)) >= 1, "and one inside the box touches it");
    const entt::entity pill = addTransformed(alone, glm::vec3(10.0f, 0.0f, 0.0f));
    alone.emplace<CapsuleColliderComponent>(pill).radius = 0.25f;
    alone.emplace<SphereColliderComponent>(pill).radius = 3.0f;
    TransformSystem::UpdateWorldTransforms(alone);
    CHECK_MSG(probeContacts(alone, pill, glm::vec3(11.5f, 0.0f, 0.0f)) == 0 && probeContacts(alone, pill, glm::vec3(10.2f, 0.0f, 0.0f)) >= 1,
              "a capsule beats a sphere in the solver, as it does here");
}

void testTheWorldDescriptionIsTheSolversPlacement() {
    // A parented, rotated, non-uniformly scaled entity with an offset centre: the description is what PlaceBox, PlaceSphere and
    // PlaceCapsule (the debug view's own, moved to ColliderGeometry) give, in the terms the editing arithmetic needs.
    entt::registry registry;
    const entt::entity parent = addTransformed(registry, glm::vec3(1.0f, 2.0f, 3.0f), glm::vec3(0.2f, 0.5f, -0.3f), glm::vec3(1.5f));
    const entt::entity entity = addTransformed(registry, glm::vec3(0.3f, 0.4f, -0.2f), glm::vec3(0.1f, 0.4f, -0.3f),
                                               glm::vec3(1.0f, 2.0f, 0.5f), parent);
    BoxColliderComponent& box = registry.emplace<BoxColliderComponent>(entity);
    box.size = glm::vec3(1.0f, 1.5f, 2.0f);
    box.center = glm::vec3(0.2f, -0.1f, 0.3f);
    box.isTrigger = true;
    TransformSystem::UpdateWorldTransforms(registry);
    const glm::mat4& world = registry.get<WorldTransformComponent>(entity).matrix;

    const ColliderGeometry::World shape = describe(registry, entity);
    const ColliderGeometry::BoxPlacement placed = ColliderGeometry::PlaceBox(world, box);
    CHECK(shape.kind == Kind::Box && shape.isTrigger);
    CHECK_MSG(near3(shape.centre, placed.centre, 1e-5f), "the centre carries the offset through the whole matrix");
    for (int axis = 0; axis < 3; ++axis) {
        CHECK_NEAR(glm::length(shape.axes[axis]), 1.0f);
        CHECK_NEAR(shape.scale[axis], glm::length(glm::vec3(world[axis])));
        CHECK_MSG(near3(shape.axes[axis] * shape.halfExtent[axis], placed.halfAxes[axis], 1e-5f), "axis " + std::to_string(axis) + " x its half extent is the column x half the size");
    }

    // Each kind the entity carries has a description of its own, the shadowed ones included.
    registry.emplace<SphereColliderComponent>(entity).radius = 0.5f;
    registry.emplace<CapsuleColliderComponent>(entity);
    ColliderGeometry::World other;
    CHECK(ColliderGeometry::Describe(registry, entity, Kind::Sphere, other) && other.kind == Kind::Sphere);
    CHECK_NEAR(other.radius, 0.5f * std::max({shape.scale.x, shape.scale.y, shape.scale.z}));
    CHECK_MSG(ColliderGeometry::Describe(registry, entity, Kind::Capsule, other) && other.kind == Kind::Capsule, "and the capsule");
    CHECK_NEAR(other.radius, 0.5f * std::max(shape.scale.x, shape.scale.z));
    CHECK(!ColliderGeometry::Describe(registry, entity, Kind::Hull, other));
    CHECK(!ColliderGeometry::Describe(registry, entity, Kind::None, other));
    // A sphere is the same extent on every axis; a capsule's is (radius, half height, radius).
    ColliderGeometry::World ball;
    CHECK(ColliderGeometry::Describe(registry, entity, Kind::Sphere, ball));
    CHECK_MSG(ball.halfExtent == glm::vec3(ball.radius), "a sphere's half extent is its radius on every axis");
    ColliderGeometry::World pill;
    CHECK(ColliderGeometry::Describe(registry, entity, Kind::Capsule, pill));
    CHECK_MSG(pill.halfExtent == glm::vec3(pill.radius, pill.halfHeight, pill.radius), "a capsule's is (radius, half height, radius)");
    CHECK_NEAR(pill.halfHeight, std::max(2.0f * 0.5f * shape.scale.y, pill.radius));
    // A kind the entity does not carry has no description: not a read through a null component.
    const entt::entity onlyASphere = addTransformed(registry, glm::vec3(0.0f));
    registry.emplace<SphereColliderComponent>(onlyASphere);
    TransformSystem::UpdateWorldTransforms(registry);
    ColliderGeometry::World absent;
    CHECK_MSG(!ColliderGeometry::Describe(registry, onlyASphere, Kind::Box, absent) && !ColliderGeometry::Describe(registry, onlyASphere, Kind::Capsule, absent),
              "an entity with only a sphere has no box and no capsule description");
    const entt::entity onlyABox = addTransformed(registry, glm::vec3(0.0f));
    registry.emplace<BoxColliderComponent>(onlyABox);
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK_MSG(!ColliderGeometry::Describe(registry, onlyABox, Kind::Sphere, absent), "nor an entity with only a box a sphere");

    // A zero-length column has the identity axis, as the solver has it, and a scale of zero.
    registry.get<TransformComponent>(entity).scale = glm::vec3(1.0f, 0.0f, 1.0f);
    TransformSystem::UpdateWorldTransforms(registry);
    const ColliderGeometry::World flat = describe(registry, entity);
    CHECK_MSG(near3(flat.axes[1], glm::vec3(0.0f, 1.0f, 0.0f), 1e-6f), "a flattened axis has the identity direction, as the solver gives it");
    CHECK_NEAR(flat.halfExtent.y, 0.0f);

    // No world transform, no description.
    const entt::entity bare = registry.create();
    registry.emplace<BoxColliderComponent>(bare);
    ColliderGeometry::World none;
    CHECK(!ColliderGeometry::DescribeEffective(registry, bare, none));
}

// ---- Dragging ----

void testFaceDragMovesOneFaceAndKeepsTheOppositeFixed() {
    for (const bool orthographic : {false, true}) {
        const std::string view = orthographic ? "orthographic: " : "perspective: ";
        entt::registry registry;
        const entt::entity parent = addTransformed(registry, glm::vec3(1.0f, 2.0f, -1.0f), glm::vec3(0.0f), glm::vec3(1.5f));
        const entt::entity box = addTransformed(registry, glm::vec3(0.4f, -0.3f, 0.2f), glm::vec3(0.0f, 0.0f, glm::radians(30.0f)),
                                                glm::vec3(2.0f, 1.0f, 1.0f), parent);
        BoxColliderComponent& collider = registry.emplace<BoxColliderComponent>(box);
        collider.size = glm::vec3(1.0f, 1.4f, 0.8f);
        collider.center = glm::vec3(0.15f, -0.1f, 0.2f);
        TransformSystem::UpdateWorldTransforms(registry);

        const CameraComponent camera = cameraAt(glm::vec3(1.5f, 2.2f, 14.0f), glm::vec3(1.5f, 2.2f, 0.0f), orthographic);
        const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, box, camera, false);
        const ColliderEdit::Handle* plus = findHandle(handles, ColliderEdit::Handle::Role::Face, 0, 1);
        CHECK_MSG(plus != nullptr && findHandle(handles, ColliderEdit::Handle::Role::Face, 0, -1) != nullptr, view + "the X faces have handles");
        if (plus == nullptr) continue;

        const ColliderGeometry::World before = describe(registry, box);
        const glm::vec3 plusBefore = facePoint(before, 0, 1);
        const glm::vec3 minusBefore = facePoint(before, 0, -1);
        CHECK_MSG(near3(plus->position, plusBefore, 1e-4f), view + "the handle is on the +X face, in the world");

        const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, box, *plus, rayThrough(camera, plus->position));
        CHECK_MSG(state.valid, view + "the drag begins");
        const glm::vec3 target = plus->position + plus->direction * 0.5f;
        CHECK_MSG(ColliderEdit::ApplyDrag(registry, box, state, rayThrough(camera, target)), view + "the drag writes");

        const ColliderGeometry::World after = describe(registry, box);
        const glm::vec3 plusAfter = facePoint(after, 0, 1);
        const glm::vec3 minusAfter = facePoint(after, 0, -1);
        CHECK_MSG(std::fabs(glm::length(plusAfter - plusBefore) - 0.5f) < 1e-4f && glm::dot(plusAfter - plusBefore, plus->direction) > 0.4999f,
                  view + "the +X face moved by 0.5 outward (" + std::to_string(glm::length(plusAfter - plusBefore)) + ")");
        CHECK_MSG(glm::length(minusAfter - minusBefore) < 1e-4f,
                  view + "and the -X face did not (" + std::to_string(glm::length(minusAfter - minusBefore)) + ")");

        // Nothing else moved: the other sizes and centres are the same, the entity's transform is untouched.
        CHECK_MSG(sameBits(collider.size.y, 1.4f) && sameBits(collider.size.z, 0.8f) && sameBits(collider.center.y, -0.1f) &&
                      sameBits(collider.center.z, 0.2f),
                  view + "the other two axes are bit for bit what they were");
        // The numbers are the card's: size += delta / axisScale, centre += delta / (2 axisScale), axisScale the column length.
        const float axisScale = before.scale.x;
        CHECK_NEAR(collider.size.x, 1.0f + 0.5f / axisScale);
        CHECK_NEAR(collider.center.x, 0.15f + 0.25f / axisScale);

        // The -X face the other way, and inward past the opposite face: a clamp, with the opposite face still where it was.
        const ColliderEdit::Handle* minus = findHandle(handles, ColliderEdit::Handle::Role::Face, 0, -1);
        const ColliderEdit::DragState inward = ColliderEdit::BeginDrag(registry, box, *minus, rayThrough(camera, minus->position));
        const ColliderGeometry::World start = describe(registry, box);
        const glm::vec3 plusStart = facePoint(start, 0, 1);
        CHECK(ColliderEdit::ApplyDrag(registry, box, inward, rayThrough(camera, minus->position - minus->direction * 50.0f)));
        const ColliderGeometry::World clamped = describe(registry, box);
        CHECK_NEAR(collider.size.x, ColliderEdit::kMinSize);
        CHECK_MSG(glm::length(facePoint(clamped, 0, 1) - plusStart) < 1e-4f, view + "a drag past the other face clamps at 0.01 and the other face stays");
    }
}

void testDragIsIgnoredWhenTheAxisPointsAlongTheView() {
    // The editor's 2D view, axis aligned: the Z faces point down the view and have no handle; the four corners of the section the
    // view shows do.
    entt::registry registry;
    const entt::entity box = addTransformed(registry, glm::vec3(0.0f));
    registry.emplace<BoxColliderComponent>(box).size = glm::vec3(3.0f, 2.0f, 1.0f);
    TransformSystem::UpdateWorldTransforms(registry);

    const CameraComponent flat = cameraAt(glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f), true);
    const std::vector<ColliderEdit::Handle> twoD = ColliderEdit::HandlesFor(registry, box, flat, true);
    int faces = 0;
    int corners = 0;
    int zFaces = 0;
    for (const ColliderEdit::Handle& handle : twoD) {
        if (handle.role == ColliderEdit::Handle::Role::Face) {
            ++faces;
            if (handle.axis == 2) ++zFaces;
        }
        if (handle.role == ColliderEdit::Handle::Role::Corner) ++corners;
    }
    CHECK_MSG(zFaces == 0, "an axis-aligned 2D view drops the Z handles");
    CHECK_MSG(faces == 4 && corners == 4, "and keeps four faces and the four corners (" + std::to_string(faces) + " faces, " + std::to_string(corners) + " corners)");
    CHECK_MSG(ColliderEdit::HandlesFor(registry, box, flat, false).size() == 4, "without the 2D flag an orthographic camera shows the four faces and no corners");

    // A tilted view of the same box has no axis along it: no corners (the section it shows is not a face of the box).
    const CameraComponent tilted = cameraAt(glm::vec3(6.0f, 5.0f, 8.0f), glm::vec3(0.0f), true);
    for (const ColliderEdit::Handle& handle : ColliderEdit::HandlesFor(registry, box, tilted, true)) {
        CHECK_MSG(handle.role != ColliderEdit::Handle::Role::Corner, "a tilted 2D view offers no corner");
    }

    // A drag whose mouse ray is parallel to the handle's axis changes nothing and makes no NaN.
    const CameraComponent camera = cameraAt(glm::vec3(5.0f, 1.0f, 9.0f), glm::vec3(0.0f), false);
    const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, box, camera, false);
    const ColliderEdit::Handle* zFace = findHandle(handles, ColliderEdit::Handle::Role::Face, 2, 1);
    CHECK_MSG(zFace != nullptr, "the +Z face is offered from an angle");
    if (zFace == nullptr) return;
    const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, box, *zFace, rayThrough(camera, zFace->position));
    CHECK(state.valid);
    const BoxColliderComponent before = registry.get<BoxColliderComponent>(box);

    const Ray parallel{zFace->position + glm::vec3(0.3f, 0.2f, 0.0f) + zFace->direction * 4.0f, zFace->direction};
    CHECK_MSG(!ColliderEdit::ApplyDrag(registry, box, state, parallel), "a ray parallel to the axis writes nothing");
    const Ray nearlyParallel{parallel.origin, glm::normalize(zFace->direction + glm::vec3(0.004f, 0.0f, 0.0f))};
    CHECK_MSG(!ColliderEdit::ApplyDrag(registry, box, state, nearlyParallel), "and neither does one a quarter of a degree off it");
    const BoxColliderComponent& after = registry.get<BoxColliderComponent>(box);
    CHECK_MSG(std::memcmp(&before, &after, sizeof(before)) == 0, "the component is bit for bit what it was");
    CHECK_MSG(isFinite(after.size) && isFinite(after.center), "and finite");

    const ColliderEdit::DragState refused = ColliderEdit::BeginDrag(registry, box, *zFace, parallel);
    CHECK_MSG(!refused.valid, "a drag cannot begin on a parallel ray");
    CHECK_MSG(!ColliderEdit::ApplyDrag(registry, box, refused, rayThrough(camera, zFace->position)), "and an invalid state writes nothing");
}

void testCornerDragMovesTwoFacesAndKeepsTheOppositeCornerFixed() {
    entt::registry registry;
    const entt::entity box = addTransformed(registry, glm::vec3(1.0f, -1.0f, 0.0f), glm::vec3(0.0f), glm::vec3(2.0f, 0.5f, 1.0f));
    BoxColliderComponent& collider = registry.emplace<BoxColliderComponent>(box);
    collider.size = glm::vec3(2.0f, 3.0f, 1.0f);
    collider.center = glm::vec3(0.25f, 0.0f, 0.5f);
    TransformSystem::UpdateWorldTransforms(registry);

    const CameraComponent camera = cameraAt(glm::vec3(1.0f, -1.0f, 12.0f), glm::vec3(1.0f, -1.0f, 0.0f), true);
    const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, box, camera, true);
    const ColliderEdit::Handle* corner = nullptr;
    for (const ColliderEdit::Handle& handle : handles) {
        if (handle.role == ColliderEdit::Handle::Role::Corner && handle.sign == 1 && handle.signB == 1) corner = &handle;
    }
    CHECK_MSG(corner != nullptr, "the (+X, +Y) corner has a handle");
    if (corner == nullptr) return;

    const ColliderGeometry::World before = describe(registry, box);
    const glm::vec3 oppositeBefore = before.centre - before.axes[corner->axis] * before.halfExtent[corner->axis] -
                                     before.axes[corner->axisB] * before.halfExtent[corner->axisB];
    const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, box, *corner, rayThrough(camera, corner->position));
    CHECK(state.valid);
    const glm::vec3 move = before.axes[corner->axis] * 0.6f - before.axes[corner->axisB] * 0.3f;   // right 0.6, down 0.3
    CHECK(ColliderEdit::ApplyDrag(registry, box, state, rayThrough(camera, corner->position + move)));

    const ColliderGeometry::World after = describe(registry, box);
    const glm::vec3 oppositeAfter = after.centre - after.axes[corner->axis] * after.halfExtent[corner->axis] -
                                    after.axes[corner->axisB] * after.halfExtent[corner->axisB];
    const glm::vec3 cornerAfter = after.centre + after.axes[corner->axis] * after.halfExtent[corner->axis] +
                                  after.axes[corner->axisB] * after.halfExtent[corner->axisB];
    CHECK_MSG(glm::length(oppositeAfter - oppositeBefore) < 1e-4f, "the opposite corner did not move");
    CHECK_MSG(near3(cornerAfter, corner->position + move, 1e-4f), "and the corner is where the mouse took it");
    CHECK_MSG(sameBits(collider.size.z, 1.0f) && sameBits(collider.center.z, 0.5f), "the depth is untouched");
}

void testSphereRadiusDragUsesTheSolversScaleRule() {
    // Scale (2, 1, 1): the solver's radius is the component's times the LARGEST column, 2, so a handle taken to world distance d from
    // the centre is the radius d / 2; the Y-largest case is the same rule with another column.
    for (const glm::vec3 scale : {glm::vec3(2.0f, 1.0f, 1.0f), glm::vec3(1.0f, 3.0f, 2.0f)}) {
        entt::registry registry;
        const entt::entity sphere = addTransformed(registry, glm::vec3(0.5f, 0.2f, -0.3f), glm::vec3(0.3f, 0.5f, 0.2f), scale);
        SphereColliderComponent& collider = registry.emplace<SphereColliderComponent>(sphere);
        collider.radius = 0.5f;
        collider.center = glm::vec3(0.1f, 0.0f, 0.0f);
        TransformSystem::UpdateWorldTransforms(registry);
        const float largest = std::max({scale.x, scale.y, scale.z});

        for (const bool orthographic : {false, true}) {
            collider.radius = 0.5f;
            const CameraComponent camera = cameraAt(glm::vec3(2.0f, 1.0f, 12.0f), glm::vec3(0.5f, 0.2f, -0.3f), orthographic);
            const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, sphere, camera, orthographic);
            CHECK_MSG(handles.size() == 1 && handles[0].role == ColliderEdit::Handle::Role::Radius, "a sphere has one radius handle");
            if (handles.empty()) continue;
            const ColliderGeometry::World before = describe(registry, sphere);
            CHECK_NEAR(before.radius, 0.5f * largest);
            CHECK_MSG(near3(handles[0].position, before.centre + handles[0].direction * before.radius, 1e-4f), "the handle is on the sphere");
            CHECK_MSG(std::fabs(glm::dot(handles[0].direction, camera.front)) < 1e-4f, "on the side the camera sees");

            const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, sphere, handles[0], rayThrough(camera, handles[0].position));
            CHECK(state.valid);
            const float wantWorld = 2.0f * largest;   // twice what it was, in the world
            const glm::vec3 target = before.centre + handles[0].direction * wantWorld;
            CHECK(ColliderEdit::ApplyDrag(registry, sphere, state, rayThrough(camera, target)));
            CHECK_MSG(std::fabs(collider.radius - wantWorld / largest) < 1e-4f,
                      "radius = distance / the largest scale: " + std::to_string(collider.radius) + " for distance " + std::to_string(wantWorld));
            CHECK_NEAR(describe(registry, sphere).radius, wantWorld);

            // Taken to the centre, the minimum.
            CHECK(ColliderEdit::ApplyDrag(registry, sphere, state, rayThrough(camera, before.centre)));
            CHECK_NEAR(collider.radius, ColliderEdit::kMinSize);
            CHECK_MSG(sameBits(collider.center.x, 0.1f), "the centre did not move");
        }
    }
}

void testARadiusDragStartsWhereTheHandleWasGrabbedNotWhereTheHandleIs() {
    // The pointer may be anywhere in the handle's square when it presses (the hit radius is a few pixels), so the radius must not jump to the
    // pointer's distance: it moves by what the pointer moves from where it grabbed. Pressed 0.2 outside a sphere's handle and not moved, the radius is unchanged;
    // moved on by 0.5, it is 0.5 bigger. The same for a capsule's radius and its end.
    entt::registry registry;
    const entt::entity ball = addTransformed(registry, glm::vec3(0.0f));
    SphereColliderComponent& sphere = registry.emplace<SphereColliderComponent>(ball);
    sphere.radius = 1.0f;
    const entt::entity pill = addTransformed(registry, glm::vec3(5.0f, 0.0f, 0.0f));
    CapsuleColliderComponent& capsule = registry.emplace<CapsuleColliderComponent>(pill);
    capsule.radius = 0.5f;
    capsule.height = 3.0f;
    TransformSystem::UpdateWorldTransforms(registry);
    const CameraComponent camera = cameraAt(glm::vec3(2.0f, 1.0f, 14.0f), glm::vec3(2.0f, 0.0f, 0.0f), false);

    {
        const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, ball, camera, false);
        const ColliderEdit::Handle* handle = findRadius(handles);
        CHECK(handle != nullptr);
        if (handle == nullptr) return;
        const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, ball, *handle, rayThrough(camera, handle->position + handle->direction * 0.2f));
        CHECK(ColliderEdit::ApplyDrag(registry, ball, state, rayThrough(camera, handle->position + handle->direction * 0.2f)));
        CHECK_MSG(std::fabs(sphere.radius - 1.0f) < 1e-4f, "a press 0.2 off the handle and no movement leaves the radius (" + std::to_string(sphere.radius) + ")");
        CHECK(ColliderEdit::ApplyDrag(registry, ball, state, rayThrough(camera, handle->position + handle->direction * 0.7f)));
        CHECK_MSG(std::fabs(sphere.radius - 1.5f) < 1e-4f, "and moved on by 0.5 it is 0.5 bigger (" + std::to_string(sphere.radius) + ")");
    }
    {
        const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, pill, camera, false);
        const ColliderEdit::Handle* handle = findRadius(handles);
        CHECK(handle != nullptr);
        if (handle == nullptr) return;
        const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, pill, *handle, rayThrough(camera, handle->position + handle->direction * 0.2f));
        CHECK(ColliderEdit::ApplyDrag(registry, pill, state, rayThrough(camera, handle->position + handle->direction * 0.2f)));
        CHECK_MSG(std::fabs(capsule.radius - 0.5f) < 1e-4f, "a capsule's radius too (" + std::to_string(capsule.radius) + ")");
        CHECK(ColliderEdit::ApplyDrag(registry, pill, state, rayThrough(camera, handle->position + handle->direction * 0.7f)));
        CHECK_MSG(std::fabs(capsule.radius - 1.0f) < 1e-4f, "moved on by 0.5 it is 0.5 bigger (" + std::to_string(capsule.radius) + ")");
    }
}

void testACapsuleRadiusIsMeasuredAcrossTheViewNotAlongTheAxis() {
    // Seen from a tilted angle, the picture of a capsule's axis runs across the screen at the handle; a pointer that follows it must not widen the
    // capsule (it would, if the radius were the distance of the pointer's point from the 3D axis). Orthographic, so that a pointer's point and its
    // projection onto the plane facing the camera have the same coordinate across the view.
    entt::registry registry;
    const entt::entity entity = addTransformed(registry, glm::vec3(0.0f), glm::vec3(0.5f, 0.0f, 0.7f), glm::vec3(1.0f));
    CapsuleColliderComponent& capsule = registry.emplace<CapsuleColliderComponent>(entity);
    capsule.radius = 0.4f;
    capsule.height = 3.0f;
    TransformSystem::UpdateWorldTransforms(registry);
    const CameraComponent camera = cameraAt(glm::vec3(0.0f, 3.0f, 12.0f), glm::vec3(0.0f), true);
    const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, entity, camera, false);
    const ColliderEdit::Handle* radius = findRadius(handles);
    CHECK(radius != nullptr);
    if (radius == nullptr) return;
    const ColliderGeometry::World shape = describe(registry, entity);
    CHECK_MSG(std::fabs(glm::dot(shape.axes[1], camera.front)) > 0.2f, "the view is tilted toward the axis, or the case would prove nothing");

    const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, entity, *radius, rayThrough(camera, radius->position));
    CHECK(state.valid);
    // 0.3 across, and 0.8 along the picture of the axis (the axis's component in the plane facing the camera).
    const glm::vec3 inPlane = shape.axes[1] - camera.front * glm::dot(shape.axes[1], camera.front);
    CHECK(ColliderEdit::ApplyDrag(registry, entity, state, rayThrough(camera, radius->position + radius->direction * 0.3f + glm::normalize(inPlane) * 0.8f)));
    CHECK_MSG(std::fabs(capsule.radius - 0.7f) < 1e-4f, "moved 0.3 across and 0.8 along the axis's picture, the radius is 0.3 bigger: " + std::to_string(capsule.radius));
}

void testAFlatEntityHasNoHandleOnItsFlatAxis() {
    // Scaled to nothing along Y, a box has no length along its Y axis in the world: a handle there could not be dragged (a division by the axis
    // scale), so none is offered, and a drag that is asked for on that axis does not begin.
    entt::registry registry;
    const entt::entity flat = addTransformed(registry, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(2.0f, 0.0f, 2.0f));
    registry.emplace<BoxColliderComponent>(flat).size = glm::vec3(1.0f);
    TransformSystem::UpdateWorldTransforms(registry);
    const CameraComponent camera = cameraAt(glm::vec3(5.0f, 3.0f, 9.0f), glm::vec3(0.0f), false);
    const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, flat, camera, false);
    int onY = 0;
    int onX = 0;
    for (const ColliderEdit::Handle& handle : handles) {
        if (handle.role == ColliderEdit::Handle::Role::Face && handle.axis == 1) ++onY;
        if (handle.role == ColliderEdit::Handle::Role::Face && handle.axis == 0) ++onX;
    }
    CHECK_MSG(onY == 0 && onX == 2, "no handle on the flat axis, the two on X are there (" + std::to_string(onY) + " and " + std::to_string(onX) + ")");

    ColliderEdit::Handle ask;
    ask.role = ColliderEdit::Handle::Role::Face;
    ask.axis = 1;
    ask.sign = 1;
    ask.position = glm::vec3(0.0f);
    ask.direction = glm::vec3(0.0f, 1.0f, 0.0f);
    CHECK_MSG(!ColliderEdit::BeginDrag(registry, flat, ask, rayThrough(camera, glm::vec3(0.0f))).valid, "a drag on the flat axis does not begin");
    ColliderEdit::Handle outOfRange = ask;
    outOfRange.axis = 3;
    CHECK_MSG(!ColliderEdit::BeginDrag(registry, flat, outOfRange, rayThrough(camera, glm::vec3(0.0f))).valid, "and an axis that is not one is refused, not indexed");
    outOfRange.axis = -1;
    CHECK_MSG(!ColliderEdit::BeginDrag(registry, flat, outOfRange, rayThrough(camera, glm::vec3(0.0f))).valid, "nor a negative one");
}

void testCapsuleHeightIsTotalAndTheOtherCapStaysPut() {
    // Both ways round: the larger lateral scale is X in one and Z in the other.
    for (const glm::vec3 scale : {glm::vec3(1.5f, 2.0f, 1.0f), glm::vec3(1.0f, 2.0f, 1.5f)}) {
        entt::registry registry;
        const entt::entity capsule = addTransformed(registry, glm::vec3(-1.0f, 0.5f, 0.0f), glm::vec3(0.3f, 0.1f, 0.6f), scale);
        CapsuleColliderComponent& collider = registry.emplace<CapsuleColliderComponent>(capsule);
        collider.radius = 0.4f;
        collider.height = 2.0f;
        collider.center = glm::vec3(0.1f, 0.2f, 0.0f);
        TransformSystem::UpdateWorldTransforms(registry);

        const CameraComponent camera = cameraAt(glm::vec3(2.0f, 0.0f, 12.0f), glm::vec3(-1.0f, 0.5f, 0.0f), false);
        const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, capsule, camera, false);
        const ColliderEdit::Handle* top = findHandle(handles, ColliderEdit::Handle::Role::CapEnd, 1, 1);
        const ColliderEdit::Handle* bottom = findHandle(handles, ColliderEdit::Handle::Role::CapEnd, 1, -1);
        const ColliderEdit::Handle* radius = findRadius(handles);
        CHECK_MSG(top != nullptr && bottom != nullptr && radius != nullptr && handles.size() == 3, "a capsule has a radius handle and two ends");
        if (top == nullptr || bottom == nullptr || radius == nullptr) continue;

        const ColliderGeometry::World before = describe(registry, capsule);
        const float lengthY = before.scale.y;
        const float lateral = std::max(before.scale.x, before.scale.z);
        CHECK_NEAR(before.radius, 0.4f * lateral);
        CHECK_MSG(near3(top->position, before.centre + before.axes[1] * before.halfHeight, 1e-4f), "the top handle is the top of the cap");
        CHECK_MSG(near3(radius->position, before.centre + radius->direction * before.radius, 1e-4f) && std::fabs(glm::dot(radius->direction, before.axes[1])) < 1e-4f &&
                      std::fabs(glm::dot(radius->direction, camera.front)) < 1e-4f,
                  "the radius handle is on the capsule's side, across both its axis and the view");
        const glm::vec3 bottomBefore = before.centre - before.axes[1] * before.halfHeight;

        // The top, by d = 0.3 along the axis.
        const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, capsule, *top, rayThrough(camera, top->position));
        CHECK(state.valid);
        CHECK(ColliderEdit::ApplyDrag(registry, capsule, state, rayThrough(camera, top->position + top->direction * 0.3f)));
        CHECK_MSG(std::fabs(collider.height - (2.0f + 0.3f / lengthY)) < 1e-4f,
                  "the TOTAL height changes by d / scaleY: " + std::to_string(collider.height));
        CHECK_MSG(std::fabs(collider.center.y - (0.2f + 0.3f / (2.0f * lengthY))) < 1e-4f, "and the centre by d / (2 scaleY)");
        CHECK_MSG(sameBits(collider.center.x, 0.1f) && sameBits(collider.center.z, 0.0f) && sameBits(collider.radius, 0.4f), "nothing else moved");
        const ColliderGeometry::World after = describe(registry, capsule);
        CHECK_MSG(glm::length((after.centre - after.axes[1] * after.halfHeight) - bottomBefore) < 1e-4f, "the bottom cap did not move");
        CHECK_MSG(near3(after.centre + after.axes[1] * after.halfHeight, top->position + top->direction * 0.3f, 1e-4f), "the top is where the mouse took it");

        // The bottom, by 0.5 out, from the original shape.
        collider.height = 2.0f;
        collider.center = glm::vec3(0.1f, 0.2f, 0.0f);
        const glm::vec3 topBefore = before.centre + before.axes[1] * before.halfHeight;
        const ColliderEdit::DragState lower = ColliderEdit::BeginDrag(registry, capsule, *bottom, rayThrough(camera, bottom->position));
        CHECK(ColliderEdit::ApplyDrag(registry, capsule, lower, rayThrough(camera, bottom->position + bottom->direction * 0.5f)));
        const ColliderGeometry::World lowered = describe(registry, capsule);
        CHECK_MSG(glm::length((lowered.centre + lowered.axes[1] * lowered.halfHeight) - topBefore) < 1e-4f, "dragging the bottom leaves the top where it was");
        CHECK_MSG(std::fabs(collider.height - (2.0f + 0.5f / lengthY)) < 1e-4f, "and grows the total height by d / scaleY");

        // The radius, by 0.3 more world units: radius += 0.3 / the larger lateral scale.
        collider.height = 2.0f;
        collider.center = glm::vec3(0.1f, 0.2f, 0.0f);
        const ColliderEdit::DragState wide = ColliderEdit::BeginDrag(registry, capsule, *radius, rayThrough(camera, radius->position));
        CHECK(wide.valid);
        CHECK(ColliderEdit::ApplyDrag(registry, capsule, wide, rayThrough(camera, radius->position + radius->direction * 0.3f)));
        CHECK_MSG(std::fabs(collider.radius - (0.4f + 0.3f / lateral)) < 1e-4f,
                  "the radius respects the larger lateral scale: " + std::to_string(collider.radius));
        CHECK_MSG(sameBits(collider.height, 2.0f), "and the height is left alone");

        // The top taken to far below the bottom: the capsule stops at the ball it becomes (the solver never sees a height below the two caps,
        // so a stored height below that is a number that moves nothing), and the bottom cap stays where it was IN THE WORLD - asked of the
        // described shape, not of the arithmetic that was meant to put it there.
        collider.height = 2.0f;
        collider.center = glm::vec3(0.1f, 0.2f, 0.0f);
        const ColliderEdit::DragState crush = ColliderEdit::BeginDrag(registry, capsule, *top, rayThrough(camera, top->position));
        CHECK(ColliderEdit::ApplyDrag(registry, capsule, crush, rayThrough(camera, top->position - top->direction * 9.0f)));
        const ColliderGeometry::World crushed = describe(registry, capsule);
        CHECK_MSG(std::fabs(collider.height - 2.0f * crushed.radius / lengthY) < 1e-4f,
                  "dragged past the other end, the height stops where the capsule becomes a ball: " + std::to_string(collider.height));
        CHECK_MSG(crushed.halfSegment < 1e-4f, "and what is left is the ball");
        const float bottomMoved = glm::length((crushed.centre - crushed.axes[1] * crushed.halfHeight) - bottomBefore);
        CHECK_MSG(bottomMoved < 1e-4f, "and the bottom cap has not moved in the world: " + std::to_string(bottomMoved));
    }

    // A capsule shorter than twice its radius is a sphere: its ends sit on the radius, and a drag from there takes the TOTAL height
    // from what the solver sees (never below the caps), so the handle follows the mouse.
    entt::registry registry;
    const entt::entity ball = addTransformed(registry, glm::vec3(0.0f));
    CapsuleColliderComponent& stub = registry.emplace<CapsuleColliderComponent>(ball);
    stub.radius = 0.5f;
    stub.height = 0.2f;
    TransformSystem::UpdateWorldTransforms(registry);
    const CameraComponent camera = cameraAt(glm::vec3(3.0f, 0.0f, 10.0f), glm::vec3(0.0f), false);
    const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, ball, camera, false);
    const ColliderEdit::Handle* top = findHandle(handles, ColliderEdit::Handle::Role::CapEnd, 1, 1);
    CHECK(top != nullptr);
    if (top == nullptr) return;
    CHECK_MSG(near3(top->position, glm::vec3(0.0f, 0.5f, 0.0f), 1e-4f), "the top of a capsule that is a ball is its radius up");
    const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, ball, *top, rayThrough(camera, top->position));
    CHECK(ColliderEdit::ApplyDrag(registry, ball, state, rayThrough(camera, top->position + top->direction * 0.5f)));
    CHECK_MSG(near3(describe(registry, ball).centre + describe(registry, ball).axes[1] * describe(registry, ball).halfHeight,
                    glm::vec3(0.0f, 1.0f, 0.0f), 1e-4f),
              "dragged 0.5 up, the top is 1 up");
    CHECK_MSG(near3(describe(registry, ball).centre - describe(registry, ball).axes[1] * describe(registry, ball).halfHeight,
                    glm::vec3(0.0f, -0.5f, 0.0f), 1e-4f),
              "and the bottom has not moved");
}

void testACapEndDraggedInwardPastTheBallStopsAtTheBallAndTheOtherCapStays() {
    // Radius 0.5 and height 3 at unit scale: the caps are at y = -1.5 and +1.5, and the capsule is a ball (the solver never sees a height under
    // two radii) once they are 1 apart, with the grabbed end at 2 in from where it began. The fixed cap stays where it is IN THE WORLD the whole way,
    // the grabbed end follows the pointer to the ball and stops there, and the stored height is never under the ball's: a stored height that went on
    // falling moved the centre at half the pointer's speed, the ball slid away from the pointer, and the inspector showed a number the solver ignores.
    for (const int sign : {1, -1}) {
        entt::registry registry;
        const entt::entity entity = addTransformed(registry, glm::vec3(0.0f));
        CapsuleColliderComponent& capsule = registry.emplace<CapsuleColliderComponent>(entity);
        capsule.radius = 0.5f;
        capsule.height = 3.0f;
        capsule.center = glm::vec3(0.0f, 0.25f, 0.0f);
        TransformSystem::UpdateWorldTransforms(registry);
        const CameraComponent camera = cameraAt(glm::vec3(2.0f, 0.5f, 12.0f), glm::vec3(0.0f), false);
        const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, entity, camera, false);
        const ColliderEdit::Handle* grabbed = findHandle(handles, ColliderEdit::Handle::Role::CapEnd, 1, sign);
        CHECK(grabbed != nullptr);
        if (grabbed == nullptr) continue;
        const ColliderGeometry::World before = describe(registry, entity);
        const glm::vec3 fixedEnd = before.centre - before.axes[1] * (static_cast<float>(sign) * before.halfHeight);
        const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, entity, *grabbed, rayThrough(camera, grabbed->position));
        CHECK(state.valid);

        for (const float inward : {0.5f, 1.5f, 2.0f, 2.2f, 2.5f, 2.9f, 9.0f}) {
            const std::string at = (sign > 0 ? "the top, in by " : "the bottom, in by ") + std::to_string(inward);
            CHECK(ColliderEdit::ApplyDrag(registry, entity, state, rayThrough(camera, grabbed->position - grabbed->direction * inward)));
            const ColliderGeometry::World shape = describe(registry, entity);
            const float otherMoved = glm::length((shape.centre - shape.axes[1] * (static_cast<float>(sign) * shape.halfHeight)) - fixedEnd);
            CHECK_MSG(otherMoved < 1e-4f, at + ": the other cap has not moved in the world (" + std::to_string(otherMoved) + ")");
            // The grabbed end is where the pointer took it, until the capsule is a ball (2 in), and not past that.
            const glm::vec3 reached = shape.centre + shape.axes[1] * (static_cast<float>(sign) * shape.halfHeight);
            const glm::vec3 wanted = grabbed->position - grabbed->direction * std::min(inward, 2.0f);
            CHECK_MSG(near3(reached, wanted, 1e-4f), at + ": the grabbed end is at " + std::to_string(glm::length(reached - wanted)) + " from where it should be");
            CHECK_MSG(capsule.height >= 1.0f - 1e-4f, at + ": the stored height is not under the two caps' (" + std::to_string(capsule.height) + ")");
        }
        // The pointer comes back to where it began: the component is as it was, to the bit.
        CHECK(ColliderEdit::ApplyDrag(registry, entity, state, rayThrough(camera, grabbed->position)));
        CHECK_MSG(sameBits(capsule.height, 3.0f) && sameBits(capsule.center.y, 0.25f), "the pointer back where it began, the component is as it was");
    }

    // A capsule that is already a ball (stored height 0.2 under radius 0.5, a ball of 1): an inward drag has nowhere to go, nothing about the
    // shape changes, and the numbers it found are the numbers it leaves.
    entt::registry registry;
    const entt::entity ball = addTransformed(registry, glm::vec3(0.0f));
    CapsuleColliderComponent& stub = registry.emplace<CapsuleColliderComponent>(ball);
    stub.radius = 0.5f;
    stub.height = 0.2f;
    TransformSystem::UpdateWorldTransforms(registry);
    const CameraComponent camera = cameraAt(glm::vec3(3.0f, 0.0f, 10.0f), glm::vec3(0.0f), false);
    const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, ball, camera, false);
    const ColliderEdit::Handle* top = findHandle(handles, ColliderEdit::Handle::Role::CapEnd, 1, 1);
    CHECK(top != nullptr);
    if (top == nullptr) return;
    const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, ball, *top, rayThrough(camera, top->position));
    CHECK(ColliderEdit::ApplyDrag(registry, ball, state, rayThrough(camera, top->position - top->direction * 0.3f)));
    CHECK_MSG(sameBits(stub.height, 0.2f) && sameBits(stub.center.y, 0.0f), "a ball dragged inward is left as it was: " + std::to_string(stub.height));
    CHECK(near3(describe(registry, ball).centre, glm::vec3(0.0f), 1e-6f));
}

// The numbers of a collider that a drag can write, to compare to the bit.
struct ColliderNumbers {
    float value[7]{};
    int count{0};
    bool operator==(const ColliderNumbers& other) const {
        return count == other.count && std::memcmp(value, other.value, sizeof(float) * static_cast<size_t>(count)) == 0;
    }
};

ColliderNumbers numbersOf(const entt::registry& registry, entt::entity entity) {
    ColliderNumbers numbers;
    auto push = [&numbers](float v) { numbers.value[numbers.count++] = v; };
    if (const auto* box = registry.try_get<BoxColliderComponent>(entity)) {
        push(box->size.x); push(box->size.y); push(box->size.z);
        push(box->center.x); push(box->center.y); push(box->center.z);
    } else if (const auto* sphere = registry.try_get<SphereColliderComponent>(entity)) {
        push(sphere->radius);
        push(sphere->center.x); push(sphere->center.y); push(sphere->center.z);
    } else if (const auto* capsule = registry.try_get<CapsuleColliderComponent>(entity)) {
        push(capsule->radius); push(capsule->height);
        push(capsule->center.x); push(capsule->center.y); push(capsule->center.z);
    }
    return numbers;
}

void testAClickOnAHandleIsNotAnEdit() {
    // A press and a release with no movement between them leave every number of the collider exactly as it was. A drag is a function of the
    // mouse, and a mouse that has not moved is no edit: otherwise the scene is dirty and the undo stack has a step for a click that changed
    // nothing visible (a sphere's radius came back through (radius x scale) / scale, which is not the radius in about one case in thirty).
    Lcg rng;
    int clicks = 0;
    int clicksByKind[4] = {0, 0, 0, 0};
    for (int round = 0; round < 80; ++round) {
        for (int shape = 0; shape < 4; ++shape) {   // a box, a sphere, a capsule, and a capsule that is a ball
            entt::registry registry;
            const glm::vec3 position = rng.vec3(-2.0f, 2.0f);
            const glm::vec3 rotation = rng.vec3(-1.5f, 1.5f);
            const glm::vec3 scale = shape == 3 ? rng.vec3(0.8f, 1.6f) : rng.vec3(0.4f, 2.5f);
            const entt::entity entity = addTransformed(registry, position, rotation, scale);
            if (shape == 0) {
                BoxColliderComponent& box = registry.emplace<BoxColliderComponent>(entity);
                box.size = rng.vec3(0.5f, 3.0f);
                box.center = rng.vec3(-0.5f, 0.5f);
            } else if (shape == 1) {
                SphereColliderComponent& sphere = registry.emplace<SphereColliderComponent>(entity);
                sphere.radius = rng.range(0.2f, 1.5f);
                sphere.center = rng.vec3(-0.5f, 0.5f);
            } else {
                CapsuleColliderComponent& capsule = registry.emplace<CapsuleColliderComponent>(entity);
                capsule.radius = rng.range(0.2f, 0.8f);
                capsule.height = shape == 3 ? capsule.radius * 0.4f : rng.range(1.0f, 3.0f);
                capsule.center = rng.vec3(-0.5f, 0.5f);
            }
            TransformSystem::UpdateWorldTransforms(registry);
            if (shape == 3) CHECK_MSG(describe(registry, entity).halfSegment == 0.0f, "the fourth shape is a ball");

            const CameraComponent perspective = cameraAt(glm::vec3(0.5f, 1.0f, 11.0f), position, false);
            const CameraComponent flat = cameraAt(glm::vec3(position.x, position.y, 11.0f), position, true);
            for (const bool twoD : {false, true}) {
                const CameraComponent& camera = twoD ? flat : perspective;
                for (const ColliderEdit::Handle& handle : ColliderEdit::HandlesFor(registry, entity, camera, twoD)) {
                    const Ray ray = rayThrough(camera, handle.position);
                    const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, entity, handle, ray);
                    if (!state.valid) continue;
                    const ColliderNumbers before = numbersOf(registry, entity);
                    ColliderEdit::ApplyDrag(registry, entity, state, ray);
                    ++clicks;
                    ++clicksByKind[shape];
                    CHECK_MSG(numbersOf(registry, entity) == before,
                              "a click on a handle changed the collider: shape " + std::to_string(shape) + ", round " + std::to_string(round));
                }
            }
        }
    }
    CHECK_MSG(clicks > 1000 && clicksByKind[0] > 100 && clicksByKind[1] > 100 && clicksByKind[2] > 100 && clicksByKind[3] > 50,
              "the cases clicked enough handles of every kind for the claim to mean something (" + std::to_string(clicks) + ")");

    // A shape thinner than the smallest a drag writes (a hand-authored 0.005) is left as it is by a click, and is not pulled UP to 0.01 by a
    // drag inward either: the floor is for a drag that makes something small, and not a size to bring what it found to. An outward drag
    // grows it from where it was.
    entt::registry registry;
    const entt::entity thin = addTransformed(registry, glm::vec3(0.0f));
    BoxColliderComponent& box = registry.emplace<BoxColliderComponent>(thin);
    box.size = glm::vec3(1.0f, 0.005f, 2.0f);
    TransformSystem::UpdateWorldTransforms(registry);
    const CameraComponent camera = cameraAt(glm::vec3(4.0f, 5.0f, 10.0f), glm::vec3(0.0f), false);
    const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, thin, camera, false);
    const ColliderEdit::Handle* top = findHandle(handles, ColliderEdit::Handle::Role::Face, 1, 1);
    CHECK(top != nullptr);
    if (top == nullptr) return;
    const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, thin, *top, rayThrough(camera, top->position));
    CHECK(ColliderEdit::ApplyDrag(registry, thin, state, rayThrough(camera, top->position)));
    CHECK_MSG(sameBits(box.size.y, 0.005f) && sameBits(box.center.y, 0.0f), "a click on a face of a box 0.005 thick leaves it 0.005: " + std::to_string(box.size.y));
    CHECK(ColliderEdit::ApplyDrag(registry, thin, state, rayThrough(camera, top->position - top->direction * 0.3f)));
    CHECK_MSG(sameBits(box.size.y, 0.005f) && sameBits(box.center.y, 0.0f), "dragged inward it stays 0.005, not 0.01: " + std::to_string(box.size.y));
    CHECK(ColliderEdit::ApplyDrag(registry, thin, state, rayThrough(camera, top->position + top->direction * 0.3f)));
    CHECK_MSG(std::fabs(box.size.y - 0.305f) < 1e-4f, "dragged outward it grows from where it was: " + std::to_string(box.size.y));
    // And a size that began at 0.5 is still held at 0.01 by a drag that crushes it, as before.
    box.size.y = 0.5f;
    box.center.y = 0.0f;
    const ColliderEdit::DragState fat = ColliderEdit::BeginDrag(registry, thin, *top, rayThrough(camera, top->position));
    CHECK(ColliderEdit::ApplyDrag(registry, thin, fat, rayThrough(camera, top->position - top->direction * 3.0f)));
    CHECK_MSG(sameBits(box.size.y, ColliderEdit::kMinSize), "a face of a box 0.5 thick, crushed, is held at 0.01: " + std::to_string(box.size.y));

    // The same for a corner of the same thin box, seen from along its Z axis in the 2D view, for a sphere's radius and for a capsule's.
    box.size = glm::vec3(1.0f, 0.005f, 2.0f);
    box.center = glm::vec3(0.0f);
    const CameraComponent flat = cameraAt(glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f), true);
    const ColliderEdit::Handle* corner = nullptr;
    const std::vector<ColliderEdit::Handle> corners = ColliderEdit::HandlesFor(registry, thin, flat, true);
    for (const ColliderEdit::Handle& handle : corners) {
        if (handle.role == ColliderEdit::Handle::Role::Corner && handle.axis == 0 && handle.axisB == 1) corner = &handle;
    }
    CHECK(corner != nullptr);
    if (corner != nullptr) {
        const ColliderEdit::DragState grab = ColliderEdit::BeginDrag(registry, thin, *corner, rayThrough(flat, corner->position));
        CHECK(grab.valid);
        CHECK(ColliderEdit::ApplyDrag(registry, thin, grab, rayThrough(flat, corner->position)));
        CHECK_MSG(sameBits(box.size.y, 0.005f) && sameBits(box.size.x, 1.0f) && sameBits(box.center.y, 0.0f),
                  "a click on a corner of a box 0.005 thick leaves it 0.005: " + std::to_string(box.size.y));
        // Out along the corner's own diagonal by 0.3 in both axes, then back past where it began: grown from 0.005, then still not 0.01.
        const glm::vec3 diagonal = glm::vec3(0.3f * static_cast<float>(corner->sign), 0.3f * static_cast<float>(corner->signB), 0.0f);
        CHECK(ColliderEdit::ApplyDrag(registry, thin, grab, rayThrough(flat, corner->position + diagonal)));
        CHECK_MSG(std::fabs(box.size.y - 0.305f) < 1e-3f, "out it grows from 0.005: " + std::to_string(box.size.y));
        CHECK(ColliderEdit::ApplyDrag(registry, thin, grab, rayThrough(flat, corner->position - diagonal)));
        CHECK_MSG(sameBits(box.size.y, 0.005f), "and in it stays 0.005, not 0.01: " + std::to_string(box.size.y));
    }

    const entt::entity tiny = addTransformed(registry, glm::vec3(0.0f));
    SphereColliderComponent& dot = registry.emplace<SphereColliderComponent>(tiny);
    dot.radius = 0.005f;
    const entt::entity pencil = addTransformed(registry, glm::vec3(0.0f));
    CapsuleColliderComponent& lead = registry.emplace<CapsuleColliderComponent>(pencil);
    lead.radius = 0.005f;
    lead.height = 2.0f;
    TransformSystem::UpdateWorldTransforms(registry);
    for (const entt::entity thing : {tiny, pencil}) {
        const std::vector<ColliderEdit::Handle> around = ColliderEdit::HandlesFor(registry, thing, camera, false);
        const ColliderEdit::Handle* radius = findRadius(around);
        CHECK(radius != nullptr);
        if (radius == nullptr) continue;
        const ColliderEdit::DragState hold = ColliderEdit::BeginDrag(registry, thing, *radius, rayThrough(camera, radius->position));
        CHECK(hold.valid);
        CHECK(ColliderEdit::ApplyDrag(registry, thing, hold, rayThrough(camera, radius->position)));
        const float radiusNow = thing == tiny ? dot.radius : lead.radius;
        CHECK_MSG(sameBits(radiusNow, 0.005f), "a click on the radius handle of a radius 0.005 leaves it 0.005: " + std::to_string(radiusNow));
        CHECK(ColliderEdit::ApplyDrag(registry, thing, hold, rayThrough(camera, radius->position - radius->direction * 0.002f)));
        const float shrunk = thing == tiny ? dot.radius : lead.radius;
        CHECK_MSG(sameBits(shrunk, 0.005f), "and in it stays 0.005, not 0.01: " + std::to_string(shrunk));
    }

    // A size that began NEGATIVE (nothing authored means it) is not left where it was: the drag, and a click, hold it at 0.01 as they always did.
    box.size = glm::vec3(1.0f, -0.5f, 2.0f);
    box.center = glm::vec3(0.0f);
    const ColliderEdit::DragState below = ColliderEdit::BeginDrag(registry, thin, *top, rayThrough(camera, top->position));
    CHECK(below.valid);
    CHECK(ColliderEdit::ApplyDrag(registry, thin, below, rayThrough(camera, top->position)));
    CHECK_MSG(sameBits(box.size.y, ColliderEdit::kMinSize), "a click on a face of a box with a size of -0.5 holds it at 0.01: " + std::to_string(box.size.y));
}

void testSnapRoundsTheDistanceTheHandleMoved() {
    entt::registry registry;
    const entt::entity box = addTransformed(registry, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(2.0f, 1.0f, 1.0f));
    BoxColliderComponent& collider = registry.emplace<BoxColliderComponent>(box);
    collider.size = glm::vec3(1.0f);
    TransformSystem::UpdateWorldTransforms(registry);
    const CameraComponent camera = cameraAt(glm::vec3(1.0f, 0.0f, 12.0f), glm::vec3(0.0f), true);
    const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, box, camera, false);
    const ColliderEdit::Handle* plus = findHandle(handles, ColliderEdit::Handle::Role::Face, 0, 1);
    CHECK(plus != nullptr);
    if (plus == nullptr) return;
    const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, box, *plus, rayThrough(camera, plus->position));

    // 0.37 world units rounds to 0.25 at a step of 0.25 (1.48 steps), 0.40 to 0.5 (1.6 steps); the scale is 2, so the size gains half of it.
    CHECK(ColliderEdit::ApplyDrag(registry, box, state, rayThrough(camera, plus->position + plus->direction * 0.37f), 0.25f));
    CHECK_NEAR(collider.size.x, 1.0f + 0.25f / 2.0f);
    CHECK(ColliderEdit::ApplyDrag(registry, box, state, rayThrough(camera, plus->position + plus->direction * 0.40f), 0.25f));
    CHECK_NEAR(collider.size.x, 1.0f + 0.5f / 2.0f);
    CHECK(ColliderEdit::ApplyDrag(registry, box, state, rayThrough(camera, plus->position + plus->direction * 0.37f), 0.0f));
    CHECK_NEAR(collider.size.x, 1.0f + 0.37f / 2.0f);
    // A negative distance snaps the same way.
    CHECK(ColliderEdit::ApplyDrag(registry, box, state, rayThrough(camera, plus->position - plus->direction * 0.4f), 0.25f));
    CHECK_NEAR(collider.size.x, 1.0f - 0.5f / 2.0f);
}

void testADragWritesNothingOnceTheEntityCollidesAsSomethingElse() {
    // A drag begun on a capsule's end, and then a Box is added to the entity: the solver now collides it as the Box and never as the
    // capsule, so the capsule is no longer what the handle was on. ApplyDrag writes nothing (and not into the capsule behind the box).
    entt::registry registry;
    const entt::entity entity = addTransformed(registry, glm::vec3(0.0f));
    CapsuleColliderComponent& capsule = registry.emplace<CapsuleColliderComponent>(entity);
    TransformSystem::UpdateWorldTransforms(registry);
    const CameraComponent camera = cameraAt(glm::vec3(4.0f, 0.0f, 10.0f), glm::vec3(0.0f), false);
    const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, entity, camera, false);
    const ColliderEdit::Handle* top = findHandle(handles, ColliderEdit::Handle::Role::CapEnd, 1, 1);
    CHECK(top != nullptr);
    if (top == nullptr) return;
    const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, entity, *top, rayThrough(camera, top->position));
    CHECK(state.valid);
    const Ray moved = rayThrough(camera, top->position + top->direction * 0.5f);
    registry.emplace<BoxColliderComponent>(entity);
    const float before = capsule.height;
    CHECK_MSG(!ColliderEdit::ApplyDrag(registry, entity, state, moved) && sameBits(capsule.height, before),
              "the capsule is shadowed by the box now: nothing is written to it");
    // And a state for another kind of handle than the collider has is not valid to begin with.
    registry.remove<BoxColliderComponent>(entity);
    ColliderEdit::Handle face;
    face.role = ColliderEdit::Handle::Role::Face;
    CHECK_MSG(!ColliderEdit::BeginDrag(registry, entity, face, rayThrough(camera, top->position)).valid, "a face handle is not a capsule's");
    ColliderEdit::Handle crazy = *top;
    crazy.role = ColliderEdit::Handle::Role::Corner;
    CHECK_MSG(!ColliderEdit::BeginDrag(registry, entity, crazy, rayThrough(camera, top->position)).valid, "nor is a corner");
}

void testTheOutlineHasTheLinesItIsDescribedAs() {
    // A box is twelve lines; a sphere three great circles of 24; a capsule two rings, four side lines and two half circles on each end;
    // a capsule with no straight section is a ball's rings once and its caps. A tool that dropped a ring or a side would still lie on
    // the surface, which the equivalence case cannot see.
    ColliderGeometry::World shape;
    shape.centre = glm::vec3(1.0f, 2.0f, 3.0f);
    shape.axes[0] = glm::vec3(0.0f, 0.0f, 1.0f);
    shape.axes[1] = glm::vec3(1.0f, 0.0f, 0.0f);
    shape.axes[2] = glm::vec3(0.0f, 1.0f, 0.0f);
    shape.halfExtent = glm::vec3(1.0f, 2.0f, 3.0f);
    shape.radius = 0.5f;
    shape.halfHeight = 1.5f;
    shape.halfSegment = 1.0f;

    std::vector<ColliderEdit::Segment> lines;
    shape.kind = Kind::Box;
    ColliderEdit::OutlineOf(shape, lines);
    CHECK_EQ(static_cast<int>(lines.size()), 12);
    // Every corner of the box is the end of exactly three of its twelve edges.
    for (const ColliderEdit::Segment& line : lines) {
        for (const glm::vec3& end : {line.a, line.b}) {
            int seen = 0;
            for (const ColliderEdit::Segment& other : lines) {
                if (near3(other.a, end, 1e-4f) || near3(other.b, end, 1e-4f)) ++seen;
            }
            CHECK_MSG(seen == 3, "each corner meets three edges");
        }
    }

    lines.clear();
    shape.kind = Kind::Sphere;
    ColliderEdit::OutlineOf(shape, lines);
    CHECK_EQ(static_cast<int>(lines.size()), 72);
    lines.clear();
    ColliderEdit::OutlineOf(shape, lines, 12);
    CHECK_MSG(lines.size() == 36, "the circle's segment count is the caller's");

    lines.clear();
    shape.kind = Kind::Capsule;
    ColliderEdit::OutlineOf(shape, lines);
    CHECK_EQ(static_cast<int>(lines.size()), 2 * 24 + 4 + 4 * 12);
    int sides = 0;
    for (const ColliderEdit::Segment& line : lines) {
        if (std::fabs(glm::length(line.b - line.a) - 2.0f * shape.halfSegment) < 1e-4f) ++sides;
    }
    CHECK_MSG(sides == 4, "four side lines, each the length of the straight section");

    lines.clear();
    shape.halfSegment = 0.0f;
    shape.halfHeight = shape.radius;
    ColliderEdit::OutlineOf(shape, lines);
    CHECK_MSG(lines.size() == 24 + 4 * 12, "a capsule with no straight section is a ring and four half circles, with no sides and no second ring (" +
                                               std::to_string(lines.size()) + ")");
}

void testDegenerateMouseRaysWriteNothing() {
    // A drag is refused, whatever the handle, by a mouse ray that has no direction, no origin, no finite point on it, or (for the two roles that
    // are read in a plane) lies along that plane. Each of the guards that does this has another that would also catch most of it, so the case
    // asks all of them together: with all of them gone it would write.
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const std::vector<Ray> rays = {
        Ray{glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f)},                  // no direction
        Ray{glm::vec3(nan, 0.0f, 10.0f), glm::vec3(0.0f, 0.0f, -1.0f)},      // no origin
        Ray{glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(inf, 0.0f, -1.0f)},      // no finite direction
        Ray{glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(nan, nan, nan)}
    };

    entt::registry registry;
    const entt::entity box = addTransformed(registry, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(2.0f, 1.0f, 1.0f));
    BoxColliderComponent& collider = registry.emplace<BoxColliderComponent>(box);
    collider.size = glm::vec3(1.0f, 2.0f, 1.0f);
    const entt::entity ball = addTransformed(registry, glm::vec3(6.0f, 0.0f, 0.0f));
    SphereColliderComponent& sphere = registry.emplace<SphereColliderComponent>(ball);
    const entt::entity pill = addTransformed(registry, glm::vec3(-6.0f, 0.0f, 0.0f));
    CapsuleColliderComponent& capsule = registry.emplace<CapsuleColliderComponent>(pill);
    TransformSystem::UpdateWorldTransforms(registry);
    const CameraComponent camera = cameraAt(glm::vec3(1.0f, 1.0f, 14.0f), glm::vec3(0.0f), true);

    // And, for the two roles read in a plane, a ray so far off and so nearly along the plane that where it meets it is not a number in a float.
    const CameraComponent view = camera;
    const Ray overflow{view.front * -3.0e38f, glm::normalize(view.right + view.front * 0.002f)};

    const auto hold = [&](entt::entity entity, ColliderEdit::Handle::Role role, int axis, int sign, const std::string& what) {
        const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, entity, camera, true);
        const ColliderEdit::Handle* handle = nullptr;
        for (const ColliderEdit::Handle& candidate : handles) {
            if (candidate.role == role && (role == ColliderEdit::Handle::Role::Radius || (candidate.axis == axis && candidate.sign == sign))) handle = &candidate;
        }
        CHECK_MSG(handle != nullptr, what + ": the handle exists");
        if (handle == nullptr) return;
        const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, entity, *handle, rayThrough(camera, handle->position));
        CHECK_MSG(state.valid, what + ": the drag begins");
        for (const Ray& ray : rays) {
            const BoxColliderComponent boxBefore = collider;
            const SphereColliderComponent sphereBefore = sphere;
            const CapsuleColliderComponent capsuleBefore = capsule;
            CHECK_MSG(!ColliderEdit::ApplyDrag(registry, entity, state, ray), what + ": a ray that is not one writes nothing");
            CHECK_MSG(std::memcmp(&boxBefore, &collider, sizeof(boxBefore)) == 0 && std::memcmp(&sphereBefore, &sphere, sizeof(sphereBefore)) == 0 &&
                          std::memcmp(&capsuleBefore, &capsule, sizeof(capsuleBefore)) == 0,
                      what + ": and the component is bit for bit what it was");
            CHECK_MSG(!ColliderEdit::BeginDrag(registry, entity, *handle, ray).valid, what + ": and a drag cannot begin on it");
        }
        if (role == ColliderEdit::Handle::Role::Radius) {
            const BoxColliderComponent boxBefore = collider;
            const SphereColliderComponent sphereBefore = sphere;
            const CapsuleColliderComponent capsuleBefore = capsule;
            CHECK_MSG(!ColliderEdit::ApplyDrag(registry, entity, state, overflow) && std::memcmp(&boxBefore, &collider, sizeof(boxBefore)) == 0 &&
                          std::memcmp(&sphereBefore, &sphere, sizeof(sphereBefore)) == 0 && std::memcmp(&capsuleBefore, &capsule, sizeof(capsuleBefore)) == 0,
                      what + ": a point that overflows writes nothing");
        }
    };
    hold(box, ColliderEdit::Handle::Role::Face, 0, 1, "a face");
    hold(ball, ColliderEdit::Handle::Role::Radius, 0, 1, "a sphere's radius");
    hold(pill, ColliderEdit::Handle::Role::CapEnd, 1, 1, "a capsule's end");
    hold(pill, ColliderEdit::Handle::Role::Radius, 0, 1, "a capsule's radius");

    // A ray along the plane of a corner or a radius handle (so that it never meets it) is refused: the plane's normal is the view, and a ray
    // across the view is parallel to the plane.
    const std::vector<ColliderEdit::Handle> corners = ColliderEdit::HandlesFor(registry, box, camera, true);
    const ColliderEdit::Handle* corner = nullptr;
    for (const ColliderEdit::Handle& handle : corners) {
        if (handle.role == ColliderEdit::Handle::Role::Corner) corner = &handle;
    }
    CHECK(corner != nullptr);
    if (corner != nullptr) {
        const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, box, *corner, rayThrough(camera, corner->position));
        CHECK(state.valid);
        const Ray along{corner->position + glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f)};   // along the section the corner is on: the box's own X axis, in the plane
        const Ray overflowing{view.front * -3.0e38f, glm::normalize(glm::vec3(1.0f, 0.0f, 0.0f) + glm::vec3(0.0f, 0.0f, 0.002f))};
        CHECK_MSG(!ColliderEdit::ApplyDrag(registry, box, state, along), "a ray along a corner's plane writes nothing");
        CHECK_MSG(!ColliderEdit::BeginDrag(registry, box, *corner, along).valid, "and begins nothing");
        const BoxColliderComponent kept = collider;
        CHECK_MSG(!ColliderEdit::ApplyDrag(registry, box, state, overflowing) && std::memcmp(&kept, &collider, sizeof(kept)) == 0,
                  "a corner's point that overflows is refused and nothing is written");
    }
    const std::vector<ColliderEdit::Handle> radii = ColliderEdit::HandlesFor(registry, ball, camera, true);
    CHECK(!radii.empty());
    if (!radii.empty()) {
        // A ray that grazes the plane without being parallel to it meets it a very long way off: not a number that overflows, a number that is
        // not a place the pointer is, which is no better. Its angle to the plane is 0.0005 and the cut-off is 0.001.
        const Ray grazing{radii[0].position - camera.front * 14.0f, glm::normalize(camera.right + camera.front * 0.0005f)};
        CHECK_MSG(!ColliderEdit::BeginDrag(registry, ball, radii[0], grazing).valid, "a ray that grazes a radius handle's plane begins nothing");
        const ColliderEdit::DragState grazed = ColliderEdit::BeginDrag(registry, ball, radii[0], rayThrough(camera, radii[0].position));
        const SphereColliderComponent kept = sphere;
        CHECK_MSG(!ColliderEdit::ApplyDrag(registry, ball, grazed, grazing) && std::memcmp(&kept, &sphere, sizeof(kept)) == 0, "and writes nothing");
        const Ray grazingCorner{corner != nullptr ? corner->position - glm::vec3(0.0f, 0.0f, 14.0f) : glm::vec3(0.0f), glm::normalize(glm::vec3(1.0f, 0.0f, 0.0005f))};
        if (corner != nullptr) CHECK_MSG(!ColliderEdit::BeginDrag(registry, box, *corner, grazingCorner).valid, "nor does one that grazes a corner's");
        const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, ball, radii[0], rayThrough(camera, radii[0].position));
        const Ray along{radii[0].position + camera.up * 3.0f, camera.up};
        CHECK_MSG(!ColliderEdit::ApplyDrag(registry, ball, state, along), "a ray along a radius handle's plane writes nothing");
        CHECK_MSG(!ColliderEdit::BeginDrag(registry, ball, radii[0], along).valid, "and begins nothing");
    }
}

void testASizeThatOverflowsIsRefusedAndNothingIsWritten() {
    // A mouse ray that is finite, and whose point on the handle's line or plane is finite, can still ask for a size that is not: the pointer's
    // distance along the axis, divided by a scale of a hundredth, is past the largest float. Each role has its own test for that, after the
    // ray's (the ray cases above never get this far), and nothing else catches it: a size of infinity would be written into the component and
    // the next save would put "inf" into the scene file. The five tests are one each: a face, a corner, a sphere's radius, a capsule's radius
    // and a capsule's end.
    const float huge = 1.0e37f;
    entt::registry registry;
    const entt::entity box = addTransformed(registry, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.01f));
    BoxColliderComponent& boxCollider = registry.emplace<BoxColliderComponent>(box);
    boxCollider.size = glm::vec3(1.0f, 2.0f, 1.0f);
    const entt::entity ball = addTransformed(registry, glm::vec3(6.0f, 0.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0.01f));
    SphereColliderComponent& sphere = registry.emplace<SphereColliderComponent>(ball);
    const entt::entity pill = addTransformed(registry, glm::vec3(-6.0f, 0.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0.01f));
    CapsuleColliderComponent& capsule = registry.emplace<CapsuleColliderComponent>(pill);
    TransformSystem::UpdateWorldTransforms(registry);
    const CameraComponent camera = cameraAt(glm::vec3(1.0f, 1.0f, 14.0f), glm::vec3(0.0f), true);

    const auto hold = [&](entt::entity entity, ColliderEdit::Handle::Role role, int axis, int sign, const Ray& distant, const std::string& what) {
        const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, entity, camera, true);
        const ColliderEdit::Handle* handle = nullptr;
        for (const ColliderEdit::Handle& candidate : handles) {
            if (candidate.role == role && (role == ColliderEdit::Handle::Role::Radius || role == ColliderEdit::Handle::Role::Corner || (candidate.axis == axis && candidate.sign == sign))) handle = &candidate;
        }
        CHECK_MSG(handle != nullptr, what + ": the handle exists");
        if (handle == nullptr) return;
        const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, entity, *handle, rayThrough(camera, handle->position));
        CHECK_MSG(state.valid, what + ": the drag begins");
        // The control: the same drag by a pointer that is somewhere, answers, so that the refusal below is the size's and not the handle's.
        CHECK_MSG(ColliderEdit::ApplyDrag(registry, entity, state, rayThrough(camera, handle->position + glm::vec3(0.003f))), what + ": a pointer nearby is answered");
        const BoxColliderComponent boxBefore = boxCollider;
        const SphereColliderComponent sphereBefore = sphere;
        const CapsuleColliderComponent capsuleBefore = capsule;
        CHECK_MSG(!ColliderEdit::ApplyDrag(registry, entity, state, distant), what + ": a size that overflows is refused");
        CHECK_MSG(std::memcmp(&boxBefore, &boxCollider, sizeof(boxBefore)) == 0 && std::memcmp(&sphereBefore, &sphere, sizeof(sphereBefore)) == 0 &&
                      std::memcmp(&capsuleBefore, &capsule, sizeof(capsuleBefore)) == 0,
                  what + ": and the component is bit for bit what it was");
    };
    hold(box, ColliderEdit::Handle::Role::Face, 0, 1, Ray{glm::vec3(huge, 0.0f, 10.0f), glm::vec3(0.0f, 0.0f, -1.0f)}, "a face");
    hold(box, ColliderEdit::Handle::Role::Corner, 0, 1, Ray{glm::vec3(huge, huge, 10.0f), glm::vec3(0.0f, 0.0f, -1.0f)}, "a corner");
    // The radius of a sphere is read as a length, whose square is past the float at 1e20: the distance is infinite before it is divided.
    hold(ball, ColliderEdit::Handle::Role::Radius, 0, 1, Ray{glm::vec3(1.0e25f, 0.0f, 10.0f), glm::vec3(0.0f, 0.0f, -1.0f)}, "a sphere's radius");
    hold(pill, ColliderEdit::Handle::Role::Radius, 0, 1, Ray{glm::vec3(huge, 0.0f, 10.0f), glm::vec3(0.0f, 0.0f, -1.0f)}, "a capsule's radius");
    hold(pill, ColliderEdit::Handle::Role::CapEnd, 1, 1, Ray{glm::vec3(0.0f, huge, 10.0f), glm::vec3(0.0f, 0.0f, -1.0f)}, "a capsule's end");
}

void testCornersOnABoxThatTheViewLooksIntoAlongAnotherAxis() {
    // The box turned a quarter about Y, so that the view down -Z is along its X axis: the section it shows is spanned by its Y and Z axes, and its
    // four corners are on those (axes 1 and 2, not the 0 and 1 of an unturned box).
    entt::registry registry;
    const entt::entity box = addTransformed(registry, glm::vec3(0.5f, -0.5f, 0.0f), glm::vec3(0.0f, glm::radians(90.0f), 0.0f), glm::vec3(1.0f, 2.0f, 0.5f));
    BoxColliderComponent& collider = registry.emplace<BoxColliderComponent>(box);
    collider.size = glm::vec3(1.0f, 1.5f, 2.0f);
    TransformSystem::UpdateWorldTransforms(registry);
    const CameraComponent camera = cameraAt(glm::vec3(0.5f, -0.5f, 12.0f), glm::vec3(0.5f, -0.5f, 0.0f), true);
    const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, box, camera, true);

    int corners = 0;
    int onX = 0;
    const ColliderGeometry::World before = describe(registry, box);
    const ColliderEdit::Handle* grab = nullptr;
    for (const ColliderEdit::Handle& handle : handles) {
        if (handle.role == ColliderEdit::Handle::Role::Face && handle.axis == 0) ++onX;
        if (handle.role != ColliderEdit::Handle::Role::Corner) continue;
        ++corners;
        CHECK_MSG(handle.axis == 1 && handle.axisB == 2, "the corners are on the Y and Z axes (" + std::to_string(handle.axis) + ", " + std::to_string(handle.axisB) + ")");
        CHECK_MSG(std::fabs(std::fabs(glm::dot(handle.normal, before.axes[0])) - 1.0f) < 1e-4f && std::fabs(glm::dot(handle.normal, before.axes[1])) < 1e-4f,
                  "and carry the section's normal, the box's X axis");
        CHECK_MSG(near3(handle.position, before.centre + before.axes[1] * (static_cast<float>(handle.sign) * before.halfExtent[1]) +
                                             before.axes[2] * (static_cast<float>(handle.signB) * before.halfExtent[2]), 1e-4f),
                  "each at a corner of the section");
        if (handle.sign == 1 && handle.signB == -1) grab = &handle;
    }
    CHECK_MSG(corners == 4 && onX == 0, "four corners, and no handle on the axis the view looks along");
    if (grab == nullptr) return;

    // Drag the (+Y, -Z) corner out: the two faces move, the opposite corner stays. Then drag it far back across the opposite one: both sizes stop at 0.01.
    const glm::vec3 oppositeBefore = before.centre - before.axes[1] * before.halfExtent[1] + before.axes[2] * before.halfExtent[2];
    const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, box, *grab, rayThrough(camera, grab->position));
    CHECK(state.valid);
    const glm::vec3 out = before.axes[1] * 0.3f - before.axes[2] * 0.2f;
    CHECK(ColliderEdit::ApplyDrag(registry, box, state, rayThrough(camera, grab->position + out)));
    const ColliderGeometry::World grown = describe(registry, box);
    CHECK_MSG(glm::length((grown.centre - grown.axes[1] * grown.halfExtent[1] + grown.axes[2] * grown.halfExtent[2]) - oppositeBefore) < 1e-4f, "the opposite corner did not move");
    CHECK_MSG(near3(grown.centre + grown.axes[1] * grown.halfExtent[1] - grown.axes[2] * grown.halfExtent[2], grab->position + out, 1e-3f), "and this one is where the pointer took it");
    CHECK(ColliderEdit::ApplyDrag(registry, box, state, rayThrough(camera, grab->position - out * 40.0f)));
    CHECK_MSG(sameBits(collider.size.y, ColliderEdit::kMinSize) && sameBits(collider.size.z, ColliderEdit::kMinSize), "past the opposite corner both sizes stop at 0.01");
    const ColliderGeometry::World crushed = describe(registry, box);
    CHECK_MSG(glm::length((crushed.centre - crushed.axes[1] * crushed.halfExtent[1] + crushed.axes[2] * crushed.halfExtent[2]) - oppositeBefore) < 1e-4f,
              "and the opposite corner is still where it was");
}

void testHandlesAndDragsOnShapesThatHaveNoSize() {
    const CameraComponent ortho = cameraAt(glm::vec3(5.0f, 3.0f, 9.0f), glm::vec3(0.0f), true);

    // A sphere scaled to nothing has no radius handle and none can be dragged.
    entt::registry registry;
    const entt::entity ball = addTransformed(registry, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f));
    registry.emplace<SphereColliderComponent>(ball);
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK_MSG(ColliderEdit::HandlesFor(registry, ball, ortho, false).empty(), "a sphere with no scale has no handle");
    ColliderEdit::Handle radius;
    radius.role = ColliderEdit::Handle::Role::Radius;
    radius.position = glm::vec3(1.0f, 0.0f, 0.0f);
    radius.direction = glm::vec3(1.0f, 0.0f, 0.0f);
    radius.normal = ortho.front;
    CHECK_MSG(!ColliderEdit::BeginDrag(registry, ball, radius, rayThrough(ortho, radius.position)).valid, "and a drag of its radius does not begin");

    // A box with no length on one axis: no corner on it, and a corner that is asked for on it does not begin.
    const entt::entity flat = addTransformed(registry, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(2.0f, 0.0f, 1.0f));
    registry.emplace<BoxColliderComponent>(flat);
    TransformSystem::UpdateWorldTransforms(registry);
    // Seen along X, the section a 2D view of it shows is spanned by its Y (no length) and Z axes.
    const CameraComponent down = cameraAt(glm::vec3(12.0f, 0.0f, 0.001f), glm::vec3(0.0f), true);
    for (const ColliderEdit::Handle& handle : ColliderEdit::HandlesFor(registry, flat, down, true)) {
        CHECK_MSG(handle.role != ColliderEdit::Handle::Role::Corner, "no corner on a box with no length on an axis");
    }
    ColliderEdit::Handle corner;
    corner.role = ColliderEdit::Handle::Role::Corner;
    corner.axis = 0;
    corner.axisB = 1;
    corner.position = glm::vec3(1.0f, 0.0f, 0.0f);
    const CameraComponent alongZ = cameraAt(glm::vec3(0.001f, 0.001f, 12.0f), glm::vec3(0.0f), true);
    CHECK_MSG(!ColliderEdit::BeginDrag(registry, flat, corner, rayThrough(alongZ, corner.position)).valid,
              "and a corner that spans the flat axis does not begin, seen from where its plane IS met");
    ColliderEdit::Handle sameTwice = corner;
    sameTwice.axisB = 0;
    CHECK_MSG(!ColliderEdit::BeginDrag(registry, flat, sameTwice, rayThrough(down, corner.position)).valid, "nor a corner of one axis twice");

    // A transform that is not a number gives no handle, in a view where there is no depth to refuse it by.
    const entt::entity broken = addTransformed(registry, glm::vec3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f));
    registry.emplace<BoxColliderComponent>(broken);
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK_MSG(ColliderEdit::HandlesFor(registry, broken, ortho, true).empty(), "no handle at a position that is not a number");

    // A capsule's end asked for along a ray parallel to its axis does not begin.
    const entt::entity pill = addTransformed(registry, glm::vec3(0.0f, 0.0f, 0.0f));
    registry.emplace<CapsuleColliderComponent>(pill);
    TransformSystem::UpdateWorldTransforms(registry);
    ColliderEdit::Handle end;
    end.role = ColliderEdit::Handle::Role::CapEnd;
    end.axis = 1;
    end.sign = 1;
    end.position = glm::vec3(0.0f, 1.0f, 0.0f);
    CHECK_MSG(!ColliderEdit::BeginDrag(registry, pill, end, Ray{glm::vec3(0.1f, 5.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f)}).valid, "a capsule's end is not grabbed along its own axis");
}

void testNearestHandleIsTheNearer() {
    const CameraComponent camera = cameraAt(glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f), true);
    const glm::mat4 viewProj = viewProjOf(camera);
    ColliderEdit::Handle left;
    left.position = glm::vec3(-0.1f, 0.0f, 0.0f);
    ColliderEdit::Handle right;
    right.position = glm::vec3(0.1f, 0.0f, 0.0f);
    const std::vector<ColliderEdit::Handle> handles{left, right};
    const glm::vec2 a = screenOf(camera, left.position);
    const glm::vec2 b = screenOf(camera, right.position);
    CHECK_MSG(glm::length(a - b) > 8.0f && glm::length(a - b) < 40.0f, "the two handles are a few pixels apart");
    CHECK_EQ(ColliderEdit::NearestHandle(handles, viewProj, kViewPos, kViewSize, a + glm::vec2(1.0f, 0.0f), 30.0f), 0);
    CHECK_MSG(ColliderEdit::NearestHandle(handles, viewProj, kViewPos, kViewSize, b - glm::vec2(1.0f, 0.0f), 30.0f) == 1,
              "both are inside the radius and the pointer is nearer the second: the second");
    CHECK_MSG(ColliderEdit::NearestHandle(handles, viewProj, kViewPos, kViewSize, (a + b) * 0.5f + glm::vec2(0.0f, 100.0f), 30.0f) == -1, "and none when the pointer is outside the radius of both");
    CHECK_MSG(ColliderEdit::NearestHandle({}, viewProj, kViewPos, kViewSize, a, 30.0f) == -1, "nothing for no handles");
}

void testProjectionRefusesWhatIsNotAPicture() {
    const CameraComponent camera = cameraAt(glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f), false);
    const glm::mat4 viewProj = viewProjOf(camera);
    const glm::vec3 point(0.5f, 0.2f, 0.0f);
    glm::vec2 out(7.0f, 7.0f);
    glm::vec2 outB(7.0f, 7.0f);
    CHECK_MSG(ColliderEdit::ProjectPoint(viewProj, kViewPos, kViewSize, point, out), "the control: a point in front projects");
    CHECK_MSG(!ColliderEdit::ProjectPoint(viewProj, kViewPos, glm::vec2(0.0f, 600.0f), point, out) && !ColliderEdit::ProjectPoint(viewProj, kViewPos, glm::vec2(800.0f, 0.0f), point, out),
              "a viewport with no width or no height has no picture");
    CHECK_MSG(!ColliderEdit::ProjectSegment(viewProj, kViewPos, glm::vec2(0.0f, 600.0f), point, point + glm::vec3(1.0f, 0.0f, 0.0f), out, outB) &&
                  !ColliderEdit::ProjectSegment(viewProj, kViewPos, glm::vec2(800.0f, 0.0f), point, point + glm::vec3(1.0f, 0.0f, 0.0f), out, outB),
              "nor does a segment of it");
    glm::mat4 broken = viewProj;
    broken[0][0] = std::numeric_limits<float>::quiet_NaN();
    CHECK_MSG(!ColliderEdit::ProjectPoint(broken, kViewPos, kViewSize, point, out), "a matrix with a NaN in the x row projects nothing");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK_MSG(!ColliderEdit::ProjectSegment(viewProj, kViewPos, kViewSize, point, glm::vec3(nan, 0.0f, 0.0f), out, outB), "a segment with an end that is not a number is not drawn");
    CHECK_MSG(!ColliderEdit::ProjectSegment(viewProj, kViewPos, kViewSize, glm::vec3(0.0f, nan, 0.0f), point, out, outB), "from either end");
    CHECK_MSG(!ColliderEdit::ProjectSegment(broken, kViewPos, kViewSize, point, point + glm::vec3(0.2f, 0.0f, 0.0f), out, outB), "nor one through a matrix that is not a number");
}

void testFitAndOutlineEdgeCases() {
    entt::registry registry;
    const entt::entity ball = addTransformed(registry, glm::vec3(0.0f));
    SphereColliderComponent& sphere = registry.emplace<SphereColliderComponent>(ball);
    sphere.center = glm::vec3(9.0f, 9.0f, 9.0f);
    const entt::entity box = addTransformed(registry, glm::vec3(0.0f));
    BoxColliderComponent& collider = registry.emplace<BoxColliderComponent>(box);
    const glm::vec3 low(-1.0f, 0.0f, -1.0f);
    const glm::vec3 high(3.0f, 2.0f, 1.0f);

    // A sphere's fit recentres it (and in the 2D view leaves the depth).
    CHECK(ColliderEdit::FitToBounds(registry, ball, low, high, false));
    CHECK_MSG(near3(sphere.center, glm::vec3(1.0f, 1.0f, 0.0f), 1e-6f), "a sphere's centre is the bounds' centre");
    sphere.center = glm::vec3(9.0f, 9.0f, 9.0f);
    CHECK(ColliderEdit::FitToBounds(registry, ball, low, high, true));
    CHECK_MSG(near3(sphere.center, glm::vec3(1.0f, 1.0f, 9.0f), 1e-6f), "and in 2D its depth is left alone");

    // Bounds that are not numbers change nothing; a kind the entity does not carry is refused (the box's and the capsule's, as the sphere's).
    const BoxColliderComponent before = collider;
    CHECK_MSG(!ColliderEdit::FitToBounds(registry, box, glm::vec3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f), high, false) &&
                  std::memcmp(&before, &collider, sizeof(before)) == 0,
              "bounds that are not numbers are refused and nothing is written");
    CHECK_MSG(!ColliderEdit::FitToBounds(registry, ball, Kind::Box, low, high, false), "a box fit on an entity with only a sphere is refused");
    CHECK_MSG(!ColliderEdit::FitToBounds(registry, ball, Kind::Capsule, low, high, false), "and a capsule fit");
    CHECK_MSG(!ColliderEdit::FitToBounds(registry, box, Kind::Sphere, low, high, false), "and a sphere fit on a box");
    CHECK_MSG(!ColliderEdit::FitToBounds(registry, box, Kind::Hull, low, high, false), "and a hull fit");

    // A hull that cannot be built has no outline.
    const entt::entity hull = addTransformed(registry, glm::vec3(0.0f));
    registry.emplace<ConvexHullColliderComponent>(hull).sourcePath = "assets/models/there_is_no_such_model.gltf";
    TransformSystem::UpdateWorldTransforms(registry);
    std::vector<ColliderEdit::Segment> lines;
    CHECK_MSG(!ColliderEdit::Outline(registry, hull, Kind::Hull, lines) && lines.empty(), "a hull that does not load has no outline, and says so");

    // The debug view's one-entity form: no world transform, no entity, no lines.
    const entt::entity bare = registry.create();
    registry.emplace<BoxColliderComponent>(bare);
    WorldShapes shapes;
    CHECK_MSG(DebugDraw::EmitColliderOf(registry, shapes, bare) == 0 && shapes.Empty(), "an entity with a collider and no world transform draws nothing");
    const entt::entity gone = registry.create();
    registry.destroy(gone);
    CHECK_MSG(DebugDraw::EmitColliderOf(registry, shapes, gone) == 0, "nor does one that was destroyed");
}

void testTheCirclesOfAnOutlineAreChains() {
    // Every circle is a ring of lines each starting where the last ended and the last ending where the first began (a fan from one point would
    // still lie on the surface and would be a different drawing), and so is each half circle of a cap, from one side of the capsule to the other.
    ColliderGeometry::World shape;
    shape.centre = glm::vec3(1.0f, 2.0f, 3.0f);
    shape.halfExtent = glm::vec3(1.0f);
    shape.radius = 0.5f;
    shape.halfHeight = 1.5f;
    shape.halfSegment = 1.0f;

    shape.kind = Kind::Sphere;
    std::vector<ColliderEdit::Segment> lines;
    ColliderEdit::OutlineOf(shape, lines);
    CHECK_EQ(static_cast<int>(lines.size()), 72);
    for (int ring = 0; ring < 3; ++ring) {
        for (int i = 0; i < 24; ++i) {
            const ColliderEdit::Segment& here = lines[static_cast<size_t>(ring * 24 + i)];
            const ColliderEdit::Segment& next = lines[static_cast<size_t>(ring * 24 + (i + 1) % 24)];
            CHECK_MSG(near3(here.b, next.a, 1e-5f), "a ring's line ends where the next begins, and the last where the first began");
            CHECK_MSG(std::fabs(glm::length(here.b - here.a) - 2.0f * shape.radius * std::sin(3.14159265f / 24.0f)) < 1e-4f, "each is a chord of the circle's own angle");
        }
    }

    shape.kind = Kind::Capsule;
    lines.clear();
    ColliderEdit::OutlineOf(shape, lines);
    // Two rings of 24, four side lines, then four half circles of 12.
    for (int ring = 0; ring < 2; ++ring) {
        for (int i = 0; i < 24; ++i) {
            CHECK_MSG(near3(lines[static_cast<size_t>(ring * 24 + i)].b, lines[static_cast<size_t>(ring * 24 + (i + 1) % 24)].a, 1e-5f), "a capsule's ring chains too");
        }
    }
    for (int arc = 0; arc < 4; ++arc) {
        const size_t first = static_cast<size_t>(52 + arc * 12);
        for (int i = 0; i + 1 < 12; ++i) CHECK_MSG(near3(lines[first + static_cast<size_t>(i)].b, lines[first + static_cast<size_t>(i + 1)].a, 1e-5f), "and so does each cap's half circle");
        CHECK_MSG(glm::length(lines[first].a - lines[first + 11].b) > 0.99f * 2.0f * shape.radius, "from one side of the capsule to the other");
    }
}

void testHandlesAreOnTheFacesTheSolverCollidesWith() {
    // Every Face handle of a rotated, non-uniformly scaled, parented box with an offset centre sits on a face the solver collides with:
    // a probe 0.01 outside it, along the handle's direction, touches nothing and one 0.01 inside does.
    entt::registry registry;
    freeSpace(registry);
    const entt::entity parent = addTransformed(registry, glm::vec3(1.0f, 2.0f, 3.0f), glm::vec3(0.2f, 0.5f, -0.3f), glm::vec3(1.5f));
    const entt::entity box = addTransformed(registry, glm::vec3(0.3f, 0.4f, -0.2f), glm::vec3(0.1f, 0.4f, -0.3f), glm::vec3(1.0f, 2.0f, 0.5f), parent);
    BoxColliderComponent& collider = registry.emplace<BoxColliderComponent>(box);
    collider.size = glm::vec3(1.0f, 1.5f, 2.0f);
    collider.center = glm::vec3(0.2f, -0.1f, 0.3f);
    TransformSystem::UpdateWorldTransforms(registry);

    const CameraComponent camera = cameraAt(glm::vec3(8.0f, 9.0f, 14.0f), glm::vec3(1.0f, 2.0f, 3.0f), false);
    const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, box, camera, false);
    CHECK_MSG(handles.size() >= 3, "the camera sees at least three faces' handles (" + std::to_string(handles.size()) + ")");
    for (const ColliderEdit::Handle& handle : handles) {
        CHECK(handle.role == ColliderEdit::Handle::Role::Face);
        CHECK_NEAR(glm::length(handle.direction), 1.0f);
        holdSurfacePointToTheSolver(registry, box, handle.position, handle.direction,
                                    "face " + std::to_string(handle.axis) + (handle.sign > 0 ? "+" : "-"));
    }
}

// ---- The outline is the shape the solver collides with ----

struct Shape {
    Kind kind;
    bool trigger;
};

void testTheDrawnShapeIsTheShapeTheSolverCollides() {
    // For random transforms and parents, in a world with no gravity, with the shape solid and as a trigger: every point of the outline the
    // editor draws (the midpoint and both ends of every line) is on the surface of the shape the description gives, and a small dynamic
    // probe 0.01 outside it touches nothing in one real physics step and one 0.01 inside touches the collider. The probe is the contact
    // list's witness: PhysicsSystem::Raycast is only a box and would not prove the narrow phase.
    Lcg rng;
    int pointsChecked = 0;
    for (const Shape shapeUnderTest : {Shape{Kind::Box, false}, Shape{Kind::Box, true}, Shape{Kind::Sphere, false}, Shape{Kind::Sphere, true},
                                       Shape{Kind::Capsule, false}, Shape{Kind::Capsule, true}}) {
        for (int trial = 0; trial < 4; ++trial) {
            entt::registry registry;
            freeSpace(registry);
            // Every draw in a statement of its own and in order: the stream is the same on every compiler.
            const glm::vec3 parentPosition = rng.vec3(-3.0f, 3.0f);
            const glm::vec3 parentRotation = rng.vec3(-1.0f, 1.0f);
            const glm::vec3 parentScale(rng.range(0.7f, 1.6f));
            const entt::entity parent = addTransformed(registry, parentPosition, parentRotation, parentScale);
            const glm::vec3 position = rng.vec3(-1.0f, 1.0f);
            const glm::vec3 rotation = rng.vec3(-1.5f, 1.5f);
            const glm::vec3 scale = rng.vec3(0.6f, 2.0f);
            const entt::entity entity = addTransformed(registry, position, rotation, scale, parent);
            const glm::vec3 center = rng.vec3(-0.3f, 0.3f);
            switch (shapeUnderTest.kind) {
            case Kind::Box: {
                BoxColliderComponent& c = registry.emplace<BoxColliderComponent>(entity);
                c.size = rng.vec3(0.5f, 2.0f);
                c.center = center;
                c.isTrigger = shapeUnderTest.trigger;
                break;
            }
            case Kind::Sphere: {
                SphereColliderComponent& c = registry.emplace<SphereColliderComponent>(entity);
                c.radius = rng.range(0.4f, 1.2f);
                c.center = center;
                c.isTrigger = shapeUnderTest.trigger;
                break;
            }
            default: {
                CapsuleColliderComponent& c = registry.emplace<CapsuleColliderComponent>(entity);
                c.radius = rng.range(0.3f, 0.7f);
                c.height = rng.range(1.5f, 3.0f);
                c.center = center;
                c.isTrigger = shapeUnderTest.trigger;
                break;
            }
            }
            TransformSystem::UpdateWorldTransforms(registry);

            const ColliderGeometry::World shape = describe(registry, entity);
            CHECK_MSG(shape.kind == shapeUnderTest.kind && shape.isTrigger == shapeUnderTest.trigger, "the description is of the shape and says whether it is a trigger");
            std::vector<ColliderEdit::Segment> outline;
            CHECK(ColliderEdit::Outline(registry, entity, shape.kind, outline));
            CHECK_MSG(outline.size() >= 12, "an outline of at least a box's twelve lines");

            // The control that the probe can tell: at the centre it touches, far away it does not, whichever way the shape is.
            CHECK_MSG(probeContacts(registry, entity, shape.centre) >= 1, "a probe at the centre touches the collider");
            CHECK_MSG(probeContacts(registry, entity, shape.centre + glm::vec3(40.0f, 0.0f, 0.0f)) == 0, "and one far away does not");

            const std::string name = std::string(shapeUnderTest.kind == Kind::Box ? "box" : shapeUnderTest.kind == Kind::Sphere ? "sphere" : "capsule") +
                                     (shapeUnderTest.trigger ? " trigger" : " solid") + " trial " + std::to_string(trial);
            // The ends of every line are vertices of the outline and lie on the surface. A line that is straight ON the surface (a box's edge,
            // a capsule's side line) has its midpoint on it too; the chord of a polygonal circle does not (it is inside the circle by a
            // fraction of a percent of the radius), so a round line's midpoint is not a sample.
            for (const ColliderEdit::Segment& line : outline) {
                std::vector<glm::vec3> samples{line.a, line.b};
                const bool straightOnTheSurface =
                    shapeUnderTest.kind == Kind::Box ||
                    (shapeUnderTest.kind == Kind::Capsule && std::fabs(glm::dot(glm::normalize(line.b - line.a), shape.axes[1])) > 0.9999f);
                if (straightOnTheSurface) samples.push_back((line.a + line.b) * 0.5f);
                for (const glm::vec3& point : samples) {
                    glm::vec3 normal(0.0f);
                    const bool on = surfaceNormal(shape, point, normal);
                    CHECK_MSG(on, name + ": a point of the outline is not on the shape's surface");
                    if (!on) continue;
                    holdSurfacePointToTheSolver(registry, entity, point, normal, name);
                    ++pointsChecked;
                }
            }
        }
    }
    CHECK_MSG(pointsChecked > 1200, "the equivalence was asked over " + std::to_string(pointsChecked) + " points");
}

void testTheOutlinesLieOnTheSameSurfaceAsTheDebugView() {
    // Two outlines of one shape - this tool's and the physics debug view's (S22a) - must lie on one surface, or one of them lies. The
    // debug view's lines are held to the solver by test_debugdraw, this tool's by the case above; this one holds them to EACH OTHER, so
    // that the three twins (the solver, DebugDraw, ColliderGeometry) cannot drift apart one at a time.
    entt::registry registry;
    const entt::entity parent = addTransformed(registry, glm::vec3(1.0f, 2.0f, 3.0f), glm::vec3(0.2f, 0.5f, -0.3f), glm::vec3(1.5f));
    std::vector<entt::entity> shapes;
    {
        const entt::entity e = addTransformed(registry, glm::vec3(0.3f, 0.4f, -0.2f), glm::vec3(0.1f, 0.4f, -0.3f), glm::vec3(1.0f, 2.0f, 0.5f), parent);
        BoxColliderComponent& c = registry.emplace<BoxColliderComponent>(e);
        c.size = glm::vec3(1.0f, 1.5f, 2.0f);
        c.center = glm::vec3(0.2f, -0.1f, 0.3f);
        shapes.push_back(e);
    }
    {
        const entt::entity e = addTransformed(registry, glm::vec3(-1.0f, 0.0f, 1.0f), glm::vec3(0.3f, 0.2f, 0.1f), glm::vec3(1.0f, 3.0f, 2.0f));
        SphereColliderComponent& c = registry.emplace<SphereColliderComponent>(e);
        c.radius = 0.5f;
        c.center = glm::vec3(0.1f, 0.2f, -0.1f);
        shapes.push_back(e);
    }
    {
        const entt::entity e = addTransformed(registry, glm::vec3(-1.0f, 0.5f, 0.0f), glm::vec3(0.3f, 0.1f, 0.6f), glm::vec3(1.5f, 2.0f, 1.0f));
        CapsuleColliderComponent& c = registry.emplace<CapsuleColliderComponent>(e);
        c.radius = 0.4f;
        c.height = 2.0f;
        c.center = glm::vec3(0.1f, 0.2f, 0.0f);
        shapes.push_back(e);
    }
    TransformSystem::UpdateWorldTransforms(registry);

    for (const entt::entity entity : shapes) {
        const ColliderGeometry::World shape = describe(registry, entity);
        WorldShapes drawn;
        DebugDrawSettings settings;
        settings.colliders = true;
        DebugDraw::EmitColliderOf(registry, drawn, entity, settings);
        CHECK_MSG(!drawn.OverlayVertices().empty(), "the debug view drew the shape");
        for (const WorldShapes::Vertex& vertex : drawn.OverlayVertices()) {
            glm::vec3 normal(0.0f);
            CHECK_MSG(surfaceNormal(shape, vertex.position, normal), "a vertex the debug view drew is on the surface the editor's description gives");
        }
        std::vector<ColliderEdit::Segment> mine;
        CHECK(ColliderEdit::Outline(registry, entity, shape.kind, mine));
        for (const ColliderEdit::Segment& line : mine) {
            glm::vec3 normal(0.0f);
            CHECK_MSG(surfaceNormal(shape, line.a, normal) && surfaceNormal(shape, line.b, normal), "and this tool's outline is on it too");
        }
    }
}

// ---- Hull and heightfield: outline only ----

void testAHullAndAFieldHaveAnOutlineAndNoHandles() {
    entt::registry registry;
    freeSpace(registry);
    const entt::entity hull = addTransformed(registry, glm::vec3(2.0f, 1.0f, -1.0f), glm::vec3(0.3f, -0.5f, 0.2f), glm::vec3(1.2f, 0.8f, 1.5f));
    registry.emplace<ConvexHullColliderComponent>(hull).sourcePath = "assets/models/monument.gltf";
    const entt::entity field = addTransformed(registry, glm::vec3(-6.0f, 0.0f, 0.0f));
    HeightfieldColliderComponent& terrain = registry.emplace<HeightfieldColliderComponent>(field);
    terrain.width = 17;
    terrain.depth = 17;
    TransformSystem::UpdateWorldTransforms(registry);

    // The outline is the debug view's own for that entity.
    for (const entt::entity entity : {hull, field}) {
        std::vector<ColliderEdit::Segment> outline;
        const Kind kind = ColliderEdit::Effective(registry, entity);
        CHECK_MSG(ColliderEdit::Outline(registry, entity, kind, outline) && !outline.empty(), "an outline for a hull and for a field");
        WorldShapes drawn;
        DebugDrawSettings settings;
        settings.colliders = true;
        const uint32_t lines = DebugDraw::EmitColliderOf(registry, drawn, entity, settings);
        CHECK_MSG(lines == outline.size(), "the same lines the debug view draws for the entity (" + std::to_string(lines) + " against " + std::to_string(outline.size()) + ")");
        CHECK_MSG(ColliderEdit::HandlesFor(registry, entity, cameraAt(glm::vec3(0.0f, 3.0f, 10.0f), glm::vec3(0.0f), false), false).empty(), "and no handles");
    }
    std::vector<ColliderEdit::Segment> nothing;
    CHECK_MSG(!ColliderEdit::Outline(registry, hull, Kind::Box, nothing) && nothing.empty(), "an entity that has no collider of that kind has no outline of it");
    CHECK_MSG(!ColliderEdit::Outline(registry, hull, Kind::None, nothing), "and None has none");
    CHECK_MSG(DebugDraw::EmitColliderOf(registry, *std::make_unique<WorldShapes>(), entt::null) == 0, "no entity, no lines");
}

void testASegmentIsCutToTheRectangle() {
    const glm::vec2 low(100.0f, 50.0f);
    const glm::vec2 high(900.0f, 650.0f);
    glm::vec2 a;
    glm::vec2 b;

    a = glm::vec2(200.0f, 100.0f);
    b = glm::vec2(300.0f, 400.0f);
    CHECK_MSG(ColliderEdit::ClipSegmentToRect(a, b, low, high) && a == glm::vec2(200.0f, 100.0f) && b == glm::vec2(300.0f, 400.0f), "inside: untouched");

    a = glm::vec2(0.0f, 350.0f);
    b = glm::vec2(500.0f, 350.0f);
    CHECK_MSG(ColliderEdit::ClipSegmentToRect(a, b, low, high) && std::fabs(a.x - 100.0f) < 1e-3f && a.y == 350.0f && b == glm::vec2(500.0f, 350.0f),
              "leaving across the left edge: cut there, the other end kept");

    a = glm::vec2(-5000.0f, 350.0f);
    b = glm::vec2(5000.0f, 350.0f);
    CHECK_MSG(ColliderEdit::ClipSegmentToRect(a, b, low, high) && std::fabs(a.x - 100.0f) < 1e-3f && std::fabs(b.x - 900.0f) < 1e-3f, "across the whole rectangle: cut at both");

    a = glm::vec2(0.0f, 0.0f);
    b = glm::vec2(1000.0f, 700.0f);
    CHECK_MSG(ColliderEdit::ClipSegmentToRect(a, b, low, high) && a.x >= 100.0f - 1e-3f && a.y >= 50.0f - 1e-3f && b.x <= 900.0f + 1e-3f && b.y <= 650.0f + 1e-3f,
              "a diagonal: both ends on the rectangle or inside it");

    // Wholly outside: refused, on each side, whether the segment is parallel to that side or not.
    for (const auto& outside : {std::pair<glm::vec2, glm::vec2>{{0.0f, 0.0f}, {50.0f, 700.0f}},          // left of it, running down
                                std::pair<glm::vec2, glm::vec2>{{950.0f, 0.0f}, {1000.0f, 700.0f}},      // right of it
                                std::pair<glm::vec2, glm::vec2>{{0.0f, 10.0f}, {1000.0f, 20.0f}},        // above it, running across
                                std::pair<glm::vec2, glm::vec2>{{0.0f, 680.0f}, {1000.0f, 690.0f}},      // below it
                                std::pair<glm::vec2, glm::vec2>{{0.0f, 0.0f}, {0.0f, 700.0f}},           // parallel to the left edge and outside it
                                std::pair<glm::vec2, glm::vec2>{{0.0f, 20.0f}, {1000.0f, 20.0f}},        // parallel to the top edge and outside it
                                std::pair<glm::vec2, glm::vec2>{{0.0f, 600.0f}, {300.0f, 800.0f}}}) {    // a diagonal that misses the corner
        a = outside.first;
        b = outside.second;
        CHECK_MSG(!ColliderEdit::ClipSegmentToRect(a, b, low, high), "a segment wholly outside is refused");
    }
    // A point.
    a = b = glm::vec2(500.0f, 300.0f);
    CHECK_MSG(ColliderEdit::ClipSegmentToRect(a, b, low, high), "a point inside is kept");
    a = b = glm::vec2(5.0f, 300.0f);
    CHECK_MSG(!ColliderEdit::ClipSegmentToRect(a, b, low, high), "and one outside is not");
}

void testResetCenterAndWrongKindHandles() {
    entt::registry registry;
    const entt::entity ball = addTransformed(registry, glm::vec3(0.0f));
    SphereColliderComponent& sphere = registry.emplace<SphereColliderComponent>(ball);
    sphere.center = glm::vec3(1.0f, 2.0f, 3.0f);
    const entt::entity pill = addTransformed(registry, glm::vec3(5.0f, 0.0f, 0.0f));
    CapsuleColliderComponent& capsule = registry.emplace<CapsuleColliderComponent>(pill);
    capsule.center = glm::vec3(1.0f, 2.0f, 3.0f);
    TransformSystem::UpdateWorldTransforms(registry);

    CHECK(ColliderEdit::ResetCenter(registry, ball, Kind::Sphere) && sphere.center == glm::vec3(0.0f));
    CHECK(ColliderEdit::ResetCenter(registry, pill, Kind::Capsule) && capsule.center == glm::vec3(0.0f));
    CHECK_MSG(!ColliderEdit::ResetCenter(registry, ball, Kind::Capsule) && !ColliderEdit::ResetCenter(registry, ball, Kind::Hull) &&
                  !ColliderEdit::ResetCenter(registry, entt::null, Kind::Box),
              "no centre to reset: false");

    // A handle for a kind the entity's collider is not: refused. A capsule's end on a sphere, a radius on a box, a face on a capsule.
    const CameraComponent camera = cameraAt(glm::vec3(2.0f, 1.0f, 14.0f), glm::vec3(2.0f, 0.0f, 0.0f), false);
    ColliderEdit::Handle end;
    end.role = ColliderEdit::Handle::Role::CapEnd;
    end.axis = 1;
    end.sign = 1;
    end.position = glm::vec3(0.0f, 1.0f, 0.0f);
    end.direction = glm::vec3(0.0f, 1.0f, 0.0f);
    CHECK_MSG(!ColliderEdit::BeginDrag(registry, ball, end, rayThrough(camera, end.position)).valid, "a capsule's end is not a sphere's handle");
    ColliderEdit::Handle radius;
    radius.role = ColliderEdit::Handle::Role::Radius;
    radius.position = glm::vec3(0.0f, 0.0f, 0.0f);
    radius.normal = glm::vec3(0.0f, 0.0f, 1.0f);
    const entt::entity box = addTransformed(registry, glm::vec3(0.0f));
    registry.emplace<BoxColliderComponent>(box);
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK_MSG(!ColliderEdit::BeginDrag(registry, box, radius, rayThrough(camera, glm::vec3(0.0f))).valid, "a radius is not a box's handle");
    CHECK_MSG(!ColliderEdit::BeginDrag(registry, box, end, rayThrough(camera, glm::vec3(0.0f, 0.5f, 0.0f))).valid, "nor is a capsule's end");
    // And an entity with no collider at all, or one that is gone.
    const entt::entity plain = addTransformed(registry, glm::vec3(0.0f));
    CHECK(!ColliderEdit::BeginDrag(registry, plain, end, rayThrough(camera, end.position)).valid);
    CHECK(!ColliderEdit::BeginDrag(registry, entt::null, end, rayThrough(camera, end.position)).valid);
}

void testAShadowedHullHasNoOutline() {
    // The outline of a hull is the debug view's, which draws the collider the solver uses: under a Box the hull is not that collider, so there is no
    // outline of it to ask for.
    entt::registry registry;
    const entt::entity entity = addTransformed(registry, glm::vec3(0.0f));
    registry.emplace<BoxColliderComponent>(entity);
    registry.emplace<ConvexHullColliderComponent>(entity).sourcePath = "assets/models/monument.gltf";
    TransformSystem::UpdateWorldTransforms(registry);
    std::vector<ColliderEdit::Segment> lines;
    CHECK_MSG(!ColliderEdit::Outline(registry, entity, Kind::Hull, lines) && lines.empty(), "a shadowed hull is not outlined");
    CHECK_MSG(ColliderEdit::Outline(registry, entity, Kind::Box, lines) && lines.size() == 12, "the box that shadows it is");
}

// ---- Fit and reset ----

void testFitToBoundsClampsThinAxesAndKeepsDepthIn2D() {
    entt::registry registry;
    const entt::entity entity = addTransformed(registry, glm::vec3(0.0f));
    BoxColliderComponent& box = registry.emplace<BoxColliderComponent>(entity);
    box.size = glm::vec3(5.0f);
    box.center = glm::vec3(0.0f, 0.0f, 0.7f);

    // A Quad: two units across, one tall, no depth, centred half a unit up and left.
    const glm::vec3 low(-1.5f, 0.0f, 0.0f);
    const glm::vec3 high(0.5f, 1.0f, 0.0f);
    CHECK(ColliderEdit::FitToBounds(registry, entity, low, high, false));
    CHECK_NEAR(box.size.x, 2.0f);
    CHECK_NEAR(box.size.y, 1.0f);
    CHECK_MSG(box.size.z == ColliderEdit::kMinSize, "a Quad's zero depth becomes 0.01 in 3D");
    CHECK_NEAR(box.center.x, -0.5f);
    CHECK_NEAR(box.center.y, 0.5f);
    CHECK_NEAR(box.center.z, 0.0f);

    // The 2D view leaves the depth, size and centre both, alone.
    box.size = glm::vec3(5.0f, 5.0f, 3.0f);
    box.center = glm::vec3(0.0f, 0.0f, 0.7f);
    CHECK(ColliderEdit::FitToBounds(registry, entity, low, high, true));
    CHECK_NEAR(box.size.x, 2.0f);
    CHECK_NEAR(box.size.y, 1.0f);
    CHECK_MSG(sameBits(box.size.z, 3.0f) && sameBits(box.center.z, 0.7f), "keepDepth leaves the z size and centre exactly as they were");
    CHECK_NEAR(box.center.x, -0.5f);

    // A sphere takes half the largest extent (not counting Z when the depth is kept), a capsule half the larger of X and Z and the Y extent.
    entt::registry other;
    const entt::entity ball = addTransformed(other, glm::vec3(0.0f));
    SphereColliderComponent& sphere = other.emplace<SphereColliderComponent>(ball);
    CHECK(ColliderEdit::FitToBounds(other, ball, glm::vec3(-1.0f, -0.5f, -3.0f), glm::vec3(1.0f, 0.5f, 3.0f), false));
    CHECK_NEAR(sphere.radius, 3.0f);
    CHECK(ColliderEdit::FitToBounds(other, ball, glm::vec3(-1.0f, -0.5f, -3.0f), glm::vec3(1.0f, 0.5f, 3.0f), true));
    CHECK_NEAR(sphere.radius, 1.0f);
    CHECK(ColliderEdit::FitToBounds(other, ball, glm::vec3(0.0f), glm::vec3(0.0f), false));
    CHECK_MSG(sphere.radius == ColliderEdit::kMinSize, "an empty bounds clamps to 0.01");

    const entt::entity pill = addTransformed(other, glm::vec3(0.0f));
    CapsuleColliderComponent& capsule = other.emplace<CapsuleColliderComponent>(pill);
    CHECK(ColliderEdit::FitToBounds(other, pill, glm::vec3(-0.4f, 0.0f, -0.6f), glm::vec3(0.4f, 1.8f, 0.6f), false));
    CHECK_NEAR(capsule.radius, 0.6f);
    CHECK_NEAR(capsule.height, 1.8f);
    CHECK_NEAR(capsule.center.y, 0.9f);

    // The explicit kind fits a SHADOWED collider, and an entity without the kind is refused.
    other.emplace<BoxColliderComponent>(pill);
    CHECK(ColliderEdit::Effective(other, pill) == Kind::Box);
    CHECK(ColliderEdit::FitToBounds(other, pill, Kind::Capsule, glm::vec3(-1.0f, 0.0f, -1.0f), glm::vec3(1.0f, 4.0f, 1.0f), false));
    CHECK_NEAR(capsule.radius, 1.0f);
    CHECK(!ColliderEdit::FitToBounds(other, pill, Kind::Sphere, low, high, false));
    CHECK(!ColliderEdit::FitToBounds(other, other.create(), low, high, false));

    // Reset center.
    box.center = glm::vec3(1.0f, 2.0f, 3.0f);
    CHECK(ColliderEdit::ResetCenter(registry, entity, Kind::Box));
    CHECK_MSG(box.center == glm::vec3(0.0f), "the centre is back at the origin");
    CHECK(!ColliderEdit::ResetCenter(registry, entity, Kind::Sphere));
}

// ---- Undo ----

void testAHandleDragIsOneUndoStep() {
    entt::registry registry;
    const entt::entity box = addTransformed(registry, glm::vec3(0.5f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 0.4f), glm::vec3(2.0f, 1.0f, 1.0f));
    registry.emplace<TagComponent>(box, "Crate");
    BoxColliderComponent& collider = registry.emplace<BoxColliderComponent>(box);
    collider.size = glm::vec3(1.1f, 1.3f, 0.9f);
    collider.center = glm::vec3(0.17f, -0.31f, 0.05f);
    TransformSystem::UpdateWorldTransforms(registry);

    EditHistory history;
    history.Reset(registry);
    const glm::vec3 originalSize = collider.size;
    const glm::vec3 originalCenter = collider.center;

    const CameraComponent camera = cameraAt(glm::vec3(1.0f, 0.5f, 12.0f), glm::vec3(0.5f, 0.0f, 0.0f), false);
    const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, box, camera, false);
    const ColliderEdit::Handle* plus = findHandle(handles, ColliderEdit::Handle::Role::Face, 0, 1);
    CHECK(plus != nullptr);
    if (plus == nullptr) return;
    const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, box, *plus, rayThrough(camera, plus->position));
    int written = 0;
    for (int frame = 1; frame <= 60; ++frame) {
        // Sixty mouse positions along a wobbling path out to 0.9 and back to 0.6.
        const float distance = 0.9f * static_cast<float>(frame) / 60.0f + 0.05f * std::sin(static_cast<float>(frame));
        if (ColliderEdit::ApplyDrag(registry, box, state, rayThrough(camera, plus->position + plus->direction * distance))) ++written;
    }
    CHECK_EQ(written, 60);
    CHECK_MSG(!sameBits(collider.size.x, originalSize.x), "the drag changed the size");

    CHECK_MSG(history.CommitIfChanged(registry), "the release is one change");
    CHECK_EQ(history.UndoDepth(), size_t{1});
    CHECK_MSG(!history.CommitIfChanged(registry), "and a second commit finds nothing more");

    CHECK(history.Undo(registry));
    entt::entity restored = entt::null;
    for (const entt::entity e : registry.view<BoxColliderComponent>()) restored = e;
    CHECK(restored != entt::null);
    if (restored == entt::null) return;
    const BoxColliderComponent& back = registry.get<BoxColliderComponent>(restored);
    CHECK_MSG(sameBits(back.size.x, originalSize.x) && sameBits(back.size.y, originalSize.y) && sameBits(back.size.z, originalSize.z) &&
                  sameBits(back.center.x, originalCenter.x) && sameBits(back.center.y, originalCenter.y) && sameBits(back.center.z, originalCenter.z),
              "undo gives back the original size and centre to the bit");
    CHECK_EQ(history.UndoDepth(), size_t{0});
}

void testAClickOnAHandleIsNoUndoStep() {
    // The history compares the scene as text after a drag, so a click that rewrote a radius by one bit would be an undo step and a dirty scene
    // for nothing. The radii are ones for which (radius x scale) / scale is not the radius, which is about one in seven at this scale.
    int steps = 0;
    int clicked = 0;
    for (int i = 1; i <= 60; ++i) {
        entt::registry registry;
        const entt::entity ball = addTransformed(registry, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(1.56512f, 1.0f, 1.0f));
        registry.emplace<TagComponent>(ball, "Ball");
        registry.emplace<SphereColliderComponent>(ball).radius = static_cast<float>(i) * 0.013f;
        TransformSystem::UpdateWorldTransforms(registry);
        EditHistory history;
        history.Reset(registry);
        const CameraComponent camera = cameraAt(glm::vec3(1.0f, 0.5f, 12.0f), glm::vec3(0.0f), false);
        const std::vector<ColliderEdit::Handle> handles = ColliderEdit::HandlesFor(registry, ball, camera, false);
        const ColliderEdit::Handle* radius = findRadius(handles);
        CHECK(radius != nullptr);
        if (radius == nullptr) continue;
        const Ray ray = rayThrough(camera, radius->position);
        const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, ball, *radius, ray);
        CHECK(state.valid);
        CHECK(ColliderEdit::ApplyDrag(registry, ball, state, ray));
        ++clicked;
        if (history.CommitIfChanged(registry)) ++steps;
    }
    CHECK_EQ(clicked, 60);
    CHECK_MSG(steps == 0, "a click on a sphere's radius handle is no undo step (" + std::to_string(steps) + " of 60 were)");
}

// ---- The ImGui layer, through a headless context ----
//
// ColliderGizmo submits no ImGui item and writes into the window's draw list, so what it drew is what is in ImDrawData after the frame,
// and the mouse it reads is the one the context was fed. The checks are on that: the colours of what was drawn (the card's: Good for a
// solid collider, Warn for a trigger, TextDim for one that is switched off, the shadowed ones dim), where the vertices are (inside the
// viewport, finite, whatever the camera is doing), and the drag the events make - which component moved by how much, who owns the
// pointer, and that the real undo stack takes one step.

struct HeadlessImGui {
    HeadlessImGui() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 720.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        // Every queued event in the next frame, and not one change per frame: a press and the move before it are one frame's input.
        io.ConfigInputTrickleEventQueue = false;
        io.AddFocusEvent(true);
    }
    ~HeadlessImGui() { ImGui::DestroyContext(); }
    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;
};

struct Frame {
    std::vector<ImDrawVert> vertices;
    std::vector<uint32_t> indices;   // into `vertices`, three to a triangle
    std::vector<ImVec4> clipRects;   // of every draw command that draws something
};

// One frame with the gizmo drawing into a window that covers the viewport rectangle, as the editor's Viewport window does.
Frame runFrame(ColliderGizmo& gizmo, entt::registry& registry, entt::entity selected, const CameraComponent& camera, bool editing, bool hovered,
               bool windowCoversTheDisplay = false, const glm::vec2* itemAt = nullptr) {
    ImGui::NewFrame();
    // Normally the window IS the viewport, as the editor's is (the image fills it). `windowCoversTheDisplay` makes the window larger than the
    // viewport, so that what the gizmo itself restricts to the viewport can be told from what the window restricts.
    ImGui::SetNextWindowPos(windowCoversTheDisplay ? ImVec2(0.0f, 0.0f) : ImVec2(kViewPos.x, kViewPos.y));
    ImGui::SetNextWindowSize(windowCoversTheDisplay ? ImVec2(1280.0f, 720.0f) : ImVec2(kViewSize.x, kViewSize.y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::Begin("Viewport", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoBackground);   // the editor's viewport is covered by the image: no window colour is seen
    const int clipStackBefore = ImGui::GetWindowDrawList()->_ClipRectStack.Size;
    // An item of the window under the pointer, submitted before the gizmo as a floating widget over the viewport is: a press on it makes it the active item.
    if (itemAt != nullptr) {
        ImGui::SetCursorScreenPos(ImVec2(itemAt->x - 20.0f, itemAt->y - 20.0f));
        ImGui::InvisibleButton("widget over the viewport", ImVec2(40.0f, 40.0f));
    }
    gizmo.Draw(registry, selected, camera, ImVec2(kViewPos.x, kViewPos.y), ImVec2(kViewSize.x, kViewSize.y), editing, hovered);
    CHECK_MSG(ImGui::GetWindowDrawList()->_ClipRectStack.Size == clipStackBefore, "the gizmo leaves the draw list's clip rectangles as it found them");
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::Render();

    Frame frame;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int n = 0; n < data->CmdListsCount; ++n) {
        const ImDrawList* list = data->CmdLists[n];
        for (const ImDrawCmd& command : list->CmdBuffer) {
            if (command.ElemCount > 0) frame.clipRects.push_back(command.ClipRect);
        }
        const uint32_t base = static_cast<uint32_t>(frame.vertices.size());
        frame.vertices.insert(frame.vertices.end(), list->VtxBuffer.Data, list->VtxBuffer.Data + list->VtxBuffer.Size);
        for (int i = 0; i < list->IdxBuffer.Size; ++i) frame.indices.push_back(base + list->IdxBuffer.Data[i]);
    }
    return frame;
}

// Vertices of `colour`'s RGB whose alpha is in [low, high]. The anti-aliased fringe of a line is the same RGB at alpha 0, and a dim
// line is the same RGB at a quarter of the alpha, which is what separates them from a bright one.
size_t countColour(const Frame& frame, const ImVec4& colour, int low = 200, int high = 255) {
    const ImU32 want = ImGui::ColorConvertFloat4ToU32(colour) & 0x00FFFFFFu;
    size_t count = 0;
    for (const ImDrawVert& vertex : frame.vertices) {
        const int alpha = static_cast<int>(vertex.col >> IM_COL32_A_SHIFT) & 0xFF;
        if ((vertex.col & 0x00FFFFFFu) == want && alpha >= low && alpha <= high) ++count;
    }
    return count;
}

entt::entity addGizmoBox(entt::registry& registry, const std::string& name = "Crate") {
    const entt::entity parent = addTransformed(registry, glm::vec3(1.0f, 2.0f, -1.0f), glm::vec3(0.0f), glm::vec3(1.5f));
    const entt::entity box = addTransformed(registry, glm::vec3(0.4f, -0.3f, 0.2f), glm::vec3(0.0f, 0.0f, glm::radians(30.0f)),
                                            glm::vec3(2.0f, 1.0f, 1.0f), parent);
    registry.emplace<TagComponent>(box, name);
    BoxColliderComponent& collider = registry.emplace<BoxColliderComponent>(box);
    collider.size = glm::vec3(1.0f, 1.4f, 0.8f);
    collider.center = glm::vec3(0.15f, -0.1f, 0.2f);
    TransformSystem::UpdateWorldTransforms(registry);
    return box;
}

void testTheGizmoDrawsTheOutlineInTheCollidersColour() {
    HeadlessImGui imgui;
    entt::registry registry;
    const entt::entity box = addGizmoBox(registry);
    const CameraComponent camera = cameraAt(glm::vec3(1.5f, 2.2f, 14.0f), glm::vec3(1.5f, 2.2f, 0.0f), false);
    ColliderGizmo gizmo;

    Frame frame = runFrame(gizmo, registry, box, camera, true, false);
    CHECK_MSG(countColour(frame, Brand::Good) > 0, "a solid collider is drawn in Brand::Good");
    CHECK_MSG(countColour(frame, Brand::Warn) == 0 && countColour(frame, Brand::TextDim) == 0, "and in no other outline colour");
    CHECK_MSG(countColour(frame, Brand::Amber) == 0, "nothing is lit with the pointer away");
    CHECK_MSG(gizmo.Handles().size() >= 3, "and the faces the camera sees have handles (" + std::to_string(gizmo.Handles().size()) + ")");
    CHECK_MSG(countColour(frame, Brand::Text) > 0, "drawn as squares in Brand::Text");
    CHECK_MSG(!gizmo.OwnsPointer() && !gizmo.Dragging() && gizmo.HoveredHandle() == -1, "the tool owns nothing until a handle is under the pointer");

    registry.get<BoxColliderComponent>(box).isTrigger = true;
    frame = runFrame(gizmo, registry, box, camera, true, false);
    CHECK_MSG(countColour(frame, Brand::Warn) > 0 && countColour(frame, Brand::Good) == 0, "a trigger is Brand::Warn and not Good");
    registry.get<BoxColliderComponent>(box).isTrigger = false;

    // Switched off (card S5): the collider is not in the world, and its outline is dim.
    Activation::SetActive(registry, box, false);
    frame = runFrame(gizmo, registry, box, camera, true, false);
    CHECK_MSG(countColour(frame, Brand::TextDim) > 0 && countColour(frame, Brand::Good) == 0, "an inactive entity's collider is Brand::TextDim");
    Activation::SetActive(registry, box, true);

    // A collider the solver ignores is drawn, dimmed: the sphere under the box is Warn at a third of the alpha; the box is Good at full.
    SphereColliderComponent& shadowed = registry.emplace<SphereColliderComponent>(box);
    shadowed.radius = 0.6f;
    shadowed.isTrigger = true;
    frame = runFrame(gizmo, registry, box, camera, true, false);
    CHECK_MSG(countColour(frame, Brand::Good) > 0, "the collider that collides is bright");
    CHECK_MSG(countColour(frame, Brand::Warn, 40, 120) > 0 && countColour(frame, Brand::Warn, 200, 255) == 0,
              "and the one the solver ignores is the same colour dimmed, not bright");
    registry.remove<SphereColliderComponent>(box);

    // Nothing selected, and a selection that no longer exists: nothing drawn, nothing owned, no crash.
    frame = runFrame(gizmo, registry, entt::null, camera, true, true);
    CHECK_MSG(countColour(frame, Brand::Good) == 0 && gizmo.Handles().empty() && !gizmo.OwnsPointer(), "nothing selected draws nothing");
    const entt::entity gone = registry.create();
    registry.destroy(gone);
    frame = runFrame(gizmo, registry, gone, camera, true, true);
    CHECK_MSG(countColour(frame, Brand::Good) == 0 && !gizmo.OwnsPointer(), "and neither does a destroyed one");
    const entt::entity plain = addTransformed(registry, glm::vec3(0.0f));
    frame = runFrame(gizmo, registry, plain, camera, true, true);
    CHECK_MSG(countColour(frame, Brand::Good) == 0 && countColour(frame, Brand::Warn) == 0, "an entity with no collider draws nothing");

    // Play: the outline and no handles.
    frame = runFrame(gizmo, registry, box, camera, false, true);
    CHECK_MSG(countColour(frame, Brand::Good) > 0 && gizmo.Handles().empty() && countColour(frame, Brand::Text) == 0, "Play draws the outline and no handle");

    // A hull is outline-only: its outline is the debug view's, and nothing is offered to grab.
    const entt::entity hull = addTransformed(registry, glm::vec3(1.0f, 2.0f, 3.0f));
    registry.emplace<ConvexHullColliderComponent>(hull).sourcePath = "assets/models/monument.gltf";
    TransformSystem::UpdateWorldTransforms(registry);
    frame = runFrame(gizmo, registry, hull, cameraAt(glm::vec3(1.0f, 4.0f, 14.0f), glm::vec3(1.0f, 2.0f, 3.0f), false), true, true);
    CHECK_MSG(countColour(frame, Brand::Good) > 0 && gizmo.Handles().empty(), "a hull is outlined and has no handles");
}

void testTheGizmoNeverDrawsMirroredGarbageOrOffTheViewport() {
    // The camera is inside a large trigger: some of the outline is in front and some behind. Every vertex of it is finite and inside the
    // viewport (with the line's own width and fringe), and there is some of it.
    HeadlessImGui imgui;
    entt::registry registry;
    const entt::entity box = addTransformed(registry, glm::vec3(0.0f));
    BoxColliderComponent& collider = registry.emplace<BoxColliderComponent>(box);
    collider.size = glm::vec3(12.0f, 8.0f, 40.0f);   // narrower than the orthographic view is tall, so that its edges are in it
    collider.isTrigger = true;
    TransformSystem::UpdateWorldTransforms(registry);
    ColliderGizmo gizmo;

    for (const bool orthographic : {false, true}) {
        const CameraComponent camera = cameraAt(glm::vec3(1.0f, 0.5f, 2.0f), glm::vec3(0.0f, 0.0f, -10.0f), orthographic);
        const Frame frame = runFrame(gizmo, registry, box, camera, true, false);
        const ImU32 want = ImGui::ColorConvertFloat4ToU32(Brand::Warn) & 0x00FFFFFFu;
        size_t drawn = 0;
        size_t outside = 0;
        for (const ImDrawVert& vertex : frame.vertices) {
            if ((vertex.col & 0x00FFFFFFu) != want) continue;
            ++drawn;
            const bool finite = std::isfinite(vertex.pos.x) && std::isfinite(vertex.pos.y);
            const float margin = 4.0f;
            if (!finite || vertex.pos.x < kViewPos.x - margin || vertex.pos.x > kViewPos.x + kViewSize.x + margin ||
                vertex.pos.y < kViewPos.y - margin || vertex.pos.y > kViewPos.y + kViewSize.y + margin) {
                ++outside;
            }
        }
        CHECK_MSG(drawn > 0, std::string(orthographic ? "orthographic" : "perspective") + ": the part of the outline in front is drawn");
        if (!orthographic) {
            // The four edges that run from in front of the eye to behind it are drawn as the part in front, which runs out to the edge of the viewport
            // (they are clipped at the camera and then at the rectangle); dropped whole (a clip at w = 0 divides by zero), none of them would reach it.
            size_t onTheBorder = 0;
            for (const ImDrawVert& vertex : frame.vertices) {
                if ((vertex.col & 0x00FFFFFFu) != want) continue;
                const bool atX = std::fabs(vertex.pos.x - kViewPos.x) < 2.5f || std::fabs(vertex.pos.x - (kViewPos.x + kViewSize.x)) < 2.5f;
                const bool atY = std::fabs(vertex.pos.y - kViewPos.y) < 2.5f || std::fabs(vertex.pos.y - (kViewPos.y + kViewSize.y)) < 2.5f;
                if (atX || atY) ++onTheBorder;
            }
            CHECK_MSG(onTheBorder > 0, "an edge that crosses the camera's plane is drawn out to the viewport's border (" + std::to_string(onTheBorder) + " vertices there)");
        }
        CHECK_MSG(outside == 0, std::string(orthographic ? "orthographic" : "perspective") + ": and nothing of it is off the viewport or not a number (" +
                                    std::to_string(outside) + " vertices)");
    }
}

void testTheGizmoDragsAHandleAndOwnsThePointer() {
    HeadlessImGui imgui;
    ImGuiIO& io = ImGui::GetIO();
    entt::registry registry;
    const entt::entity box = addGizmoBox(registry);
    BoxColliderComponent& collider = registry.get<BoxColliderComponent>(box);
    const CameraComponent camera = cameraAt(glm::vec3(1.5f, 2.2f, 14.0f), glm::vec3(1.5f, 2.2f, 0.0f), false);
    ColliderGizmo gizmo;

    const auto moveTo = [&](const glm::vec2& at) { io.AddMousePosEvent(at.x, at.y); };
    moveTo(glm::vec2(5.0f, 5.0f));
    runFrame(gizmo, registry, box, camera, true, false);
    const ColliderEdit::Handle* found = nullptr;
    for (const ColliderEdit::Handle& handle : gizmo.Handles()) {
        if (handle.role == ColliderEdit::Handle::Role::Face && handle.axis == 0 && handle.sign == 1) found = &handle;
    }
    CHECK(found != nullptr);
    if (found == nullptr) return;
    const ColliderEdit::Handle plus = *found;
    const ColliderGeometry::World before = describe(registry, box);
    const glm::vec3 plusBefore = facePoint(before, 0, 1);
    const glm::vec3 minusBefore = facePoint(before, 0, -1);

    // The pointer over the handle, but the viewport not hovered (a floating panel is over it): the tool owns nothing and a press grabs nothing.
    moveTo(screenOf(camera, plus.position));
    runFrame(gizmo, registry, box, camera, true, false);
    CHECK_MSG(!gizmo.OwnsPointer(), "a pointer the viewport does not have is not the tool's");
    io.AddMouseButtonEvent(0, true);
    runFrame(gizmo, registry, box, camera, true, false);
    CHECK_MSG(!gizmo.Dragging(), "and a press there starts nothing");
    io.AddMouseButtonEvent(0, false);
    runFrame(gizmo, registry, box, camera, true, false);

    // Hover: the tool has the pointer, the handle is lit.
    Frame frame = runFrame(gizmo, registry, box, camera, true, true);
    CHECK_MSG(gizmo.OwnsPointer() && !gizmo.Dragging() && gizmo.HoveredHandle() >= 0, "over a handle, the tool owns the pointer");
    CHECK_MSG(countColour(frame, Brand::Amber) > 0, "and the handle is lit");

    // Press: a drag begins, the click is the tool's.
    io.AddMouseButtonEvent(0, true);
    runFrame(gizmo, registry, box, camera, true, true);
    CHECK_MSG(gizmo.Dragging() && gizmo.OwnsPointer(), "a press on a handle begins a drag");

    // Move 0.5 outward and hold for a few frames: the face moved by 0.5, the opposite one did not.
    const glm::vec2 target = screenOf(camera, plus.position + plus.direction * 0.5f);
    moveTo(target);
    for (int i = 0; i < 4; ++i) frame = runFrame(gizmo, registry, box, camera, true, true);
    CHECK(gizmo.Dragging());
    const ColliderGeometry::World during = describe(registry, box);
    // ImGui floors a mouse position to a whole pixel (ImGuiIO::AddMousePosEvent), which here is 0.022 world units, so a drag driven through
    // its events lands within a pixel of where it was aimed: the tolerance is one pixel, and the exact arithmetic is the cases above's.
    constexpr float kPixel = 0.03f;
    CHECK_MSG(std::fabs(glm::length(facePoint(during, 0, 1) - plusBefore) - 0.5f) < kPixel,
              "the dragged face moved by 0.5, to a pixel (moved " + std::to_string(glm::length(facePoint(during, 0, 1) - plusBefore)) + ")");
    CHECK_MSG(glm::length(facePoint(during, 0, -1) - minusBefore) < 1e-4f, "and the opposite face did not move at all");
    CHECK_MSG(countColour(frame, Brand::Amber) > 0, "the dragged handle stays lit");

    // Even with the pointer taken far off the handle the drag follows it, and the tool still owns the click.
    moveTo(glm::vec2(5.0f, 5.0f));
    runFrame(gizmo, registry, box, camera, true, false);
    CHECK_MSG(gizmo.Dragging() && gizmo.OwnsPointer(), "a drag is held while the button is down, wherever the pointer is");
    moveTo(target);
    runFrame(gizmo, registry, box, camera, true, true);

    // Release: the drag ends. The handle is under the pointer where it was dragged to, so the tool still has the pointer for hover.
    io.AddMouseButtonEvent(0, false);
    runFrame(gizmo, registry, box, camera, true, true);
    CHECK_MSG(!gizmo.Dragging(), "the release ends the drag");
    CHECK_MSG(gizmo.OwnsPointer(), "the pointer is still over the handle");
    moveTo(glm::vec2(5.0f, 5.0f));
    runFrame(gizmo, registry, box, camera, true, true);
    CHECK_MSG(!gizmo.OwnsPointer(), "and nothing once it leaves");
    const float afterRelease = collider.size.x;
    runFrame(gizmo, registry, box, camera, true, true);
    CHECK_MSG(sameBits(collider.size.x, afterRelease), "no write without a drag");

    // The button already down when the pointer comes onto a handle (a drag that began elsewhere, or a pan) does not begin a drag: only a
    // press ON the handle does.
    moveTo(glm::vec2(5.0f, 5.0f));
    io.AddMouseButtonEvent(0, true);
    runFrame(gizmo, registry, box, camera, true, true);
    runFrame(gizmo, registry, box, camera, true, true);
    ColliderEdit::Handle held;
    for (const ColliderEdit::Handle& handle : gizmo.Handles()) {
        if (handle.role == ColliderEdit::Handle::Role::Face && handle.axis == 1 && handle.sign == 1) held = handle;
    }
    moveTo(screenOf(camera, held.position));
    runFrame(gizmo, registry, box, camera, true, true);
    runFrame(gizmo, registry, box, camera, true, true);
    CHECK_MSG(!gizmo.Dragging(), "a button held down as the pointer arrives on a handle does not grab it");
    CHECK_MSG(gizmo.OwnsPointer(), "though the handle is under the pointer");
    io.AddMouseButtonEvent(0, false);
    runFrame(gizmo, registry, box, camera, true, true);

    // Ctrl rounds the distance to 0.25: a drag of 0.37 is 0.25.
    const ColliderGeometry::World start = describe(registry, box);
    const glm::vec3 plusStart = facePoint(start, 0, 1);
    ColliderEdit::Handle again;
    runFrame(gizmo, registry, box, camera, true, false);
    for (const ColliderEdit::Handle& handle : gizmo.Handles()) {
        if (handle.role == ColliderEdit::Handle::Role::Face && handle.axis == 0 && handle.sign == 1) again = handle;
    }
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    moveTo(screenOf(camera, again.position));
    runFrame(gizmo, registry, box, camera, true, true);
    io.AddMouseButtonEvent(0, true);
    runFrame(gizmo, registry, box, camera, true, true);
    moveTo(screenOf(camera, again.position + again.direction * 0.37f));
    runFrame(gizmo, registry, box, camera, true, true);
    CHECK_MSG(std::fabs(glm::length(facePoint(describe(registry, box), 0, 1) - plusStart) - ColliderGizmo::kCtrlSnap) < 1e-4f,
              "held Ctrl, a drag of 0.37 (to a pixel) moves the face exactly 0.25");
    io.AddMouseButtonEvent(0, false);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    runFrame(gizmo, registry, box, camera, true, true);
    CHECK(!gizmo.Dragging());

    // A press begun, then the selection moves on, or Play starts, or the entity is destroyed: the drag ends and writes no more.
    const entt::entity other = addGizmoBox(registry, "Other");
    for (const int ending : {0, 1, 2}) {
        const entt::entity subject = addGizmoBox(registry, "Subject");
        moveTo(glm::vec2(5.0f, 5.0f));
        runFrame(gizmo, registry, subject, camera, true, true);
        ColliderEdit::Handle grab;
        for (const ColliderEdit::Handle& handle : gizmo.Handles()) {
            if (handle.role == ColliderEdit::Handle::Role::Face && handle.axis == 0 && handle.sign == -1) grab = handle;
        }
        moveTo(screenOf(camera, grab.position));
        runFrame(gizmo, registry, subject, camera, true, true);
        io.AddMouseButtonEvent(0, true);
        runFrame(gizmo, registry, subject, camera, true, true);
        CHECK_MSG(gizmo.Dragging(), "a drag is in progress before it is ended (" + std::to_string(ending) + ")");
        if (ending == 0) runFrame(gizmo, registry, other, camera, true, true);        // another entity became the selection
        if (ending == 1) runFrame(gizmo, registry, subject, camera, false, true);     // Play began
        if (ending == 2) {
            registry.destroy(subject);                                                // the entity is gone
            runFrame(gizmo, registry, subject, camera, true, true);
        }
        CHECK_MSG(!gizmo.Dragging(), "the drag ends when its entity is no longer the selection, when Play starts, or when the entity is gone (" +
                                         std::to_string(ending) + ")");
        io.AddMouseButtonEvent(0, false);
        runFrame(gizmo, registry, other, camera, true, true);
        if (registry.valid(subject)) registry.destroy(subject);
    }
}

void testAnItemThatTookThePressHasThePointerNotTheTool() {
    // A widget of the window that is under the pointer and took the press (it is the ACTIVE item) has the click: a press on a handle behind it does
    // not begin a drag. ImGui's own hover test says the same while the viewport is hovered, but this is the gizmo's second line of defence and
    // the one that says so for an item that became active on this very frame.
    HeadlessImGui imgui;
    ImGuiIO& io = ImGui::GetIO();
    entt::registry registry;
    const entt::entity box = addGizmoBox(registry);
    const CameraComponent camera = cameraAt(glm::vec3(1.5f, 2.2f, 14.0f), glm::vec3(1.5f, 2.2f, 0.0f), false);
    ColliderGizmo gizmo;

    io.AddMousePosEvent(5.0f, 5.0f);
    runFrame(gizmo, registry, box, camera, true, false);
    const ColliderEdit::Handle* found = nullptr;
    for (const ColliderEdit::Handle& handle : gizmo.Handles()) {
        if (handle.role == ColliderEdit::Handle::Role::Face && handle.axis == 0 && handle.sign == 1) found = &handle;
    }
    CHECK(found != nullptr);
    if (found == nullptr) return;
    const glm::vec2 over = screenOf(camera, found->position);
    io.AddMousePosEvent(over.x, over.y);
    runFrame(gizmo, registry, box, camera, true, true, false, &over);
    CHECK_MSG(!ImGui::IsAnyItemActive() && gizmo.OwnsPointer(), "over the handle with the widget there and nothing pressed yet, the tool has the pointer");

    io.AddMouseButtonEvent(0, true);
    runFrame(gizmo, registry, box, camera, true, true, false, &over);
    CHECK_MSG(ImGui::IsAnyItemActive(), "the widget took the press (or the case proves nothing)");
    CHECK_MSG(!gizmo.Dragging(), "and a handle behind a widget that took the press is not grabbed");
    io.AddMouseButtonEvent(0, false);
    runFrame(gizmo, registry, box, camera, true, true, false, &over);

    // The control: the same press with no widget there is a drag.
    runFrame(gizmo, registry, box, camera, true, true);
    io.AddMouseButtonEvent(0, true);
    runFrame(gizmo, registry, box, camera, true, true);
    CHECK_MSG(gizmo.OwnsPointer() && gizmo.Dragging(), "with no widget there the same press begins a drag");
}

void testAGizmoDragIsOneUndoStepOnTheRealStack() {
    HeadlessImGui imgui;
    ImGuiIO& io = ImGui::GetIO();
    entt::registry registry;
    const entt::entity box = addGizmoBox(registry);
    const BoxColliderComponent original = registry.get<BoxColliderComponent>(box);
    const CameraComponent camera = cameraAt(glm::vec3(1.5f, 2.2f, 14.0f), glm::vec3(1.5f, 2.2f, 0.0f), false);
    ColliderGizmo gizmo;
    EditHistory history;
    history.Reset(registry);

    io.AddMousePosEvent(5.0f, 5.0f);
    runFrame(gizmo, registry, box, camera, true, true);
    ColliderEdit::Handle plus;
    for (const ColliderEdit::Handle& handle : gizmo.Handles()) {
        if (handle.role == ColliderEdit::Handle::Role::Face && handle.axis == 0 && handle.sign == 1) plus = handle;
    }
    const glm::vec2 from = screenOf(camera, plus.position);
    io.AddMousePosEvent(from.x, from.y);
    runFrame(gizmo, registry, box, camera, true, true);
    io.AddMouseButtonEvent(0, true);
    runFrame(gizmo, registry, box, camera, true, true);
    for (int frame = 1; frame <= 60; ++frame) {
        const glm::vec2 at = screenOf(camera, plus.position + plus.direction * (0.9f * static_cast<float>(frame) / 60.0f));
        io.AddMousePosEvent(at.x, at.y);
        runFrame(gizmo, registry, box, camera, true, true);
        // The editor does not commit while the button is down; the history sees nothing mid-drag.
        if (frame % 20 == 0) CHECK_MSG(ImGui::IsMouseDown(ImGuiMouseButton_Left), "the button is down for the whole drag");
    }
    io.AddMouseButtonEvent(0, false);
    runFrame(gizmo, registry, box, camera, true, true);
    CHECK_MSG(!sameBits(registry.get<BoxColliderComponent>(box).size.x, original.size.x), "the sixty frames changed the size");

    CHECK_MSG(history.CommitIfChanged(registry), "the release is one change");
    CHECK_EQ(history.UndoDepth(), size_t{1});
    CHECK(history.Undo(registry));
    entt::entity restored = entt::null;
    for (const entt::entity e : registry.view<BoxColliderComponent>()) restored = e;
    CHECK(restored != entt::null);
    if (restored == entt::null) return;
    const BoxColliderComponent& back = registry.get<BoxColliderComponent>(restored);
    CHECK_MSG(std::memcmp(&back, &original, sizeof(original)) == 0, "undo restores the whole component to the bit");
}

void testTheGizmoOffersCornersInA2DViewAndDragsThem() {
    HeadlessImGui imgui;
    ImGuiIO& io = ImGui::GetIO();
    entt::registry registry;
    const entt::entity box = addTransformed(registry, glm::vec3(1.0f, -1.0f, 0.0f), glm::vec3(0.0f), glm::vec3(2.0f, 0.5f, 1.0f));
    BoxColliderComponent& collider = registry.emplace<BoxColliderComponent>(box);
    collider.size = glm::vec3(2.0f, 3.0f, 1.0f);
    TransformSystem::UpdateWorldTransforms(registry);
    const CameraComponent camera = cameraAt(glm::vec3(1.0f, -1.0f, 12.0f), glm::vec3(1.0f, -1.0f, 0.0f), true);
    ColliderGizmo gizmo;

    io.AddMousePosEvent(5.0f, 5.0f);
    runFrame(gizmo, registry, box, camera, true, true);
    int faces = 0;
    int corners = 0;
    ColliderEdit::Handle corner;
    for (const ColliderEdit::Handle& handle : gizmo.Handles()) {
        if (handle.role == ColliderEdit::Handle::Role::Face) ++faces;
        if (handle.role == ColliderEdit::Handle::Role::Corner) {
            ++corners;
            if (handle.sign == 1 && handle.signB == 1) corner = handle;
        }
    }
    CHECK_MSG(faces == 4 && corners == 4, "the 2D view of a box: four faces and four corners (" + std::to_string(faces) + " and " + std::to_string(corners) + ")");

    const ColliderGeometry::World before = describe(registry, box);
    const glm::vec3 oppositeBefore = before.centre - before.axes[corner.axis] * before.halfExtent[corner.axis] -
                                     before.axes[corner.axisB] * before.halfExtent[corner.axisB];
    const glm::vec2 from = screenOf(camera, corner.position);
    io.AddMousePosEvent(from.x, from.y);
    runFrame(gizmo, registry, box, camera, true, true);
    io.AddMouseButtonEvent(0, true);
    runFrame(gizmo, registry, box, camera, true, true);
    CHECK(gizmo.Dragging());
    const glm::vec3 move = before.axes[corner.axis] * 0.6f - before.axes[corner.axisB] * 0.3f;
    const glm::vec2 to = screenOf(camera, corner.position + move);
    io.AddMousePosEvent(to.x, to.y);
    runFrame(gizmo, registry, box, camera, true, true);
    io.AddMouseButtonEvent(0, false);
    runFrame(gizmo, registry, box, camera, true, true);

    const ColliderGeometry::World after = describe(registry, box);
    const glm::vec3 oppositeAfter = after.centre - after.axes[corner.axis] * after.halfExtent[corner.axis] -
                                    after.axes[corner.axisB] * after.halfExtent[corner.axisB];
    CHECK_MSG(glm::length(oppositeAfter - oppositeBefore) < 1e-4f, "the opposite corner did not move at all");
    CHECK_MSG(near3(after.centre + after.axes[corner.axis] * after.halfExtent[corner.axis] + after.axes[corner.axisB] * after.halfExtent[corner.axisB],
                    corner.position + move, 0.05f),
              "and the corner went where the mouse took it, to a pixel (ImGui floors the pointer to whole pixels)");
}

// The overlay of a frame as a picture: every triangle of the draw data filled with its interpolated vertex colours, over a transparent
// background, as RGBA (a PAM file). A software stand-in for the ImGui Vulkan backend that is exact for what this layer draws (flat
// and anti-aliased lines, filled squares, circles: every vertex samples the font atlas's white texel, so the texture does nothing).
void writeOverlay(const Frame& frame, const std::string& path) {
    const int width = static_cast<int>(kViewSize.x);
    const int height = static_cast<int>(kViewSize.y);
    std::vector<float> rgba(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u, 0.0f);
    const auto channel = [](ImU32 colour, int shift) { return static_cast<float>((colour >> shift) & 0xFFu) / 255.0f; };
    for (size_t t = 0; t + 2 < frame.indices.size(); t += 3) {
        const ImDrawVert v[3] = {frame.vertices[frame.indices[t]], frame.vertices[frame.indices[t + 1]], frame.vertices[frame.indices[t + 2]]};
        const glm::vec2 p[3] = {glm::vec2(v[0].pos.x - kViewPos.x, v[0].pos.y - kViewPos.y), glm::vec2(v[1].pos.x - kViewPos.x, v[1].pos.y - kViewPos.y),
                                glm::vec2(v[2].pos.x - kViewPos.x, v[2].pos.y - kViewPos.y)};
        const float area = (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[2].x - p[0].x) * (p[1].y - p[0].y);
        if (std::fabs(area) < 1e-6f) continue;
        const int x0 = std::max(0, static_cast<int>(std::floor(std::min({p[0].x, p[1].x, p[2].x}))));
        const int x1 = std::min(width - 1, static_cast<int>(std::ceil(std::max({p[0].x, p[1].x, p[2].x}))));
        const int y0 = std::max(0, static_cast<int>(std::floor(std::min({p[0].y, p[1].y, p[2].y}))));
        const int y1 = std::min(height - 1, static_cast<int>(std::ceil(std::max({p[0].y, p[1].y, p[2].y}))));
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const glm::vec2 q(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
                const float w0 = ((p[1].x - q.x) * (p[2].y - q.y) - (p[2].x - q.x) * (p[1].y - q.y)) / area;
                const float w1 = ((p[2].x - q.x) * (p[0].y - q.y) - (p[0].x - q.x) * (p[2].y - q.y)) / area;
                const float w2 = 1.0f - w0 - w1;
                if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;
                float source[4];
                for (int c = 0; c < 4; ++c) source[c] = w0 * channel(v[0].col, 8 * c) + w1 * channel(v[1].col, 8 * c) + w2 * channel(v[2].col, 8 * c);
                float* out = &rgba[(static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4u];
                // Source over, on non-premultiplied colour.
                const float outAlpha = source[3] + out[3] * (1.0f - source[3]);
                for (int c = 0; c < 3; ++c) out[c] = outAlpha > 0.0f ? (source[c] * source[3] + out[c] * out[3] * (1.0f - source[3])) / outAlpha : 0.0f;
                out[3] = outAlpha;
            }
        }
    }
    std::ofstream file(path, std::ios::binary);
    file << "P7\nWIDTH " << width << "\nHEIGHT " << height << "\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n";
    for (const float value : rgba) file.put(static_cast<char>(static_cast<int>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f))));
}

void testTheGizmoKeepsToItsViewportAndDrawsWhatItHas() {
    HeadlessImGui imgui;
    ImGui::GetIO().AddMousePosEvent(5.0f, 5.0f);
    entt::registry registry;
    const entt::entity box = addGizmoBox(registry);
    const CameraComponent camera = cameraAt(glm::vec3(1.5f, 2.2f, 14.0f), glm::vec3(1.5f, 2.2f, 0.0f), false);
    ColliderGizmo gizmo;

    // In a window bigger than the viewport (the editor's has a title and a tab bar, and docks beside other panels), what the gizmo draws is
    // still cut to the viewport: every draw command's clip rectangle is inside it.
    const Frame wide = runFrame(gizmo, registry, box, camera, true, false, true);
    CHECK(!wide.clipRects.empty());
    for (const ImVec4& clip : wide.clipRects) {
        CHECK_MSG(clip.x >= kViewPos.x - 0.01f && clip.y >= kViewPos.y - 0.01f && clip.z <= kViewPos.x + kViewSize.x + 0.01f && clip.w <= kViewPos.y + kViewSize.y + 0.01f,
                  "a draw command's clip rectangle is inside the viewport");
    }

    // Handles are squares with a dark border; a sphere's is a circle with one.
    CHECK_MSG(countColour(wide, Brand::Bg0) > 0, "the squares have a border");
    entt::registry spheres;
    const entt::entity ball = addTransformed(spheres, glm::vec3(1.5f, 2.2f, 0.0f));
    spheres.emplace<SphereColliderComponent>(ball).radius = 1.0f;
    TransformSystem::UpdateWorldTransforms(spheres);
    const Frame round = runFrame(gizmo, spheres, ball, camera, true, false);
    CHECK_MSG(gizmo.Handles().size() == 1 && gizmo.Handles()[0].role == ColliderEdit::Handle::Role::Radius, "a sphere has one handle");
    CHECK_MSG(countColour(round, Brand::Text) > 0 && countColour(round, Brand::Bg0) > 0, "a circle with a border");
    // A radius handle is a circle: its fill has more than the four corners of a square (a filled circle of 16 segments is a fan of 16).
    size_t fillVertices = 0;
    for (const ImDrawVert& vertex : round.vertices) {
        if ((vertex.col & 0x00FFFFFFu) == (ImGui::ColorConvertFloat4ToU32(Brand::Text) & 0x00FFFFFFu) && ((vertex.col >> IM_COL32_A_SHIFT) & 0xFF) == 255) ++fillVertices;
    }
    CHECK_MSG(fillVertices > 8, "filled as a circle and not a square (" + std::to_string(fillVertices) + " vertices)");

    // The collider the solver ignores are drawn once each, dimmed, and the one that collides is not drawn again with them: with a sphere AND a capsule
    // under a box, the bright outline is the box's alone, whatever the shadowed ones are.
    const Frame solo = runFrame(gizmo, registry, box, camera, true, false);
    const size_t brightAlone = countColour(solo, Brand::Good);
    SphereColliderComponent& underSphere = registry.emplace<SphereColliderComponent>(box);
    underSphere.radius = 0.6f;
    const Frame withSphere = runFrame(gizmo, registry, box, camera, true, false);
    CHECK_MSG(countColour(withSphere, Brand::Good) == brightAlone, "the dim sphere's lines are dim, and the bright count is the box's alone");
    const size_t dimSphere = countColour(withSphere, Brand::Good, 40, 120);
    registry.remove<SphereColliderComponent>(box);
    registry.emplace<CapsuleColliderComponent>(box).radius = 0.3f;
    const Frame withCapsule = runFrame(gizmo, registry, box, camera, true, false);
    const size_t dimCapsule = countColour(withCapsule, Brand::Good, 40, 120);
    registry.emplace<SphereColliderComponent>(box).radius = 0.6f;
    const Frame withBoth = runFrame(gizmo, registry, box, camera, true, false);
    CHECK_MSG(dimSphere > 0 && dimCapsule > 0, "each shadowed collider is drawn");
    CHECK_MSG(countColour(withBoth, Brand::Good, 40, 120) == dimSphere + dimCapsule, "and two of them are drawn once each, not one of them twice");
    CHECK_MSG(countColour(withBoth, Brand::Good) == brightAlone, "with the bright count still the box's alone");
}

void testADragLetsGoOfAHandleThatIsNoLongerThere() {
    HeadlessImGui imgui;
    ImGuiIO& io = ImGui::GetIO();
    entt::registry registry;
    const entt::entity box = addGizmoBox(registry);
    BoxColliderComponent& collider = registry.get<BoxColliderComponent>(box);
    const CameraComponent camera = cameraAt(glm::vec3(1.5f, 2.2f, 14.0f), glm::vec3(1.5f, 2.2f, 0.0f), false);
    ColliderGizmo gizmo;

    io.AddMousePosEvent(5.0f, 5.0f);
    runFrame(gizmo, registry, box, camera, true, true);
    ColliderEdit::Handle plus;
    for (const ColliderEdit::Handle& handle : gizmo.Handles()) {
        if (handle.role == ColliderEdit::Handle::Role::Face && handle.axis == 0 && handle.sign == 1) plus = handle;
    }
    const glm::vec2 at = screenOf(camera, plus.position);
    io.AddMousePosEvent(at.x, at.y);
    runFrame(gizmo, registry, box, camera, true, true);
    io.AddMouseButtonEvent(0, true);
    runFrame(gizmo, registry, box, camera, true, true);
    CHECK(gizmo.Dragging() && gizmo.HoveredHandle() >= 0);

    // The handles are current: after a drag frame they are where the collider is NOW, not where it was a frame ago.
    const glm::vec2 farther = screenOf(camera, plus.position + plus.direction * 0.6f);
    io.AddMousePosEvent(farther.x, farther.y);
    runFrame(gizmo, registry, box, camera, true, true);
    const std::vector<ColliderEdit::Handle> fresh = ColliderEdit::HandlesFor(registry, box, camera, false);
    CHECK_MSG(fresh.size() == gizmo.Handles().size(), "as many handles as the collider has");
    for (size_t i = 0; i < fresh.size() && i < gizmo.Handles().size(); ++i) {
        CHECK_MSG(near3(fresh[i].position, gizmo.Handles()[i].position, 1e-5f), "a handle is drawn where the collider's face is after this frame's drag");
    }

    // The camera swings round until the dragged handle's axis points along the view: the handle is gone, the drag is still the tool's, and no handle is lit.
    const CameraComponent along = cameraAt(plus.position + plus.direction * 12.0f, plus.position, false);
    runFrame(gizmo, registry, box, along, true, true);
    CHECK_MSG(gizmo.Dragging() && gizmo.OwnsPointer(), "a drag goes on when its handle is no longer offered");
    CHECK_MSG(gizmo.HoveredHandle() == -1, "and no handle is lit (the one it holds is not among those drawn)");

    // And a collider that stops being editable under the drag (the Box replaced by a Hull) ends it.
    io.AddMouseButtonEvent(0, false);
    runFrame(gizmo, registry, box, camera, true, true);
    CHECK(!gizmo.Dragging());
    runFrame(gizmo, registry, box, camera, true, true);
    for (const ColliderEdit::Handle& handle : gizmo.Handles()) {
        if (handle.role == ColliderEdit::Handle::Role::Face && handle.axis == 0 && handle.sign == 1) plus = handle;
    }
    const glm::vec2 again = screenOf(camera, plus.position);
    io.AddMousePosEvent(again.x, again.y);
    runFrame(gizmo, registry, box, camera, true, true);
    io.AddMouseButtonEvent(0, true);
    runFrame(gizmo, registry, box, camera, true, true);
    CHECK(gizmo.Dragging());
    registry.remove<BoxColliderComponent>(box);
    registry.emplace<ConvexHullColliderComponent>(box).sourcePath = "assets/models/monument.gltf";
    runFrame(gizmo, registry, box, camera, true, true);
    CHECK_MSG(!gizmo.Dragging(), "a drag ends when the collider it was on is no longer one with handles");
    (void)collider;
}

void testTheEditorsDecisionsAboutTheTool() {
    // The keys: W, E and R are the transform gizmo (whatever tool it was), C is the collider tool, nothing changes nothing, and C wins in a frame that has both.
    using ViewportToolRules::AfterKeys;
    for (const ViewportTool from : {ViewportTool::Transform, ViewportTool::Collider}) {
        CHECK(AfterKeys(from, false, false, false, false) == from);
        CHECK(AfterKeys(from, true, false, false, false) == ViewportTool::Transform);
        CHECK(AfterKeys(from, false, true, false, false) == ViewportTool::Transform);
        CHECK(AfterKeys(from, false, false, true, false) == ViewportTool::Transform);
        CHECK(AfterKeys(from, false, false, false, true) == ViewportTool::Collider);
        CHECK(AfterKeys(from, true, true, true, true) == ViewportTool::Collider);
    }

    // A click picks unless the brush, the collider tool's pointer or (only while it is the tool) the transform gizmo has it.
    using ViewportToolRules::ClickPicks;
    CHECK(ClickPicks(false, false, true, ViewportTool::Transform, false));
    CHECK(ClickPicks(false, false, true, ViewportTool::Collider, false));
    CHECK_MSG(!ClickPicks(false, false, false, ViewportTool::Transform, false), "no click, no pick");
    CHECK_MSG(!ClickPicks(true, false, true, ViewportTool::Transform, false), "the tile brush has the click");
    CHECK_MSG(!ClickPicks(false, true, true, ViewportTool::Collider, false), "a click on a collider handle is a drag, not a pick");
    CHECK_MSG(!ClickPicks(false, true, true, ViewportTool::Transform, false), "the tool's pointer is the tool's whichever tool is asked");
    CHECK_MSG(!ClickPicks(false, false, true, ViewportTool::Transform, true), "the transform gizmo under the pointer has the click");
    CHECK_MSG(ClickPicks(false, false, true, ViewportTool::Collider, true), "ImGuizmo's stale answer means nothing while the collider tool is the tool");

    CHECK(ViewportToolRules::DrawsTransformGizmo(ViewportTool::Transform) && !ViewportToolRules::DrawsTransformGizmo(ViewportTool::Collider));

    // What a pick may look at: collider-only volumes exactly while Debug Draw > Colliders is on, and not when there is no debug view at all.
    entt::registry registry;
    CHECK_MSG(!ViewportToolRules::PickOptionsFor(registry).includeColliderOnly, "no debug view in the context: the default");
    registry.ctx().emplace<DebugDrawSettings>();
    CHECK(!ViewportToolRules::PickOptionsFor(registry).includeColliderOnly);
    registry.ctx().get<DebugDrawSettings>().joints = true;
    registry.ctx().get<DebugDrawSettings>().contacts = true;
    CHECK_MSG(!ViewportToolRules::PickOptionsFor(registry).includeColliderOnly, "joints and contacts are not colliders");
    registry.ctx().get<DebugDrawSettings>().colliders = true;
    CHECK_MSG(ViewportToolRules::PickOptionsFor(registry).includeColliderOnly, "colliders on: volumes are selectable");
    registry.ctx().get<DebugDrawSettings>().colliders = false;
    CHECK(!ViewportToolRules::PickOptionsFor(registry).includeColliderOnly);

    // "Selected only": the volumes on screen are the selection's, and only those are pickable; none when nothing is selected.
    DebugDrawSettings& view = registry.ctx().get<DebugDrawSettings>();
    view.colliders = true;
    view.selectedOnly = true;
    CHECK_MSG(!ViewportToolRules::PickOptionsFor(registry).includeColliderOnly, "nothing selected: no volume is shown, so none is picked");
    view.selected = registry.create();
    const PickOptions some = ViewportToolRules::PickOptionsFor(registry);
    CHECK(some.includeColliderOnly && some.colliderOnlyWithin == view.selected);
    registry.destroy(view.selected);
    CHECK_MSG(!ViewportToolRules::PickOptionsFor(registry).includeColliderOnly, "a destroyed selection shows nothing");
    view.selectedOnly = false;
    const PickOptions all = ViewportToolRules::PickOptionsFor(registry);
    CHECK(all.includeColliderOnly && all.colliderOnlyWithin == entt::null);
}

// One frame of the viewport window as the editor builds it around the transform gizmo (EditorLayer::BuildUI, RenderGizmo): the gizmo is
// manipulated on a frame it is the tool, and on a frame the collider tool is the tool the editor calls ViewportToolRules::ReleaseTransformGizmo
// (or, for the control that shows why, does not).
size_t transformGizmoFrame(const CameraComponent& camera, glm::mat4& model, bool transformIsTheTool, bool releaseWhenItIsNot) {
    ImGui::NewFrame();
    ImGuizmo::BeginFrame();
    ImGui::SetNextWindowPos(ImVec2(kViewPos.x, kViewPos.y));
    ImGui::SetNextWindowSize(ImVec2(kViewSize.x, kViewSize.y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::Begin("Viewport", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground);
    if (transformIsTheTool) {
        glm::mat4 view = camera.getViewMatrix();
        glm::mat4 projection = camera.getProjectionMatrix();
        projection[1][1] *= -1.0f;   // as InspectorPanel::RenderGizmo does
        ImGuizmo::SetOrthographic(false);
        ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
        ImGuizmo::SetRect(kViewPos.x, kViewPos.y, kViewSize.x, kViewSize.y);
        ImGuizmo::Manipulate(glm::value_ptr(view), glm::value_ptr(projection), ImGuizmo::TRANSLATE, ImGuizmo::LOCAL, glm::value_ptr(model));
    } else if (releaseWhenItIsNot) {
        ViewportToolRules::ReleaseTransformGizmo();
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::Render();

    // The vertices drawn in the X axis's colour: ImGuizmo draws every handle in the inactive grey while it is disabled (Enable(false)), so a gizmo
    // that was released and not switched back on is the one that draws none.
    const ImU32 axisColour = ImGui::ColorConvertFloat4ToU32(ImGuizmo::GetStyle().Colors[ImGuizmo::DIRECTION_X]);
    size_t drawn = 0;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int n = 0; n < data->CmdListsCount; ++n) {
        const ImDrawList* list = data->CmdLists[n];
        for (int v = 0; v < list->VtxBuffer.Size; ++v) {
            if (list->VtxBuffer.Data[v].col == axisColour) ++drawn;
        }
    }
    return drawn;
}

// The left button goes down on the transform gizmo and is dragged, and then the tool is taken away (C) with the button still down, and let go of.
// Returns ImGuizmo's answers on the last frame: whether it is still "in use", and whether it is "over".
struct GizmoAnswers {
    bool usedBeforeLeaving{false};
    bool movedByTheDrag{false};
    bool usingAfter{false};
    bool overAfter{false};
    size_t axisVerticesWhenItIsTheToolAgain{0};
};

GizmoAnswers dragTheTransformGizmoThenTakeTheToolAway(bool release) {
    HeadlessImGui imgui;
    ImGuiIO& io = ImGui::GetIO();
    const CameraComponent camera = cameraAt(glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f), false);
    glm::mat4 model(1.0f);
    const glm::vec2 centre = kViewPos + kViewSize * 0.5f;   // the gizmo is at the origin, which this camera looks at

    io.AddMousePosEvent(centre.x, centre.y);
    for (int i = 0; i < 3; ++i) transformGizmoFrame(camera, model, true, release);
    io.AddMouseButtonEvent(0, true);
    transformGizmoFrame(camera, model, true, release);
    io.AddMousePosEvent(centre.x + 30.0f, centre.y + 12.0f);
    transformGizmoFrame(camera, model, true, release);
    transformGizmoFrame(camera, model, true, release);

    GizmoAnswers answers;
    answers.usedBeforeLeaving = ImGuizmo::IsUsing();
    answers.movedByTheDrag = model != glm::mat4(1.0f);
    // C: the transform gizmo is no longer called. The button is let go of a frame later, which nothing that Manipulate runs ever sees.
    transformGizmoFrame(camera, model, false, release);
    io.AddMouseButtonEvent(0, false);
    transformGizmoFrame(camera, model, false, release);
    transformGizmoFrame(camera, model, false, release);
    answers.usingAfter = ImGuizmo::IsUsing();
    answers.overAfter = ImGuizmo::IsOver();
    // Leave nothing "in use" behind for the next case: ImGuizmo's state is the process's.
    glm::mat4 scratch(1.0f);
    answers.axisVerticesWhenItIsTheToolAgain = transformGizmoFrame(camera, scratch, true, false);
    return answers;
}

void testTakingTheToolAwayEndsTheTransformGizmosDrag() {
    // C pressed with the left button down on the transform gizmo. ImGuizmo's "in use" is cleared only by the handle code Manipulate runs, and the
    // editor stops calling it: the history then waits for a drag that never ends (handleUndoRedo returns while IsUsing), and every edit that follows
    // is one step. The control is the same sequence without the release, which shows the answer the release is for.
    const GizmoAnswers without = dragTheTransformGizmoThenTakeTheToolAway(false);
    CHECK_MSG(without.usedBeforeLeaving && without.movedByTheDrag, "the drag really was on the gizmo before the tool left (or the case proves nothing)");
    CHECK_MSG(without.usingAfter, "the control: nothing releases it, and ImGuizmo goes on saying it is in use after the button is up");
    CHECK_MSG(without.overAfter, "and that the pointer is over it");

    const GizmoAnswers with = dragTheTransformGizmoThenTakeTheToolAway(true);
    CHECK_MSG(with.usedBeforeLeaving && with.movedByTheDrag, "the same drag on the same gizmo");
    CHECK_MSG(!with.usingAfter, "released, ImGuizmo is not in use once the tool is away, button up or not");
    CHECK_MSG(!with.overAfter, "and does not claim the pointer, so a click can pick again");
    CHECK_MSG(without.axisVerticesWhenItIsTheToolAgain > 0, "the gizmo draws its axes in their own colour when nothing has touched its switch");
    CHECK_MSG(with.axisVerticesWhenItIsTheToolAgain > 0, "and still does once it was released and the transform tool is the tool again (the release puts the switch back)");

    // With nothing in use the release does nothing at all: it is called every frame of the collider tool.
    HeadlessImGui imgui;
    ViewportToolRules::ReleaseTransformGizmo();
    CHECK(!ImGuizmo::IsUsing());
}

void testAPictureOfTheGizmoIfAskedFor() {
    // Not a check: with SUPERSONIC_S22B_PICTURE_DIR set, writes the overlay of the gizmo over a transparent viewport (a PAM file per case) for a
    // person to composite over an engine screenshot of the same camera and look at. Without it the case does nothing. With
    // SUPERSONIC_S22B_PICTURE_SCENE (a scene file) and SUPERSONIC_S22B_PICTURE_ENTITIES (tags, comma separated) the overlays are of those
    // entities of that scene, through the scene's own primary camera at the viewport's aspect, which is the picture a packaged run of the
    // scene at 800 x 600 makes; otherwise of three made-up shapes.
    const std::string base = envText("SUPERSONIC_S22B_PICTURE_DIR");
    if (base.empty()) return;
    HeadlessImGui imgui;
    ImGui::GetIO().AddMousePosEvent(5.0f, 5.0f);
    ColliderGizmo gizmo;

    const std::string scenePath = envText("SUPERSONIC_S22B_PICTURE_SCENE");
    if (!scenePath.empty()) {
        entt::registry registry;
        const SerializationResult loaded = SceneSerializer::Deserialize(registry, scenePath);
        CHECK_MSG(loaded.ok, std::string("the scene loads: ") + loaded.message);
        TransformSystem::UpdateWorldTransforms(registry);
        CameraComponent camera;
        for (const entt::entity e : registry.view<CameraComponent>()) {
            if (registry.get<CameraComponent>(e).isPrimary) camera = registry.get<CameraComponent>(e);
        }
        camera.aspect = kViewSize.x / kViewSize.y;
        camera.updateCameraVectors();
        const std::string list = envText("SUPERSONIC_S22B_PICTURE_ENTITIES");
        size_t from = 0;
        while (from <= list.size() && !list.empty()) {
            const size_t comma = list.find(',', from);
            const std::string tag = list.substr(from, comma == std::string::npos ? std::string::npos : comma - from);
            for (const entt::entity e : registry.view<TagComponent>()) {
                if (registry.get<TagComponent>(e).tag != tag) continue;
                const Frame frame = runFrame(gizmo, registry, e, camera, true, false);
                std::string file = tag;
                for (char& c : file) if (!std::isalnum(static_cast<unsigned char>(c))) c = '_';
                writeOverlay(frame, base + "/gizmo-scene-" + file + ".pam");
            }
            if (comma == std::string::npos) break;
            from = comma + 1;
        }
        return;
    }

    entt::registry registry;
    const entt::entity box = addGizmoBox(registry);
    const entt::entity ball = addTransformed(registry, glm::vec3(-3.0f, 2.0f, 0.0f), glm::vec3(0.3f, 0.2f, 0.1f), glm::vec3(1.0f, 1.0f, 1.0f));
    registry.emplace<SphereColliderComponent>(ball).radius = 0.8f;
    const entt::entity pill = addTransformed(registry, glm::vec3(-1.0f, 2.0f, 0.0f), glm::vec3(0.0f, 0.0f, 0.4f), glm::vec3(1.0f, 1.0f, 1.0f));
    CapsuleColliderComponent& capsule = registry.emplace<CapsuleColliderComponent>(pill);
    capsule.radius = 0.4f;
    capsule.height = 2.2f;
    capsule.isTrigger = true;
    TransformSystem::UpdateWorldTransforms(registry);
    const CameraComponent camera = cameraAt(glm::vec3(0.0f, 3.0f, 12.0f), glm::vec3(0.0f, 1.5f, 0.0f), false);
    for (const auto& [entity, name] : {std::pair<entt::entity, const char*>{box, "box"}, {ball, "sphere"}, {pill, "capsule"}}) {
        const Frame frame = runFrame(gizmo, registry, entity, camera, true, false);
        writeOverlay(frame, base + "/gizmo-" + name + ".pam");
    }
}

void runTests() {
    testProjectionRoundTripsWithScreenPointToRay();
    testSegmentsAreClippedAtTheNearPlane();
    testHandlesBehindTheCameraAreDropped();
    testEffectiveColliderFollowsTheSolversPriority();
    testTheWorldDescriptionIsTheSolversPlacement();
    testFaceDragMovesOneFaceAndKeepsTheOppositeFixed();
    testDragIsIgnoredWhenTheAxisPointsAlongTheView();
    testCornerDragMovesTwoFacesAndKeepsTheOppositeCornerFixed();
    testSphereRadiusDragUsesTheSolversScaleRule();
    testARadiusDragStartsWhereTheHandleWasGrabbedNotWhereTheHandleIs();
    testCapsuleHeightIsTotalAndTheOtherCapStaysPut();
    testACapEndDraggedInwardPastTheBallStopsAtTheBallAndTheOtherCapStays();
    testAClickOnAHandleIsNotAnEdit();
    testACapsuleRadiusIsMeasuredAcrossTheViewNotAlongTheAxis();
    testAFlatEntityHasNoHandleOnItsFlatAxis();
    testSnapRoundsTheDistanceTheHandleMoved();
    testADragWritesNothingOnceTheEntityCollidesAsSomethingElse();
    testTheOutlineHasTheLinesItIsDescribedAs();
    testDegenerateMouseRaysWriteNothing();
    testASizeThatOverflowsIsRefusedAndNothingIsWritten();
    testCornersOnABoxThatTheViewLooksIntoAlongAnotherAxis();
    testHandlesAndDragsOnShapesThatHaveNoSize();
    testNearestHandleIsTheNearer();
    testProjectionRefusesWhatIsNotAPicture();
    testFitAndOutlineEdgeCases();
    testTheCirclesOfAnOutlineAreChains();
    testHandlesAreOnTheFacesTheSolverCollidesWith();
    testTheDrawnShapeIsTheShapeTheSolverCollides();
    testTheOutlinesLieOnTheSameSurfaceAsTheDebugView();
    testAHullAndAFieldHaveAnOutlineAndNoHandles();
    testASegmentIsCutToTheRectangle();
    testResetCenterAndWrongKindHandles();
    testAShadowedHullHasNoOutline();
    testFitToBoundsClampsThinAxesAndKeepsDepthIn2D();
    testAHandleDragIsOneUndoStep();
    testAClickOnAHandleIsNoUndoStep();
    testTheGizmoDrawsTheOutlineInTheCollidersColour();
    testTheGizmoNeverDrawsMirroredGarbageOrOffTheViewport();
    testTheGizmoDragsAHandleAndOwnsThePointer();
    testAnItemThatTookThePressHasThePointerNotTheTool();
    testAGizmoDragIsOneUndoStepOnTheRealStack();
    testTheGizmoOffersCornersInA2DViewAndDragsThem();
    testTheGizmoKeepsToItsViewportAndDrawsWhatItHas();
    testADragLetsGoOfAHandleThatIsNoLongerThere();
    testTheEditorsDecisionsAboutTheTool();
    testTakingTheToolAwayEndsTheTransformGizmosDrag();
    testAPictureOfTheGizmoIfAskedFor();
}

} // namespace

TEST_MAIN("test_collideredit", 15500)

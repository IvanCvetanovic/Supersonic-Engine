#include "editor/ColliderEdit.hpp"

#include <algorithm>
#include <cmath>

#include "core/DebugDraw.hpp"
#include "core/WorldShapes.hpp"

namespace Supersonic::ColliderEdit {

namespace {

using ColliderGeometry::World;

constexpr float kEpsilonLength = 1e-6f;

bool finite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

bool validEntity(const entt::registry& registry, entt::entity entity) { return entity != entt::null && registry.valid(entity); }

// A unit vector, or `fallback` for one with no length.
glm::vec3 unitOr(const glm::vec3& v, const glm::vec3& fallback) {
    const float length = glm::length(v);
    return length > kEpsilonLength && std::isfinite(length) ? v / length : fallback;
}

// The parameter s at which the point origin + s * dir (dir a unit vector) is nearest the mouse ray, or false when the ray is within a
// degree and a half of parallel to the line (the nearest point is then anywhere along it: no answer, and a division that blows up).
bool lineParam(const glm::vec3& origin, const glm::vec3& dir, const Ray& mouse, float& out) {
    const float rayLength = glm::length(mouse.direction);
    if (!(rayLength > kEpsilonLength) || !std::isfinite(rayLength) || !finite3(mouse.origin)) return false;
    const glm::vec3 r = mouse.direction / rayLength;
    const float b = glm::dot(dir, r);
    const float denominator = 1.0f - b * b;
    if (!(denominator >= kParallelEpsilon)) return false;
    const glm::vec3 w0 = origin - mouse.origin;
    const float s = (b * glm::dot(r, w0) - glm::dot(dir, w0)) / denominator;
    if (!std::isfinite(s)) return false;
    out = s;
    return true;
}

// Where the mouse ray meets the plane through `point` with unit normal `normal`; false for a ray (nearly) in the plane.
bool planeHit(const glm::vec3& point, const glm::vec3& normal, const Ray& mouse, glm::vec3& out) {
    const float rayLength = glm::length(mouse.direction);
    if (!(rayLength > kEpsilonLength) || !std::isfinite(rayLength) || !finite3(mouse.origin)) return false;
    const glm::vec3 r = mouse.direction / rayLength;
    const float facing = glm::dot(r, normal);
    if (!(std::fabs(facing) > 1e-3f)) return false;
    const float t = glm::dot(point - mouse.origin, normal) / facing;
    const glm::vec3 hit = mouse.origin + r * t;
    if (!finite3(hit)) return false;
    out = hit;
    return true;
}

float snapped(float distance, float snap) {
    if (!(snap > 0.0f)) return distance;
    return std::round(distance / snap) * snap;
}

float largestOf(const glm::vec3& v) { return std::max({v.x, v.y, v.z}); }

// A value a drag writes, held at `minimum` - except that a number which BEGAN under it (a hand-authored 0.005, or a zero) is not pulled up to
// it: a click, or a drag inward, is not a reason to make that thicker, and a drag outward grows it from where it was. A negative start is no
// such number (nothing authored means it), and is held at `minimum` as before.
float heldAt(float value, float start, float minimum) { return std::max(value, start >= 0.0f && start < minimum ? start : minimum); }

// The axes of the box a corner handle is on that are not the corner's two: the one the view looks along.
int thirdAxis(int a, int b) { return 3 - a - b; }

// What a radius handle measures: a sphere's is the distance from its centre; a capsule's is how far the point is from its axis ACROSS the view
// (along the handle's own direction), which is the same distance when the capsule is seen side on and does not grow when the pointer moves along
// the axis's picture in a view that is tilted toward it.
float radialDistance(const DragState& state, const glm::vec3& point) {
    const glm::vec3 v = point - state.centre;
    if (state.kind == Kind::Capsule) return glm::dot(v, state.radialDir);
    return glm::length(v);
}

} // namespace

// ---- Which collider ----

Kind Effective(const entt::registry& registry, entt::entity entity) {
    if (!validEntity(registry, entity)) return Kind::None;
    return ColliderGeometry::KindOf(registry, entity);
}

bool Editable(Kind kind) { return kind == Kind::Box || kind == Kind::Capsule || kind == Kind::Sphere; }

std::vector<Kind> Shadowed(const entt::registry& registry, entt::entity entity) {
    std::vector<Kind> shadowed;
    const Kind effective = Effective(registry, entity);
    if (effective == Kind::None) return shadowed;
    // (A Box is never shadowed: it is the first the solver looks for.)
    if (registry.all_of<CapsuleColliderComponent>(entity) && effective != Kind::Capsule) shadowed.push_back(Kind::Capsule);
    if (registry.all_of<SphereColliderComponent>(entity) && effective != Kind::Sphere) shadowed.push_back(Kind::Sphere);
    if (registry.all_of<ConvexHullColliderComponent>(entity) && effective != Kind::Hull) shadowed.push_back(Kind::Hull);
    if (registry.all_of<HeightfieldColliderComponent>(entity) && effective != Kind::Heightfield) shadowed.push_back(Kind::Heightfield);
    if (registry.all_of<MeshColliderComponent>(entity) && effective != Kind::Mesh) shadowed.push_back(Kind::Mesh);
    if (registry.all_of<CompoundColliderComponent>(entity) && effective != Kind::Compound) shadowed.push_back(Kind::Compound);
    return shadowed;
}

bool SameHandle(const Handle& a, const Handle& b) {
    return a.role == b.role && a.axis == b.axis && a.sign == b.sign && (a.role != Handle::Role::Corner || (a.axisB == b.axisB && a.signB == b.signB));
}

// ---- Handles ----

std::vector<Handle> HandlesFor(const entt::registry& registry, entt::entity entity, const CameraComponent& camera, bool twoD) {
    std::vector<Handle> handles;
    World shape;
    if (!validEntity(registry, entity) || !ColliderGeometry::DescribeEffective(registry, entity, shape)) return handles;

    const bool orthographic = camera.isOrthographic();
    const glm::vec3 front = unitOr(camera.front, glm::vec3(0.0f, 0.0f, -1.0f));
    const glm::vec3 right = unitOr(camera.right, shape.axes[0]);

    // A handle is offered unless it is behind the near plane (perspective), or its direction is along the line of sight: its motion
    // is then depth, which a mouse cannot drag.
    const auto offer = [&](const Handle& handle) {
        if (!finite3(handle.position)) return;
        if (!orthographic && !(glm::dot(handle.position - camera.position, front) > camera.nearPlane)) return;
        if (glm::length(handle.direction) > 0.5f) {
            const glm::vec3 view = orthographic ? front : unitOr(handle.position - camera.position, front);
            if (std::fabs(glm::dot(handle.direction, view)) > kViewAlignedCos) return;
        }
        handles.push_back(handle);
    };

    switch (shape.kind) {
    case Kind::Box: {
        for (int axis = 0; axis < 3; ++axis) {
            if (!(shape.scale[axis] > kEpsilonLength)) continue;   // an axis with no length in the world cannot be dragged
            for (const int sign : {1, -1}) {
                Handle handle;
                handle.role = Handle::Role::Face;
                handle.axis = axis;
                handle.sign = sign;
                handle.direction = shape.axes[axis] * static_cast<float>(sign);
                handle.position = shape.centre + handle.direction * shape.halfExtent[axis];
                offer(handle);
            }
        }
        if (twoD) {
            // The section the view shows: when the view looks along one of the box's axes, the other two make a rectangle, and its four
            // corners are handles. A view along none of them shows no section of the box, and so offers no corner.
            int depthAxis = 0;
            for (int axis = 1; axis < 3; ++axis) {
                if (std::fabs(glm::dot(shape.axes[axis], front)) > std::fabs(glm::dot(shape.axes[depthAxis], front))) depthAxis = axis;
            }
            if (std::fabs(glm::dot(shape.axes[depthAxis], front)) > kViewAlignedCos) {
                const int a = depthAxis == 0 ? 1 : 0;
                const int b = depthAxis == 2 ? 1 : 2;
                if (shape.scale[a] > kEpsilonLength && shape.scale[b] > kEpsilonLength) {
                    for (const int signA : {1, -1}) {
                        for (const int signB : {1, -1}) {
                            Handle handle;
                            handle.role = Handle::Role::Corner;
                            handle.axis = a;
                            handle.sign = signA;
                            handle.axisB = b;
                            handle.signB = signB;
                            handle.normal = shape.axes[depthAxis];
                            handle.position = shape.centre + shape.axes[a] * (static_cast<float>(signA) * shape.halfExtent[a]) +
                                              shape.axes[b] * (static_cast<float>(signB) * shape.halfExtent[b]);
                            offer(handle);
                        }
                    }
                }
            }
        }
        break;
    }
    case Kind::Sphere: {
        if (!(largestOf(shape.scale) > kEpsilonLength)) break;
        Handle handle;
        handle.role = Handle::Role::Radius;
        handle.direction = right;
        handle.normal = front;
        handle.position = shape.centre + right * shape.radius;
        offer(handle);
        break;
    }
    case Kind::Capsule: {
        if (shape.scale.y > kEpsilonLength) {
            for (const int sign : {1, -1}) {
                Handle handle;
                handle.role = Handle::Role::CapEnd;
                handle.axis = 1;
                handle.sign = sign;
                handle.direction = shape.axes[1] * static_cast<float>(sign);
                handle.position = shape.centre + handle.direction * shape.halfHeight;
                offer(handle);
            }
        }
        if (std::max(shape.scale.x, shape.scale.z) > kEpsilonLength) {
            // Across both the capsule's axis and the line of sight, so that it is on the silhouette; along the camera's right when the
            // capsule is seen end on and every direction across it is as good as another.
            const glm::vec3 lateral = unitOr(glm::cross(shape.axes[1], front), right);
            Handle handle;
            handle.role = Handle::Role::Radius;
            handle.direction = lateral;
            handle.normal = front;
            handle.position = shape.centre + lateral * shape.radius;
            offer(handle);
        }
        break;
    }
    default:
        break;
    }
    return handles;
}

// ---- Dragging ----

DragState BeginDrag(const entt::registry& registry, entt::entity entity, const Handle& handle, const Ray& mouse) {
    DragState state;
    World shape;
    if (!validEntity(registry, entity) || !ColliderGeometry::DescribeEffective(registry, entity, shape) || !Editable(shape.kind)) return state;

    state.kind = shape.kind;
    state.handle = handle;
    state.centre = shape.centre;
    for (int axis = 0; axis < 3; ++axis) state.axes[axis] = shape.axes[axis];
    state.scale = shape.scale;
    state.radiusWorld = shape.radius;

    switch (shape.kind) {
    case Kind::Box: {
        const auto& box = registry.get<BoxColliderComponent>(entity);
        state.startSize = box.size;
        state.startCenter = box.center;
        break;
    }
    case Kind::Sphere:
        // The radius as the component has it, to which the move is added: the world radius divided by the scale is the radius only to within a
        // rounding, and a click that wrote it back would change the number by a bit and the scene with it.
        state.startRadius = registry.get<SphereColliderComponent>(entity).radius;
        break;
    case Kind::Capsule: {
        const auto& capsule = registry.get<CapsuleColliderComponent>(entity);
        state.startCenter = capsule.center;
        state.startRadius = capsule.radius;
        state.authoredHeight = capsule.height;
        // The height the solver sees: never below the two caps, so a capsule that is a ball starts from the ball's height and the end
        // handle then follows the mouse from where it is drawn.
        state.startHeight = capsule.height * 0.5f * shape.scale.y >= shape.radius || !(shape.scale.y > kEpsilonLength)
                                ? capsule.height
                                : 2.0f * shape.radius / shape.scale.y;
        break;
    }
    default:
        return state;
    }

    switch (handle.role) {
    case Handle::Role::Face: {
        if (shape.kind != Kind::Box || handle.axis < 0 || handle.axis > 2 || !(shape.scale[handle.axis] > kEpsilonLength)) return state;
        state.lineDir = shape.axes[handle.axis] * static_cast<float>(handle.sign);
        state.lineOrigin = shape.centre + state.lineDir * shape.halfExtent[handle.axis];
        if (!lineParam(state.lineOrigin, state.lineDir, mouse, state.startParam)) return state;
        break;
    }
    case Handle::Role::CapEnd: {
        if (shape.kind != Kind::Capsule || !(shape.scale.y > kEpsilonLength)) return state;
        state.lineDir = shape.axes[1] * static_cast<float>(handle.sign);
        state.lineOrigin = shape.centre + state.lineDir * shape.halfHeight;
        if (!lineParam(state.lineOrigin, state.lineDir, mouse, state.startParam)) return state;
        break;
    }
    case Handle::Role::Corner: {
        if (shape.kind != Kind::Box || handle.axis < 0 || handle.axis > 2 || handle.axisB < 0 || handle.axisB > 2 || handle.axis == handle.axisB) return state;
        if (!(shape.scale[handle.axis] > kEpsilonLength) || !(shape.scale[handle.axisB] > kEpsilonLength)) return state;
        // The plane of the section the corner is on: through the corner, along the box's two axes, so that the mouse is read where the
        // corner is drawn.
        state.planeNormal = shape.axes[thirdAxis(handle.axis, handle.axisB)];
        state.lineOrigin = shape.centre + shape.axes[handle.axis] * (static_cast<float>(handle.sign) * shape.halfExtent[handle.axis]) +
                           shape.axes[handle.axisB] * (static_cast<float>(handle.signB) * shape.halfExtent[handle.axisB]);
        if (!planeHit(state.lineOrigin, state.planeNormal, mouse, state.startPoint)) return state;
        break;
    }
    case Handle::Role::Radius: {
        if (shape.kind != Kind::Sphere && shape.kind != Kind::Capsule) return state;
        const float radiusScale = shape.kind == Kind::Sphere ? largestOf(shape.scale) : std::max(shape.scale.x, shape.scale.z);
        if (!(radiusScale > kEpsilonLength)) return state;
        // The plane through the handle that faces the camera, which holds the centre (the handle is across the view from it).
        state.planeNormal = unitOr(handle.normal, unitOr(mouse.direction, glm::vec3(0.0f, 0.0f, -1.0f)));
        state.lineOrigin = handle.position;
        if (shape.kind == Kind::Capsule) {
            state.radialDir = unitOr(handle.direction, unitOr(glm::cross(shape.axes[1], state.planeNormal), shape.axes[0]));
        }
        if (!planeHit(handle.position, state.planeNormal, mouse, state.startPoint)) return state;
        break;
    }
    }
    state.valid = true;
    return state;
}

bool ApplyDrag(entt::registry& registry, entt::entity entity, const DragState& state, const Ray& mouse, float snap) {
    if (!state.valid || !validEntity(registry, entity)) return false;
    // The entity must still have the collider the drag began on, and it must still be the one the solver uses.
    if (Effective(registry, entity) != state.kind) return false;

    const Handle& handle = state.handle;
    switch (handle.role) {
    case Handle::Role::Face: {
        auto* box = registry.try_get<BoxColliderComponent>(entity);
        float param = 0.0f;
        if (box == nullptr || !lineParam(state.lineOrigin, state.lineDir, mouse, param)) return false;
        const float delta = snapped(param - state.startParam, snap);
        const int axis = handle.axis;
        float size = state.startSize[axis] + delta / state.scale[axis];
        if (!std::isfinite(size)) return false;
        size = heldAt(size, state.startSize[axis], kMinSize);
        box->size[axis] = size;
        box->center[axis] = state.startCenter[axis] + static_cast<float>(handle.sign) * (size - state.startSize[axis]) * 0.5f;
        return true;
    }
    case Handle::Role::Corner: {
        auto* box = registry.try_get<BoxColliderComponent>(entity);
        glm::vec3 point(0.0f);
        if (box == nullptr || !planeHit(state.lineOrigin, state.planeNormal, mouse, point)) return false;
        const glm::vec3 moved = point - state.startPoint;
        const int axes[2] = {handle.axis, handle.axisB};
        const int signs[2] = {handle.sign, handle.signB};
        float sizes[2];
        for (int i = 0; i < 2; ++i) {
            const float delta = snapped(glm::dot(moved, state.axes[axes[i]] * static_cast<float>(signs[i])), snap);
            sizes[i] = state.startSize[axes[i]] + delta / state.scale[axes[i]];
            if (!std::isfinite(sizes[i])) return false;
            sizes[i] = heldAt(sizes[i], state.startSize[axes[i]], kMinSize);
        }
        for (int i = 0; i < 2; ++i) {
            box->size[axes[i]] = sizes[i];
            box->center[axes[i]] = state.startCenter[axes[i]] + static_cast<float>(signs[i]) * (sizes[i] - state.startSize[axes[i]]) * 0.5f;
        }
        return true;
    }
    case Handle::Role::Radius: {
        glm::vec3 point(0.0f);
        if (!planeHit(state.lineOrigin, state.planeNormal, mouse, point)) return false;
        // From where the grab began, so that the radius does not jump to wherever the mouse happens to be inside the handle's square.
        const float moved = snapped(radialDistance(state, point) - radialDistance(state, state.startPoint), snap);
        if (state.kind == Kind::Sphere) {
            auto* sphere = registry.try_get<SphereColliderComponent>(entity);
            if (sphere == nullptr) return false;
            const float radius = state.startRadius + moved / largestOf(state.scale);
            if (!std::isfinite(radius)) return false;
            sphere->radius = heldAt(radius, state.startRadius, kMinSize);
            return true;
        }
        auto* capsule = registry.try_get<CapsuleColliderComponent>(entity);
        if (capsule == nullptr) return false;
        const float radius = state.startRadius + moved / std::max(state.scale.x, state.scale.z);
        if (!std::isfinite(radius)) return false;
        capsule->radius = heldAt(radius, state.startRadius, kMinSize);
        return true;
    }
    case Handle::Role::CapEnd: {
        auto* capsule = registry.try_get<CapsuleColliderComponent>(entity);
        float param = 0.0f;
        if (capsule == nullptr || !lineParam(state.lineOrigin, state.lineDir, mouse, param)) return false;
        const float delta = snapped(param - state.startParam, snap);
        float height = state.startHeight + delta / state.scale.y;
        if (!std::isfinite(height)) return false;
        // Not under the two caps' own height: the solver sees max(height, two radii), so below that a smaller number moves nothing in the
        // world while the centre goes on moving with it - the other end would leave where it was and the ball would slide at half the
        // pointer's speed. The end that is dragged stops at the ball, and the other stays.
        height = heldAt(height, state.startHeight, std::max(kMinSize, 2.0f * state.radiusWorld / state.scale.y));
        // Back where the drag began (a click, or a ball pushed inward): the number the capsule was authored with, which for a ball is not the
        // height the solver sees and the drag started from.
        capsule->height = height == state.startHeight ? state.authoredHeight : height;
        capsule->center.y = state.startCenter.y + static_cast<float>(handle.sign) * (height - state.startHeight) * 0.5f;
        return true;
    }
    }
    return false;
}

int NearestHandle(const std::vector<Handle>& handles, const glm::mat4& viewProj, const glm::vec2& viewportPos, const glm::vec2& viewportSize,
                  const glm::vec2& mouse, float radiusPixels) {
    int best = -1;
    float bestDistance = radiusPixels * radiusPixels;
    for (size_t i = 0; i < handles.size(); ++i) {
        glm::vec2 screen(0.0f);
        if (!ProjectPoint(viewProj, viewportPos, viewportSize, handles[i].position, screen)) continue;
        const glm::vec2 offset = screen - mouse;
        const float distance = glm::dot(offset, offset);
        if (distance <= bestDistance) {
            bestDistance = distance;
            best = static_cast<int>(i);
        }
    }
    return best;
}

// ---- Projection ----

bool ProjectPoint(const glm::mat4& viewProj, const glm::vec2& viewportPos, const glm::vec2& viewportSize, const glm::vec3& point,
                  glm::vec2& out) {
    if (!(viewportSize.x > 0.0f) || !(viewportSize.y > 0.0f)) return false;
    const glm::vec4 clip = viewProj * glm::vec4(point, 1.0f);
    // NaN fails this too. A perspective w is the distance in front of the eye, so at or behind it the divide below would mirror the point.
    if (!(clip.w > kMinW)) return false;
    // Vulkan's clip space has +Y down and the matrices carry it, so NDC y is a straight remap of the pixel, as in ScreenPointToRay.
    const float ndcX = clip.x / clip.w;
    const float ndcY = clip.y / clip.w;
    if (!std::isfinite(ndcX) || !std::isfinite(ndcY)) return false;
    out = glm::vec2(viewportPos.x + (ndcX * 0.5f + 0.5f) * viewportSize.x, viewportPos.y + (ndcY * 0.5f + 0.5f) * viewportSize.y);
    return true;
}

bool ProjectSegment(const glm::mat4& viewProj, const glm::vec2& viewportPos, const glm::vec2& viewportSize, const glm::vec3& a,
                    const glm::vec3& b, glm::vec2& outA, glm::vec2& outB, float minW) {
    if (!(viewportSize.x > 0.0f) || !(viewportSize.y > 0.0f)) return false;
    glm::vec4 clipA = viewProj * glm::vec4(a, 1.0f);
    glm::vec4 clipB = viewProj * glm::vec4(b, 1.0f);
    if (!(std::isfinite(clipA.w) && std::isfinite(clipB.w))) return false;

    // The part with w >= minW, cut in homogeneous coordinates (where the segment is still straight) and before the divide.
    const bool aInFront = clipA.w >= minW;
    const bool bInFront = clipB.w >= minW;
    if (!aInFront && !bInFront) return false;
    if (!aInFront) {
        const float t = (minW - clipA.w) / (clipB.w - clipA.w);
        clipA = clipA + (clipB - clipA) * t;
        clipA.w = minW;
    } else if (!bInFront) {
        const float t = (minW - clipB.w) / (clipA.w - clipB.w);
        clipB = clipB + (clipA - clipB) * t;
        clipB.w = minW;
    }

    const auto toScreen = [&](const glm::vec4& clip) {
        const float ndcX = clip.x / clip.w;
        const float ndcY = clip.y / clip.w;
        return glm::vec2(viewportPos.x + (ndcX * 0.5f + 0.5f) * viewportSize.x, viewportPos.y + (ndcY * 0.5f + 0.5f) * viewportSize.y);
    };
    const glm::vec2 screenA = toScreen(clipA);
    const glm::vec2 screenB = toScreen(clipB);
    if (!(std::isfinite(screenA.x) && std::isfinite(screenA.y) && std::isfinite(screenB.x) && std::isfinite(screenB.y))) return false;
    outA = screenA;
    outB = screenB;
    return true;
}

bool ClipSegmentToRect(glm::vec2& a, glm::vec2& b, const glm::vec2& min, const glm::vec2& max) {
    const glm::vec2 delta = b - a;
    float t0 = 0.0f;
    float t1 = 1.0f;
    // For each of the four edges: p is the direction of travel across it (negative entering), q the distance to it from the start.
    const float p[4] = {-delta.x, delta.x, -delta.y, delta.y};
    const float q[4] = {a.x - min.x, max.x - a.x, a.y - min.y, max.y - a.y};
    for (int edge = 0; edge < 4; ++edge) {
        if (p[edge] == 0.0f) {
            if (q[edge] < 0.0f) return false;   // parallel to this edge and outside it
            continue;
        }
        const float t = q[edge] / p[edge];
        if (p[edge] < 0.0f) {
            if (t > t1) return false;
            t0 = std::max(t0, t);
        } else {
            if (t < t0) return false;
            t1 = std::min(t1, t);
        }
    }
    const glm::vec2 start = a;
    a = start + delta * t0;
    b = start + delta * t1;
    return true;
}

// ---- Fit and reset ----

bool FitToBounds(entt::registry& registry, entt::entity entity, const glm::vec3& boundsMin, const glm::vec3& boundsMax, bool keepDepth) {
    return FitToBounds(registry, entity, Effective(registry, entity), boundsMin, boundsMax, keepDepth);
}

bool FitToBounds(entt::registry& registry, entt::entity entity, Kind kind, const glm::vec3& boundsMin, const glm::vec3& boundsMax,
                 bool keepDepth) {
    if (!validEntity(registry, entity)) return false;
    const glm::vec3 centre = (boundsMin + boundsMax) * 0.5f;
    const glm::vec3 extent = glm::max(boundsMax - boundsMin, glm::vec3(0.0f));
    if (!finite3(centre) || !finite3(extent)) return false;

    // Where the 2D view leaves the depth alone, the depth is neither measured nor written.
    const auto recentre = [&](glm::vec3& center) {
        center.x = centre.x;
        center.y = centre.y;
        if (!keepDepth) center.z = centre.z;
    };

    switch (kind) {
    case Kind::Box: {
        auto* box = registry.try_get<BoxColliderComponent>(entity);
        if (box == nullptr) return false;
        box->size.x = std::max(extent.x, kMinSize);
        box->size.y = std::max(extent.y, kMinSize);
        if (!keepDepth) box->size.z = std::max(extent.z, kMinSize);
        recentre(box->center);
        return true;
    }
    case Kind::Sphere: {
        auto* sphere = registry.try_get<SphereColliderComponent>(entity);
        if (sphere == nullptr) return false;
        sphere->radius = std::max(0.5f * std::max({extent.x, extent.y, keepDepth ? 0.0f : extent.z}), kMinSize);
        recentre(sphere->center);
        return true;
    }
    case Kind::Capsule: {
        auto* capsule = registry.try_get<CapsuleColliderComponent>(entity);
        if (capsule == nullptr) return false;
        capsule->radius = std::max(0.5f * std::max(extent.x, keepDepth ? 0.0f : extent.z), kMinSize);
        capsule->height = std::max(extent.y, kMinSize);
        recentre(capsule->center);
        return true;
    }
    default:
        return false;
    }
}

bool ResetCenter(entt::registry& registry, entt::entity entity, Kind kind) {
    if (!validEntity(registry, entity)) return false;
    switch (kind) {
    case Kind::Box:
        if (auto* box = registry.try_get<BoxColliderComponent>(entity)) {
            box->center = glm::vec3(0.0f);
            return true;
        }
        return false;
    case Kind::Sphere:
        if (auto* sphere = registry.try_get<SphereColliderComponent>(entity)) {
            sphere->center = glm::vec3(0.0f);
            return true;
        }
        return false;
    case Kind::Capsule:
        if (auto* capsule = registry.try_get<CapsuleColliderComponent>(entity)) {
            capsule->center = glm::vec3(0.0f);
            return true;
        }
        return false;
    default:
        return false;
    }
}

// ---- The outline ----

namespace {

constexpr float kPi = 3.14159265358979323846f;

// A full circle of `segments` lines about `centre` in the plane spanned by the unit vectors u and v.
void circle(std::vector<Segment>& out, const glm::vec3& centre, const glm::vec3& u, const glm::vec3& v, float radius, int segments) {
    glm::vec3 previous = centre + u * radius;
    for (int i = 1; i <= segments; ++i) {
        const float angle = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(segments);
        const glm::vec3 point = centre + (u * std::cos(angle) + v * std::sin(angle)) * radius;
        out.push_back({previous, point});
        previous = point;
    }
}

// A half circle from +u over `up` to -u: the cap of a capsule.
void halfCircle(std::vector<Segment>& out, const glm::vec3& centre, const glm::vec3& u, const glm::vec3& up, float radius, int segments) {
    glm::vec3 previous = centre + u * radius;
    for (int i = 1; i <= segments; ++i) {
        const float angle = kPi * static_cast<float>(i) / static_cast<float>(segments);
        const glm::vec3 point = centre + (u * std::cos(angle) + up * std::sin(angle)) * radius;
        out.push_back({previous, point});
        previous = point;
    }
}

} // namespace

void OutlineOf(const World& shape, std::vector<Segment>& out, int arcSegments) {
    const int ring = std::max(arcSegments, 4) & ~1;   // even, so that a half circle is a whole number of segments
    switch (shape.kind) {
    case Kind::Box: {
        glm::vec3 half[3];
        for (int axis = 0; axis < 3; ++axis) half[axis] = shape.axes[axis] * shape.halfExtent[axis];
        // Twelve edges: along each axis, from the -1 face to the +1 face at each of the four corners of the other two.
        for (int axis = 0; axis < 3; ++axis) {
            const int other1 = (axis + 1) % 3;
            const int other2 = (axis + 2) % 3;
            for (const float s1 : {-1.0f, 1.0f}) {
                for (const float s2 : {-1.0f, 1.0f}) {
                    const glm::vec3 base = shape.centre + half[other1] * s1 + half[other2] * s2;
                    out.push_back({base - half[axis], base + half[axis]});
                }
            }
        }
        break;
    }
    case Kind::Sphere: {
        circle(out, shape.centre, shape.axes[1], shape.axes[2], shape.radius, ring);
        circle(out, shape.centre, shape.axes[0], shape.axes[2], shape.radius, ring);
        circle(out, shape.centre, shape.axes[0], shape.axes[1], shape.radius, ring);
        break;
    }
    case Kind::Capsule: {
        // Any two perpendicular directions across the axis will do: a capsule is round, whatever the matrix's lateral columns are.
        const glm::vec3 axis = shape.axes[1];
        const glm::vec3 u = unitOr(shape.axes[0] - axis * glm::dot(shape.axes[0], axis), unitOr(glm::cross(axis, glm::vec3(0.0f, 0.0f, 1.0f)),
                                                                                                 glm::vec3(1.0f, 0.0f, 0.0f)));
        const glm::vec3 v = glm::cross(axis, u);
        const glm::vec3 low = shape.centre - axis * shape.halfSegment;
        const glm::vec3 high = shape.centre + axis * shape.halfSegment;
        circle(out, low, u, v, shape.radius, ring);
        if (shape.halfSegment > 1e-5f) circle(out, high, u, v, shape.radius, ring);
        if (shape.halfSegment > 1e-5f) {
            for (const glm::vec3& across : {u, v, -u, -v}) out.push_back({low + across * shape.radius, high + across * shape.radius});
        }
        for (const glm::vec3& across : {u, v}) {
            halfCircle(out, high, across, axis, shape.radius, ring / 2);
            halfCircle(out, low, across, -axis, shape.radius, ring / 2);
        }
        break;
    }
    default:
        break;
    }
}

bool Outline(entt::registry& registry, entt::entity entity, Kind kind, std::vector<Segment>& out) {
    if (!validEntity(registry, entity) || kind == Kind::None) return false;

    if (Editable(kind)) {
        World shape;
        if (!ColliderGeometry::Describe(registry, entity, kind, shape)) return false;
        OutlineOf(shape, out);
        return true;
    }

    // A hull and a heightfield are the debug view's own lines for the entity (the net of a field included), and only for the collider the
    // solver uses: a shadowed one is not the shape that collides.
    if (Effective(registry, entity) != kind) return false;
    WorldShapes scratch;
    DebugDrawSettings settings;
    settings.throughGeometry = true;   // the overlay list, which is what is read below (EmitColliderOf does its own work whatever the switches say)
    DebugDraw::EmitColliderOf(registry, scratch, entity, settings);
    const std::vector<WorldShapes::Vertex>& vertices = scratch.OverlayVertices();
    if (vertices.size() < 2) return false;
    for (size_t i = 0; i + 1 < vertices.size(); i += 2) out.push_back({vertices[i].position, vertices[i + 1].position});
    return true;
}

} // namespace Supersonic::ColliderEdit

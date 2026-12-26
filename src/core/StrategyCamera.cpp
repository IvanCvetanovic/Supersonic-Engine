#include "core/StrategyCamera.hpp"

#include <algorithm>
#include <cmath>

#include "core/CameraFollow.hpp"
#include "core/CameraRig3D.hpp"
#include "core/DetMath.hpp"
#include "core/Raycast.hpp"

namespace Supersonic::StrategyCamera {

namespace {

bool finite(const glm::vec2& v) { return std::isfinite(v.x) && std::isfinite(v.y); }
bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
float orZero(float value) { return std::isfinite(value) ? value : 0.0f; }

// The limits the settings give, made into a range whatever they say.
float nearest(const StrategyCameraSettings& settings) { return std::max(0.01f, orZero(settings.minDistance)); }
float farthest(const StrategyCameraSettings& settings) { return std::max(nearest(settings), orZero(settings.maxDistance)); }
float heldDistance(const StrategyCameraSettings& settings, float distance) {
    return std::clamp(std::isfinite(distance) ? distance : farthest(settings), nearest(settings), farthest(settings));
}
float heldPitch(const StrategyCameraSettings& settings, float pitch) {
    const float low = std::clamp(orZero(settings.minPitch), -89.0f, 89.0f);
    const float high = std::clamp(orZero(settings.maxPitch), low, 89.0f);
    return std::clamp(std::isfinite(pitch) ? pitch : low, low, high);
}

void holdInBounds(StrategyCameraState& state, const StrategyCameraSettings& settings) {
    if (!settings.useBounds) return;
    state.focus = CameraRig3D::ClampFocus(state.focus, settings.boundsMin, settings.boundsMax);
    state.focusGoal = CameraRig3D::ClampFocus(state.focusGoal, settings.boundsMin, settings.boundsMax);
}

float eased(float value, float goal, float halfLife, float dt) {
    float unused = 0.0f;
    return CameraFollow::SmoothStep(CameraFollowComponent::Model::Lag, value, goal, unused, halfLife, dt);
}

} // namespace

void Place(StrategyCameraState& state, const StrategyCameraSettings& settings, const glm::vec3& focus, float yaw, float pitch, float distance) {
    if (finite(focus)) state.focus = state.focusGoal = focus;
    if (std::isfinite(yaw)) state.yaw = CameraRig3D::ShortestDegrees(0.0f, yaw);
    state.pitch = heldPitch(settings, pitch);
    state.distance = state.distanceGoal = heldDistance(settings, distance);
    state.rotating = false;
    state.dragging = false;
    state.rotateHeld = false;
    state.dragHeld = false;
    state.initialised = true;
    holdInBounds(state, settings);
}

void Update(StrategyCameraState& state, const StrategyCameraSettings& settings, const StrategyCameraInput& input, float dt) {
    const float seconds = (std::isfinite(dt) && dt > 0.0f) ? dt : 0.0f;
    state.time += seconds;
    state.trauma = CameraFollow::DecayTrauma(state.trauma, settings.shakeDecay, seconds);

    // ---- Turn and tilt.
    const float step = orZero(settings.turnSpeed) * seconds;
    float yaw = state.yaw + std::clamp(orZero(input.turn), -1.0f, 1.0f) * step;
    float pitch = state.pitch + std::clamp(orZero(input.tilt), -1.0f, 1.0f) * step;
    if (input.rotating && finite(input.mouseDelta)) {
        yaw += input.mouseDelta.x * orZero(settings.dragTurn);
        pitch -= input.mouseDelta.y * orZero(settings.dragTurn);   // the mouse moving down looks down
    }
    state.yaw = CameraRig3D::ShortestDegrees(0.0f, yaw);
    state.pitch = heldPitch(settings, pitch);

    // ---- Zoom: every notch the same fraction of the distance, the distance easing to where the notches put its goal.
    const float notches = orZero(input.notches) + std::clamp(orZero(input.zoomRate), -1.0f, 1.0f) * orZero(settings.zoomKeySpeed) * seconds;
    if (notches != 0.0f) {
        const float base = 1.0f - std::clamp(orZero(settings.zoomStep), 0.0f, 0.9f);
        state.distanceGoal = heldDistance(settings, state.distanceGoal * DetMath::pow(base, notches));
    }
    state.distance = heldDistance(settings, eased(state.distance, heldDistance(settings, state.distanceGoal), settings.zoomHalfLife, seconds));

    // ---- Pan: the keys and the pointer at the edge, on the ground as the view is turned.
    glm::vec2 pan = finite(input.pan) ? input.pan : glm::vec2(0.0f);
    if (settings.edgeScroll && input.pointerInView && finite(input.pointer) && finite(input.viewSize)) {
        glm::vec2 pointer = input.pointer;
        if (input.pointerConfined) {
            pointer.x = std::clamp(pointer.x, 0.0f, std::max(input.viewSize.x - 0.5f, 0.0f));
            pointer.y = std::clamp(pointer.y, 0.0f, std::max(input.viewSize.y - 0.5f, 0.0f));
        }
        pan += CameraRig3D::EdgePan(pointer, input.viewSize, settings.edgeMargin);
    }
    const float length = glm::length(pan);
    if (length > 1.0f) pan /= length;
    const float scale = settings.referenceDistance > 0.0f ? state.distance / settings.referenceDistance : 1.0f;
    state.focusGoal += CameraRig3D::GroundPan(state.yaw, pan) * (orZero(settings.panSpeed) * orZero(scale) * seconds);

    // ---- A drag is taken at once, so that what was grabbed stays under the pointer.
    if (finite(input.drag)) {
        const glm::vec3 offset(input.drag.x, 0.0f, input.drag.z);
        state.focus += offset;
        state.focusGoal += offset;
    }
    holdInBounds(state, settings);

    state.focus.x = eased(state.focus.x, state.focusGoal.x, settings.focusHalfLife, seconds);
    state.focus.z = eased(state.focus.z, state.focusGoal.z, settings.focusHalfLife, seconds);
    // Following the ground, the height is FollowGround's and has its own half-life.
    if (!settings.followGround) state.focus.y = eased(state.focus.y, state.focusGoal.y, settings.focusHalfLife, seconds);
}

void FollowGround(StrategyCameraState& state, const StrategyCameraSettings& settings, float groundHeight, float dt) {
    if (!settings.followGround || !std::isfinite(groundHeight)) return;
    state.focusGoal.y = groundHeight;
    state.focus.y = eased(state.focus.y, groundHeight, settings.groundHalfLife, dt);
}

bool Focus(StrategyCameraState& state, const StrategyCameraSettings& settings, const glm::vec3& point, bool snap) {
    if (!finite(point)) return false;
    state.focusGoal = point;
    if (snap) state.focus = point;
    holdInBounds(state, settings);
    return true;
}

bool Focus(StrategyCameraState& state, const StrategyCameraSettings& settings, std::span<const glm::vec3> points, bool snap) {
    bool any = false;
    glm::vec3 low(0.0f), high(0.0f);
    for (const glm::vec3& point : points) {
        if (!finite(point)) continue;
        low = any ? glm::min(low, point) : point;
        high = any ? glm::max(high, point) : point;
        any = true;
    }
    return any && Focus(state, settings, (low + high) * 0.5f, snap);
}

void AddTrauma(StrategyCameraState& state, float amount) { state.trauma = CameraFollow::AddTrauma(state.trauma, amount); }

CameraComponent Apply(const CameraComponent& lens, const StrategyCameraState& state, const StrategyCameraSettings& settings, bool shaken) {
    CameraComponent camera = lens;
    camera.yaw = state.yaw;
    camera.pitch = state.pitch;
    CameraRig3D::SetBasis(camera);
    camera.position = state.focus - CameraRig3D::Forward(state.yaw, state.pitch) * state.distance;
    if (camera.isOrthographic() && state.orthoHeight > 0.0f && state.orthoDistance > 0.0f) {
        camera.orthoHeight = std::max(state.orthoHeight * state.distance / state.orthoDistance, 0.01f);
    }
    if (shaken) {
        const glm::vec2 offset = CameraFollow::ShakeOffset(settings.shakeSeed, state.trauma, settings.shakeMaxOffset, settings.shakeFrequency, state.time);
        camera.position += camera.right * offset.x + camera.up * offset.y;
    }
    return camera;
}

std::optional<glm::vec3> DragOffset(const CameraComponent& camera, const glm::vec2& viewSize, const glm::vec2& before, const glm::vec2& now, float planeHeight) {
    if (!finite(viewSize) || !(viewSize.x > 0.0f) || !(viewSize.y > 0.0f) || !finite(before) || !finite(now) || !std::isfinite(planeHeight)) return std::nullopt;
    CameraComponent seen = camera;
    seen.aspect = viewSize.x / viewSize.y;
    const auto onPlane = [&](const glm::vec2& pixel) -> std::optional<glm::vec3> {
        const Ray ray = Raycast::ScreenPointToRay(pixel, viewSize, seen);
        const float length = glm::length(ray.direction);
        if (!(length > 0.0f)) return std::nullopt;
        const glm::vec3 direction = ray.direction / length;
        if (!(direction.y < -0.05f)) return std::nullopt;   // level or upward: it grabs nothing near
        const float distance = (planeHeight - ray.origin.y) / direction.y;
        if (!(distance >= 0.0f)) return std::nullopt;
        return ray.origin + direction * distance;
    };
    const auto from = onPlane(before);
    const auto to = onPlane(now);
    if (!from || !to) return std::nullopt;
    glm::vec3 offset = *from - *to;
    offset.y = 0.0f;
    if (!finite(offset)) return std::nullopt;
    return offset;
}

} // namespace Supersonic::StrategyCamera

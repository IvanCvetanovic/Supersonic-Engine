#include "core/CameraFollow.hpp"

#include <algorithm>
#include <cmath>

#include "core/Activation.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/ViewportInfo.hpp"

namespace Supersonic {

namespace CameraFollow {

namespace {

constexpr float kInvLn2 = 1.44269504088896340736f;
constexpr double kTwoPi = 6.283185307179586;

bool finite(float value) { return std::isfinite(value); }

// e^-z for a z of zero or more, from the one exponential DetMath has: 0.5^(z / ln 2).
float expNegative(float z) { return DetMath::pow(0.5f, z * kInvLn2); }

// A well mixed 32-bit value from a seed, an axis and a term: the phase of one sine of the shake. Integer arithmetic only, so it is
// the same on every machine; two seeds, or two axes of one seed, have unrelated phases.
uint32_t phaseHash(uint32_t seed, uint32_t axis, uint32_t term) {
    uint32_t h = seed * 0x9E3779B1u;
    h ^= (axis + 1u) * 0x85EBCA6Bu;
    h ^= (term + 1u) * 0xC2B2AE35u;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return h;
}

// The shake's noise on one axis, in [-1, 1]: three sines at one, 1.6 and 2.3 times the frequency, weighted 0.5, 0.3 and 0.2
// (they sum to 1, so the sum cannot leave the interval), each from a phase of its own. The turns are reduced in double with
// floor, which is exact, so a long run does not lose the sine's precision.
float shakeNoise(uint32_t seed, uint32_t axis, float frequency, double t) {
    constexpr double multiplier[3] = {1.0, 1.6, 2.3};
    constexpr float weight[3] = {0.5f, 0.3f, 0.2f};
    float sum = 0.0f;
    for (uint32_t term = 0; term < 3; ++term) {
        const double phase = static_cast<double>(phaseHash(seed, axis, term) & 0xFFFFu) / 65536.0;
        const double turns = static_cast<double>(frequency) * multiplier[term] * t + phase;
        const double fraction = turns - std::floor(turns);
        sum += weight[term] * DetMath::sin(static_cast<float>(fraction * kTwoPi));
    }
    return sum;
}

} // namespace

float SmoothStep(CameraFollowComponent::Model model, float value, float goal, float& velocity, float time, float dt) {
    if (!finite(goal)) return value;
    if (!finite(value)) {
        velocity = 0.0f;
        return goal;
    }
    if (!(dt > 0.0f)) return value;   // zero, negative and NaN: no time passed
    if (model == CameraFollowComponent::Model::Instant || !(time > 0.0f) || !finite(time) || !finite(dt)) {
        velocity = 0.0f;
        return goal;
    }

    if (model == CameraFollowComponent::Model::Lag) {
        velocity = 0.0f;
        const float remaining = goal - value;
        const float result = goal - remaining * DetMath::pow(0.5f, dt / time);
        return finite(result) ? result : goal;
    }

    // Damped: the exact solution of the critically damped spring, x(t) = (x0 + (v0 + w x0) t) e^-wt, v(t) = (v0 - w (v0 + w x0) t) e^-wt,
    // about the goal, with w = 2 / T. Exact for any step, so the cadence the ticks arrive at does not change where it ends.
    if (!finite(velocity)) velocity = 0.0f;
    const float w = 2.0f / time;
    const float z = w * dt;
    const float decay = finite(z) ? expNegative(z) : 0.0f;
    if (decay == 0.0f) {
        velocity = 0.0f;
        return goal;
    }
    const float x0 = value - goal;
    const float temp = (velocity + w * x0) * dt;
    const float result = goal + (x0 + temp) * decay;
    const float newVelocity = (velocity - w * temp) * decay;
    if (!finite(result) || !finite(newVelocity)) {
        velocity = 0.0f;
        return goal;
    }
    velocity = newVelocity;
    return result;
}

float DeadZoneGoal(float camera, float target, float halfExtent) {
    if (!finite(camera)) return target;
    if (!finite(target)) return camera;
    const float half = (halfExtent > 0.0f && finite(halfExtent)) ? halfExtent : 0.0f;
    const float difference = target - camera;
    if (difference > half) return target - half;
    if (difference < -half) return target + half;
    return camera;
}

glm::vec2 LookAheadGoal(CameraFollowComponent::LookAhead source, const glm::vec2& velocity, float facing, float distance,
                        float time) {
    if (!(distance > 0.0f) || !finite(distance)) return glm::vec2(0.0f);
    switch (source) {
        case CameraFollowComponent::LookAhead::Velocity: {
            if (!finite(velocity.x) || !finite(velocity.y) || !(time > 0.0f) || !finite(time)) return glm::vec2(0.0f);
            glm::vec2 ahead(velocity.x * time, velocity.y * time);
            if (!finite(ahead.x) || !finite(ahead.y)) return glm::vec2(0.0f);
            const float length = std::sqrt(ahead.x * ahead.x + ahead.y * ahead.y);
            if (!finite(length)) return glm::vec2(0.0f);
            if (length > distance) {
                const float scale = distance / length;
                ahead.x *= scale;
                ahead.y *= scale;
            }
            return ahead;
        }
        case CameraFollowComponent::LookAhead::Facing:
            if (!finite(facing)) return glm::vec2(0.0f);
            return glm::vec2(facing > 0.0f ? distance : (facing < 0.0f ? -distance : 0.0f), 0.0f);
        case CameraFollowComponent::LookAhead::None:
            break;
    }
    return glm::vec2(0.0f);
}

glm::vec2 ViewHalfExtent(float orthoHeight, float aspect) {
    if (!(orthoHeight > 0.0f) || !finite(orthoHeight)) return glm::vec2(0.0f);
    const float halfHeight = orthoHeight * 0.5f;
    const float halfWidth = (aspect > 0.0f && finite(aspect)) ? halfHeight * aspect : 0.0f;
    return glm::vec2(finite(halfWidth) ? halfWidth : 0.0f, halfHeight);
}

float ClampAxis(float value, float lo, float hi, float halfView) {
    if (!finite(lo) || !finite(hi) || std::isnan(value)) return value;
    if (lo > hi) std::swap(lo, hi);
    const float half = (halfView > 0.0f && finite(halfView)) ? halfView : 0.0f;
    const float low = lo + half;
    const float high = hi - half;
    if (low > high) return lo * 0.5f + hi * 0.5f;   // the view is wider than the interval: its middle
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

glm::vec2 ClampToBounds(const glm::vec2& position, const glm::vec2& boundsMin, const glm::vec2& boundsMax,
                        const glm::vec2& halfView, glm::bvec2* clamped) {
    const glm::vec2 result(ClampAxis(position.x, boundsMin.x, boundsMax.x, halfView.x),
                           ClampAxis(position.y, boundsMin.y, boundsMax.y, halfView.y));
    if (clamped != nullptr) {
        clamped->x = !std::isnan(position.x) && result.x != position.x;
        clamped->y = !std::isnan(position.y) && result.y != position.y;
    }
    return result;
}

float ClampZoom(float orthoHeight, float minHeight, float maxHeight) {
    if (!finite(orthoHeight)) return orthoHeight;
    float lo = (minHeight > 0.0f && finite(minHeight)) ? minHeight : 0.0f;
    float hi = (maxHeight > 0.0f && finite(maxHeight)) ? maxHeight : 0.0f;
    if (lo > 0.0f && hi > 0.0f && lo > hi) std::swap(lo, hi);
    if (lo > 0.0f && orthoHeight < lo) orthoHeight = lo;
    if (hi > 0.0f && orthoHeight > hi) orthoHeight = hi;
    return orthoHeight;
}

float AddTrauma(float trauma, float amount) {
    const float base = finite(trauma) ? trauma : 0.0f;
    const float added = (amount > 0.0f && finite(amount)) ? amount : 0.0f;
    return std::clamp(base + added, 0.0f, kMaxTrauma);
}

float DecayTrauma(float trauma, float decayPerSecond, float dt) {
    const float base = finite(trauma) ? trauma : 0.0f;
    if (!(decayPerSecond > 0.0f) || !finite(decayPerSecond) || !(dt > 0.0f) || !finite(dt)) return std::clamp(base, 0.0f, kMaxTrauma);
    return std::clamp(base - decayPerSecond * dt, 0.0f, kMaxTrauma);
}

glm::vec2 ShakeOffset(uint32_t seed, float trauma, float maxOffset, float frequency, double t) {
    const float level = std::clamp(finite(trauma) ? trauma : 0.0f, 0.0f, kMaxTrauma);
    if (!(maxOffset > 0.0f) || !finite(maxOffset) || !(level > 0.0f)) return glm::vec2(0.0f);
    if (!finite(frequency) || !std::isfinite(t)) return glm::vec2(0.0f);
    const float amplitude = maxOffset * (level * level);
    return glm::vec2(amplitude * shakeNoise(seed, 0u, frequency, t), amplitude * shakeNoise(seed, 1u, frequency, t));
}

float SnapToGrid(float value, float step) {
    if (!(step > 0.0f) || !finite(step) || !finite(value)) return value;
    return std::floor(value / step + 0.5f) * step;
}

glm::vec3 SnapCameraPosition(const glm::vec3& position, const glm::vec3& right, const glm::vec3& up, float step) {
    if (!(step > 0.0f) || !finite(step)) return position;
    const float u = position.x * right.x + position.y * right.y + position.z * right.z;
    const float v = position.x * up.x + position.y * up.y + position.z * up.z;
    const float du = SnapToGrid(u, step) - u;
    const float dv = SnapToGrid(v, step) - v;
    if (!finite(du) || !finite(dv)) return position;
    return glm::vec3(position.x + right.x * du + up.x * dv,
                     position.y + right.y * du + up.y * dv,
                     position.z + right.z * du + up.z * dv);
}

float FitOrthoHeight(CameraFollowComponent::Fit fit, const glm::vec2& designSize, float pixelsPerUnit, uint32_t targetWidth,
                     uint32_t targetHeight, float* scaleOut) {
    if (fit == CameraFollowComponent::Fit::None || targetWidth == 0 || targetHeight == 0) return 0.0f;
    if (!(designSize.x > 0.0f) || !(designSize.y > 0.0f) || !finite(designSize.x) || !finite(designSize.y)) return 0.0f;
    if (!(pixelsPerUnit > 0.0f) || !finite(pixelsPerUnit)) return 0.0f;
    const float width = static_cast<float>(targetWidth);
    const float height = static_cast<float>(targetHeight);

    if (fit == CameraFollowComponent::Fit::Integer) {
        const float fits = std::floor(std::min(width / designSize.x, height / designSize.y));
        const float scale = std::max(1.0f, fits);
        if (scaleOut != nullptr) *scaleOut = scale;
        return height / (scale * pixelsPerUnit);
    }

    // Contain: the whole design area, at the target's own shape.
    const float aspect = width / height;
    return std::max(designSize.y / pixelsPerUnit, designSize.x / pixelsPerUnit / aspect);
}

glm::vec2 ParallaxShift(const glm::vec2& cameraXY, const glm::vec2& anchor, const glm::vec2& factor) {
    auto axis = [](float camera, float from, float f) {
        if (!finite(camera) || !finite(from) || !finite(f)) return 0.0f;
        const float shift = (camera - from) * (1.0f - f);
        return finite(shift) ? shift : 0.0f;   // a finite factor can still overflow the product (-1e38): that axis shifts nothing and not infinity
    };
    return glm::vec2(axis(cameraXY.x, anchor.x, factor.x), axis(cameraXY.y, anchor.y, factor.y));
}

} // namespace CameraFollow

// ---- The system ---------------------------------------------------------------------------------------------------------

namespace {

// The world xy of the target, and its facing, when it can be read: it exists, has a transform, and the position is a number.
bool readTarget(const entt::registry& registry, entt::entity target, glm::vec2& xy, float& facing) {
    glm::vec3 world(0.0f);
    if (!CameraFollowSystem::WorldPosition(registry, target, world)) return false;
    if (!std::isfinite(world.x) || !std::isfinite(world.y)) return false;
    xy = glm::vec2(world.x, world.y);
    facing = registry.get<TransformComponent>(target).scale.x;
    return true;
}

void step(entt::registry& registry, entt::entity entity, CameraFollowComponent& follow, CameraComponent& camera, float dt, float aspect) {
    using Follow = CameraFollowComponent;

    follow.trauma = CameraFollow::DecayTrauma(follow.trauma, follow.traumaDecay, dt);

    // ---- Zoom: an orthographic height heading for its target within its limits. A first tick adopts the camera's own height.
    const bool ortho = camera.isOrthographic();
    if (!follow.zoomInitialised) {
        const float own = (camera.orthoHeight > 0.0f && std::isfinite(camera.orthoHeight)) ? camera.orthoHeight : 10.0f;
        follow.zoom = CameraFollow::ClampZoom(own, follow.minOrthoHeight, follow.maxOrthoHeight);
        follow.zoomVelocity = 0.0f;
        follow.zoomInitialised = true;
    }
    const float zoomGoal = (follow.zoomTarget > 0.0f && std::isfinite(follow.zoomTarget))
                               ? CameraFollow::ClampZoom(follow.zoomTarget, follow.minOrthoHeight, follow.maxOrthoHeight)
                               : CameraFollow::ClampZoom(follow.zoom, follow.minOrthoHeight, follow.maxOrthoHeight);
    follow.zoom = CameraFollow::SmoothStep(follow.model, follow.zoom, zoomGoal, follow.zoomVelocity, follow.zoomSmoothTime, dt);
    follow.zoom = CameraFollow::ClampZoom(follow.zoom, follow.minOrthoHeight, follow.maxOrthoHeight);
    if (ortho) camera.orthoHeight = follow.zoom;

    // The view's half extent, from the zoom this tick ended on and the recording's own viewport shape.
    const glm::vec2 half = ortho ? CameraFollow::ViewHalfExtent(follow.zoom, aspect) : glm::vec2(0.0f);
    const auto clampToBounds = [&](glm::vec2& position) {
        if (!follow.useBounds) return;
        glm::bvec2 clamped(false);
        position = CameraFollow::ClampToBounds(position, follow.boundsMin, follow.boundsMax, half, &clamped);
        if (clamped.x) follow.velocity.x = 0.0f;
        if (clamped.y) follow.velocity.y = 0.0f;
    };

    // ---- Position.
    if (follow.target.id == EntityIds::kNone) {
        follow.initialised = false;
        follow.hasLastTarget = false;
        return;   // nothing to follow: the camera is left where the scene or a script put it
    }

    glm::vec2 targetXY(0.0f);
    float facing = 0.0f;
    const entt::entity targetEntity = follow.target.Resolve(registry);
    const bool readable = targetEntity != entt::null && readTarget(registry, targetEntity, targetXY, facing);

    if (readable) {
        const glm::vec2 offset((std::isfinite(follow.offset.x) ? follow.offset.x : 0.0f), (std::isfinite(follow.offset.y) ? follow.offset.y : 0.0f));
        if (!follow.initialised) {
            // First tick, or the first after a cut: the camera is put on its goal.
            follow.position = targetXY + offset;
            follow.velocity = glm::vec2(0.0f);
            follow.lookAheadValue = glm::vec2(0.0f);
            follow.initialised = true;
            clampToBounds(follow.position);
            // A JUMP IS NOT DRAWN AS A SLIDE. The frames until the next tick are drawn between the interpolated camera's last two poses, and the older of them is where the
            // camera was before this jump: left as it is, a cut streaks across the whole distance in the frames after it (at 144 Hz over 60 ticks, two or three of them). Clearing
            // `captured` makes this tick's EndTick take the new pose as both ends (the first tick of any interpolated entity does the same), so the picture is on the goal at once.
            // Interpolation state is neither hashed nor saved, so nothing a replay reads moves.
            if (auto* interpolated = registry.try_get<InterpolatedCameraComponent>(entity)) interpolated->captured = false;
        } else {
            const glm::vec2 targetVelocity = follow.hasLastTarget ? (targetXY - follow.lastTarget) / dt : glm::vec2(0.0f);
            const glm::vec2 lookGoal = CameraFollow::LookAheadGoal(follow.lookAheadSource, targetVelocity, facing,
                                                                  follow.lookAheadDistance, follow.lookAheadTime);
            float ignored = 0.0f;
            follow.lookAheadValue.x = CameraFollow::SmoothStep(Follow::Model::Lag, follow.lookAheadValue.x, lookGoal.x, ignored, follow.lookAheadHalfLife, dt);
            follow.lookAheadValue.y = CameraFollow::SmoothStep(Follow::Model::Lag, follow.lookAheadValue.y, lookGoal.y, ignored, follow.lookAheadHalfLife, dt);

            // The dead zone is about the camera without its look-ahead, so the look-ahead never pushes the target out of the box.
            const glm::vec2 base = follow.position - follow.lookAheadValue;
            const glm::vec2 wanted = targetXY + offset;
            glm::vec2 goal(CameraFollow::DeadZoneGoal(base.x, wanted.x, follow.deadZone.x) + follow.lookAheadValue.x,
                           CameraFollow::DeadZoneGoal(base.y, wanted.y, follow.deadZone.y) + follow.lookAheadValue.y);
            if (follow.useBounds) goal = CameraFollow::ClampToBounds(goal, follow.boundsMin, follow.boundsMax, half);

            follow.position.x = CameraFollow::SmoothStep(follow.model, follow.position.x, goal.x, follow.velocity.x, follow.smoothTime, dt);
            follow.position.y = CameraFollow::SmoothStep(follow.model, follow.position.y, goal.y, follow.velocity.y, follow.smoothTime, dt);
            clampToBounds(follow.position);   // a zoom can have moved the walls, and a spring can have carried the camera past one
        }
        follow.lastTarget = targetXY;
        follow.hasLastTarget = true;
    } else {
        // A target that is gone, has no transform or is at a position that is not a number holds the camera. The walls may have
        // moved (the zoom), so the held position is clamped again.
        follow.hasLastTarget = false;
        if (follow.initialised) clampToBounds(follow.position);
    }

    if (!follow.initialised) return;   // a target that has never been readable: nothing has been decided

    camera.position.x = follow.position.x;
    camera.position.y = follow.position.y;

    // A root camera's transform says where the camera is, for whatever hangs off it or reads it. A parented one would need the
    // inverse of its parent's matrix, and the camera is drawn from CameraComponent in any case.
    if (auto* transform = registry.try_get<TransformComponent>(entity)) {
        const auto* hierarchy = registry.try_get<HierarchyComponent>(entity);
        if (hierarchy == nullptr || hierarchy->parent == entt::null) {
            transform->position.x = follow.position.x;
            transform->position.y = follow.position.y;
        }
    }

    // The drawn pose is interpolated between ticks, so the camera is smooth at any frame rate.
    if (!registry.all_of<InterpolatedCameraComponent>(entity)) registry.emplace<InterpolatedCameraComponent>(entity);
}

} // namespace

void CameraFollowSystem::Update(entt::registry& registry, float dt) {
    if (!(dt > 0.0f) || !std::isfinite(dt)) return;

    float aspect = 0.0f;
    if (const auto* viewport = registry.ctx().find<ViewportInfo>()) {
        const glm::vec2 size = viewport->Size();
        if (size.x > 0.0f && size.y > 0.0f && std::isfinite(size.x) && std::isfinite(size.y)) aspect = size.x / size.y;
    }

    const bool anyInactive = Activation::Any(registry);
    for (const entt::entity entity : registry.view<CameraFollowComponent, CameraComponent>()) {
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        step(registry, entity, registry.get<CameraFollowComponent>(entity), registry.get<CameraComponent>(entity), dt, aspect);
    }
}

bool CameraFollowSystem::Cut(entt::registry& registry, entt::entity camera) {
    if (camera == entt::null || !registry.valid(camera)) return false;
    auto* follow = registry.try_get<CameraFollowComponent>(camera);
    if (follow == nullptr) return false;
    follow->initialised = false;
    follow->hasLastTarget = false;
    follow->velocity = glm::vec2(0.0f);
    follow->lookAheadValue = glm::vec2(0.0f);
    follow->zoomVelocity = 0.0f;
    if (follow->zoomTarget > 0.0f && std::isfinite(follow->zoomTarget)) {
        follow->zoom = CameraFollow::ClampZoom(follow->zoomTarget, follow->minOrthoHeight, follow->maxOrthoHeight);
        follow->zoomInitialised = true;
    }
    return true;
}

bool CameraFollowSystem::AddTrauma(entt::registry& registry, entt::entity camera, float amount) {
    if (camera == entt::null || !registry.valid(camera)) return false;
    auto* follow = registry.try_get<CameraFollowComponent>(camera);
    if (follow == nullptr) return false;
    follow->trauma = CameraFollow::AddTrauma(follow->trauma, amount);
    return true;
}

bool CameraFollowSystem::SetTarget(entt::registry& registry, entt::entity camera, entt::entity target) {
    if (camera == entt::null || !registry.valid(camera)) return false;
    auto* follow = registry.try_get<CameraFollowComponent>(camera);
    if (follow == nullptr) return false;
    EntityIds::Id id = EntityIds::kNone;
    if (target != entt::null && registry.valid(target)) {
        id = EntityIds::Of(registry, target);
        if (id == EntityIds::kNone) id = EntityIds::AssignIfInUse(registry, target);
    }
    // A DIFFERENT target forgets where the last one was. The target's velocity is its move since the last tick, and the last tick's place was the old target's: kept, the first
    // tick on a target thirty units away read as a walk of thirty units in one tick and kicked the look-ahead for a tick (the review of S16). The same target named again (a
    // script that says setTarget in every pass) is no change, and its velocity is still measured.
    if (id != follow->target.id) follow->hasLastTarget = false;
    follow->target.id = id;
    return true;
}

bool CameraFollowSystem::SetZoom(entt::registry& registry, entt::entity camera, float orthoHeight) {
    if (camera == entt::null || !registry.valid(camera)) return false;
    auto* follow = registry.try_get<CameraFollowComponent>(camera);
    if (follow == nullptr) return false;
    if (std::isfinite(orthoHeight) && orthoHeight >= 0.0f) follow->zoomTarget = orthoHeight;
    return true;
}

bool CameraFollowSystem::WorldPosition(const entt::registry& registry, entt::entity entity, glm::vec3& out) {
    if (entity == entt::null || !registry.valid(entity)) return false;
    const auto* transform = registry.try_get<TransformComponent>(entity);
    if (transform == nullptr) return false;
    const auto* hierarchy = registry.try_get<HierarchyComponent>(entity);
    if (hierarchy == nullptr || hierarchy->parent == entt::null) {
        out = transform->position;   // a root: the position itself, with none of a matrix's rounding
        return true;
    }

    glm::mat4 world = transform->getModelMatrix();
    entt::entity current = hierarchy->parent;
    for (int depth = 0; depth < 64; ++depth) {
        if (current == entt::null || !registry.valid(current)) return false;
        if (const auto* parent = registry.try_get<TransformComponent>(current)) world = parent->getModelMatrix() * world;
        const auto* up = registry.try_get<HierarchyComponent>(current);
        if (up == nullptr || up->parent == entt::null) {
            out = glm::vec3(world[3]);
            return true;
        }
        current = up->parent;
    }
    return false;
}

} // namespace Supersonic

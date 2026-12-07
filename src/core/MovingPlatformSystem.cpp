#include "core/MovingPlatformSystem.hpp"

#include <cmath>
#include <unordered_set>

#include "core/Activation.hpp"
#include "core/EntityIds.hpp"
#include "core/Log.hpp"
#include "core/PhysicsSystem.hpp"

namespace Supersonic {

namespace {

// The most segments a single tick may cross: a path of nothing but coincident points would otherwise loop for ever, and a tick that crosses more than this many
// real ones (a speed of a million metres a tick over 3-centimetre segments) has gone far past anything a platform is for.
constexpr int kMaxSegmentsPerTick = 1024;

// The warning for a platform that cannot be moved, once per (entity, scene), bounded as the character controller's memory is: forgotten when full.
constexpr size_t kMaxWarned = 64;
std::unordered_set<uint64_t>& warned() {
    static std::unordered_set<uint64_t> keys;
    return keys;
}

void warnNotKinematic(const entt::registry& registry, entt::entity entity) {
    const auto* scene = registry.ctx().find<SceneGeneration>();
    const uint64_t generation = scene != nullptr ? (scene->value & 0xFFFFFFull) : 0ull;
    const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(entity)) << 32) | generation;
    if (warned().count(key) != 0) return;
    if (warned().size() >= kMaxWarned) warned().clear();
    warned().insert(key);
    SUPERSONIC_LOG_WARN("MovingPlatform") << "An entity with a MovingPlatformComponent has no kinematic RigidBodyComponent, so it is not moved: MoveKinematic refuses a body that is not kinematic. "
                                             "Add a RigidBodyComponent with IsKinematic on, and a collider for the platform to be solid." << std::endl;
}

glm::vec3 parentWorldPoint(const entt::registry& registry, entt::entity entity, const glm::vec3& local) {
    const auto* hierarchy = registry.try_get<HierarchyComponent>(entity);
    if (hierarchy == nullptr || hierarchy->parent == entt::null || !registry.valid(hierarchy->parent)) return local;
    const auto* world = registry.try_get<WorldTransformComponent>(hierarchy->parent);
    if (world == nullptr) return local;
    return glm::vec3(world->matrix * glm::vec4(local, 1.0f));
}

bool finite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

} // namespace

uint32_t MovingPlatformSystem::SegmentCount(size_t waypointCount, bool pingPong) {
    if (waypointCount < 2) return 0;
    return static_cast<uint32_t>(pingPong ? 2 * (waypointCount - 1) : waypointCount);
}

void MovingPlatformSystem::SegmentEnds(const std::vector<glm::vec3>& waypoints, bool pingPong, uint32_t segment, glm::vec3& from, glm::vec3& to) {
    from = to = glm::vec3(0.0f);
    const uint32_t count = SegmentCount(waypoints.size(), pingPong);
    if (count == 0) return;
    segment %= count;
    if (!pingPong) {
        from = waypoints[segment];
        to = waypoints[(segment + 1) % waypoints.size()];
        return;
    }
    const uint32_t forward = static_cast<uint32_t>(waypoints.size()) - 1;
    if (segment < forward) {
        from = waypoints[segment];
        to = waypoints[segment + 1];
    } else {
        // The way back runs the first half in reverse: segment `forward` goes from the last point to the one before it.
        const uint32_t back = segment - forward;
        from = waypoints[forward - back];
        to = waypoints[forward - back - 1];
    }
}

glm::vec3 MovingPlatformSystem::PositionAt(const std::vector<glm::vec3>& waypoints, bool pingPong, uint32_t segment, float along) {
    glm::vec3 from(0.0f), to(0.0f);
    SegmentEnds(waypoints, pingPong, segment, from, to);
    const glm::vec3 span = to - from;
    const float length = std::sqrt(glm::dot(span, span));
    if (!(length > 0.0f)) return from;
    // From the segment's own start by the distance along it, clamped to the segment: a state written by hand that is past the end is at the end.
    const float t = along <= 0.0f ? 0.0f : (along >= length ? 1.0f : along / length);
    return t >= 1.0f ? to : from + span * t;
}

void MovingPlatformSystem::Advance(MovingPlatformComponent& platform, float gameTick) {
    const uint32_t count = SegmentCount(platform.waypoints.size(), platform.pingPong);
    if (count == 0) return;
    if (platform.segment >= count) platform.segment %= count;

    // Waiting at a waypoint: the wait is counted down and the platform does not move.
    if (platform.pauseLeft > 0) {
        --platform.pauseLeft;
        return;
    }
    if (!(platform.speed > 0.0f) || !(gameTick > 0.0f) || !std::isfinite(platform.speed) || !std::isfinite(gameTick)) return;

    float remaining = platform.speed * gameTick;
    if (!std::isfinite(remaining)) return;

    for (int crossed = 0; crossed < kMaxSegmentsPerTick && remaining > 0.0f; ++crossed) {
        glm::vec3 from(0.0f), to(0.0f);
        SegmentEnds(platform.waypoints, platform.pingPong, platform.segment, from, to);
        const glm::vec3 span = to - from;
        const float length = std::sqrt(glm::dot(span, span));
        if (!(length > 0.0f) || !std::isfinite(length)) {
            // A zero-length segment is passed over.
            platform.segment = (platform.segment + 1) % count;
            platform.along = 0.0f;
            continue;
        }
        const float left = length - platform.along;
        if (remaining < left) {
            platform.along += remaining;
            return;
        }
        // Arrives at the end of the segment with `remaining - left` of the step to spend.
        remaining -= left;
        platform.segment = (platform.segment + 1) % count;
        platform.along = 0.0f;
        if (platform.pauseTicks > 0) {
            // It stops exactly where it arrived, and the ticks that follow are the wait: this tick's move ends here.
            platform.pauseLeft = platform.pauseTicks;
            return;
        }
    }
}

void MovingPlatformSystem::Halt(entt::registry& registry, entt::entity entity) {
    auto* rigid = registry.try_get<RigidBodyComponent>(entity);
    if (rigid == nullptr || !rigid->isKinematic) return;
    rigid->velocity = glm::vec3(0.0f);
    rigid->angularVelocity = glm::vec3(0.0f);
}

bool MovingPlatformSystem::Attach(entt::registry& registry, entt::entity entity) {
    if (!registry.all_of<MovingPlatformComponent>(entity)) {
        auto& platform = registry.emplace<MovingPlatformComponent>(entity);
        const auto* transform = registry.try_get<TransformComponent>(entity);
        const glm::vec3 here = transform != nullptr ? transform->position : glm::vec3(0.0f);
        platform.waypoints = {here, here + glm::vec3(4.0f, 0.0f, 0.0f)};
    }
    // A body that is not there is made, kinematic. One that is there is the author's: kinematic is what it has to be, and a DYNAMIC one is not turned into it without a word.
    if (!registry.all_of<RigidBodyComponent>(entity)) registry.emplace<RigidBodyComponent>(entity).isKinematic = true;
    return registry.get<RigidBodyComponent>(entity).isKinematic;
}

void MovingPlatformSystem::Update(entt::registry& registry, float gameTick) {
    auto view = registry.view<MovingPlatformComponent, TransformComponent>();
    if (view.begin() == view.end()) return;

    const bool anyInactive = Activation::Any(registry);
    for (const entt::entity entity : view) {
        // A switched-off platform is not in the world (core/Activation.hpp): it does not move, and does not wait.
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;

        auto& platform = view.get<MovingPlatformComponent>(entity);
        // A platform with no path to follow (fewer than two waypoints, or one that is not a number) is not driven, and a kinematic body that nobody moves stands still: the
        // velocity its last move left is what the contact solve carries a rider by, and it would go on carrying them at that speed from a platform that does not move.
        bool drivable = platform.waypoints.size() >= 2;
        for (size_t i = 0; drivable && i < platform.waypoints.size(); ++i) drivable = finite3(platform.waypoints[i]);
        if (!drivable) {
            Halt(registry, entity);
            continue;
        }

        const auto* rigid = registry.try_get<RigidBodyComponent>(entity);
        if (rigid == nullptr || !rigid->isKinematic) {
            warnNotKinematic(registry, entity);
            continue;
        }

        Advance(platform, gameTick);
        const glm::vec3 local = PositionAt(platform.waypoints, platform.pingPong, platform.segment, platform.along);
        if (!finite3(local)) continue;
        // dt IS THE GAME TICK, not the physics step: see the class comment and PhysicsSystem::MoveKinematic.
        PhysicsSystem::MoveKinematic(registry, entity, parentWorldPoint(registry, entity, local), gameTick);
    }
}

} // namespace Supersonic

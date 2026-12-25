#include "core/PathFollowerSystem.hpp"

#include <cmath>
#include <unordered_map>
#include <unordered_set>

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/Log.hpp"
#include "core/MovingPlatformSystem.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/TransformSystem.hpp"

namespace Supersonic {

namespace {

bool finite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// The warning for a follower that cannot be moved, once per (entity, scene) and bounded, as the moving platform's is.
constexpr size_t kMaxWarned = 64;
void warnDynamic(const entt::registry& registry, entt::entity entity) {
    static std::unordered_set<uint64_t> warned;
    const auto* scene = registry.ctx().find<SceneGeneration>();
    const uint64_t generation = scene != nullptr ? (scene->value & 0xFFFFFFull) : 0ull;
    const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(entity)) << 32) | generation;
    if (warned.count(key) != 0) return;
    if (warned.size() >= kMaxWarned) warned.clear();
    warned.insert(key);
    SUPERSONIC_LOG_WARN("PathFollower") << "An entity with a PathFollowerComponent has a dynamic RigidBodyComponent, so it is left to the solver and not moved. "
                                           "Make the body kinematic (IsKinematic), or give it no body." << std::endl;
}

entt::entity parentOf(const entt::registry& registry, entt::entity entity) {
    const auto* hierarchy = registry.try_get<HierarchyComponent>(entity);
    if (hierarchy == nullptr || hierarchy->parent == entt::null || !registry.valid(hierarchy->parent)) return entt::null;
    return hierarchy->parent;
}

// The entity whose SplineComponent a follower without a route walks: the one it names, else its parent. Never itself.
entt::entity splineSourceOf(const entt::registry& registry, entt::entity entity, const PathFollowerComponent& follower) {
    const entt::entity source = follower.spline.id != EntityIds::kNone ? follower.spline.Resolve(registry) : parentOf(registry, entity);
    if (source == entt::null || source == entity || !registry.valid(source) || !registry.all_of<SplineComponent>(source)) return entt::null;
    if (Activation::Any(registry) && !Activation::IsActive(registry, source)) return entt::null;
    return source;
}

struct Move {
    entt::entity entity;
    PathFollowerSystem::Step step;
    glm::vec3 world;    // where it goes
    glm::vec3 local;    // the same in the parent's frame
    glm::vec3 travel;   // the direction of travel in the parent's frame; zero to leave the rotation alone
    bool parented;
    glm::mat4 parentWorld;   // where the parent IS (composed from its locals), for a parented mover
};

} // namespace

// The control points carried by the source's current world matrix (a Hermite tangent is a vector, carried by the linear part alone). Every spline type is affine
// invariant, so the curve of the carried points is the carried curve, and it is measured in world units.
SplinePath PathFollowerSystem::SplineInWorld(const entt::registry& registry, entt::entity source) {
    if (!registry.valid(source) || !registry.all_of<SplineComponent>(source)) return SplinePath{};
    const SplineComponent& spline = registry.get<SplineComponent>(source);
    const glm::mat4 world = TransformSystem::CurrentWorldMatrix(registry, source);
    const glm::mat3 linear(world);
    std::vector<glm::vec3> points;
    points.reserve(spline.points.size());
    for (size_t i = 0; i < spline.points.size(); ++i) {
        const bool tangent = spline.type == SplineType::Hermite && (i % 2) == 1;
        points.push_back(tangent ? linear * spline.points[i] : glm::vec3(world * glm::vec4(spline.points[i], 1.0f)));
    }
    return SplinePath::Build(spline.type, spline.closed, points);
}

PathFollowerSystem::Step PathFollowerSystem::Advance(PathMode mode, float distance, bool backwards, float speed, float dt, float length, bool closedPath) {
    Step out;
    if (!(length > 0.0f) || !std::isfinite(length)) {
        out.finished = mode == PathMode::Once;
        return out;
    }
    float at = std::isfinite(distance) ? distance : 0.0f;
    float step = speed * dt;
    if (!std::isfinite(step)) step = 0.0f;
    if (at < 0.0f) at = 0.0f;
    // A distance that is past the end of the path (a path cut shorter under its follower) is not walked to: the follower is put there. The slack is for a length that
    // moves in its last places when the curve is carried by a moving source.
    const bool cut = at > length + std::max(1.0e-3f, length * 1.0e-4f);
    switch (mode) {
    case PathMode::Once: {
        out.jumped = cut;
        if (at > length) at = length;
        float d = at + step;
        if (d < 0.0f) d = 0.0f;
        if (d > length) d = length;
        out.distance = d;
        out.finished = (speed > 0.0f && d >= length) || (speed < 0.0f && d <= 0.0f);
        break;
    }
    case PathMode::Loop: {
        // The end of an open loop is its start: a distance there or beyond (a finished Once follower made a Loop) is a jump back.
        const bool past = at >= length;
        if (past) at = std::fmod(at, length);
        const float raw = at + step;
        float d = std::fmod(raw, length);
        if (d < 0.0f) d += length;
        if (!(d < length)) d = 0.0f;
        out.distance = d;
        out.jumped = cut || (!closedPath && (past || raw >= length || raw < 0.0f));
        break;
    }
    case PathMode::PingPong: {
        out.jumped = cut;
        if (at > length) at = length;
        const float total = length * 2.0f;
        float phase = std::fmod((backwards ? total - at : at) + step, total);
        if (phase < 0.0f) phase += total;
        if (!(phase < total)) phase = 0.0f;
        out.backwards = phase > length;
        out.distance = out.backwards ? total - phase : phase;
        break;
    }
    }
    return out;
}

SplinePath PathFollowerSystem::PathOf(const entt::registry& registry, entt::entity entity) {
    const auto* follower = registry.try_get<PathFollowerComponent>(entity);
    if (follower == nullptr) return SplinePath{};
    if (!follower->route.empty()) return SplinePath::Build(SplineType::Polyline, false, follower->route);
    const entt::entity source = splineSourceOf(registry, entity, *follower);
    return source == entt::null ? SplinePath{} : SplineInWorld(registry, source);
}

void PathFollowerSystem::Update(entt::registry& registry, float gameTick) {
    auto view = registry.view<PathFollowerComponent, TransformComponent>();
    if (view.begin() == view.end()) return;

    const bool anyInactive = Activation::Any(registry);
    std::vector<Move> moves;
    std::vector<entt::entity> pathless;
    // A curve is measured once a tick however many follow it.
    std::unordered_map<entt::entity, SplinePath> splines;

    for (const entt::entity entity : view) {
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        const auto& follower = view.get<PathFollowerComponent>(entity);

        SplinePath routed;
        const SplinePath* path = &routed;
        if (!follower.route.empty()) {
            routed = SplinePath::Build(SplineType::Polyline, false, follower.route);
        } else if (const entt::entity source = splineSourceOf(registry, entity, follower); source != entt::null) {
            auto found = splines.find(source);
            if (found == splines.end()) found = splines.emplace(source, SplineInWorld(registry, source)).first;
            path = &found->second;
        }
        if (path->Empty()) {
            pathless.push_back(entity);
            continue;
        }

        const auto* rigid = registry.try_get<RigidBodyComponent>(entity);
        if (rigid != nullptr && !rigid->isKinematic && rigid->mass > 0.0f) {
            warnDynamic(registry, entity);
            continue;
        }

        Move move;
        move.entity = entity;
        move.step = Advance(follower.mode, follower.distance, follower.backwards, follower.speed, gameTick, path->Length(), path->Closed());
        move.world = path->SampleByDistance(move.step.distance);
        move.local = move.world;
        move.travel = glm::vec3(0.0f);
        move.parented = false;
        move.parentWorld = glm::mat4(1.0f);
        if (!finite3(move.world)) continue;
        if (follower.facing != PathFacing::None && follower.speed != 0.0f) {
            const bool reversed = (move.step.backwards) != (follower.speed < 0.0f);
            move.travel = path->TangentByDistance(move.step.distance) * (reversed ? -1.0f : 1.0f);
        }
        if (const entt::entity parent = parentOf(registry, entity); parent != entt::null) {
            // From where the parent IS at the start of this tick, so that a follower of a follower does not depend on which of the two is visited first.
            move.parented = true;
            move.parentWorld = TransformSystem::CurrentWorldMatrix(registry, parent);
            move.local = glm::vec3(glm::inverse(move.parentWorld) * glm::vec4(move.world, 1.0f));
            move.travel = glm::inverse(glm::mat3(move.parentWorld)) * move.travel;
            // A parent with no way back into its space (a zero scale): there is no local place to write, so it stays where it is, as one with no path does.
            if (!finite3(move.local)) {
                pathless.push_back(entity);
                continue;
            }
            if (!finite3(move.travel)) move.travel = glm::vec3(0.0f);
        }
        moves.push_back(move);
    }

    // Nobody is moving a pathless kinematic body: the velocity of its last move would go on carrying riders. A platform on the same entity is its own driver.
    for (const entt::entity entity : pathless) {
        if (!registry.all_of<MovingPlatformComponent>(entity)) MovingPlatformSystem::Halt(registry, entity);
    }

    for (const Move& move : moves) {
        auto& follower = registry.get<PathFollowerComponent>(move.entity);
        follower.distance = move.step.distance;
        follower.backwards = move.step.backwards;
        follower.finished = move.step.finished;

        auto* rigid = registry.try_get<RigidBodyComponent>(move.entity);
        if (rigid != nullptr && rigid->isKinematic && !move.step.jumped && !move.parented) {
            // dt IS THE GAME TICK: see PhysicsSystem::MoveKinematic.
            PhysicsSystem::MoveKinematic(registry, move.entity, move.world, gameTick);
        } else if (rigid != nullptr && rigid->isKinematic && !move.step.jumped) {
            // Parented: MoveKinematic would go back into the parent's space by the world cache, which is a frame old, so the follower would leave its path (further the more ticks a frame
            // has). The local place is written from the parent's own matrix, and the velocity is the motion within the parent, as a moving platform's is.
            TransformComponent& transform = registry.get<TransformComponent>(move.entity);
            const glm::vec3 was = glm::vec3(move.parentWorld * glm::vec4(transform.position, 1.0f));
            rigid->velocity = gameTick > 0.0f ? (move.world - was) / gameTick : glm::vec3(0.0f);
            transform.position = move.local;
        } else {
            registry.get<TransformComponent>(move.entity).position = move.local;
            if (rigid != nullptr && rigid->isKinematic) rigid->velocity = glm::vec3(0.0f);
            // A loop that crossed the seam of an open path went there, it did not travel: nothing is to be interpolated across it.
            if (move.step.jumped) InterpolationSystem::Snap(registry, move.entity);
        }

        auto& transform = registry.get<TransformComponent>(move.entity);
        if (follower.facing == PathFacing::Yaw && (move.travel.x != 0.0f || move.travel.z != 0.0f)) {
            transform.rotation.y = DetMath::atan2(move.travel.x, move.travel.z);
        } else if (follower.facing == PathFacing::Angle2D && (move.travel.x != 0.0f || move.travel.y != 0.0f)) {
            transform.rotation.z = DetMath::atan2(move.travel.y, move.travel.x);
        }
    }
}

bool PathFollowerSystem::FollowRoute(entt::registry& registry, entt::entity entity, const std::vector<glm::vec3>& points, float speed, const RouteOptions& options) {
    if (!registry.valid(entity) || !registry.all_of<TransformComponent>(entity) || points.empty()) return false;
    std::vector<glm::vec3> route;
    route.reserve(points.size() + 1);
    if (options.fromEntity) route.push_back(glm::vec3(TransformSystem::CurrentWorldMatrix(registry, entity)[3]));
    for (const glm::vec3& point : points) route.push_back(point + options.offset);
    for (const glm::vec3& point : route) {
        if (!finite3(point)) return false;
    }
    if (route.size() > kMaxSplinePoints) return false;

    auto& follower = registry.get_or_emplace<PathFollowerComponent>(entity);
    follower.spline = EntityRef{};
    follower.route = std::move(route);
    follower.speed = speed;
    follower.mode = options.mode;
    follower.facing = options.facing;
    follower.distance = 0.0f;
    follower.backwards = false;
    follower.finished = false;
    return true;
}

bool PathFollowerSystem::FollowRoute(entt::registry& registry, entt::entity entity, const std::vector<glm::vec3>& points, float speed) {
    return FollowRoute(registry, entity, points, speed, RouteOptions{});
}

} // namespace Supersonic

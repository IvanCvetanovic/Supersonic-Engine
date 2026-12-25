#include "core/NavAgentSystem.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/Steering.hpp"

namespace Supersonic {
namespace {

constexpr float kPi = 3.14159265358979323846f;
// A unit's substep is under half a cell along each axis, so it can never pass a cell without standing in it.
constexpr float kSubstepCells = 0.45f;
constexpr int kMaxSubsteps = 32;
// The least distance that counts as being on a goal: an arrive radius of 0 is this.
constexpr float kOnGoal = 1e-4f;

using Status = NavAgentComponent::Status;
using Goal = NavAgentComponent::Goal;

bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
// An authored number that can be used: finite and not negative, else 0.
float usable(float value) { return std::isfinite(value) && value > 0.0f ? value : 0.0f; }
float length(const glm::vec2& v) { return std::sqrt(v.x * v.x + v.y * v.y); }

// The plane a unit moves in: (x, z) on XZ, (x, y) on XY.
glm::vec2 planar(const NavBounds& bounds, const glm::vec3& world) {
    return bounds.plane == NavBounds::Plane::XY ? glm::vec2(world.x, world.y) : glm::vec2(world.x, world.z);
}
void place(const NavBounds& bounds, glm::vec3& world, const glm::vec2& at) {
    world.x = at.x;
    (bounds.plane == NavBounds::Plane::XY ? world.y : world.z) = at.y;
}
glm::vec3 inWorld(const NavBounds& bounds, const glm::vec2& at) {
    glm::vec3 world = bounds.origin;
    place(bounds, world, at);
    return world;
}

// The cell of a planar position; false off the grid.
bool cellOf(const NavBounds& bounds, const NavCostMap& map, const glm::vec2& at, uint32_t& x, uint32_t& y) {
    return bounds.CellAt(inWorld(bounds, at), map.Width(), map.Height(), x, y);
}

// Whether a unit whose middle is at `from` may go to `to`, a substep under half a cell along each axis: into an open cell, not off the grid,
// and not diagonally between two walls. A unit that stands in a wall may move anywhere (that is how it gets out); one that is off the grid may
// move anywhere off it and onto open cells.
bool mayMove(const NavBounds& bounds, const NavCostMap& map, const glm::vec2& from, const glm::vec2& to) {
    uint32_t fx = 0, fy = 0, tx = 0, ty = 0;
    const bool fromIn = cellOf(bounds, map, from, fx, fy);
    if (fromIn && map.Blocked(fx, fy)) return true;
    const bool toIn = cellOf(bounds, map, to, tx, ty);
    if (!toIn) return !fromIn;
    if (map.Blocked(tx, ty)) return false;
    return !fromIn || fx == tx || fy == ty || (!map.Blocked(fx, ty) && !map.Blocked(tx, fy));
}

// Moves `position` by `velocity * dt` against the walls, sliding along one that stops it, and takes out of `velocity` the part a wall stopped.
void moveAgainstWalls(const NavBounds& bounds, const NavCostMap* walls, glm::vec2& position, glm::vec2& velocity, float dt) {
    glm::vec2 delta = velocity * dt;
    if (walls == nullptr || !(bounds.cellSize > 0.0f)) {
        position += delta;
        return;
    }
    const float limit = kSubstepCells * bounds.cellSize;
    const float largest = std::max(std::fabs(delta.x), std::fabs(delta.y));
    int substeps = 1;
    if (largest > limit) {
        // A unit faster than the substeps can follow goes as far as they reach.
        const float most = limit * static_cast<float>(kMaxSubsteps);
        if (largest > most) delta *= most / largest;
        substeps = std::min(kMaxSubsteps, static_cast<int>(std::ceil(std::min(largest, most) / limit)));
    }
    glm::vec2 step = delta / static_cast<float>(substeps);
    for (int i = 0; i < substeps; ++i) {
        if (mayMove(bounds, *walls, position, position + step)) {
            position += step;
            continue;
        }
        // The slide: whichever axis alone is free, the larger first.
        const bool xFirst = std::fabs(step.x) >= std::fabs(step.y);
        const glm::vec2 alongX(step.x, 0.0f);
        const glm::vec2 alongY(0.0f, step.y);
        const glm::vec2 first = xFirst ? alongX : alongY;
        const glm::vec2 second = xFirst ? alongY : alongX;
        glm::vec2 kept(0.0f);
        if (first != glm::vec2(0.0f) && mayMove(bounds, *walls, position, position + first)) kept = first;
        else if (second != glm::vec2(0.0f) && mayMove(bounds, *walls, position, position + second)) kept = second;
        if (kept == glm::vec2(0.0f)) {
            velocity = glm::vec2(0.0f);
            return;
        }
        if (kept.x == 0.0f) velocity.x = 0.0f;
        if (kept.y == 0.0f) velocity.y = 0.0f;
        position += kept;
        step = kept;
    }
}

// The walls a unit of `sizeClass` sees: the grid's map, eroded for a larger class. Null with no grid.
const NavCostMap* wallsFor(const NavAgentWorld& world, uint32_t sizeClass) {
    if (world.grid == nullptr) return nullptr;
    const NavCostMap& base = world.grid->CostMap();
    if (base.CellCount() == 0) return nullptr;
    const uint32_t radius = std::min(sizeClass, kNavAgentMaxSizeClass);
    if (radius == 0 || world.classes == nullptr) return &base;
    return &world.classes->Map(base, radius);
}

// `heading` turned toward `toward` (a unit vector) by at most `maxAngle` radians; 0 or less is no limit. A turn right about goes to +.
glm::vec2 turned(const glm::vec2& heading, const glm::vec2& toward, float maxAngle) {
    if (!(maxAngle > 0.0f) || maxAngle >= kPi || heading == glm::vec2(0.0f)) return toward;
    if (heading.x * toward.x + heading.y * toward.y >= DetMath::cos(maxAngle)) return toward;
    const float cross = heading.x * toward.y - heading.y * toward.x;
    float s = 0.0f;
    float c = 1.0f;
    DetMath::sincos(cross >= 0.0f ? maxAngle : -maxAngle, s, c);
    const glm::vec2 h(heading.x * c - heading.y * s, heading.x * s + heading.y * c);
    const float size = length(h);
    return size > 0.0f ? h / size : toward;
}

// The direction the transform's yaw faces, in the plane.
glm::vec2 facing(const NavBounds& bounds, const glm::vec3& rotation) {
    float s = 0.0f;
    float c = 1.0f;
    DetMath::sincos(bounds.plane == NavBounds::Plane::XY ? rotation.z : rotation.y, s, c);
    return bounds.plane == NavBounds::Plane::XY ? glm::vec2(c, s) : glm::vec2(s, c);
}

// One upright terrain, placed as NavSystem::StampHeightfield places it.
struct Terrain {
    const Heightfield* field{nullptr};
    glm::vec3 origin{0.0f};
    glm::vec3 right{1.0f, 0.0f, 0.0f};
    glm::vec3 forward{0.0f, 0.0f, 1.0f};
    float scale{1.0f};
};

std::vector<Terrain> gatherTerrains(entt::registry& registry) {
    std::vector<Terrain> terrains;
    const bool anyInactive = Activation::Any(registry);
    for (auto [entity, world, collider] : registry.view<const WorldTransformComponent, const HeightfieldColliderComponent>().each()) {
        if (collider.isTrigger || (anyInactive && !Activation::IsActive(registry, entity))) continue;
        if (registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent>(entity)) continue;
        Terrain terrain;
        terrain.origin = glm::vec3(world.matrix[3]);
        glm::vec3 axes[3];
        float largest = 0.0f;
        for (int axis = 0; axis < 3; ++axis) {
            const glm::vec3 column(world.matrix[axis]);
            const float size = glm::length(column);
            axes[axis] = size > 1e-6f ? column / size : glm::vec3(axis == 0, axis == 1, axis == 2);
            largest = std::max(largest, size);
        }
        const bool upright = axes[1].y >= 1.0f - 1e-6f && std::fabs(axes[0].y) <= 1e-3f && std::fabs(axes[2].y) <= 1e-3f &&
                             std::fabs(glm::dot(axes[0], axes[2])) <= 1e-3f && glm::dot(glm::cross(axes[0], axes[1]), axes[2]) > 0.0f;
        if (!upright) continue;
        terrain.right = axes[0];
        terrain.forward = axes[2];
        terrain.scale = largest > 1e-6f ? largest : 1.0f;
        terrain.field = HeightfieldCache::For(registry).Get(collider);
        if (terrain.field != nullptr) terrains.push_back(terrain);
    }
    return terrains;
}

// The highest of the terrains under (x, z).
bool groundAt(const std::vector<Terrain>& terrains, float x, float z, float& out) {
    bool found = false;
    for (const Terrain& terrain : terrains) {
        const glm::vec3 offset(x - terrain.origin.x, 0.0f, z - terrain.origin.z);
        float local = 0.0f;
        if (!terrain.field->HeightAt(glm::dot(offset, terrain.right) / terrain.scale, glm::dot(offset, terrain.forward) / terrain.scale, local)) continue;
        const float height = terrain.origin.y + terrain.scale * local;
        if (!found || height > out) out = height;
        found = true;
    }
    return found;
}

bool movable(const entt::registry& registry, entt::entity entity) {
    if (const auto* hierarchy = registry.try_get<HierarchyComponent>(entity); hierarchy != nullptr && hierarchy->parent != entt::null) return false;
    if (const auto* body = registry.try_get<RigidBodyComponent>(entity); body != nullptr && !body->isKinematic) return false;
    return true;
}

// The units of this tick, in stable-id order (EntityIds::Before).
std::vector<entt::entity> gatherUnits(const entt::registry& registry) {
    std::vector<entt::entity> units;
    const bool anyInactive = Activation::Any(registry);
    for (auto [entity, agent, transform] : registry.view<const NavAgentComponent, const TransformComponent>().each()) {
        if ((anyInactive && !Activation::IsActive(registry, entity)) || !movable(registry, entity) || !finite(transform.position)) continue;
        units.push_back(entity);
    }
    std::sort(units.begin(), units.end(), [&registry](entt::entity a, entt::entity b) { return EntityIds::Before(registry, a, b); });
    return units;
}

// What one unit becomes this tick, worked out from the start of the tick and applied after every unit has been.
struct Step {
    entt::entity entity{entt::null};
    NavAgentComponent::State state;
    glm::vec3 position{0.0f};
    float yaw{0.0f};
    bool turns{false};
};

// The velocity the unit's orders ask for this tick, and its status.
glm::vec2 desiredFor(const NavAgentComponent& agent, const NavAgentWorld& world, const glm::vec2& at, NavAgentComponent::State& state, float dt) {
    if (state.goal == Goal::None || state.status == Status::Arrived || state.status == Status::Stuck) return glm::vec2(0.0f);
    const float speed = usable(agent.maxSpeed);
    const glm::vec2 target = planar(world.bounds, state.target);
    if (length(target - at) <= std::max(usable(agent.arriveRadius), kOnGoal)) {
        state.status = Status::Arrived;
        return glm::vec2(0.0f);
    }
    state.status = Status::Moving;
    return Steering::Arrive(at, target, speed, usable(agent.maxAcceleration), dt);
}

Step stepUnit(const entt::registry& registry, const NavAgentWorld& world, entt::entity entity, float dt, const std::vector<Terrain>& terrains) {
    const NavAgentComponent& agent = registry.get<NavAgentComponent>(entity);
    const TransformComponent& transform = registry.get<TransformComponent>(entity);
    Step step;
    step.entity = entity;
    step.state = agent.state;
    step.position = transform.position;
    NavAgentComponent::State& state = step.state;
    const glm::vec2 start = planar(world.bounds, transform.position);

    const glm::vec2 desired = desiredFor(agent, world, start, state, dt);

    // The heading turns toward where it wants to go; the speed it asks for is what its heading covers of that.
    float wanted = length(desired);
    if (wanted > 0.0f) {
        const glm::vec2 toward = desired / wanted;
        if (state.heading == glm::vec2(0.0f)) state.heading = facing(world.bounds, transform.rotation);
        const float rate = usable(agent.maxTurnRate);
        state.heading = turned(state.heading, toward, rate * dt);
        if (rate > 0.0f) wanted *= std::max(0.0f, state.heading.x * toward.x + state.heading.y * toward.y);
    }
    glm::vec2 change = state.heading * wanted - state.velocity;
    const float acceleration = usable(agent.maxAcceleration);
    if (acceleration > 0.0f) change = Steering::Limit(change, acceleration * dt);
    state.velocity += change;

    const bool moving = state.velocity != glm::vec2(0.0f);
    if (moving) {
        glm::vec2 at = start;
        moveAgainstWalls(world.bounds, wallsFor(world, agent.sizeClass), at, state.velocity, dt);
        place(world.bounds, step.position, at);
        if (agent.followGround && world.bounds.plane == NavBounds::Plane::XZ) {
            float height = 0.0f;
            if (groundAt(terrains, step.position.x, step.position.z, height)) step.position.y = height;
        }
    }
    step.turns = agent.faceHeading && (moving || wanted > 0.0f) && state.heading != glm::vec2(0.0f);
    if (step.turns) {
        step.yaw = world.bounds.plane == NavBounds::Plane::XY ? DetMath::atan2(state.heading.y, state.heading.x)
                                                              : DetMath::atan2(state.heading.x, state.heading.y);
    }
    return step;
}

// A new order: the goal and what it remembers of the last one start over. Velocity and heading are the unit's.
void order(NavAgentComponent::State& state, Goal goal, const glm::vec3& target) {
    state.goal = goal;
    state.status = goal == Goal::None ? Status::Idle : Status::Moving;
    state.target = target;
    state.path.clear();
    state.cursor = 0;
    state.windowTicks = 0;
    state.windowStart = glm::vec2(0.0f);
    state.windowRemaining = 0.0f;
    state.repaths = 0;
}

NavAgentComponent* agentOf(entt::registry& registry, entt::entity entity) {
    return registry.valid(entity) ? registry.try_get<NavAgentComponent>(entity) : nullptr;
}

} // namespace

namespace NavAgentSystem {

bool MoveTo(entt::registry& registry, entt::entity entity, const glm::vec3& point) {
    NavAgentComponent* agent = agentOf(registry, entity);
    if (agent == nullptr || !finite(point)) return false;
    order(agent->state, Goal::Direct, point);
    return true;
}

bool Stop(entt::registry& registry, entt::entity entity) {
    NavAgentComponent* agent = agentOf(registry, entity);
    if (agent == nullptr) return false;
    order(agent->state, Goal::None, glm::vec3(0.0f));
    return true;
}

void Update(entt::registry& registry, const NavAgentWorld& world, float dt) {
    // Nothing at all for a registry with no unit.
    const auto* pool = std::as_const(registry).storage<NavAgentComponent>();
    if (pool == nullptr || pool->empty() || !(dt > 0.0f) || !std::isfinite(dt)) return;

    const std::vector<entt::entity> units = gatherUnits(registry);
    if (units.empty()) return;
    const std::vector<Terrain> terrains = gatherTerrains(registry);

    std::vector<Step> steps;
    steps.reserve(units.size());
    for (const entt::entity unit : units) steps.push_back(stepUnit(registry, world, unit, dt, terrains));

    for (const Step& step : steps) {
        registry.get<NavAgentComponent>(step.entity).state = step.state;
        TransformComponent& transform = registry.get<TransformComponent>(step.entity);
        transform.position = step.position;
        if (step.turns) (world.bounds.plane == NavBounds::Plane::XY ? transform.rotation.z : transform.rotation.y) = step.yaw;
    }
}

bool GroundHeight(entt::registry& registry, float x, float z, float& outHeight) {
    float height = 0.0f;
    if (!groundAt(gatherTerrains(registry), x, z, height)) return false;
    outHeight = height;
    return true;
}

} // namespace NavAgentSystem
} // namespace Supersonic

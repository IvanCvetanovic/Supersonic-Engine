#include "core/NavAgentSystem.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <tuple>
#include <unordered_set>
#include <utility>

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/CrowdAvoidance.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/FlowFieldCache.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/Log.hpp"
#include "core/NavSystem.hpp"
#include "core/PathFollowerSystem.hpp"
#include "core/SimulationClock.hpp"
#include "core/SpatialIndex.hpp"
#include "core/Steering.hpp"

namespace Supersonic {
namespace {

constexpr float kPi = 3.14159265358979323846f;
// A unit's substep is under half a cell along each axis, so it can never pass a cell without standing in it.
constexpr float kSubstepCells = 0.45f;
constexpr int kMaxSubsteps = 32;
// The least distance that counts as being on a goal: an arrive radius of 0 is this.
constexpr float kOnGoal = 1e-4f;
// How much wider the arrival disc is per square root of the units already arrived at the point, in radii.
constexpr float kGroupSpread = 1.2f;
// Waypoints passed in one tick at most.
constexpr int kMostPassed = 2;
// How near a waypoint counts as on it, in cells: there the unit goes on whatever it sees.
constexpr float kOnWaypoint = 0.1f;
// How far, in cells each way, a unit in its class's margin looks for the way out of it. NavClearance's margin is about the class in cells.
constexpr int kWayOutReach = 16;
// Times a stuck path unit asks for another route before it gives up.
constexpr uint32_t kMostRepaths = 2;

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

// Whether a unit whose middle is at `from` may go to `to`, a substep under half a cell along each axis. Never off the grid from on it, nor into
// a wall of the grid (`ground`), nor diagonally between two. Never into a blocked cell of its class's map (`walls`, which holds the grid's walls)
// unless it already stands in one, which it is walking out of. A unit inside a wall of the grid (a building placed on it) only comes nearer
// `out`, so it does not cross to the far side. A unit that is off the grid may move anywhere off it and onto open cells.
bool mayMove(const NavBounds& bounds, const NavCostMap& ground, const NavCostMap& walls, const glm::vec2* out, const glm::vec2& from,
             const glm::vec2& to) {
    uint32_t fx = 0, fy = 0, tx = 0, ty = 0;
    const bool fromIn = cellOf(bounds, ground, from, fx, fy);
    const bool toIn = cellOf(bounds, ground, to, tx, ty);
    if (!toIn) return !fromIn;
    if (!fromIn) return !walls.Blocked(tx, ty);
    if (ground.Blocked(fx, fy)) {
        if (out == nullptr) return !ground.Blocked(tx, ty);
        const glm::vec2 before = from - *out;
        const glm::vec2 after = to - *out;
        return after.x * after.x + after.y * after.y < before.x * before.x + before.y * before.y;
    }
    const bool diagonal = fx != tx && fy != ty;
    if (ground.Blocked(tx, ty) || (diagonal && (ground.Blocked(fx, ty) || ground.Blocked(tx, fy)))) return false;
    if (walls.Blocked(fx, fy)) return true;
    return !walls.Blocked(tx, ty) && (!diagonal || (!walls.Blocked(fx, ty) && !walls.Blocked(tx, fy)));
}

// The middle of a cell, in the plane.
glm::vec2 middle(const NavBounds& bounds, uint32_t x, uint32_t y) { return planar(bounds, bounds.CellCenter(x, y)); }

// Where a unit that stands in a blocked cell of its class's map goes to get out: from inside a wall of the grid, the nearest open cell of the
// grid; from its class's margin, the nearest cell open to its class that the grid lets it walk to (breadth first, straight before diagonal,
// within kWayOutReach). False where it stands in no blocked cell, or there is none.
bool wayOut(const NavBounds& bounds, const NavCostMap& ground, const NavCostMap& walls, const glm::vec2& at, glm::vec2& out) {
    NavCell here{};
    if (!cellOf(bounds, walls, at, here.x, here.y) || !walls.Blocked(here.x, here.y)) return false;
    if (ground.Blocked(here.x, here.y)) {
        NavCell free{};
        if (!NavNearestFree(ground, here, free)) return false;
        out = middle(bounds, free.x, free.y);
        return true;
    }
    const int width = static_cast<int>(ground.Width());
    const int height = static_cast<int>(ground.Height());
    const int centreX = static_cast<int>(here.x);
    const int centreY = static_cast<int>(here.y);
    const auto open = [&](int x, int y) {
        return x >= 0 && y >= 0 && x < width && y < height && !ground.Blocked(static_cast<uint32_t>(x), static_cast<uint32_t>(y));
    };
    static constexpr int kNeighbours[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}};
    constexpr int kSide = 2 * kWayOutReach + 1;
    std::array<bool, kSide * kSide> seen{};
    std::array<NavCell, kSide * kSide> queue;
    seen[kWayOutReach * kSide + kWayOutReach] = true;
    queue[0] = here;
    int count = 1;
    for (int head = 0; head < count; ++head) {
        const int x = static_cast<int>(queue[head].x);
        const int y = static_cast<int>(queue[head].y);
        for (const auto& d : kNeighbours) {
            const int nx = x + d[0];
            const int ny = y + d[1];
            if (std::abs(nx - centreX) > kWayOutReach || std::abs(ny - centreY) > kWayOutReach) continue;
            if (!open(nx, ny) || (d[0] != 0 && d[1] != 0 && (!open(nx, y) || !open(x, ny)))) continue;
            bool& was = seen[static_cast<size_t>((ny - centreY + kWayOutReach) * kSide + (nx - centreX + kWayOutReach))];
            if (was) continue;
            was = true;
            const NavCell next{static_cast<uint32_t>(nx), static_cast<uint32_t>(ny)};
            if (!walls.Blocked(next.x, next.y)) {
                out = middle(bounds, next.x, next.y);
                return true;
            }
            queue[static_cast<size_t>(count++)] = next;
        }
    }
    return false;
}

// Moves `position` by `velocity * dt` against the walls, sliding along one that stops it, and takes out of `velocity` the part a wall stopped.
void moveAgainstWalls(const NavBounds& bounds, const NavCostMap* ground, const NavCostMap* walls, glm::vec2& position, glm::vec2& velocity, float dt) {
    glm::vec2 delta = velocity * dt;
    if (ground == nullptr || walls == nullptr || !(bounds.cellSize > 0.0f)) {
        position += delta;
        return;
    }
    // Where a unit inside a wall may still go.
    glm::vec2 way(0.0f);
    uint32_t x = 0, y = 0;
    const bool inWall = cellOf(bounds, *ground, position, x, y) && ground->Blocked(x, y) && wayOut(bounds, *ground, *walls, position, way);
    const glm::vec2* out = inWall ? &way : nullptr;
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
        if (mayMove(bounds, *ground, *walls, out, position, position + step)) {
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
        if (first != glm::vec2(0.0f) && mayMove(bounds, *ground, *walls, out, position, position + first)) kept = first;
        else if (second != glm::vec2(0.0f) && mayMove(bounds, *ground, *walls, out, position, position + second)) kept = second;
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

// Whether the straight walk from `from` to `to` enters only open cells of `map` and squeezes between no two walls, the way a unit moves (the
// cell it starts in is not asked). Off the grid there is nothing to stand in the way.
bool walkable(const NavBounds& bounds, const NavCostMap& map, const glm::vec2& from, const glm::vec2& to) {
    uint32_t ax = 0, ay = 0, bx = 0, by = 0;
    if (!cellOf(bounds, map, from, ax, ay) || !cellOf(bounds, map, to, bx, by)) return true;
    // In cells, x to the next column and y to the next row (rows count down on an XY grid).
    const bool xy = bounds.plane == NavBounds::Plane::XY;
    const double sign = xy ? -1.0 : 1.0;
    const double originV = xy ? bounds.origin.y : bounds.origin.z;
    const double cell = bounds.cellSize;
    const double x0 = (static_cast<double>(from.x) - bounds.origin.x) / cell;
    const double y0 = sign * (static_cast<double>(from.y) - originV) / cell;
    const double dx = (static_cast<double>(to.x) - bounds.origin.x) / cell - x0;
    const double dy = sign * (static_cast<double>(to.y) - originV) / cell - y0;
    uint32_t x = ax, y = ay;
    uint32_t across = bx > ax ? bx - ax : ax - bx;
    uint32_t down = by > ay ? by - ay : ay - by;
    const bool right = bx > ax;
    const bool lower = by > ay;
    constexpr double kNever = std::numeric_limits<double>::infinity();
    // How far along the walk (0 to 1) the next column and the next row are entered.
    double nextX = across > 0 ? (static_cast<double>(right ? x + 1u : x) - x0) / dx : kNever;
    double nextY = down > 0 ? (static_cast<double>(lower ? y + 1u : y) - y0) / dy : kNever;
    const double perX = across > 0 ? std::fabs(1.0 / dx) : kNever;
    const double perY = down > 0 ? std::fabs(1.0 / dy) : kNever;
    while (across > 0 || down > 0) {
        const bool stepX = across > 0 && (down == 0 || nextX <= nextY);
        const bool stepY = down > 0 && (across == 0 || nextY <= nextX);
        const uint32_t tx = stepX ? (right ? x + 1u : x - 1u) : x;
        const uint32_t ty = stepY ? (lower ? y + 1u : y - 1u) : y;
        // Through a corner: neither of the two cells beside it may be a wall.
        if (stepX && stepY && (map.Blocked(tx, y) || map.Blocked(x, ty))) return false;
        if (map.Blocked(tx, ty)) return false;
        x = tx;
        y = ty;
        if (stepX) {
            --across;
            nextX += perX;
        }
        if (stepY) {
            --down;
            nextY += perY;
        }
    }
    return true;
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

// A unit whose PathFollower has a path is the follower's (HU8, ARCHITECTURE.md 12d): it writes the position every tick, a finished or a still one too, so a move
// made here would be undone on the next. An empty path is the test PathFollowerSystem::Update itself makes for a follower it does not move.
bool followed(const entt::registry& registry, entt::entity entity) {
    return registry.all_of<PathFollowerComponent>(entity) && !PathFollowerSystem::PathOf(registry, entity).Empty();
}

// Said for a unit with an order waiting on its follower: once per (entity, scene) and bounded, as the follower's own warning is.
constexpr size_t kMaxFollowedWarned = 64;
void warnFollowed(const entt::registry& registry, entt::entity entity) {
    static std::unordered_set<uint64_t> warned;
    const auto* scene = registry.ctx().find<SceneGeneration>();
    const uint64_t generation = scene != nullptr ? (scene->value & 0xFFFFFFull) : 0ull;
    const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(entity)) << 32) | generation;
    if (warned.count(key) != 0) return;
    if (warned.size() >= kMaxFollowedWarned) warned.clear();
    warned.insert(key);
    SUPERSONIC_LOG_WARN("NavAgent") << "A unit with an order also has a PathFollowerComponent with a path, which moves it, so NavAgentSystem leaves it alone. "
                                       "Remove the follower, or clear its route and spline, for the order to be carried out." << std::endl;
}

// The units of this tick, in stable-id order (EntityIds::Before).
std::vector<entt::entity> gatherUnits(const entt::registry& registry) {
    std::vector<entt::entity> units;
    const bool anyInactive = Activation::Any(registry);
    for (auto [entity, agent, transform] : registry.view<const NavAgentComponent, const TransformComponent>().each()) {
        if ((anyInactive && !Activation::IsActive(registry, entity)) || !movable(registry, entity) || !finite(transform.position)) continue;
        if (followed(registry, entity)) {
            if (agent.state.status == Status::Moving) warnFollowed(registry, entity);
            continue;
        }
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
    glm::vec2 desired{0.0f};  // the velocity it wants, before anyone else is taken into account
    float aim{0.0f};          // how far off the point it steers at is
    float yaw{0.0f};
    bool turns{false};
};

// What the units of one tick share: the tick, the arrivals at each goal point as the tick began, and the fields asked for (once a goal cell
// and size class, so that a crowd is one request).
struct Shared {
    uint64_t tick{0};
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> arrived;
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>, FlowFieldCache::Result> fields;
};

std::pair<uint32_t, uint32_t> pointKey(const glm::vec2& point) { return {std::bit_cast<uint32_t>(point.x), std::bit_cast<uint32_t>(point.y)}; }

// How much wider than its own the disc of a unit is where `there` units have gathered at its point.
float spreadOver(const NavAgentComponent& agent, uint32_t there) {
    if (!agent.groupArrival) return 0.0f;
    return kGroupSpread * usable(agent.radius) * std::sqrt(static_cast<float>(there));
}

// The radius within which a unit sent to `point` has arrived: its own, and wider by the units already there.
float groupRadius(const NavAgentComponent& agent, const Shared& shared, const glm::vec2& point) {
    const auto found = shared.arrived.find(pointKey(point));
    return found == shared.arrived.end() ? 0.0f : spreadOver(agent, found->second);
}

// Whether nothing stands between the two places, on the grid's own map. Off the grid there is nothing to stand there.
bool sees(const NavAgentWorld& world, const glm::vec2& from, const glm::vec2& to) {
    if (world.grid == nullptr || world.grid->CostMap().CellCount() == 0) return true;
    const NavCostMap& map = world.grid->CostMap();
    NavGrid::Cell a{};
    NavGrid::Cell b{};
    if (!cellOf(world.bounds, map, from, a.x, a.y) || !cellOf(world.bounds, map, to, b.x, b.y)) return true;
    return world.grid->LineOfSight(a, b);
}

// What a unit's orders want this tick: a velocity, how far off the point it steers at is, the way it has left, and whether it waits for a field
// (and is not stuck while it does).
struct Want {
    glm::vec2 velocity{0.0f};
    float aim{0.0f};
    float remaining{0.0f};
    bool waiting{false};
};

float pathRemaining(const NavBounds& bounds, const NavAgentComponent::State& state, const glm::vec2& at) {
    if (state.cursor >= state.path.size()) return 0.0f;
    glm::vec2 from = planar(bounds, state.path[state.cursor]);
    float total = length(from - at);
    for (size_t i = state.cursor + 1; i < state.path.size(); ++i) {
        const glm::vec2 to = planar(bounds, state.path[i]);
        total += length(to - from);
        from = to;
    }
    return total;
}

// Straight at a point that is the last of the way: arrived inside the disc, else braking onto it.
Want toward(const NavAgentComponent& agent, const NavAgentWorld& world, const Shared& shared, const glm::vec2& at, const glm::vec2& point,
            NavAgentComponent::State& state, float dt) {
    Want want;
    want.remaining = length(point - at);
    want.aim = want.remaining;
    const float arrive = std::max(usable(agent.arriveRadius), kOnGoal);
    if (want.remaining <= arrive ||
        (want.remaining <= arrive + groupRadius(agent, shared, planar(world.bounds, state.target)) && sees(world, at, point))) {
        state.status = Status::Arrived;
        return want;
    }
    want.velocity = Steering::Arrive(at, point, usable(agent.maxSpeed), usable(agent.maxAcceleration), dt);
    return want;
}

// Whether a unit at `at`, heading for the waypoint `point`, may go on to `next` now: its walk there is clear. It asks the walls of its class,
// but the grid's own where the class's margin holds the unit or the waypoint (it cannot stand there, so only the real walls matter).
bool canGoOn(const NavAgentComponent& agent, const NavAgentWorld& world, const glm::vec2& at, const glm::vec2& point, const glm::vec2& next) {
    const NavCostMap* walls = wallsFor(world, agent.sizeClass);
    if (walls == nullptr) return true;
    uint32_t x = 0, y = 0;
    if ((cellOf(world.bounds, *walls, at, x, y) && walls->Blocked(x, y)) || (cellOf(world.bounds, *walls, point, x, y) && walls->Blocked(x, y))) {
        walls = &world.grid->CostMap();
    }
    return walkable(world.bounds, *walls, at, next);
}

Want alongPath(const NavAgentComponent& agent, const NavAgentWorld& world, const Shared& shared, const glm::vec2& at,
               NavAgentComponent::State& state, float dt) {
    if (state.path.empty()) {
        state.status = Status::Stuck;
        return {};
    }
    state.cursor = std::min<uint32_t>(state.cursor, static_cast<uint32_t>(state.path.size() - 1));
    // Past a waypoint: within the pass radius of it, or beyond it (nearer the next) within a cell, and only once the next can be walked to from
    // where the unit is (a detour round a wall is not skipped from the near side), or on the waypoint itself.
    const float pass = std::max(usable(agent.radius), usable(agent.maxSpeed) * dt);
    const float on = std::max(kOnGoal, kOnWaypoint * world.bounds.cellSize);
    bool closingOnIt = false;
    for (int i = 0; i < kMostPassed && state.cursor + 1u < state.path.size(); ++i) {
        const glm::vec2 point = planar(world.bounds, state.path[state.cursor]);
        const glm::vec2 next = planar(world.bounds, state.path[state.cursor + 1u]);
        const glm::vec2 from = at - point;
        const float distance = length(from);
        if (!(distance <= pass || (distance < world.bounds.cellSize && from.x * (next.x - point.x) + from.y * (next.y - point.y) > 0.0f))) break;
        if (!(distance <= on) && !canGoOn(agent, world, at, point, next)) {
            closingOnIt = true;
            break;
        }
        ++state.cursor;
    }
    const glm::vec2 point = planar(world.bounds, state.path[state.cursor]);
    if (state.cursor + 1u == state.path.size()) return toward(agent, world, shared, at, point, state, dt);
    Want want;
    // Close to a corner it cannot see round yet, it brakes onto the waypoint rather than overshoot it.
    want.velocity = closingOnIt ? Steering::Arrive(at, point, usable(agent.maxSpeed), usable(agent.maxAcceleration), dt)
                                : Steering::Seek(at, point, usable(agent.maxSpeed));
    want.aim = length(point - at);
    want.remaining = pathRemaining(world.bounds, state, at);
    return want;
}

Want downField(const NavAgentComponent& agent, const NavAgentWorld& world, Shared& shared, const glm::vec2& at, NavAgentComponent::State& state,
               float dt) {
    const NavCostMap* map = wallsFor(world, agent.sizeClass);
    NavGrid::Cell goal{};
    if (world.flows == nullptr || map == nullptr || !cellOf(world.bounds, *map, planar(world.bounds, state.target), goal.x, goal.y)) {
        state.status = Status::Stuck;
        return {};
    }
    // The point it walks to in the goal's cell; a goal inside a wall is the nearest open cell of the class's map.
    glm::vec2 end = planar(world.bounds, state.target);
    if (map->Blocked(goal.x, goal.y)) {
        NavCell free{};
        if (!NavNearestFree(*map, goal, free)) {
            state.status = Status::Stuck;
            return {};
        }
        goal = free;
        end = planar(world.bounds, world.bounds.CellCenter(goal.x, goal.y));
    }
    NavCell here{};
    // Off the grid, where nothing stands: straight for the goal.
    if (!cellOf(world.bounds, *map, at, here.x, here.y)) return toward(agent, world, shared, at, end, state, dt);
    if (map->Blocked(here.x, here.y)) {
        // It walks out first (planUnit): no field is asked for from in here.
        Want out;
        out.remaining = length(end - at);
        return out;
    }
    if (here == goal) return toward(agent, world, shared, at, end, state, dt);

    const auto key = std::make_tuple(goal.x, goal.y, agent.sizeClass);
    auto found = shared.fields.find(key);
    if (found == shared.fields.end()) {
        found = shared.fields.emplace(key, world.flows->Request(*map, {goal}, shared.tick, agent.sizeClass)).first;
    }
    const FlowFieldCache::Result& result = found->second;
    Want want;
    const uint32_t distance = result.field ? result.field->DistanceAt(here.x, here.y) : NavCostMap::kUnreachable;
    if (distance == NavCostMap::kUnreachable) {
        // No field yet, or one for an older map that does not reach: wait for the new one. A current one that does not reach never will.
        if (result.field && result.current) state.status = Status::Stuck;
        want.waiting = true;
        return want;
    }
    want.remaining = static_cast<float>(distance) * world.bounds.cellSize / static_cast<float>(NavCostMap::kStraightStep);
    const float arrive = std::max(usable(agent.arriveRadius), kOnGoal);
    // The way down the field is a way round the walls, so a unit inside the group's disc by it has nothing between it and the crowd.
    if (want.remaining <= arrive + groupRadius(agent, shared, planar(world.bounds, state.target))) {
        state.status = Status::Arrived;
        return want;
    }
    const glm::vec2 direction = planar(world.bounds, world.bounds.Direction(result.field->FlowDirection(here.x, here.y)));
    const float size = length(direction);
    if (!(size > 0.0f)) {
        want.waiting = true;
        return want;
    }
    want.aim = want.remaining;
    want.velocity = Steering::Arrive(at, at + direction * (want.remaining / size), usable(agent.maxSpeed), usable(agent.maxAcceleration), dt);
    return want;
}

Want wantFor(const NavAgentComponent& agent, const NavAgentWorld& world, Shared& shared, const glm::vec2& at, NavAgentComponent::State& state,
             float dt) {
    if (state.goal == Goal::None || state.status == Status::Arrived || state.status == Status::Stuck) return {};
    state.status = Status::Moving;
    switch (state.goal) {
    case Goal::Path: return alongPath(agent, world, shared, at, state, dt);
    case Goal::Flow: return downField(agent, world, shared, at, state, dt);
    case Goal::Direct:
    case Goal::None: break;
    }
    return toward(agent, world, shared, at, planar(world.bounds, state.target), state, dt);
}

// How long a unit is measured over: its stuckSeconds, and for one that turns or speeds up slowly the time a half turn and a reversal at full
// speed take on top (when either is more than half of stuckSeconds, so that a quick unit is measured as written).
float stuckWindow(const NavAgentComponent& agent, float patience) {
    float window = patience;
    const float rate = usable(agent.maxTurnRate);
    if (rate > 0.0f && kPi / rate > 0.5f * patience) window += kPi / rate;
    const float acceleration = usable(agent.maxAcceleration);
    const float reversal = acceleration > 0.0f ? 2.0f * usable(agent.maxSpeed) / acceleration : 0.0f;
    if (reversal > 0.5f * patience) window += reversal;
    return window;
}

// A unit that neither moved nor shortened its way in the last window asks for another route (a path unit of class 0) or gives up.
void watchProgress(const NavAgentComponent& agent, const NavAgentWorld& world, const glm::vec2& at, Want& want, NavAgentComponent::State& state,
                   float dt) {
    const float patience = usable(agent.stuckSeconds);
    if (state.status != Status::Moving || !(patience > 0.0f)) return;
    if (want.waiting) {
        state.windowTicks = 0;
        return;
    }
    const uint32_t window = static_cast<uint32_t>(std::max(1l, std::lround(std::min(stuckWindow(agent, patience) / dt, 1.0e6f))));
    if (state.windowTicks != 0 && state.windowTicks < window) {
        ++state.windowTicks;
        return;
    }
    if (state.windowTicks != 0) {
        const float limit = std::min(0.25f * usable(agent.maxSpeed) * patience, std::max(usable(agent.radius), 0.1f));
        if (length(at - state.windowStart) <= limit && state.windowRemaining - want.remaining <= limit) {
            NavRoute route;
            if (state.goal == Goal::Path && world.grid != nullptr && agent.sizeClass == 0 && state.repaths < kMostRepaths) {
                route = NavSystem::FindRoute(*world.grid, world.bounds, inWorld(world.bounds, at), state.target);
            }
            if (!route.found) {
                state.status = Status::Stuck;
                want.velocity = glm::vec2(0.0f);
                return;
            }
            route.waypoints.back() = state.target;
            state.path = std::move(route.waypoints);
            state.cursor = 0;
            ++state.repaths;
            want.remaining = pathRemaining(world.bounds, state, at);
        }
    }
    state.windowTicks = 1;
    state.windowStart = at;
    state.windowRemaining = want.remaining;
}

// The start of a unit's tick: its orders turned into a wanted velocity, and the stuck rule. Reads the tick's start and nothing this tick wrote.
Step planUnit(const entt::registry& registry, const NavAgentWorld& world, Shared& shared, entt::entity entity, float dt) {
    const NavAgentComponent& agent = registry.get<NavAgentComponent>(entity);
    Step step;
    step.entity = entity;
    step.state = agent.state;
    step.position = registry.get<TransformComponent>(entity).position;
    const glm::vec2 start = planar(world.bounds, step.position);

    Want want = wantFor(agent, world, shared, start, step.state, dt);
    // A unit that stands where it may not (a building placed on it, a spawn beside a wall) walks out before it goes on with its order.
    glm::vec2 out(0.0f);
    const NavCostMap* walls = wallsFor(world, agent.sizeClass);
    if (step.state.status == Status::Moving && walls != nullptr && wayOut(world.bounds, world.grid->CostMap(), *walls, start, out)) {
        want.velocity = Steering::Seek(start, out, usable(agent.maxSpeed));
        want.aim = length(out - start);
        want.waiting = false;
    }
    watchProgress(agent, world, start, want, step.state, dt);
    step.desired = step.state.status == Status::Moving ? want.velocity : glm::vec2(0.0f);
    step.aim = want.aim;
    return step;
}

// The rest of it: the velocity asked for (the wanted one, or what the crowd made of it) through the turn and acceleration limits, then the walls
// and the ground. `makingWay` is a unit that wanted nothing and was asked to move by the crowd: it goes without turning.
void moveUnit(const entt::registry& registry, const NavAgentWorld& world, Step& step, const glm::vec2& target, bool makingWay, float dt,
              const std::vector<Terrain>& terrains) {
    const NavAgentComponent& agent = registry.get<NavAgentComponent>(step.entity);
    const TransformComponent& transform = registry.get<TransformComponent>(step.entity);
    NavAgentComponent::State& state = step.state;
    const glm::vec2 start = planar(world.bounds, transform.position);

    // The heading turns toward where it wants to go; the speed it asks for is what its heading covers of that.
    float wanted = makingWay ? 0.0f : length(target);
    if (wanted > 0.0f) {
        const glm::vec2 direction = target / wanted;
        if (state.heading == glm::vec2(0.0f)) state.heading = facing(world.bounds, transform.rotation);
        const float rate = usable(agent.maxTurnRate);
        state.heading = turned(state.heading, direction, rate * dt);
        if (rate > 0.0f) {
            // A unit whose turning circle is wider than its arrival tolerates would circle its aim: it holds its speed to what lets it turn onto it.
            if (step.aim > 0.0f && usable(agent.maxSpeed) > rate * (usable(agent.radius) + usable(agent.arriveRadius))) {
                const float across = std::fabs(state.heading.x * direction.y - state.heading.y * direction.x);
                if (across > 0.0f) wanted = std::min(wanted, rate * step.aim / (2.0f * across));
            }
            wanted *= std::max(0.0f, state.heading.x * direction.x + state.heading.y * direction.y);
        }
    }
    glm::vec2 change = (makingWay ? target : state.heading * wanted) - state.velocity;
    const float acceleration = usable(agent.maxAcceleration);
    if (acceleration > 0.0f) change = Steering::Limit(change, acceleration * dt);
    state.velocity += change;

    const bool moving = state.velocity != glm::vec2(0.0f);
    if (moving) {
        glm::vec2 at = start;
        const NavCostMap* walls = wallsFor(world, agent.sizeClass);
        moveAgainstWalls(world.bounds, walls != nullptr ? &world.grid->CostMap() : nullptr, walls, at, state.velocity, dt);
        place(world.bounds, step.position, at);
        if (agent.followGround && world.bounds.plane == NavBounds::Plane::XZ) {
            float height = 0.0f;
            if (groundAt(terrains, step.position.x, step.position.z, height)) step.position.y = height;
        }
    }
    // Its yaw is its heading while it steers somewhere, turning on the spot included. A unit that wants nothing, braking or making way, leaves
    // the rotation alone, so that a game may turn it.
    step.turns = !makingWay && agent.faceHeading && target != glm::vec2(0.0f) && state.heading != glm::vec2(0.0f);
    if (step.turns) {
        step.yaw = world.bounds.plane == NavBounds::Plane::XY ? DetMath::atan2(state.heading.y, state.heading.x)
                                                              : DetMath::atan2(state.heading.x, state.heading.y);
    }
}

// Every unit's wanted velocity handed to the crowd at once, and solved: the velocities of the store's slots are the units' in order.
void avoid(const entt::registry& registry, const NavAgentWorld& world, const std::vector<Step>& steps, float dt) {
    CrowdStore& crowd = *world.crowd;
    crowd.Clear();
    for (const Step& step : steps) {
        const NavAgentComponent& agent = registry.get<NavAgentComponent>(step.entity);
        const glm::vec2 at = planar(world.bounds, step.position);
        // The maps of the larger classes are built here, before the parallel part: NavClearance is not thread-safe. A unit in its class's margin
        // is kept out of the grid's walls instead: the crowd gives no wall lines for the cell a unit stands in.
        const NavCostMap* walls = wallsFor(world, agent.sizeClass);
        uint32_t x = 0, y = 0;
        if (walls != nullptr && cellOf(world.bounds, *walls, at, x, y) && walls->Blocked(x, y)) walls = &world.grid->CostMap();
        crowd.Add(SpatialKey(registry, step.entity), at, agent.state.velocity, step.desired, usable(agent.radius), usable(agent.maxSpeed), walls);
    }
    crowd.Solve(world.bounds, dt);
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

bool FollowPath(entt::registry& registry, entt::entity entity, std::span<const glm::vec3> waypoints) {
    NavAgentComponent* agent = agentOf(registry, entity);
    if (agent == nullptr || waypoints.empty() || !std::all_of(waypoints.begin(), waypoints.end(), [](const glm::vec3& p) { return finite(p); })) return false;
    order(agent->state, Goal::Path, waypoints.back());
    agent->state.path.assign(waypoints.begin(), waypoints.end());
    return true;
}

bool FlowTo(entt::registry& registry, entt::entity entity, const glm::vec3& point) {
    NavAgentComponent* agent = agentOf(registry, entity);
    if (agent == nullptr || !finite(point)) return false;
    order(agent->state, Goal::Flow, point);
    return true;
}

bool Stop(entt::registry& registry, entt::entity entity) {
    NavAgentComponent* agent = agentOf(registry, entity);
    if (agent == nullptr) return false;
    order(agent->state, Goal::None, glm::vec3(0.0f));
    return true;
}

bool Retarget(entt::registry& registry, entt::entity entity, const glm::vec3& point) {
    NavAgentComponent* agent = agentOf(registry, entity);
    if (agent == nullptr || !finite(point)) return false;
    if (agent->state.goal == Goal::Direct && agent->state.status == Status::Moving) {
        agent->state.target = point;
        return true;
    }
    order(agent->state, Goal::Direct, point);
    return true;
}

bool CanWalk(const entt::registry& registry, entt::entity entity) {
    if (!registry.valid(entity) || !registry.all_of<NavAgentComponent, TransformComponent>(entity)) return false;
    if (Activation::Any(registry) && !Activation::IsActive(registry, entity)) return false;
    return usable(registry.get<NavAgentComponent>(entity).maxSpeed) > 0.0f && movable(registry, entity) && !followed(registry, entity);
}

float ArrivalRadius(const NavAgentComponent& agent, uint32_t there) { return std::max(usable(agent.arriveRadius), kOnGoal) + spreadOver(agent, there); }

bool Walkable(const NavBounds& bounds, const NavCostMap& map, const glm::vec2& from, const glm::vec2& to) {
    return walkable(bounds, map, from, to);
}

void Update(entt::registry& registry, const NavAgentWorld& world, float dt) {
    // Nothing at all for a registry with no unit.
    const auto* pool = std::as_const(registry).storage<NavAgentComponent>();
    if (pool == nullptr || pool->empty() || !(dt > 0.0f) || !std::isfinite(dt)) return;

    const std::vector<entt::entity> units = gatherUnits(registry);
    if (units.empty()) return;
    const std::vector<Terrain> terrains = gatherTerrains(registry);

    Shared shared;
    if (const auto* clock = registry.ctx().find<const SimulationClock>()) shared.tick = clock->tick;
    for (const entt::entity unit : units) {
        const NavAgentComponent::State& state = registry.get<NavAgentComponent>(unit).state;
        if (state.status == Status::Arrived) ++shared.arrived[pointKey(planar(world.bounds, state.target))];
    }

    std::vector<Step> steps;
    steps.reserve(units.size());
    for (const entt::entity unit : units) steps.push_back(planUnit(registry, world, shared, unit, dt));
    if (world.crowd != nullptr) avoid(registry, world, steps, dt);
    for (size_t i = 0; i < steps.size(); ++i) {
        const glm::vec2 target = world.crowd != nullptr ? world.crowd->Velocity(i) : steps[i].desired;
        // A unit that wanted nothing and is given something is making way.
        const bool makingWay = world.crowd != nullptr && steps[i].desired == glm::vec2(0.0f) && target != glm::vec2(0.0f);
        moveUnit(registry, world, steps[i], target, makingWay, dt, terrains);
    }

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

#include "core/Formations.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>
#include <iterator>
#include <numeric>
#include <set>
#include <tuple>
#include <utility>

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/FlowFieldCache.hpp"
#include "core/NavClearance.hpp"
#include "core/NavGrid.hpp"
#include "core/NavSystem.hpp"
#include "core/RuntimeState.hpp"
#include "core/StateHash.hpp"
#include "core/SimulationClock.hpp"
#include "core/Steering.hpp"

namespace Supersonic {

namespace {

constexpr float kPi = 3.14159265358979323846f;

bool finite(const glm::vec2& v) { return std::isfinite(v.x) && std::isfinite(v.y); }

// The smallest number of files that squares to hold `count`.
uint32_t squareSide(uint32_t count) {
    uint32_t side = 1;
    while (static_cast<uint64_t>(side) * side < count) ++side;
    return side;
}

// Ranks of at most `inRank(r)` units, each centred on the middle of the shape, `spacing` apart behind the front; then centred on the mean.
std::vector<FormationSlot> ranks(uint32_t count, float spacing, const std::function<uint32_t(uint32_t)>& inRank) {
    std::vector<FormationSlot> slots;
    slots.reserve(count);
    for (uint32_t rank = 0; slots.size() < count; ++rank) {
        const uint32_t held = std::min(std::max(1u, inRank(rank)), count - static_cast<uint32_t>(slots.size()));
        for (uint32_t file = 0; file < held; ++file) {
            const float across = (static_cast<float>(file) - 0.5f * static_cast<float>(held - 1u)) * spacing;
            slots.push_back({glm::vec2(across, -static_cast<float>(rank) * spacing), rank});
        }
    }
    glm::vec2 mean(0.0f);
    for (const FormationSlot& slot : slots) mean += slot.offset;
    mean /= static_cast<float>(count);
    for (FormationSlot& slot : slots) slot.offset -= mean;
    return slots;
}

std::vector<FormationSlot> ring(uint32_t count, float spacing) {
    std::vector<FormationSlot> slots(count);
    if (count < 2u) return slots;
    const float radius = spacing / (2.0f * DetMath::sin(kPi / static_cast<float>(count)));
    for (uint32_t i = 0; i < count; ++i) {
        float s = 0.0f;
        float c = 1.0f;
        DetMath::sincos(2.0f * kPi * static_cast<float>(i) / static_cast<float>(count), s, c);
        slots[i].offset = glm::vec2(radius * s, radius * c);
    }
    return slots;
}

std::vector<FormationSlot> custom(const std::vector<glm::vec2>& offsets, uint32_t count) {
    std::vector<FormationSlot> slots;
    if (offsets.size() < count) return slots;
    for (uint32_t i = 0; i < count; ++i) {
        if (!finite(offsets[i])) return {};
        slots.push_back({offsets[i], 0u});
    }
    // A rank is the units as far forward as one another; front first.
    std::vector<float> depths;
    for (const FormationSlot& slot : slots) depths.push_back(slot.offset.y);
    std::sort(depths.begin(), depths.end(), [](float a, float b) { return a > b; });
    depths.erase(std::unique(depths.begin(), depths.end()), depths.end());
    for (FormationSlot& slot : slots) {
        slot.rank = static_cast<uint32_t>(std::lower_bound(depths.begin(), depths.end(), slot.offset.y, [](float a, float b) { return a > b; }) - depths.begin());
    }
    return slots;
}

} // namespace

std::vector<FormationSlot> FormationSlots(const FormationTemplate& shape, uint32_t count) {
    if (count == 0u) return {};
    if (shape.shape == FormationShape::Custom) return custom(shape.offsets, count);
    if (!(shape.spacing > 0.0f) || !std::isfinite(shape.spacing)) return {};
    switch (shape.shape) {
    case FormationShape::Line: return ranks(count, shape.spacing, [&](uint32_t) { return shape.columns != 0u ? shape.columns : count; });
    case FormationShape::Column: return ranks(count, shape.spacing, [&](uint32_t) { return shape.columns != 0u ? shape.columns : 1u; });
    case FormationShape::Box: {
        const uint32_t side = shape.columns != 0u ? shape.columns : squareSide(count);
        return ranks(count, shape.spacing, [side](uint32_t) { return side; });
    }
    case FormationShape::Wedge: return ranks(count, shape.spacing, [](uint32_t rank) { return rank + 1u; });
    case FormationShape::Circle: return ring(count, shape.spacing);
    case FormationShape::Custom: break;
    }
    return {};
}

glm::vec2 FormationSlotPosition(NavBounds::Plane plane, const glm::vec2& leader, const glm::vec2& heading, const glm::vec2& offset) {
    // Seen from above, XZ is left-handed in (x, z) and XY is not, so right is the other perpendicular.
    const glm::vec2 right = plane == NavBounds::Plane::XY ? glm::vec2(heading.y, -heading.x) : glm::vec2(-heading.y, heading.x);
    return leader + right * offset.x + heading * offset.y;
}

// ---- the store -----------------------------------------------------------------------------------------------------------------------------

namespace {

// The leader is at its goal within this.
constexpr float kThere = 1.0e-3f;

bool finite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

glm::vec2 planar(NavBounds::Plane plane, const glm::vec3& world) {
    return plane == NavBounds::Plane::XY ? glm::vec2(world.x, world.y) : glm::vec2(world.x, world.z);
}

float lengthOf(const glm::vec2& v) { return std::sqrt(v.x * v.x + v.y * v.y); }

// Whether the unit can be a member: there, switched on, with an agent and a place.
bool canBeMember(const entt::registry& registry, entt::entity entity) {
    if (!registry.valid(entity) || !registry.all_of<NavAgentComponent, TransformComponent>(entity)) return false;
    if (Activation::Any(registry) && !Activation::IsActive(registry, entity)) return false;
    return finite3(registry.get<TransformComponent>(entity).position);
}

// The way a unit faces in the plane: its heading once it has one, else its yaw.
glm::vec2 facingOf(const entt::registry& registry, entt::entity entity, NavBounds::Plane plane) {
    const glm::vec2 heading = registry.get<NavAgentComponent>(entity).state.heading;
    if (heading != glm::vec2(0.0f)) return heading;
    const glm::vec3 rotation = registry.get<TransformComponent>(entity).rotation;
    float s = 0.0f;
    float c = 1.0f;
    DetMath::sincos(plane == NavBounds::Plane::XY ? rotation.z : rotation.y, s, c);
    return plane == NavBounds::Plane::XY ? glm::vec2(c, s) : glm::vec2(s, c);
}

// The place in the world of a point of the plane (the plane's normal at the grid's origin).
glm::vec3 inWorld(const NavBounds& bounds, const glm::vec2& at) {
    glm::vec3 world = bounds.origin;
    world.x = at.x;
    (bounds.plane == NavBounds::Plane::XY ? world.y : world.z) = at.y;
    return world;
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

bool cellOf(const NavBounds& bounds, const NavCostMap& map, const glm::vec2& at, NavCell& cell) {
    return bounds.CellAt(inWorld(bounds, at), map.Width(), map.Height(), cell.x, cell.y);
}

glm::vec2 centreOf(const NavBounds& bounds, const NavCell& cell) { return planar(bounds.plane, bounds.CellCenter(cell.x, cell.y)); }

// A place a unit of this map can be sent to: `at` where its cell is open, else the middle of the nearest open cell (NavNearestFree's fixed spiral) from
// the cell it is in, or from the grid's cell nearest to it when it is off the grid. With `side`, a cell just as near that can be walked to straight from
// there is taken instead, so that a place in a thin wall is not moved through to the far side of it. False when the map has no open cell.
bool openPlace(const NavBounds& bounds, const NavCostMap& map, glm::vec2& at, const glm::vec2* side = nullptr) {
    NavCell cell{};
    if (cellOf(bounds, map, at, cell)) {
        if (!map.Blocked(cell.x, cell.y)) return true;
    } else {
        const float originV = bounds.plane == NavBounds::Plane::XY ? bounds.origin.y : bounds.origin.z;
        const float column = (at.x - bounds.origin.x) / bounds.cellSize;
        const float row = (bounds.plane == NavBounds::Plane::XY ? originV - at.y : at.y - originV) / bounds.cellSize;
        const auto clamped = [](float v, uint32_t size) {
            return static_cast<uint32_t>(std::clamp(v, 0.0f, static_cast<float>(size - 1u)));
        };
        cell = NavCell{clamped(column, map.Width()), clamped(row, map.Height())};
    }
    NavCell free{};
    if (!NavNearestFree(map, cell, free)) return false;
    if (side != nullptr) {
        // As near as the first cell the spiral met (the same ring round the place), so that only the choice of side changes.
        const auto apart = [](uint32_t a, uint32_t b) { return a > b ? a - b : b - a; };
        const uint32_t ring = std::max(apart(free.x, cell.x), apart(free.y, cell.y));
        NavCell own{};
        const auto seen = [&](const NavCell& c) { return NavAgentSystem::Walkable(bounds, map, *side, centreOf(bounds, c)); };
        if (NavNearestFree(map, cell, own, ring, nullptr, seen)) free = own;
    }
    at = centreOf(bounds, free);
    return true;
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
    const float size = lengthOf(h);
    return size > 0.0f ? h / size : toward;
}

// What the slowest of a group allows its leader, and what walls the biggest of it keeps off.
struct Pace {
    float speed{0.0f};          // the leader's, metres a second
    float acceleration{0.0f};   // the leader brakes at; 0 is no limit
    uint32_t sizeClass{0};
};

Pace paceOf(const entt::registry& registry, const std::vector<entt::entity>& members, const FormationSettings& settings) {
    Pace pace;
    float slowest = 0.0f;
    for (const entt::entity entity : members) {
        const NavAgentComponent& agent = registry.get<NavAgentComponent>(entity);
        const auto positive = [](float v) { return std::isfinite(v) && v > 0.0f; };
        if (positive(agent.maxSpeed) && (slowest == 0.0f || agent.maxSpeed < slowest)) slowest = agent.maxSpeed;
        if (positive(agent.maxAcceleration) && (pace.acceleration == 0.0f || agent.maxAcceleration < pace.acceleration)) {
            pace.acceleration = agent.maxAcceleration;
        }
        pace.sizeClass = std::max(pace.sizeClass, std::min(agent.sizeClass, kNavAgentMaxSizeClass));
    }
    const float fraction = std::isfinite(settings.speedFraction) && settings.speedFraction > 0.0f ? settings.speedFraction : 0.0f;
    pace.speed = slowest * fraction;
    return pace;
}

// Where the leader heads this tick and how far it has to go; nothing to head along while it waits for a field.
struct Way {
    glm::vec2 direction{0.0f};
    float remaining{0.0f};
    glm::vec2 end{0.0f};       // where it stops
    bool straight{false};      // nothing stands between the leader and the end
    bool stuck{false};
};

Way straightTo(const glm::vec2& leader, const glm::vec2& end) {
    Way way;
    way.end = end;
    way.straight = true;
    const glm::vec2 to = end - leader;
    way.remaining = lengthOf(to);
    if (way.remaining > 0.0f) way.direction = to / way.remaining;
    return way;
}

// Whether the path the leader set off along still holds: it ends where the leader is sent, and no wall has come to stand on a hop it has yet to
// walk. Asked each tick, as the path does not know of a building that lands after it was found.
bool routeHolds(const Formation& formation, const NavBounds& bounds, const NavCostMap& walls, const glm::vec2& end) {
    if (formation.route.empty() || planar(bounds.plane, formation.route.back()) != end) return false;
    const size_t cursor = std::min<size_t>(formation.cursor, formation.route.size() - 1u);
    const size_t first = cursor > 0u ? cursor - 1u : 0u;
    NavCell from{};
    if (!cellOf(bounds, walls, planar(bounds.plane, formation.route[first]), from) || walls.Blocked(from.x, from.y)) return false;
    for (size_t i = first + 1u; i < formation.route.size(); ++i) {
        NavCell to{};
        if (!cellOf(bounds, walls, planar(bounds.plane, formation.route[i]), to) || !NavLineOfSight(walls, from, to)) return false;
        from = to;
    }
    return true;
}

// A route over `walls`, the grid's own map or a size class's.
NavRoute routeOver(const NavAgentWorld& world, const NavCostMap& walls, const glm::vec2& from, const glm::vec2& to) {
    const glm::vec3 start = inWorld(world.bounds, from);
    const glm::vec3 goal = inWorld(world.bounds, to);
    return &walls == &world.grid->CostMap() ? NavSystem::FindRoute(*world.grid, world.bounds, start, goal)
                                            : NavSystem::FindRoute(NavGrid(walls), world.bounds, start, goal);
}

// Where a group's leader is put: the middle of the members at `at`, unless no way leads there from the nearest of them (a walled yard they stand
// round, or a building in their midst), when it is put on that member.
glm::vec2 leaderPlace(const NavAgentWorld& world, const NavCostMap* walls, const std::vector<glm::vec2>& at) {
    glm::vec2 middle(0.0f);
    for (const glm::vec2& point : at) middle += point;
    middle /= static_cast<float>(at.size());
    if (walls == nullptr) return middle;
    for (const glm::vec2& point : at) {
        if (NavAgentSystem::Walkable(world.bounds, *walls, point, middle)) return middle;
    }
    const glm::vec2 nearest = *std::min_element(at.begin(), at.end(), [&middle](const glm::vec2& a, const glm::vec2& b) {
        return lengthOf(a - middle) < lengthOf(b - middle);
    });
    glm::vec2 out = middle;   // where it comes to once it has walked out of a wall it is put in
    return openPlace(world.bounds, *walls, out) && routeOver(world, *walls, nearest, out).found ? middle : nearest;
}

// The way along the leader's own path (a world without flow fields): searched among the cells its units fit, again only when a wall has come onto
// it, a corner passed when the next one can be walked to.
Way alongRoute(Formation& formation, const NavAgentWorld& world, const NavCostMap& walls, const glm::vec2& end, float step) {
    Way way;
    way.end = end;
    if (!routeHolds(formation, world.bounds, walls, end)) {
        formation.route.clear();
        formation.cursor = 0;
        NavRoute found = routeOver(world, walls, formation.leader, end);
        if (!found.found) {
            way.stuck = true;
            return way;
        }
        found.waypoints.back() = inWorld(world.bounds, end);
        formation.route = std::move(found.waypoints);
    }
    formation.cursor = std::min<uint32_t>(formation.cursor, static_cast<uint32_t>(formation.route.size() - 1));
    while (formation.cursor + 1u < formation.route.size()) {
        const glm::vec2 point = planar(world.bounds.plane, formation.route[formation.cursor]);
        const glm::vec2 next = planar(world.bounds.plane, formation.route[formation.cursor + 1u]);
        if (lengthOf(point - formation.leader) > step && !NavAgentSystem::Walkable(world.bounds, walls, formation.leader, next)) break;
        ++formation.cursor;
    }
    glm::vec2 from = planar(world.bounds.plane, formation.route[formation.cursor]);
    way = straightTo(formation.leader, from);
    way.end = end;
    way.straight = formation.cursor + 1u == formation.route.size();
    for (size_t i = formation.cursor + 1u; i < formation.route.size(); ++i) {
        const glm::vec2 to = planar(world.bounds.plane, formation.route[i]);
        way.remaining += lengthOf(to - from);
        from = to;
    }
    return way;
}

// Where the leader heads: down the flow field of its goal, or straight where nothing stands between, or along a path.
Way wayFor(Formation& formation, const NavAgentWorld& world, const Pace& pace, uint64_t tick, float step) {
    const glm::vec2 goal = planar(world.bounds.plane, formation.goal);
    const NavCostMap* walls = wallsFor(world, pace.sizeClass);
    if (walls == nullptr) return straightTo(formation.leader, goal);
    Way way;
    NavCell target{};
    glm::vec2 end = goal;
    if (!cellOf(world.bounds, *walls, goal, target) || !openPlace(world.bounds, *walls, end) || !cellOf(world.bounds, *walls, end, target)) {
        way.stuck = true;
        return way;
    }
    NavCell here{};
    if (!cellOf(world.bounds, *walls, formation.leader, here)) return straightTo(formation.leader, end);
    if (walls->Blocked(here.x, here.y)) {
        // It walks out of a wall a building put on it before it goes on, and looks for its path again from where it comes out: the wall may stand
        // between there and the rest of the old one.
        formation.route.clear();
        formation.cursor = 0;
        NavCell free{};
        if (!NavNearestFree(*walls, here, free)) {
            way.stuck = true;
            return way;
        }
        way = straightTo(formation.leader, centreOf(world.bounds, free));
        way.end = end;
        way.straight = false;
        way.remaining += lengthOf(end - centreOf(world.bounds, free));
        return way;
    }
    if (here == target || NavAgentSystem::Walkable(world.bounds, *walls, formation.leader, end)) return straightTo(formation.leader, end);
    if (world.flows == nullptr) return alongRoute(formation, world, *walls, end, step);
    const FlowFieldCache::Result result = world.flows->Request(*walls, {target}, tick, pace.sizeClass);
    const uint32_t distance = result.field ? result.field->DistanceAt(here.x, here.y) : NavCostMap::kUnreachable;
    way.end = end;
    if (distance == NavCostMap::kUnreachable) {
        way.stuck = result.field != nullptr && result.current;   // else it waits for the field
        return way;
    }
    const glm::vec2 direction = planar(world.bounds.plane, world.bounds.Direction(result.field->FlowDirection(here.x, here.y)));
    const float size = lengthOf(direction);
    if (size > 0.0f) way.direction = direction / size;
    way.remaining = static_cast<float>(distance) * world.bounds.cellSize / static_cast<float>(NavCostMap::kStraightStep);
    return way;
}

// The leader's tick. Returns the velocity it went at.
glm::vec2 moveLeader(Formation& formation, const NavAgentWorld& world, const Pace& pace, const FormationSettings& settings, uint64_t tick, float dt) {
    if (formation.status != FormationStatus::Moving || !formation.hasGoal || formation.leaderThere) return glm::vec2(0.0f);
    const Way way = wayFor(formation, world, pace, tick, pace.speed * dt);
    if (way.stuck) {
        formation.status = FormationStatus::Stuck;
        return glm::vec2(0.0f);
    }
    if (way.direction == glm::vec2(0.0f)) {
        if (way.straight && way.remaining <= kThere) formation.leaderThere = true;
        return glm::vec2(0.0f);
    }
    if (formation.snapHeading) {
        formation.heading = way.direction;
        formation.snapHeading = false;
    } else {
        formation.heading = turned(formation.heading, way.direction, std::max(0.0f, settings.turnRate) * dt);
    }
    const glm::vec2 wanted = Steering::Arrive(formation.leader, formation.leader + way.direction * way.remaining, pace.speed, pace.acceleration, dt);
    float travel = lengthOf(wanted) * dt;
    // Never a cell in a tick: the flow directions are safe for steps shorter than one.
    if (world.grid != nullptr) travel = std::min(travel, 0.9f * world.bounds.cellSize);
    if (!(travel > 0.0f)) return glm::vec2(0.0f);
    if (way.straight && way.remaining - travel <= kThere) {
        formation.leader = way.end;
        formation.leaderThere = true;
    } else {
        formation.leader += way.direction * travel;
    }
    return way.direction * (travel / dt);
}

// Sends a member to `target`: nothing when it has it already and is on its way or there. A member that has come to rest further from it than its
// arrive radius (it went past a slot that stopped at once, or was pushed) is sent back, unless another member shares the place (they arrive as a crowd
// round it).
bool command(entt::registry& registry, entt::entity entity, FormationMember& member, const NavAgentWorld& world, const glm::vec2& target,
             bool shared, const NavCostMap* walls, const FormationSettings& settings, bool leaderThere) {
    const NavAgentComponent& agent = registry.get<NavAgentComponent>(entity);
    const NavAgentComponent::State& state = agent.state;
    const glm::vec3 to = inWorld(world.bounds, target);
    const glm::vec2 from = planar(world.bounds.plane, registry.get<TransformComponent>(entity).position);
    const bool gaveUp = state.status == NavAgentComponent::Status::Stuck;
    const bool astray = !shared && state.status == NavAgentComponent::Status::Arrived && state.velocity == glm::vec2(0.0f) &&
                        lengthOf(from - target) > std::max(agent.arriveRadius, 1.0e-4f) + 1.0e-3f;
    if (member.issued && state.target == to && (!gaveUp || leaderThere) && !astray) return false;

    if (walls == nullptr || NavAgentSystem::Walkable(world.bounds, *walls, from, target)) {
        // A unit at rest is Arrived: a new order, not a moved one.
        if (astray) NavAgentSystem::MoveTo(registry, entity, to);
        else NavAgentSystem::Retarget(registry, entity, to);
    } else {
        // Round something: a path to the point it is aimed at, searched again only when that point has gone some way from the path's end, or the unit has
        // given up. (Not the slot: the aim leads it by v*v/2a, which for a heavy unit is further than the path is let go.)
        const bool onPath = member.issued && state.goal == NavAgentComponent::Goal::Path && state.status == NavAgentComponent::Status::Moving;
        const float far = std::max(0.0f, settings.repathCells) * world.bounds.cellSize;
        if (onPath && lengthOf(planar(world.bounds.plane, state.target) - target) <= far) return false;
        NavRoute route = NavSystem::FindRoute(*world.grid, world.bounds, registry.get<TransformComponent>(entity).position, to);
        if (route.found) {
            route.waypoints.back() = to;
            NavAgentSystem::FollowPath(registry, entity, route.waypoints);
        } else {
            NavAgentSystem::Retarget(registry, entity, to);
        }
    }
    member.issued = true;
    member.issuedGoal = agent.state.goal;
    member.issuedTarget = agent.state.target;
    return true;
}

// Every member sent to its slot, the point it is aimed at a little ahead of the slot so that, at the slot, it goes the leader's way at its speed.
void follow(entt::registry& registry, Formation& formation, const std::vector<entt::entity>& entities, const NavAgentWorld& world,
            const glm::vec2& velocity, const FormationSettings& settings, float dt) {
    const std::vector<FormationSlot> slots = FormationSlots(formation.shape, static_cast<uint32_t>(formation.members.size()));
    if (slots.size() != formation.members.size()) return;
    const float speed = lengthOf(velocity);
    struct Aim {
        glm::vec2 slot{0.0f};
        glm::vec2 target{0.0f};
        bool open{false};
    };
    std::vector<Aim> aims(formation.members.size());
    for (size_t i = 0; i < formation.members.size(); ++i) {
        const NavAgentComponent& agent = registry.get<NavAgentComponent>(entities[i]);
        const NavCostMap* walls = wallsFor(world, agent.sizeClass);
        Aim& out = aims[i];
        out.slot = FormationSlotPosition(world.bounds.plane, formation.leader, formation.heading, slots[formation.members[i].slot].offset);
        out.open = walls == nullptr || openPlace(world.bounds, *walls, out.slot, &formation.leader);
        if (!out.open) continue;
        out.target = out.slot;
        if (speed > 0.0f) {
            const float acceleration = std::isfinite(agent.maxAcceleration) && agent.maxAcceleration > 0.0f ? agent.maxAcceleration : 0.0f;
            const float lead = (acceleration > 0.0f ? speed * speed / (2.0f * acceleration) : 0.0f) + 0.5f * speed * dt;
            const glm::vec2 ahead = out.slot + velocity * (lead / speed);
            NavCell cell{};
            if (walls == nullptr || (cellOf(world.bounds, *walls, ahead, cell) && !walls->Blocked(cell.x, cell.y))) out.target = ahead;
        }
    }
    // The places more than one member is aimed at (a wall pushes several slots into one cell), to the bit, as NavAgentSystem tells them apart.
    std::vector<std::pair<uint32_t, uint32_t>> places;
    places.reserve(aims.size());
    const auto placeOf = [](const glm::vec2& at) { return std::make_pair(std::bit_cast<uint32_t>(at.x), std::bit_cast<uint32_t>(at.y)); };
    for (const Aim& aim : aims) {
        if (aim.open) places.push_back(placeOf(aim.target));
    }
    std::sort(places.begin(), places.end());
    bool sent = false;
    bool settled = true;
    for (size_t i = 0; i < formation.members.size(); ++i) {
        if (!aims[i].open) continue;
        const entt::entity entity = entities[i];
        const NavAgentComponent& agent = registry.get<NavAgentComponent>(entity);
        const auto range = std::equal_range(places.begin(), places.end(), placeOf(aims[i].target));
        const bool shared = range.second - range.first > 1;
        const NavAgentComponent::Status status = agent.state.status;
        if (command(registry, entity, formation.members[i], world, aims[i].target, shared, wallsFor(world, agent.sizeClass), settings,
                    formation.leaderThere)) {
            sent = true;
        }
        if (status != NavAgentComponent::Status::Arrived && status != NavAgentComponent::Status::Stuck && NavAgentSystem::CanWalk(registry, entity)) {
            settled = false;
        }
    }
    if (formation.status == FormationStatus::Moving && formation.leaderThere && !sent && settled) formation.status = FormationStatus::Arrived;
}

// Whether somebody else has ordered or stopped the member since the formation last did: the formation lets it go, as it does not fight the game. A
// broken formation does not ask: its members are the game's until Reform.
bool orderedElsewhere(const entt::registry& registry, entt::entity entity, const Formation& formation, const FormationMember& member) {
    if (formation.status == FormationStatus::Broken || !member.issued) return false;
    const NavAgentComponent::State& state = registry.get<NavAgentComponent>(entity).state;
    return state.goal != member.issuedGoal || state.target != member.issuedTarget;
}

// Which member takes which slot. `positions[i]` is member i's place in the plane, members in ascending unit id.
void assignSlots(Formation& formation, const std::vector<glm::vec2>& positions, NavBounds::Plane plane, const FormationSettings& settings) {
    const uint32_t count = static_cast<uint32_t>(formation.members.size());
    const std::vector<FormationSlot> slots = FormationSlots(formation.shape, count);
    if (slots.size() != count) return;
    formation.assignedHeading = formation.heading;
    formation.reassign = false;

    if (count <= settings.smallGroup) {
        // Each slot, in template order, takes the nearest unit not yet taken; a tie goes to the lower id, which is met first.
        std::vector<char> taken(count, 0);
        for (uint32_t slot = 0; slot < count; ++slot) {
            const glm::vec2 at = FormationSlotPosition(plane, formation.leader, formation.heading, slots[slot].offset);
            uint32_t best = count;
            float bestDistance = 0.0f;
            for (uint32_t i = 0; i < count; ++i) {
                if (taken[i] != 0) continue;
                const glm::vec2 to = positions[i] - at;
                const float distance = to.x * to.x + to.y * to.y;
                if (best == count || distance < bestDistance) {
                    best = i;
                    bestDistance = distance;
                }
            }
            taken[best] = 1;
            formation.members[best].slot = slot;
        }
        return;
    }

    // A large group: units and slots in the order of their projections on the formation's axes, and paired, so that no two paths cross.
    const glm::vec2 right = FormationSlotPosition(plane, glm::vec2(0.0f), formation.heading, glm::vec2(1.0f, 0.0f));
    const auto across = [&](uint32_t i) {
        const glm::vec2 from = positions[i] - formation.leader;
        return from.x * right.x + from.y * right.y;
    };
    const auto ahead = [&](uint32_t i) {
        const glm::vec2 from = positions[i] - formation.leader;
        return from.x * formation.heading.x + from.y * formation.heading.y;
    };
    std::vector<uint32_t> order(count);
    std::iota(order.begin(), order.end(), 0u);

    if (formation.shape.shape == FormationShape::Circle) {
        // Slot i is at 2 pi i / count clockwise from the front, so the units go by their own angle, measured from half a sector before the front
        // so that no unit on the front is split from its neighbours.
        std::vector<float> angle(count);
        const float half = kPi / static_cast<float>(count);
        for (uint32_t i = 0; i < count; ++i) {
            float a = DetMath::atan2(across(i), ahead(i)) + half;
            if (a < 0.0f) a += 2.0f * kPi;
            angle[i] = a;
        }
        std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return std::tie(angle[a], a) < std::tie(angle[b], b); });
        for (uint32_t slot = 0; slot < count; ++slot) formation.members[order[slot]].slot = slot;
        return;
    }

    std::vector<float> f(count);
    std::vector<float> r(count);
    for (uint32_t i = 0; i < count; ++i) {
        f[i] = ahead(i);
        r[i] = across(i);
    }
    // Front first; then a rank at a time, left to right. `a` and `b` are member indices, which are in the order of the unit ids.
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return std::make_tuple(-f[a], r[a], a) < std::make_tuple(-f[b], r[b], b); });
    std::vector<uint32_t> bySlot(count);
    std::iota(bySlot.begin(), bySlot.end(), 0u);
    std::sort(bySlot.begin(), bySlot.end(), [&](uint32_t a, uint32_t b) {
        return std::tie(slots[a].rank, slots[a].offset.x, a) < std::tie(slots[b].rank, slots[b].offset.x, b);
    });
    for (uint32_t first = 0; first < count;) {
        uint32_t end = first + 1;
        while (end < count && slots[bySlot[end]].rank == slots[bySlot[first]].rank) ++end;
        std::sort(order.begin() + first, order.begin() + end, [&](uint32_t a, uint32_t b) { return std::tie(r[a], a) < std::tie(r[b], b); });
        for (uint32_t k = first; k < end; ++k) formation.members[order[k]].slot = bySlot[k];
        first = end;
    }
}

// A group taken back into the formation's charge: what it handed out is forgotten, and the leader goes to the members.
void takeBack(Formation& formation) {
    formation.placed = false;
    formation.reassign = true;
    formation.leaderThere = false;
    formation.snapHeading = formation.hasGoal;
    formation.route.clear();
    formation.cursor = 0;
    for (FormationMember& member : formation.members) member.issued = false;
}

} // namespace

Formation* FormationStore::find(uint32_t group) {
    const auto found = m_groups.find(group);
    return found == m_groups.end() ? nullptr : &found->second;
}

const Formation* FormationStore::Find(uint32_t group) const {
    const auto found = m_groups.find(group);
    return found == m_groups.end() ? nullptr : &found->second;
}

uint32_t FormationStore::GroupOf(EntityIds::Id unit) const {
    for (const auto& [id, formation] : m_groups) {
        for (const FormationMember& member : formation.members) {
            if (member.unit == unit) return id;
        }
    }
    return 0;
}

std::vector<uint32_t> FormationStore::Groups() const {
    std::vector<uint32_t> out;
    out.reserve(m_groups.size());
    for (const auto& [id, formation] : m_groups) out.push_back(id);
    return out;
}

void FormationStore::Clear() { m_groups.clear(); }

void FormationStore::leave(EntityIds::Id unit) {
    for (auto it = m_groups.begin(); it != m_groups.end();) {
        Formation& formation = it->second;
        const auto held = std::find_if(formation.members.begin(), formation.members.end(), [unit](const FormationMember& m) { return m.unit == unit; });
        if (held != formation.members.end()) {
            formation.members.erase(held);
            formation.reassign = true;
        }
        it = formation.members.empty() ? m_groups.erase(it) : std::next(it);
    }
}

bool FormationStore::Release(EntityIds::Id unit) {
    if (GroupOf(unit) == 0) return false;
    leave(unit);
    return true;
}

uint32_t FormationStore::Form(entt::registry& registry, std::span<const entt::entity> units, const FormationTemplate& shape) {
    std::vector<entt::entity> taken;
    std::set<entt::entity> seen;
    for (const entt::entity unit : units) {
        if (canBeMember(registry, unit) && seen.insert(unit).second) taken.push_back(unit);
    }
    if (taken.empty() || taken.size() > kMaxMembers || m_groups.size() >= kMaxGroups ||
        FormationSlots(shape, static_cast<uint32_t>(taken.size())).empty()) {
        return 0;
    }
    Formation formation;
    formation.shape = shape;
    for (const entt::entity unit : taken) {
        FormationMember& member = formation.members.emplace_back();
        member.unit = EntityIds::Assign(registry, unit);
        member.held = unit;
        member.heldIn = SceneGenerationOf(registry);
    }
    std::sort(formation.members.begin(), formation.members.end(), [](const FormationMember& a, const FormationMember& b) { return a.unit < b.unit; });
    for (const FormationMember& member : formation.members) leave(member.unit);
    formation.id = m_next++;
    const uint32_t id = formation.id;
    m_groups.emplace(id, std::move(formation));
    return id;
}

bool FormationStore::Move(uint32_t group, const glm::vec3& goal) {
    Formation* formation = find(group);
    if (formation == nullptr || !finite3(goal)) return false;
    formation->goal = goal;
    formation->hasGoal = true;
    formation->leaderThere = false;
    formation->snapHeading = true;
    formation->route.clear();
    formation->cursor = 0;
    if (formation->status == FormationStatus::Broken) takeBack(*formation);
    formation->status = FormationStatus::Moving;
    return true;
}

bool FormationStore::Stop(uint32_t group) {
    Formation* formation = find(group);
    if (formation == nullptr) return false;
    formation->hasGoal = false;
    formation->leaderThere = false;
    formation->snapHeading = false;
    formation->route.clear();
    formation->cursor = 0;
    if (formation->status != FormationStatus::Broken) formation->status = FormationStatus::Holding;
    return true;
}

bool FormationStore::SetShape(uint32_t group, const FormationTemplate& shape) {
    Formation* formation = find(group);
    if (formation == nullptr || FormationSlots(shape, static_cast<uint32_t>(formation->members.size())).empty()) return false;
    formation->shape = shape;
    formation->reassign = true;
    if (formation->status == FormationStatus::Arrived) formation->status = FormationStatus::Moving;
    return true;
}

bool FormationStore::Break(uint32_t group) {
    Formation* formation = find(group);
    if (formation == nullptr) return false;
    formation->status = FormationStatus::Broken;
    return true;
}

bool FormationStore::Reform(uint32_t group) {
    Formation* formation = find(group);
    if (formation == nullptr) return false;
    formation->status = formation->hasGoal ? FormationStatus::Moving : FormationStatus::Holding;
    takeBack(*formation);
    return true;
}

bool FormationStore::Disband(uint32_t group) { return m_groups.erase(group) != 0; }

void FormationStore::Update(entt::registry& registry, const NavAgentWorld& world, float dt) {
    if (!(dt > 0.0f) || !std::isfinite(dt)) return;
    const NavBounds::Plane plane = world.bounds.plane;
    const auto* clock = registry.ctx().find<const SimulationClock>();
    const uint64_t tick = clock != nullptr ? clock->tick : 0u;
    for (auto it = m_groups.begin(); it != m_groups.end();) {
        Formation& formation = it->second;
        std::vector<entt::entity> entities;
        std::vector<FormationMember> members;
        for (FormationMember member : formation.members) {
            const entt::entity entity = EntityIds::Find(registry, member.unit);
            // An id handed to another entity with no scene replaced (AiWorld::Update says when) is not the member.
            const bool another = member.held != entt::null && member.heldIn == SceneGenerationOf(registry) && member.held != entity;
            member.held = entity;
            member.heldIn = SceneGenerationOf(registry);
            if (entity == entt::null || another || !canBeMember(registry, entity) || orderedElsewhere(registry, entity, formation, member)) {
                formation.reassign = true;
                continue;
            }
            members.push_back(member);
            entities.push_back(entity);
        }
        formation.members = std::move(members);
        if (formation.members.empty()) {
            it = m_groups.erase(it);
            continue;
        }
        ++it;
        if (formation.status == FormationStatus::Broken) continue;

        std::vector<glm::vec2> positions;
        positions.reserve(entities.size());
        for (const entt::entity entity : entities) positions.push_back(planar(plane, registry.get<TransformComponent>(entity).position));
        // A member NavAgentSystem will not walk (a child, a dynamic body, one a path follower moves, no speed) keeps its place in the group, but
        // the leader neither waits for it nor goes at its pace.
        std::vector<entt::entity> walkers;
        std::copy_if(entities.begin(), entities.end(), std::back_inserter(walkers),
                     [&](entt::entity entity) { return NavAgentSystem::CanWalk(registry, entity); });

        const Pace pace = paceOf(registry, walkers, m_settings);
        if (!formation.placed) {
            std::vector<glm::vec2> placing;
            for (const entt::entity entity : walkers.empty() ? entities : walkers) {
                placing.push_back(planar(plane, registry.get<TransformComponent>(entity).position));
            }
            formation.leader = leaderPlace(world, wallsFor(world, pace.sizeClass), placing);
            formation.heading = facingOf(registry, entities.front(), plane);
            formation.placed = true;
            formation.reassign = true;
        }
        const glm::vec2 velocity = moveLeader(formation, world, pace, m_settings, tick, dt);
        const float kept = formation.heading.x * formation.assignedHeading.x + formation.heading.y * formation.assignedHeading.y;
        if (formation.reassign || kept < DetMath::cos(std::max(0.0f, m_settings.reassignAngle))) {
            assignSlots(formation, positions, plane, m_settings);
            // Members may have new places to go to: Arrived says they are all there, and follow says so again at once when nobody has to move.
            if (formation.status == FormationStatus::Arrived) formation.status = FormationStatus::Moving;
        }
        follow(registry, formation, entities, world, velocity, m_settings, dt);
    }
}

// ---- bytes, the hash and the checkpoint --------------------------------------------------------------------------------------------------------

namespace {

constexpr uint8_t kBytesVersion = 1;

struct Writer {
    std::string out;
    void u8(uint8_t v) { out.push_back(static_cast<char>(v)); }
    void flag(bool v) { u8(v ? 1 : 0); }
    void u32(uint32_t v) {
        for (int i = 0; i < 4; ++i) u8(static_cast<uint8_t>(v >> (8 * i)));
    }
    void u64(uint64_t v) {
        for (int i = 0; i < 8; ++i) u8(static_cast<uint8_t>(v >> (8 * i)));
    }
    void f32(float v) { u32(std::bit_cast<uint32_t>(v)); }
    void vec2(const glm::vec2& v) {
        f32(v.x);
        f32(v.y);
    }
    void vec3(const glm::vec3& v) {
        f32(v.x);
        f32(v.y);
        f32(v.z);
    }
};

// Reads what Writer wrote; `ok` goes false, and stays false, at the first thing that is not there or is not allowed.
struct Reader {
    std::string_view in;
    size_t at{0};
    bool ok{true};

    size_t left() const { return in.size() - at; }
    uint8_t u8() {
        if (!ok || left() < 1) {
            ok = false;
            return 0;
        }
        return static_cast<uint8_t>(in[at++]);
    }
    // 0 to `most`.
    uint8_t byte(uint8_t most) {
        const uint8_t v = u8();
        ok = ok && v <= most;
        return static_cast<uint8_t>(ok ? v : 0);
    }
    bool flag() { return byte(1) != 0; }
    uint32_t u32() {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(u8()) << (8 * i);
        return v;
    }
    uint64_t u64() {
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(u8()) << (8 * i);
        return v;
    }
    float f32() { return std::bit_cast<float>(u32()); }
    float finite() {
        const float v = f32();
        ok = ok && std::isfinite(v);
        return v;
    }
    glm::vec2 vec2() {
        const float x = finite();
        const float y = finite();
        return {x, y};
    }
    glm::vec3 vec3() {
        const float x = finite();
        const float y = finite();
        const float z = finite();
        return {x, y, z};
    }
    // A count of things of `bytes` bytes each at least, no more than `most` and no more than are there.
    uint32_t count(size_t bytes, size_t most) {
        const uint32_t n = u32();
        ok = ok && n <= most && n <= left() / bytes;
        return ok ? n : 0;
    }
};

struct PublishedFormations {
    std::map<std::string, FormationStore*> stores;
};

FormationStore* publishedStore(const entt::registry& registry, const std::string& name) {
    const auto* directory = registry.ctx().find<PublishedFormations>();
    if (directory == nullptr) return nullptr;
    const auto found = directory->stores.find(name);
    return found == directory->stores.end() ? nullptr : found->second;
}

} // namespace

std::string FormationStore::Encode() const {
    Writer w;
    w.u8(kBytesVersion);
    w.u32(m_next);
    w.u32(static_cast<uint32_t>(m_groups.size()));
    for (const auto& [id, group] : m_groups) {
        w.u32(id);
        w.u8(static_cast<uint8_t>(group.shape.shape));
        w.f32(group.shape.spacing);
        w.u32(group.shape.columns);
        w.u32(static_cast<uint32_t>(group.shape.offsets.size()));
        // Offsets a shape does not read may be anything, so they go as they are.
        for (const glm::vec2& offset : group.shape.offsets) w.vec2(offset);
        w.u32(static_cast<uint32_t>(group.members.size()));
        for (const FormationMember& member : group.members) {
            w.u64(member.unit);
            w.u32(member.slot);
            w.flag(member.issued);
            w.u8(static_cast<uint8_t>(member.issuedGoal));
            w.vec3(member.issuedTarget);
        }
        w.vec2(group.leader);
        w.vec2(group.heading);
        w.vec2(group.assignedHeading);
        w.u8(static_cast<uint8_t>(group.status));
        w.vec3(group.goal);
        w.flag(group.hasGoal);
        w.flag(group.placed);
        w.flag(group.reassign);
        w.flag(group.snapHeading);
        w.flag(group.leaderThere);
        w.u32(static_cast<uint32_t>(group.route.size()));
        for (const glm::vec3& point : group.route) w.vec3(point);
        w.u32(group.cursor);
    }
    return std::move(w.out);
}

bool FormationStore::Decode(std::string_view bytes) {
    Reader r{bytes};
    if (r.u8() != kBytesVersion) return false;
    const uint32_t next = r.u32();
    const uint32_t groups = r.count(1, kMaxGroups);
    std::map<uint32_t, Formation> read;
    std::set<EntityIds::Id> units;
    uint32_t last = 0;
    for (uint32_t g = 0; r.ok && g < groups; ++g) {
        Formation group;
        group.id = r.u32();
        r.ok = r.ok && group.id > last && group.id < next;
        last = group.id;
        group.shape.shape = static_cast<FormationShape>(r.byte(static_cast<uint8_t>(FormationShape::Custom)));
        group.shape.spacing = r.f32();
        group.shape.columns = r.u32();
        const uint32_t offsets = r.count(8, bytes.size());
        group.shape.offsets.reserve(offsets);
        for (uint32_t i = 0; i < offsets; ++i) {
            const float x = r.f32();
            const float y = r.f32();
            group.shape.offsets.emplace_back(x, y);
        }
        const uint32_t members = r.count(26, kMaxMembers);
        r.ok = r.ok && members > 0;
        EntityIds::Id before = EntityIds::kNone;
        for (uint32_t i = 0; r.ok && i < members; ++i) {
            FormationMember member;
            member.unit = r.u64();
            member.slot = r.u32();
            member.issued = r.flag();
            member.issuedGoal = static_cast<NavAgentComponent::Goal>(r.byte(static_cast<uint8_t>(NavAgentComponent::Goal::Flow)));
            member.issuedTarget = r.vec3();
            r.ok = r.ok && member.unit > before && units.insert(member.unit).second && member.slot < kMaxMembers;
            before = member.unit;
            group.members.push_back(member);
        }
        group.leader = r.vec2();
        group.heading = r.vec2();
        group.assignedHeading = r.vec2();
        group.status = static_cast<FormationStatus>(r.byte(static_cast<uint8_t>(FormationStatus::Broken)));
        group.goal = r.vec3();
        group.hasGoal = r.flag();
        group.placed = r.flag();
        group.reassign = r.flag();
        group.snapHeading = r.flag();
        group.leaderThere = r.flag();
        const uint32_t points = r.count(12, bytes.size());
        group.route.reserve(points);
        for (uint32_t i = 0; i < points; ++i) group.route.push_back(r.vec3());
        group.cursor = r.u32();
        if (!r.ok) break;
        r.ok = group.cursor <= group.route.size() &&
               FormationSlots(group.shape, static_cast<uint32_t>(group.members.size())).size() == group.members.size();
        // Slots once given out are each a different one of the group's.
        if (r.ok && !group.reassign) {
            std::vector<bool> taken(group.members.size(), false);
            for (const FormationMember& member : group.members) {
                r.ok = r.ok && member.slot < taken.size() && !taken[member.slot];
                if (r.ok) taken[member.slot] = true;
            }
        }
        if (r.ok) read.emplace(group.id, std::move(group));
    }
    if (!r.ok || next == 0 || r.left() != 0) return false;
    m_groups = std::move(read);
    m_next = next;
    return true;
}

void FormationStore::Publish(entt::registry& registry, const std::string& name, FormationStore* store) {
    auto* directory = registry.ctx().find<PublishedFormations>();
    if (store == nullptr) {
        if (directory != nullptr) directory->stores.erase(name);
        return;
    }
    if (directory == nullptr) directory = &registry.ctx().emplace<PublishedFormations>();
    directory->stores[name] = store;
}

bool FormationStore::RegisterContributor(const std::string& name) {
    // A name with no store published folds nothing, so a game can register once at start-up.
    if (!StateHash::RegisterContributor(name, [name](const entt::registry& registry, StateHash::Mixer& out) {
            if (const FormationStore* store = publishedStore(registry, name)) {
                const std::string bytes = store->Encode();
                out.Bytes(bytes.data(), bytes.size());
            }
        })) {
        return false;
    }
    RuntimeState::RegisterContributor(
        name,
        [name](const entt::registry& registry) {
            const FormationStore* store = publishedStore(registry, name);
            return store != nullptr ? store->Encode() : std::string();
        },
        [name](entt::registry& registry, const std::string& bytes) {
            FormationStore* store = publishedStore(registry, name);
            if (bytes.empty()) {
                if (store != nullptr) store->Clear();
                return true;
            }
            return store != nullptr && store->Decode(bytes);
        });
    return true;
}

} // namespace Supersonic

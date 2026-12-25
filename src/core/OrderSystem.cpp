#include "core/OrderSystem.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/NavClearance.hpp"
#include "core/NavGrid.hpp"
#include "core/NavSystem.hpp"

#include <entt/entity/registry.hpp>

#include <algorithm>
#include <bit>
#include <map>
#include <utility>

namespace Supersonic {
namespace {

constexpr std::array<const char*, kOrderKindCount> kKindNames = {"move", "attackMove", "patrol", "stop", "hold"};

using Status = NavAgentComponent::Status;
using Goal = NavAgentComponent::Goal;

bool builtIn(uint8_t type) {
    return type >= static_cast<uint8_t>(CommandType::Stop) && type <= static_cast<uint8_t>(CommandType::AttackMove);
}

OrderKind kindOf(uint8_t type) {
    switch (static_cast<CommandType>(type)) {
    case CommandType::Stop: return OrderKind::Stop;
    case CommandType::Hold: return OrderKind::Hold;
    case CommandType::Patrol: return OrderKind::Patrol;
    case CommandType::AttackMove: return OrderKind::AttackMove;
    case CommandType::Move: break;
    }
    return OrderKind::Move;
}

bool pointInside(const glm::ivec3& p) {
    const auto inside = [](int32_t v) { return v >= -kCommandPointLimit && v <= kCommandPointLimit; };
    return inside(p.x) && inside(p.y) && inside(p.z);
}

// Forgets everything about the order at the front.
void forgetFront(OrderQueueComponent& queue) {
    queue.patrolFrom = glm::ivec3(0);
    queue.patrolStarted = false;
    queue.returning = false;
    queue.issued = false;
    queue.issuedTarget = glm::vec3(0.0f);
}

void clearQueue(OrderQueueComponent& queue) {
    queue.orders = {};
    queue.count = 0;
    forgetFront(queue);
}

void popFront(OrderQueueComponent& queue) {
    if (queue.count == 0) return;
    for (uint32_t i = 1; i < queue.count; ++i) queue.orders[i - 1] = queue.orders[i];
    queue.orders[--queue.count] = {};
    forgetFront(queue);
}

// A queue that ends here never ends, so nothing may wait behind it.
bool endless(OrderKind kind) { return kind == OrderKind::Hold || kind == OrderKind::Patrol; }

void applyCommand(entt::registry& registry, const Command& command, const OrderHandlers* handlers, OrderReport& report) {
    const bool own = builtIn(command.type);
    const OrderHandlers::Handler* handler = nullptr;
    if (own) {
        if (command.units.empty() || command.target != EntityIds::kNone || (command.flags & ~kCommandQueue) != 0 || !pointInside(command.point)) {
            ++report.illegal;
            return;
        }
    } else {
        handler = handlers != nullptr ? handlers->Find(command.type) : nullptr;
        if (handler == nullptr) {
            ++report.unknownType;
            return;
        }
        if (command.units.empty()) {
            ++report.illegal;
            return;
        }
    }

    bool any = false;
    for (const EntityIds::Id id : command.units) {
        const entt::entity unit = EntityIds::Find(registry, id);
        if (unit == entt::null) {
            ++report.deadUnits;
            continue;
        }
        const auto* owner = registry.try_get<OwnerComponent>(unit);
        if ((owner != nullptr ? owner->player : PlayerId{0}) != command.player) {
            ++report.unownedUnits;
            continue;
        }
        if (!Activation::IsActive(registry, unit) || (own && !registry.all_of<NavAgentComponent>(unit))) {
            ++report.notOrderable;
            continue;
        }
        if (!own) {
            if ((*handler)(registry, unit, command)) any = true;
            else ++report.illegal;
            continue;
        }
        OrderQueueComponent& queue = registry.get_or_emplace<OrderQueueComponent>(unit);
        if ((command.flags & kCommandQueue) == 0) {
            clearQueue(queue);
            // What it was doing is over, even if no way to what it is told now is found. A new target handed over below starts from rest or from the
            // way it is going just the same.
            NavAgentSystem::Stop(registry, unit);
        } else if (queue.count >= OrderQueueComponent::kCapacity) {
            ++report.queueFull;
            continue;
        } else if (queue.count > 0 && endless(queue.orders[queue.count - 1].kind)) {
            ++report.behindEndless;
            continue;
        }
        queue.orders[queue.count++] = {kindOf(command.type), command.point};
        any = true;
    }
    if (any) ++report.applied;
}

// A route over `grid`. A unit standing in a wall routes from the nearest open cell (the agent walks out to it first), and a point in a wall aims for
// the nearest open cell, which `to` is then. Not found when there is no way.
NavRoute wayTo(const NavGrid& grid, const NavBounds& bounds, glm::vec3 from, glm::vec3& to) {
    const NavCostMap& map = grid.CostMap();
    const auto openCell = [&](glm::vec3& point, bool keepHeight) {
        NavCell cell{};
        if (!bounds.CellAt(point, map.Width(), map.Height(), cell.x, cell.y) || !map.Blocked(cell.x, cell.y)) return true;
        NavCell free{};
        if (!NavNearestFree(map, cell, free)) return false;
        const float height = bounds.plane == NavBounds::Plane::XY ? point.z : point.y;
        point = bounds.CellCenter(free.x, free.y);
        if (keepHeight) (bounds.plane == NavBounds::Plane::XY ? point.z : point.y) = height;
        return true;
    };
    if (!openCell(from, false) || !openCell(to, true)) return {};
    return NavSystem::FindRoute(grid, bounds, from, to);
}

bool alongRoute(entt::registry& registry, entt::entity unit, glm::vec3 to, const NavAgentWorld& nav) {
    if (nav.grid == nullptr) return false;
    NavRoute route = wayTo(*nav.grid, nav.bounds, registry.get<TransformComponent>(unit).position, to);
    if (!route.found) return false;
    route.waypoints.back() = to;   // the very point it was sent to, not the middle of its cell
    return NavAgentSystem::FollowPath(registry, unit, route.waypoints);
}

OrderWorld::Route routeOf(const OrderWorld& world) {
    if (world.route != OrderWorld::Route::Auto) return world.route;
    return world.nav.grid == nullptr ? OrderWorld::Route::Direct : (world.nav.flows != nullptr ? OrderWorld::Route::Flow : OrderWorld::Route::Path);
}

// Whether nothing leads from where the unit is to `point`: asked of a patrol leg the agent has given up, which is otherwise only turned round. A flow
// field is over the cells the unit's size class fits; a path is over the grid's own. Without a grid it cannot be told.
bool shutOut(const entt::registry& registry, entt::entity unit, const glm::ivec3& point, const OrderWorld& world) {
    if (world.nav.grid == nullptr || world.nav.grid->CostMap().CellCount() == 0) return false;
    const glm::vec3 from = registry.get<TransformComponent>(unit).position;
    glm::vec3 to = Commands::Position(point);
    const uint32_t sizeClass = std::min(registry.get<NavAgentComponent>(unit).sizeClass, kNavAgentMaxSizeClass);
    if (routeOf(world) != OrderWorld::Route::Flow || sizeClass == 0 || world.nav.classes == nullptr) {
        return !wayTo(*world.nav.grid, world.nav.bounds, from, to).found;
    }
    const NavGrid fits(world.nav.classes->Map(world.nav.grid->CostMap(), sizeClass));
    return !wayTo(fits, world.nav.bounds, from, to).found;
}

bool issue(entt::registry& registry, entt::entity unit, const glm::ivec3& point, const OrderWorld& world) {
    const glm::vec3 target = Commands::Position(point);
    switch (routeOf(world)) {
    case OrderWorld::Route::Flow: return NavAgentSystem::FlowTo(registry, unit, target);
    case OrderWorld::Route::Path: return alongRoute(registry, unit, target, world.nav);
    case OrderWorld::Route::Direct:
    case OrderWorld::Route::Auto: break;
    }
    return NavAgentSystem::MoveTo(registry, unit, target);
}

// The units whose queues have handed each point to their agents, as the tick's orders began.
using Heading = std::map<std::pair<uint32_t, uint32_t>, uint32_t>;

glm::vec2 planar(const NavBounds& bounds, const glm::vec3& world) {
    return bounds.plane == NavBounds::Plane::XY ? glm::vec2(world.x, world.y) : glm::vec2(world.x, world.z);
}

std::pair<uint32_t, uint32_t> pointKey(const glm::vec2& point) { return {std::bit_cast<uint32_t>(point.x), std::bit_cast<uint32_t>(point.y)}; }

Heading headingFor(const entt::registry& registry, const std::vector<entt::entity>& units, const NavBounds& bounds) {
    Heading heading;
    for (const entt::entity unit : units) {
        const OrderQueueComponent& queue = registry.get<OrderQueueComponent>(unit);
        const NavAgentComponent::State& state = registry.get<NavAgentComponent>(unit).state;
        if (queue.issued && state.goal != Goal::None && state.target == queue.issuedTarget) ++heading[pointKey(planar(bounds, state.target))];
    }
    return heading;
}

// Whether a unit on its way to a point that others are sent to is near enough to it to go on to what comes after: inside the room they all take round it,
// with nothing in between. A unit on its own goes all the way. It is asked only of a leg with something after it, as the units that have gone on are no
// longer there for Update to count as arrived, and the point would jam.
bool passes(const entt::registry& registry, entt::entity unit, const OrderWorld& world, const Heading& heading) {
    const NavAgentComponent& agent = registry.get<NavAgentComponent>(unit);
    const glm::vec2 point = planar(world.nav.bounds, agent.state.target);
    const auto found = heading.find(pointKey(point));
    if (found == heading.end() || found->second < 2u) return false;
    const glm::vec2 at = planar(world.nav.bounds, registry.get<TransformComponent>(unit).position);
    const glm::vec2 to = point - at;
    const float radius = NavAgentSystem::ArrivalRadius(agent, found->second - 1u);
    if (!(to.x * to.x + to.y * to.y <= radius * radius)) return false;
    return world.nav.grid == nullptr || NavAgentSystem::Walkable(world.nav.bounds, world.nav.grid->CostMap(), at, point);
}

// The front order of one unit: ends what has ended, and hands the agent what comes next.
void advance(entt::registry& registry, entt::entity unit, const OrderWorld& world, const Heading& heading, OrderReport& report) {
    OrderQueueComponent& queue = registry.get<OrderQueueComponent>(unit);
    // Each turn ends the front order, turns a patrol round or returns, so the queue's length bounds it.
    for (uint32_t turn = 0; turn <= OrderQueueComponent::kCapacity && queue.count > 0; ++turn) {
        const Order order = queue.orders[0];
        if (order.kind == OrderKind::Stop) {
            NavAgentSystem::Stop(registry, unit);
            ++report.completed;
            popFront(queue);
            continue;
        }
        if (order.kind == OrderKind::Hold) {
            if (!queue.issued) {
                NavAgentSystem::Stop(registry, unit);
                queue.issued = true;
            }
            return;
        }
        if (queue.issued) {
            const NavAgentComponent::State& state = registry.get<NavAgentComponent>(unit).state;
            // Somebody else gave the agent another goal, or stopped it: the queue leaves it alone (OrderSystem::Resume).
            if (state.goal == Goal::None || state.target != queue.issuedTarget) return;
            if (state.status != Status::Arrived && state.status != Status::Stuck) {
                const bool more = queue.count > 1 || order.kind == OrderKind::Patrol;
                if (!more || !passes(registry, unit, world, heading)) return;
            }
            if (state.status == Status::Stuck) ++report.gaveUp;
            if (order.kind == OrderKind::Patrol) {
                // A leg nothing leads to ends the patrol, as a route that cannot be found does; one that was only held up turns round.
                if (state.status == Status::Stuck && shutOut(registry, unit, queue.returning ? queue.patrolFrom : queue.orders[0].point, world)) {
                    ++report.noRoute;
                    popFront(queue);
                    continue;
                }
                queue.returning = !queue.returning;
                queue.issued = false;
                continue;
            }
            ++report.completed;
            popFront(queue);
            continue;
        }
        glm::ivec3 point = order.point;
        if (order.kind == OrderKind::Patrol) {
            if (!queue.patrolStarted) {
                if (!Commands::Quantise(registry.get<TransformComponent>(unit).position, queue.patrolFrom)) {
                    ++report.noRoute;
                    popFront(queue);
                    continue;
                }
                queue.patrolStarted = true;
                queue.returning = false;
            }
            if (queue.returning) point = queue.patrolFrom;
        }
        if (!issue(registry, unit, point, world)) {
            ++report.noRoute;
            popFront(queue);
            continue;
        }
        queue.issued = true;
        queue.issuedTarget = registry.get<NavAgentComponent>(unit).state.target;
        return;
    }
}

} // namespace

const char* OrderKindName(OrderKind kind) {
    const auto index = static_cast<std::size_t>(kind);
    return index < kKindNames.size() ? kKindNames[index] : "move";
}

bool OrderKindFromName(std::string_view name, OrderKind& out) {
    for (std::size_t i = 0; i < kKindNames.size(); ++i) {
        if (name == kKindNames[i]) {
            out = static_cast<OrderKind>(i);
            return true;
        }
    }
    return false;
}

bool OrderHandlers::Register(uint8_t type, Handler handler) {
    if (type < kGameCommandFirst || !handler) return false;
    m_handlers[type] = std::move(handler);
    return true;
}

const OrderHandlers::Handler* OrderHandlers::Find(uint8_t type) const {
    const auto found = m_handlers.find(type);
    return found != m_handlers.end() ? &found->second : nullptr;
}

namespace OrderSystem {

OrderReport Update(entt::registry& registry, std::vector<Command> commands, const OrderWorld& world, const OrderHandlers* handlers) {
    OrderReport report;
    Commands::SortAndDeduplicate(commands);
    for (const Command& command : commands) applyCommand(registry, command, handlers, report);

    std::vector<entt::entity> units;
    const bool anyInactive = Activation::Any(registry);
    for (auto [entity, queue] : registry.view<const OrderQueueComponent>().each()) {
        if (queue.count == 0 || !registry.all_of<NavAgentComponent, TransformComponent>(entity)) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        units.push_back(entity);
    }
    std::sort(units.begin(), units.end(), [&registry](entt::entity a, entt::entity b) { return EntityIds::Before(registry, a, b); });
    const Heading heading = headingFor(registry, units, world.nav.bounds);
    for (const entt::entity unit : units) advance(registry, unit, world, heading, report);
    return report;
}

bool Resume(entt::registry& registry, entt::entity unit) {
    OrderQueueComponent* queue = registry.valid(unit) ? registry.try_get<OrderQueueComponent>(unit) : nullptr;
    if (queue == nullptr) return false;
    queue->issued = false;
    return true;
}

bool Clear(entt::registry& registry, entt::entity unit) {
    OrderQueueComponent* queue = registry.valid(unit) ? registry.try_get<OrderQueueComponent>(unit) : nullptr;
    if (queue == nullptr) return false;
    clearQueue(*queue);
    NavAgentSystem::Stop(registry, unit);
    return true;
}

} // namespace OrderSystem
} // namespace Supersonic

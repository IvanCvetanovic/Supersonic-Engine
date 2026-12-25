#pragma once

#include "core/Commands.hpp"
#include "core/NavAgentSystem.hpp"

#include <entt/entity/fwd.hpp>
#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <string_view>
#include <vector>

// ORDERS ON UNITS (card HS10): whose a unit is, the queue of things it was told to do, and the one call a tick that turns commands (core/Commands.hpp) into orders and orders
// into the goals core/NavAgentSystem.hpp walks.
//
// A game calls OrderSystem::Update from its layer's OnFixedUpdate, BEFORE NavAgentSystem::Update, with the commands for that tick (a CommandBuffer, a CommandSession or a
// lockstep payload). Nothing else runs: there is no new step in the tick. Units are taken in stable-id order (EntityIds::Before) and every decision reads only the registry,
// the world handed in and the commands, so a replay or a lockstep peer makes the same ones.
namespace Supersonic {

// Whose unit this is and which side it is on. A unit WITHOUT one belongs to player 0.
struct OwnerComponent {
    PlayerId player{0};
    TeamId team{0};

    bool operator==(const OwnerComponent&) const = default;
};

// What a queued order is. The numbers are only in memory and in the state hash; files say the names (OrderKindName).
enum class OrderKind : uint8_t {
    Move = 0,
    AttackMove = 1,   // data for a game's combat; walked as a Move
    Patrol = 2,       // to the point and back to where it started, for ever, or until there is no way
    Stop = 3,         // stop, then go on to the next
    Hold = 4,         // stop and stay, for ever
};
inline constexpr uint8_t kOrderKindCount = 5;

const char* OrderKindName(OrderKind kind);
bool OrderKindFromName(std::string_view name, OrderKind& out);

struct Order {
    OrderKind kind{OrderKind::Move};
    glm::ivec3 point{0};   // whole 1/64 units (core/Commands.hpp)

    bool operator==(const Order&) const = default;
};

struct OrderQueueComponent {
    static constexpr uint32_t kCapacity = 8;

    // The front is the order being carried out. A saved scene and a gameplay save keep these.
    std::array<Order, kCapacity> orders{};
    uint32_t count{0};

    // The Patrol at the front: where it started from, and whether it is on its way back there.
    glm::ivec3 patrolFrom{0};
    bool patrolStarted{false};
    bool returning{false};

    // RUNNING STATE, not in a scene and in a runtime checkpoint: the target last handed to the unit's agent for the front order. A queue with `issued` false hands it again.
    bool issued{false};
    glm::vec3 issuedTarget{0.0f};

    bool operator==(const OrderQueueComponent&) const = default;
    bool Empty() const { return count == 0; }
};

// What the orders walk over.
struct OrderWorld {
    // Auto: a flow field when the world has one and a grid, else a path when it has a grid, else straight.
    enum class Route : uint8_t { Auto, Direct, Path, Flow };
    NavAgentWorld nav{};
    Route route{Route::Auto};
};

// What an Update dropped and did, for a game's messages and a test.
struct OrderReport {
    uint32_t applied{0};        // commands that did something to at least one unit
    uint32_t illegal{0};        // commands (no units, a target, an unknown flag) and units a game's handler refused
    uint32_t unknownType{0};    // commands of a type with no handler
    uint32_t deadUnits{0};      // ids no entity holds
    uint32_t unownedUnits{0};   // another player's
    uint32_t notOrderable{0};   // no NavAgentComponent, or switched off
    uint32_t queueFull{0};      // a queued order with no room
    uint32_t behindEndless{0};  // a queued order behind a Hold or a Patrol
    uint32_t completed{0};      // orders that ended
    uint32_t gaveUp{0};         // orders and patrol legs that ended because the agent was stuck
    uint32_t noRoute{0};        // orders dropped because there was no way to go

    bool operator==(const OrderReport&) const = default;
};

// A game's own command types (kGameCommandFirst and up).
class OrderHandlers {
public:
    // For one unit of one command, already validated as alive, owned and switched on. False: the order is illegal for this unit, and is counted.
    using Handler = std::function<bool(entt::registry&, entt::entity unit, const Command& command)>;

    // False for a type under kGameCommandFirst and for an empty handler.
    bool Register(uint8_t type, Handler handler);
    const Handler* Find(uint8_t type) const;

private:
    std::map<uint8_t, Handler> m_handlers;
};

namespace OrderSystem {

// The commands, in canonical order (their submission order does not matter), then every queue. Read before NavAgentSystem::Update runs.
OrderReport Update(entt::registry& registry, std::vector<Command> commands, const OrderWorld& world, const OrderHandlers* handlers = nullptr);

// Hands the unit its front order again at the next Update: after a game moved it itself. False without a queue.
bool Resume(entt::registry& registry, entt::entity unit);

// Drops the unit's queue and stops its agent. False without a queue.
bool Clear(entt::registry& registry, entt::entity unit);

} // namespace OrderSystem
} // namespace Supersonic

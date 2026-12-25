#pragma once

#include "core/EntityIds.hpp"

#include <entt/entity/fwd.hpp>
#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <vector>

// THE SIMULATION'S INPUT FORMAT FOR A STRATEGY GAME (card HS10): what a player told their units to do, as integers.
//
// A click becomes a Command AT THE EDGE: the client turns its float ray hit into whole 1/64 units with Commands::Quantise, and from there on the network, the command log and
// the simulation never see a float. Units are named by stable id (core/EntityIds.hpp), never by an EnTT handle, so a slot the registry reused is not ordered in place of the
// unit that died. Commands are executed in (player, sequence) order whatever order they arrived in (SortAndDeduplicate), and core/OrderSystem.hpp applies them.
//
// Nothing here reads a registry except CurrentTick.
namespace Supersonic {

// Who a command is from, and whose side a unit is on. 0 is the first player; a unit that names none belongs to it (core/OrderSystem.hpp).
using PlayerId = uint8_t;
using TeamId = uint8_t;

// What a command tells its units. A game's own types start at kGameCommandFirst and need a handler (core/OrderSystem.hpp); 32 to 47 are the lockstep session layer's (core/TurnSession.hpp);
// the numbers are written in command logs and on the wire.
enum class CommandType : uint8_t {
    Stop = 1,         // stop, and drop the queue
    Move = 2,         // go to the point
    Hold = 3,         // stop and stay
    Patrol = 4,       // to the point and back to where it started, for ever
    AttackMove = 5,   // a Move a game's combat may interrupt; the engine walks it as a Move
};
inline constexpr uint8_t kGameCommandFirst = 64;

// flags: add to the units' queues instead of replacing them.
inline constexpr uint8_t kCommandQueue = 1;

// A command's point is in whole 1/64 units of the world (kCommandUnitsPerMetre), at most kCommandPointLimit from the origin on each axis (16,777,216 m).
inline constexpr int32_t kCommandUnitsPerMetre = 64;
inline constexpr int32_t kCommandPointLimit = 1 << 30;

struct Command {
    uint8_t type{0};                                // CommandType, or a game's own type from kGameCommandFirst
    PlayerId player{0};
    uint8_t flags{0};
    uint32_t sequence{0};                           // the player's own count of the commands they issued
    EntityIds::Id target{EntityIds::kNone};         // for a game's types; the built-in orders take none
    glm::ivec3 point{0};                            // in 1/64 units
    std::vector<EntityIds::Id> units{};             // who is told

    bool operator==(const Command&) const = default;
};

namespace Commands {

// The nearest whole 1/64 unit of each axis, halves rounded up. False, and `out` untouched, for a value that is not finite or is past kCommandPointLimit.
bool Quantise(const glm::vec3& world, glm::ivec3& out);
// The place a point names. Exact for every point under 2^24 units from the origin on each axis.
glm::vec3 Position(const glm::ivec3& point);

// A command's units in ascending order, each once, without 0.
void Canonicalise(Command& command);

// A strict total order on canonical commands: player, sequence, then what they say.
bool Before(const Command& a, const Command& b);

// Canonicalises each, sorts them by Before and drops the exact repeats (a datagram that arrived twice). Returns how many it dropped. What OrderSystem::Update does with its
// commands, so that the order they were handed in cannot matter.
std::size_t SortAndDeduplicate(std::vector<Command>& commands);

// ---- the bytes (for a lockstep payload) -------------------------------------------------------------------------------------------------
//
// One encoding (core/net/BitStream.hpp): the count, then per command its type, player, flags, sequence, target, point and units, the units as the first id and the differences
// minus one, then zero padding. A lockstep payload holds at most Net::kMaxPayloadBytes (255) per player and tick, so a large selection is more than one command.
inline constexpr std::size_t kMaxPerPayload = 256;
inline constexpr std::size_t kMaxUnits = 1024;
inline constexpr std::size_t kDefaultMaxBytes = std::size_t{1} << 20;

// Each command is canonicalised first. False, and `out` empty, for more than kMaxPerPayload commands or kMaxUnits units in one, an id past EntityIds::kMax, a point past
// kCommandPointLimit, or bytes past `maxBytes`.
bool Encode(std::span<const Command> commands, std::vector<uint8_t>& out, std::size_t maxBytes = kDefaultMaxBytes);
// False, and `out` empty, for anything Encode does not write.
bool Decode(const uint8_t* data, std::size_t size, std::vector<Command>& out);
// Decode, refusing the whole payload when any command names another player: what a lockstep compose function calls with the sender's slot.
bool DecodeFrom(PlayerId player, const uint8_t* data, std::size_t size, std::vector<Command>& out);

// The index of the tick that is running, as a layer's OnFixedUpdate sees it and as a recording and a lockstep session number it: SimulationClock::runTick - 1 (the clock step
// has counted this tick already), 0 with no clock.
uint64_t CurrentTick(const entt::registry& registry);

} // namespace Commands

// Commands waiting for their tick. A convenience and not state: it is in no hash and no save, so a game that loads a scene calls Clear (a load reissues stable ids).
class CommandBuffer {
public:
    static constexpr std::size_t kMaxPending = 65536;

    // For the tick `tick` (Commands::CurrentTick's numbering). False, and counted in Refused, for a tick already taken and when kMaxPending commands wait. The units are
    // canonicalised.
    bool Submit(uint64_t tick, Command command);

    // The commands for `tick`, in canonical order with exact repeats dropped. Commands for earlier ticks that were never taken are dropped and counted in Refused.
    std::vector<Command> Take(uint64_t tick);

    // Drops everything waiting. The ticks already taken stay taken.
    void Clear();

    std::size_t Pending() const { return m_count; }
    uint64_t Refused() const { return m_refused; }

private:
    std::map<uint64_t, std::vector<Command>> m_pending;
    std::size_t m_count{0};
    uint64_t m_next{0};
    uint64_t m_refused{0};
};

} // namespace Supersonic

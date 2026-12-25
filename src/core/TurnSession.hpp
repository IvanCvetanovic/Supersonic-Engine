#pragma once

#include "core/Commands.hpp"

#include <entt/entity/fwd.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

// THE LOCKSTEP SESSION LAYER (card HS16): a game of commands in turns over S26's exchange of bytes (core/net/LockstepSession.hpp).
//
// What is here so far is the SESSION'S OWN COMMANDS: what the players agree on that is not an order to a unit. They travel in the turns, are logged with the orders and are carried out by
// ApplySessionCommands, which the live peers and a replay of the command log both call, so that both arrive at the same state.
namespace Supersonic {

// ---- the session's commands --------------------------------------------------------------------------------------------------
//
// Types 32 to 47 are the session's (core/Commands.hpp: the orders are 1 to 5 and a game's own start at 64). A game's layer calls ApplySessionCommands before it hands the rest to OrderSystem.
inline constexpr uint8_t kSessionCommandFirst = 32;
inline constexpr uint8_t kSessionCommandLast = 47;

enum class SessionCommand : uint8_t {
    Pause = 32,    // hold the world (any player)
    Resume = 33,   // let it go (any player)
    Speed = 34,    // the dial: point.x in 1/16, 1 to 256 (any player)
    Delay = 35,    // turns between a command and its turn: point.x (player 0; the session itself reads it, core/TurnSession.hpp)
    Seed = 36,     // RandomService's root seed, the 64 bits in the point (player 0)
    Drop = 37,     // a player is out: point.x is the slot, point.y the DropPolicy (the session makes it, never a packet)
};

// What a game does with a dropped player's units. The session says which; doing it is the game's code, which runs the same on every peer.
enum class DropPolicy : uint8_t {
    Remove = 0,   // the units leave
    Ai = 1,       // the game plays them
};

inline bool IsSessionCommand(uint8_t type) { return type >= kSessionCommandFirst && type <= kSessionCommandLast; }

// A command of `kind` from `player`, with `sequence`. MakeSpeedCommand takes the dial as a factor (held to 1/16..16); MakeSeedCommand is player 0's at sequence 0, which sorts first in its
// turn; MakeDropCommand is the session's own, from player 0.
Command MakeSessionCommand(SessionCommand kind, PlayerId player, uint32_t sequence);
Command MakeSpeedCommand(PlayerId player, uint32_t sequence, float scale);
Command MakeDelayCommand(uint32_t sequence, uint32_t turns);
Command MakeSeedCommand(uint64_t seed);
Command MakeDropCommand(uint8_t slot, DropPolicy policy);
// The seed a Seed command carries.
uint64_t SeedOf(const Command& command);

// Carries out every session command in `commands`, in the order given, and takes them out; the rest keep their places. Returns how many it ignored (a command a player may not give, or one that
// says nothing sensible), which are taken out too. Called from inside a tick (a layer's OnFixedUpdate): Pause and Resume are the world's hold, which only a tick may set, so the game's own
// systems must skip what they should not do while TimeControl's worldHeld is set. Delay changes nothing in the registry. A Drop writes the masks IsPlayerDropped and IsPlayerAi read, which are
// GlobalState entries ("lockstep.dropped", "lockstep.ai"), so they are hashed, saved and kept over a scene load.
std::size_t ApplySessionCommands(entt::registry& registry, std::vector<Command>& commands);

bool IsPlayerDropped(const entt::registry& registry, PlayerId player);
bool IsPlayerAi(const entt::registry& registry, PlayerId player);

} // namespace Supersonic

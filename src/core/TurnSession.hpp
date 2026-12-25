#pragma once

#include "core/Commands.hpp"
#include "core/StateBreakdown.hpp"
#include "core/TickInputProvider.hpp"
#include "core/net/LockstepSession.hpp"

#include <entt/entity/fwd.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// THE LOCKSTEP SESSION LAYER (card HS16): a game of commands in turns over S26's exchange of bytes (core/net/LockstepSession.hpp).
//
// A TURN is `ticksPerTurn` run ticks. Each player says in turn T what it wants done in turn T + `delayTurns`: a list of commands (core/Commands.hpp), which may be empty. No player's tick of turn
// T runs before every player's turn T has arrived, and when it has, every player carries out the same commands at the same tick, in (player, sequence) order. So the only thing that crosses the
// network is what the players said; the world is made by each peer alone, identically.
//
// HOW A GAME USES IT.
//   - Build a TurnSession over its Transport (after the handshake, with its slot and the others' addresses), and give the host its input: host.Session().SetInputProvider(session.Provider()). The
//     session must outlive the host.
//   - Every frame: session.Pump(host.Tick()), the host's frame, session.Pump(host.Tick()) again.
//   - What the local player wants: session.Submit(command), from OnUpdate or the frame loop, never from the tick.
//   - In the game layer's OnFixedUpdate, FIRST: auto due = session.Due(registry, Commands::CurrentTick(registry)); then record it (CommandSession::Step) if the match is logged, then
//     ApplySessionCommands(registry, due), then OrderSystem::Update(registry, due, ...) and the game's own systems, which skip themselves while TimeControl's worldHeld is set (a paused match).
// A replay of the command log is the same layer with no TurnSession: it takes its commands from the CommandSession.
//
// THE DEMANDS ON A GAME are lockstep's own: everything in the tick is a function of the world and of the due commands, nothing reads the clock or a device, and no collider sits under a moving
// parent (core/net/LockstepSession.hpp, H1).
//
// THE SESSION'S OWN COMMANDS are what the players agree on that is not an order to a unit. They travel in the turns, are logged with the orders and are carried out by ApplySessionCommands, which
// the live peers and a replay of the command log both call, so that both arrive at the same state.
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

// ---- what one player says for one turn ----------------------------------------------------------------------------------------

// The state a peer had at the first tick of a turn, before its commands (StateHash::Compute).
struct TurnHash {
    uint64_t turn{0};
    uint64_t hash{0};
    bool operator==(const TurnHash&) const = default;
};

struct TurnPacket {
    std::vector<TurnHash> hashes;    // at most kMaxTurnHashes
    std::vector<Command> commands;
};

inline constexpr std::size_t kMaxTurnHashes = 2;
// The bytes of a turn's commands (Commands::Encode): what `ticksPerTurn` ticks of at most Net::kMaxPayloadBytes carry, less room for the flags and the hashes.
std::size_t TurnCommandBytes(uint32_t ticksPerTurn);

// The packet cut into one piece per tick of the turn, each at most Net::kMaxPayloadBytes, the earlier full before the later is used. A packet that says nothing is `ticksPerTurn` empty pieces.
// False (and `chunks` empty) for more than kMaxTurnHashes, commands that do not fit TurnCommandBytes, or no ticks.
bool EncodeTurnPacket(const TurnPacket& packet, uint32_t ticksPerTurn, std::vector<std::vector<uint8_t>>& chunks);
// False (and `out` empty) for pieces that are not exactly what EncodeTurnPacket makes, and for a command that names a player other than `from`.
bool DecodeTurnPacket(PlayerId from, const std::vector<std::vector<uint8_t>>& chunks, TurnPacket& out);

// ---- what is agreed before the start -----------------------------------------------------------------------------------------
//
// The players must hold the same world and play by the same numbers, or the first turn parts them. SessionTerms::Hash is one number of all of it: give it to the handshake
// (Net::HandshakeConfig::worldHash, core/net/Handshake.hpp) and a joiner whose terms differ is turned away before a turn is said. The handshake's answer is then what a TurnSession is built
// from: link.localSlot, link.playerCount, link.startTick and link.peers. The match's random seed is not a term: the host says it in turn 0 (TurnConfig::seed).
struct SessionTerms {
    std::string scene;              // the scene's path as the project names it, not an absolute one
    uint64_t sceneHash{0};          // of the file's content (HashFile)
    std::string engine;             // EngineVersion()
    uint64_t settings{0};           // the game's own settings, hashed however it likes
    uint32_t ticksPerTurn{6};
    uint32_t delayTurns{2};
    uint32_t checkTurns{10};
    DropPolicy dropPolicy{DropPolicy::Remove};

    uint64_t Hash() const;
};

// The script ABI's version as "major.minor": the number that moves whenever what a game sees of the engine does.
std::string EngineVersion();
// The terms of a session built from `config`.
SessionTerms TermsOf(const struct TurnConfig& config, std::string scene, uint64_t sceneHash, uint64_t settings);
// The hash of a file's bytes; none when it cannot be read.
std::optional<uint64_t> HashFile(const std::string& path);

// ---- the session -------------------------------------------------------------------------------------------------------------

struct TurnConfig {
    Net::LockstepConfig link;                 // the exchange's: slot, players, start tick, addresses. Its input delay and silence are the session's own and are set by it
    uint32_t ticksPerTurn{6};                 // 1 to 32; at 60 Hz, 6 is ten turns a second
    uint32_t delayTurns{2};                   // 1 and up, with ticksPerTurn * (delayTurns + 2) at most 128
    // The match's random seed (RandomService's root), the host's: it goes to every player in turn 0 and takes effect at the start tick, before anything is drawn. A joiner's is not read.
    std::optional<uint64_t> seed;
    // Every `checkTurns` turns each peer hashes its state (StateHash::Compute) at the turn's first tick and says it with a later turn; when the hashes of one turn differ, every peer stops at the
    // same turn. 0: no check. The same on every peer (a session's term).
    uint32_t checkTurns{10};
    // A player the run has waited for and not heard from for this long is dropped by the host, with `dropPolicy` (0: only by RequestDrop, and everyone waits); and, while the run waits for a
    // player being dropped, anybody not heard from for that long, as the drop cannot be agreed without them. The time is counted from when the
    // session was made, so make it when every player is ready to run. Read by the host alone.
    uint64_t dropAfterMicros{0};
    DropPolicy dropPolicy{DropPolicy::Remove};
    // Where this peer writes what it had (StateHash::Dump of the turn that differed) when the peers disagree; empty writes nothing. Setting it keeps the breakdown of the last few checked turns.
    std::string desyncDumpPath;
};

// What the peers disagreed about.
struct TurnDesync {
    bool found{false};
    uint64_t turn{0};               // the turn at whose first tick the states differed
    uint64_t tick{0};
    uint64_t foundAtTurn{0};        // the turn that did not start
    std::vector<uint64_t> hashes;   // by slot; 0 for a slot that said none
    std::string dumpPath;           // what was written; empty when nothing was
};

// What the run waits for, when it waits.
struct TurnWaiting {
    bool waiting{false};
    uint64_t turn{0};
    uint32_t missingSlots{0};     // bit s: player s has not said all of `turn`
};

struct TurnCounters {
    uint64_t turnsCommitted{0};
    uint64_t turnsAssembled{0};
    uint64_t commandsSubmitted{0};
    uint64_t commandsRefused{0};      // by Submit: not the player's to give, or too big for a turn
    uint64_t commandsForbidden{0};    // received, and not the sender's to give (a delay or a seed from a joiner, a drop from anybody)
    uint64_t packetsMalformed{0};     // turn packets received that do not decode: read as nothing, on every peer alike
    uint64_t checksCompared{0};       // checked turns whose hashes were all in and alike or not
};

class TurnSession {
public:
    static constexpr uint32_t kMaxTicksPerTurn = 32;
    static constexpr std::size_t kMaxPending = 4096;

    // `transport` and `time` are borrowed and must outlive the session. A configuration out of range leaves it inert and Problem() says why.
    TurnSession(Net::Transport& transport, const Net::NetTimeSource& time, TurnConfig config);
    ~TurnSession();
    TurnSession(const TurnSession&) = delete;
    TurnSession& operator=(const TurnSession&) = delete;

    bool Valid() const { return m_problem.empty(); }
    const std::string& Problem() const { return m_problem; }

    // What feeds the host's ticks (RecordingSession::SetInputProvider). It refuses the first tick of a turn that not every player has said; the session must outlive it.
    std::unique_ptr<TickInputProvider> Provider();

    // Receive, say the turns that are due to be said, send. `runTick` is the host's next tick. Call at the top of a frame and again after its ticks.
    void Pump(uint64_t runTick);

    // The commands the turn that starts at `tick` carries out, in (player, sequence) order; empty for every other tick, and for a turn already taken. Call it first in the game layer's
    // OnFixedUpdate, before anything of the tick has changed the world.
    std::vector<Command> Due(const entt::registry& registry, uint64_t tick);

    // The local player's command: its player and its sequence are set here. False, and counted, for a command the player may not give or that does not fit a turn.
    bool Submit(Command command);
    uint32_t LastSequence() const { return m_sequence; }
    bool Pause() { return Submit(MakeSessionCommand(SessionCommand::Pause, 0, 0)); }
    bool Resume() { return Submit(MakeSessionCommand(SessionCommand::Resume, 0, 0)); }
    bool SetSpeed(float scale) { return Submit(MakeSpeedCommand(0, 0, scale)); }
    // The host's only: the turns between saying and doing, for everyone, from the turn that carries it out.
    bool SetDelay(uint32_t turns) { return Submit(MakeDelayCommand(0, turns)); }
    uint32_t DelayTurns() const { return m_delay; }
    // The host's only: drop `slot` (Net::LockstepSession::RequestDrop). Every peer carries out the Drop command at the same turn and awaits nothing more from it.
    bool RequestDrop(uint8_t slot, DropPolicy policy) { return Valid() && m_link->RequestDrop(slot, static_cast<uint8_t>(policy)); }
    // This player was dropped: its run is over.
    bool Removed() const { return Valid() && m_link->Removed(); }

    uint64_t TurnOf(uint64_t tick) const;
    const TurnWaiting& Waiting() const { return m_waiting; }
    // One line for a player: what the game is waiting for; empty when it is not.
    std::string StatusLine() const;

    const TurnDesync& Desync() const { return m_desync; }
    const std::string& DumpPath() const { return m_config.desyncDumpPath; }
    const Net::LockstepSession& Link() const { return *m_link; }
    const TurnCounters& Counters() const { return m_counters; }

private:
    class Gate;
    struct Turn {
        std::vector<Command> commands;
    };
    static constexpr std::size_t kKeptChecks = 8;

    bool beginTick(entt::registry& registry, uint64_t runTick);
    void compose(uint64_t tick, const std::vector<std::vector<uint8_t>>& payloads);
    void assemble(uint64_t turn);
    void check(uint64_t turn);      // after `turn` is assembled: compares every checked turn whose hashes are all in
    void hashTurn(const entt::registry& registry, uint64_t turn);
    void commit(uint64_t turn);   // says what this player wants done in `turn`
    void flush();
    uint32_t missingFor(uint64_t turn) const;
    uint32_t maxDelay() const;

    TurnConfig m_config;
    std::string m_problem;
    QueuedInputProvider m_queue;
    std::unique_ptr<Net::LockstepSession> m_link;

    uint32_t m_delay{0};
    uint32_t m_sequence{0};
    uint64_t m_nextCommit{0};                          // the next turn to be said
    std::deque<std::vector<uint8_t>> m_outbox;         // said turns, a chunk a tick, not yet taken by the exchange
    std::deque<Command> m_pending;                     // the local player's commands waiting for a turn
    std::vector<std::vector<std::vector<uint8_t>>> m_composing;   // [tick in turn][slot] of the turn being composed
    uint64_t m_assembled{0};                           // every turn below this has been assembled
    std::map<uint64_t, Turn> m_turns;                  // assembled, not yet taken by Due
    std::deque<TurnHash> m_hashesOut;                  // this peer's, waiting for a turn
    std::map<uint64_t, std::map<uint8_t, uint64_t>> m_reports;   // [checked turn][slot], as they arrive
    std::map<uint64_t, StateHash::StateBreakdown> m_breakdowns;  // this peer's own, of checked turns not yet compared (only with a dump path)
    uint64_t m_comparedThrough{0};
    bool m_anyCompared{false};
    TurnDesync m_desync;
    TurnWaiting m_waiting;
    TurnCounters m_counters;
};

} // namespace Supersonic

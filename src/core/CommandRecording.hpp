#pragma once

#include "core/Commands.hpp"

#include <entt/entity/fwd.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// THE COMMAND LOG (card HS10): the commands of a run, stamped with their ticks, and StateHash checkpoints to tell a reproduction from a run that has parted ways.
//
// A strategy game's match is its starting scene and the commands its players gave; the raw per-tick input replay (core/InputRecording.hpp) records devices, which a
// lockstep game has many of and a match does not want to store. This log sits BESIDE that one and changes nothing about it. The game calls CommandSession::Step from its
// layer once a tick, before OrderSystem::Update: recording, it keeps the commands and takes a checkpoint on the interval; replaying, it gives the logged commands back and
// compares. A replay is the same scene, the same build and the same game logic.
//
// The text:
//
//     SUPERSONICCOMMANDS 1
//     step <8 hex: the fixed step's float bits>
//     command <tick> <type> <player> <flags> <sequence> <target> <x> <y> <z> <count> <unit ids>...
//     checkpoint <tick> <16 hex>
//     end <ticks>
//
// Command ticks do not decrease and checkpoint ticks ascend; numbers are decimal; a file without its `end` line is truncated and refused, as is a malformed line.
namespace Supersonic {

struct CommandTick {
    uint64_t tick{0};
    std::vector<Command> commands;   // canonical, never empty

    bool operator==(const CommandTick&) const = default;
};

struct CommandCheckpoint {
    uint64_t tick{0};
    uint64_t hash{0};

    bool operator==(const CommandCheckpoint&) const = default;
};

struct CommandRecording {
    static constexpr uint32_t kVersion = 1;

    float fixedStep{0.0f};
    uint64_t ticks{0};                            // how many ticks the run had
    std::vector<CommandTick> commands;            // ascending ticks
    std::vector<CommandCheckpoint> checkpoints;   // ascending ticks; one at `ticks` is the final state

    std::string Write() const;
    static bool Parse(std::string_view text, CommandRecording& out, std::string& error);
    // Atomically: a failed save leaves the old file.
    bool Save(const std::string& path, std::string& error) const;
    static bool Load(const std::string& path, CommandRecording& out, std::string& error);

    bool operator==(const CommandRecording&) const = default;
};

class CommandSession {
public:
    static constexpr uint32_t kDefaultInterval = 60;

    // Recording: `interval` ticks between checkpoints (0 is taken as 1), the first at the first tick stepped.
    void StartRecording(float fixedStep, uint32_t interval = kDefaultInterval);
    void StartReplay(CommandRecording recording);

    bool Recording() const { return m_mode == Mode::Record; }
    bool Replaying() const { return m_mode == Mode::Replay; }

    // Once a tick, ticks ascending (Commands::CurrentTick), BEFORE the commands are applied: the checkpoint is of the world as the tick finds it.
    // Recording: keeps `commands` (made what the log keeps and its replay gives back: without what it cannot hold, a point past the limit or too many units, in the canonical order, repeats once) and, on the interval, a checkpoint. Replaying: puts the logged commands of the tick into `commands` in place of what was there, and
    // compares a logged checkpoint. False for a tick that does not ascend, and past the recording's end (with `commands` emptied). Off: nothing, true.
    bool Step(const entt::registry& registry, uint64_t tick, std::vector<Command>& commands);

    // After the last tick: the state the run ended in. Recording: the final checkpoint and the tick count. Replaying: compared, if every recorded tick was stepped.
    void Finish(const entt::registry& registry);

    // Replaying: the run parted from the log: a checkpoint differed, a logged tick was skipped, or the step was another. `At` is the first such tick.
    bool Diverged() const { return m_diverged; }
    uint64_t DivergedAt() const { return m_divergedAt; }
    const std::string& Why() const { return m_why; }
    // Replaying: every tick stepped, every checkpoint compared and equal, and Finish called.
    bool Reproduced() const;

    const CommandRecording& Log() const { return m_log; }

private:
    enum class Mode { Off, Record, Replay };
    void part(uint64_t tick, std::string why);

    Mode m_mode{Mode::Off};
    CommandRecording m_log;
    uint32_t m_interval{kDefaultInterval};
    uint64_t m_next{0};               // the lowest tick Step takes next
    std::size_t m_command{0};         // replaying: the next logged tick of commands
    std::size_t m_checkpoint{0};      // replaying: the next logged checkpoint
    bool m_diverged{false};
    uint64_t m_divergedAt{0};
    std::string m_why;
    bool m_finished{false};
};

} // namespace Supersonic

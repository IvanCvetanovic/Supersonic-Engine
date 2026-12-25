#include "core/CommandRecording.hpp"

#include "core/AtomicFile.hpp"
#include "core/SimulationClock.hpp"
#include "core/StateHash.hpp"

#include <entt/entity/registry.hpp>

#include <algorithm>
#include <bit>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <utility>

namespace Supersonic {
namespace {

constexpr std::string_view kMagic = "SUPERSONICCOMMANDS";

std::string hex(uint64_t value, int digits) {
    char buffer[17];
    std::snprintf(buffer, sizeof(buffer), "%0*llx", digits, static_cast<unsigned long long>(value));
    return buffer;
}

bool parseHex(std::string_view token, std::size_t digits, uint64_t& out) {
    if (token.size() != digits) return false;
    const auto [end, ec] = std::from_chars(token.data(), token.data() + token.size(), out, 16);
    return ec == std::errc{} && end == token.data() + token.size();
}

template <typename Integer>
bool parseInteger(std::string_view token, Integer& out) {
    if (token.empty()) return false;
    const auto [end, ec] = std::from_chars(token.data(), token.data() + token.size(), out);
    return ec == std::errc{} && end == token.data() + token.size();
}

template <typename Integer>
bool parseUpTo(std::string_view token, uint64_t most, Integer& out) {
    uint64_t value = 0;
    if (!parseInteger(token, value) || value > most) return false;
    out = static_cast<Integer>(value);
    return true;
}

std::vector<std::string_view> split(std::string_view line) {
    std::vector<std::string_view> tokens;
    std::size_t start = 0;
    while (start <= line.size()) {
        const std::size_t space = line.find(' ', start);
        if (space == std::string_view::npos) {
            tokens.push_back(line.substr(start));
            break;
        }
        tokens.push_back(line.substr(start, space - start));
        start = space + 1;
    }
    return tokens;
}

// The fields after "command <tick>": type player flags sequence target x y z count ids...
bool parseCommand(const std::vector<std::string_view>& t, Command& out, const char*& why) {
    why = "a command line has too few fields";
    if (t.size() < 11) return false;
    why = "a command field is not a number, or is out of range";
    std::size_t count = 0;
    if (!parseUpTo(t[2], UINT8_MAX, out.type) || !parseUpTo(t[3], UINT8_MAX, out.player) || !parseUpTo(t[4], UINT8_MAX, out.flags) ||
        !parseUpTo(t[5], UINT32_MAX, out.sequence) || !parseUpTo(t[6], EntityIds::kMax, out.target) || !parseUpTo(t[10], Commands::kMaxUnits, count)) {
        return false;
    }
    for (int axis = 0; axis < 3; ++axis) {
        int32_t value = 0;
        if (!parseInteger(t[7 + static_cast<std::size_t>(axis)], value) || value > kCommandPointLimit || value < -kCommandPointLimit) return false;
        out.point[axis] = value;
    }
    why = "a command does not have the units it counts";
    if (t.size() != 11 + count) return false;
    why = "a command's units are not ids in ascending order";
    for (std::size_t i = 0; i < count; ++i) {
        EntityIds::Id id = 0;
        if (!parseUpTo(t[11 + i], EntityIds::kMax, id) || id == EntityIds::kNone || (!out.units.empty() && id <= out.units.back())) return false;
        out.units.push_back(id);
    }
    return true;
}

// What Parse reads back. A command that fails this is not one the log can hold.
bool representable(const Command& command) {
    const auto inside = [](int32_t v) { return v >= -kCommandPointLimit && v <= kCommandPointLimit; };
    return inside(command.point.x) && inside(command.point.y) && inside(command.point.z) && command.units.size() <= Commands::kMaxUnits &&
           command.target <= EntityIds::kMax && (command.units.empty() || command.units.back() <= EntityIds::kMax);
}

} // namespace

std::string CommandRecording::Write() const {
    std::ostringstream out;
    out << kMagic << ' ' << kVersion << '\n';
    out << "step " << hex(std::bit_cast<uint32_t>(fixedStep), 8) << '\n';
    std::size_t c = 0;
    std::size_t k = 0;
    while (c < commands.size() || k < checkpoints.size()) {
        // A checkpoint is of the world as its tick found it, so it goes before that tick's commands.
        if (k < checkpoints.size() && (c >= commands.size() || checkpoints[k].tick <= commands[c].tick)) {
            out << "checkpoint " << checkpoints[k].tick << ' ' << hex(checkpoints[k].hash, 16) << '\n';
            ++k;
            continue;
        }
        for (const Command& command : commands[c].commands) {
            out << "command " << commands[c].tick << ' ' << static_cast<int>(command.type) << ' ' << static_cast<int>(command.player) << ' '
                << static_cast<int>(command.flags) << ' ' << command.sequence << ' ' << command.target << ' ' << command.point.x << ' ' << command.point.y << ' '
                << command.point.z << ' ' << command.units.size();
            for (const EntityIds::Id id : command.units) out << ' ' << id;
            out << '\n';
        }
        ++c;
    }
    out << "end " << ticks << '\n';
    return out.str();
}

bool CommandRecording::Parse(std::string_view text, CommandRecording& out, std::string& error) {
    out = CommandRecording{};
    error.clear();
    CommandRecording log;
    std::size_t line = 0;
    const auto fail = [&](const char* why) {
        error = "line " + std::to_string(line) + ": " + why;
        return false;
    };
    bool ended = false;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t stop = text.find('\n', start);
        if (stop == std::string_view::npos) stop = text.size();
        std::string_view row = text.substr(start, stop - start);
        start = stop + 1;
        if (!row.empty() && row.back() == '\r') row.remove_suffix(1);
        ++line;
        if (ended) return fail("something follows the end");
        const std::vector<std::string_view> t = split(row);
        if (line == 1) {
            if (t.size() != 2 || t[0] != kMagic) return fail("not a command log");
            uint32_t version = 0;
            if (!parseInteger(t[1], version) || version != kVersion) return fail("a version this engine does not read");
            continue;
        }
        if (line == 2) {
            uint64_t bits = 0;
            if (t.size() != 2 || t[0] != "step" || !parseHex(t[1], 8, bits)) return fail("the step line is expected here");
            log.fixedStep = std::bit_cast<float>(static_cast<uint32_t>(bits));
            continue;
        }
        if (t[0] == "command") {
            uint64_t tick = 0;
            Command command;
            const char* why = "";
            if (t.size() < 2 || !parseInteger(t[1], tick)) return fail("a command has no tick");
            if (!parseCommand(t, command, why)) return fail(why);
            if (!log.commands.empty() && tick < log.commands.back().tick) return fail("command ticks go back");
            if (log.commands.empty() || log.commands.back().tick != tick) log.commands.push_back({tick, {}});
            log.commands.back().commands.push_back(std::move(command));
        } else if (t[0] == "checkpoint") {
            CommandCheckpoint checkpoint;
            if (t.size() != 3 || !parseInteger(t[1], checkpoint.tick) || !parseHex(t[2], 16, checkpoint.hash)) return fail("a checkpoint is a tick and 16 hex digits");
            if (!log.checkpoints.empty() && checkpoint.tick <= log.checkpoints.back().tick) return fail("checkpoint ticks do not ascend");
            log.checkpoints.push_back(checkpoint);
        } else if (t[0] == "end") {
            if (t.size() != 2 || !parseInteger(t[1], log.ticks)) return fail("the end line has no tick count");
            if (!log.commands.empty() && log.commands.back().tick >= log.ticks) return fail("a command is past the end");
            if (!log.checkpoints.empty() && log.checkpoints.back().tick > log.ticks) return fail("a checkpoint is past the end");
            ended = true;
        } else {
            return fail("a line this engine does not write");
        }
    }
    if (!ended) {
        ++line;
        return fail("the log is cut short: there is no end line");
    }
    out = std::move(log);
    return true;
}

bool CommandRecording::Save(const std::string& path, std::string& error) const {
    error.clear();
    AtomicFile file(path, /*binary=*/true);
    if (file.IsOpen()) {
        file.Stream() << Write();
        if (file.Commit()) return true;
    }
    error = "cannot write " + path;
    return false;
}

bool CommandRecording::Load(const std::string& path, CommandRecording& out, std::string& error) {
    out = CommandRecording{};
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "cannot read " + path;
        return false;
    }
    std::ostringstream text;
    text << file.rdbuf();
    if (Parse(text.str(), out, error)) return true;
    error = path + ": " + error;
    return false;
}

void CommandSession::StartRecording(float fixedStep, uint32_t interval) {
    *this = CommandSession{};
    m_mode = Mode::Record;
    m_log.fixedStep = fixedStep;
    m_interval = std::max(interval, 1u);
}

void CommandSession::StartReplay(CommandRecording recording) {
    *this = CommandSession{};
    m_mode = Mode::Replay;
    m_log = std::move(recording);
}

void CommandSession::part(uint64_t tick, std::string why) {
    if (m_diverged) return;
    m_diverged = true;
    m_divergedAt = tick;
    m_why = std::move(why);
}

bool CommandSession::Step(const entt::registry& registry, uint64_t tick, std::vector<Command>& commands) {
    if (m_mode == Mode::Off) return true;
    if (m_finished || tick < m_next) return false;

    if (m_mode == Mode::Record) {
        if (m_log.checkpoints.empty() || tick % m_interval == 0) m_log.checkpoints.push_back({tick, StateHash::Compute(registry)});
        // What the log cannot hold is not carried out either, so that the run and its replay see the same commands.
        // Likewise the order and the repeats: the run is given the list its replay will be.
        for (Command& command : commands) Commands::Canonicalise(command);
        std::erase_if(commands, [](const Command& command) { return !representable(command); });
        Commands::SortAndDeduplicate(commands);
        if (!commands.empty()) m_log.commands.push_back({tick, commands});
        m_next = tick + 1;
        m_log.ticks = m_next;
        return true;
    }

    const SimulationClock* clock = registry.ctx().find<SimulationClock>();
    if (clock != nullptr && std::bit_cast<uint32_t>(clock->fixedDelta) != std::bit_cast<uint32_t>(m_log.fixedStep)) {
        part(tick, "the fixed step is " + std::to_string(clock->fixedDelta) + " and the log's is " + std::to_string(m_log.fixedStep));
    }
    if (tick >= m_log.ticks) {
        commands.clear();
        return false;
    }
    while (m_command < m_log.commands.size() && m_log.commands[m_command].tick < tick) {
        part(m_log.commands[m_command].tick, "a tick with logged commands was never stepped");
        ++m_command;
    }
    while (m_checkpoint < m_log.checkpoints.size() && m_log.checkpoints[m_checkpoint].tick < tick) {
        part(m_log.checkpoints[m_checkpoint].tick, "a tick with a logged checkpoint was never stepped");
        ++m_checkpoint;
    }
    if (m_checkpoint < m_log.checkpoints.size() && m_log.checkpoints[m_checkpoint].tick == tick) {
        const uint64_t hash = StateHash::Compute(registry);
        if (hash != m_log.checkpoints[m_checkpoint].hash) {
            part(tick, "the state differs: " + hex(hash, 16) + " and the log has " + hex(m_log.checkpoints[m_checkpoint].hash, 16));
        }
        ++m_checkpoint;
    }
    commands.clear();
    if (m_command < m_log.commands.size() && m_log.commands[m_command].tick == tick) commands = m_log.commands[m_command++].commands;
    m_next = tick + 1;
    return true;
}

void CommandSession::Finish(const entt::registry& registry) {
    if (m_mode == Mode::Off || m_finished) return;
    m_finished = true;
    if (m_mode == Mode::Record) {
        m_log.checkpoints.push_back({m_log.ticks, StateHash::Compute(registry)});
        return;
    }
    // The final state says nothing about a run that stopped short.
    if (m_next != m_log.ticks) return;
    if (m_checkpoint < m_log.checkpoints.size() && m_log.checkpoints[m_checkpoint].tick == m_log.ticks) {
        const uint64_t hash = StateHash::Compute(registry);
        if (hash != m_log.checkpoints[m_checkpoint].hash) {
            part(m_log.ticks, "the final state differs: " + hex(hash, 16) + " and the log has " + hex(m_log.checkpoints[m_checkpoint].hash, 16));
        }
        ++m_checkpoint;
    }
}

bool CommandSession::Reproduced() const {
    return m_mode == Mode::Replay && m_finished && !m_diverged && m_next == m_log.ticks && m_checkpoint == m_log.checkpoints.size();
}

} // namespace Supersonic

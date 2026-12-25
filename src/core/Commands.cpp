#include "core/Commands.hpp"

#include "core/SimulationClock.hpp"
#include "core/net/BitStream.hpp"

#include <entt/entity/registry.hpp>

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>

namespace Supersonic {
namespace {

bool pointIsInside(const glm::ivec3& p) {
    for (const int32_t v : {p.x, p.y, p.z}) {
        if (v > kCommandPointLimit || v < -kCommandPointLimit) return false;
    }
    return true;
}

// The one order of two canonical commands, by every field.
auto key(const Command& c) {
    return std::tie(c.player, c.sequence, c.type, c.flags, c.target, c.point.x, c.point.y, c.point.z, c.units);
}

} // namespace

namespace Commands {

bool Quantise(const glm::vec3& world, glm::ivec3& out) {
    glm::ivec3 q{0};
    for (int axis = 0; axis < 3; ++axis) {
        const float v = world[axis];
        if (!std::isfinite(v)) return false;
        const double units = std::floor(static_cast<double>(v) * kCommandUnitsPerMetre + 0.5);
        if (units > kCommandPointLimit || units < -kCommandPointLimit) return false;
        q[axis] = static_cast<int32_t>(units);
    }
    out = q;
    return true;
}

glm::vec3 Position(const glm::ivec3& point) {
    constexpr float kStep = 1.0f / static_cast<float>(kCommandUnitsPerMetre);
    return {static_cast<float>(point.x) * kStep, static_cast<float>(point.y) * kStep, static_cast<float>(point.z) * kStep};
}

void Canonicalise(Command& command) {
    std::vector<EntityIds::Id>& units = command.units;
    std::erase(units, EntityIds::kNone);
    std::sort(units.begin(), units.end());
    units.erase(std::unique(units.begin(), units.end()), units.end());
}

bool Before(const Command& a, const Command& b) {
    return key(a) < key(b);
}

std::size_t SortAndDeduplicate(std::vector<Command>& commands) {
    for (Command& command : commands) Canonicalise(command);
    // Before is a strict total order over canonical commands (two that are equal under it are equal in every field), so what std::sort does with them cannot differ.
    std::sort(commands.begin(), commands.end(), Before);
    const auto last = std::unique(commands.begin(), commands.end());
    const std::size_t dropped = static_cast<std::size_t>(commands.end() - last);
    commands.erase(last, commands.end());
    return dropped;
}

bool Encode(std::span<const Command> commands, std::vector<uint8_t>& out, std::size_t maxBytes) {
    out.clear();
    if (commands.size() > kMaxPerPayload) return false;
    Net::BitWriter writer(maxBytes);
    writer.WriteVarUint(commands.size());
    for (const Command& source : commands) {
        Command command = source;
        Canonicalise(command);
        if (command.units.size() > kMaxUnits || command.target > EntityIds::kMax || !pointIsInside(command.point)) return false;
        if (!command.units.empty() && command.units.back() > EntityIds::kMax) return false;
        writer.WriteBits(command.type, 8);
        writer.WriteBits(command.player, 8);
        writer.WriteBits(command.flags, 8);
        writer.WriteVarUint(command.sequence);
        writer.WriteVarUint(command.target);
        writer.WriteVarInt(command.point.x);
        writer.WriteVarInt(command.point.y);
        writer.WriteVarInt(command.point.z);
        writer.WriteVarUint(command.units.size());
        EntityIds::Id previous = EntityIds::kNone;
        for (std::size_t i = 0; i < command.units.size(); ++i) {
            const EntityIds::Id id = command.units[i];
            // The first as it is, the rest as the gap after the one before (they ascend, so the gap is at least 1 and is written less it).
            writer.WriteVarUint(i == 0 ? id : id - previous - 1);
            previous = id;
        }
    }
    if (writer.Failed()) return false;
    out = writer.Bytes();
    return true;
}

bool Decode(const uint8_t* data, std::size_t size, std::vector<Command>& out) {
    out.clear();
    Net::BitReader reader(data, size);
    const uint64_t count = reader.ReadVarUint();
    if (reader.Failed() || count > kMaxPerPayload) return false;
    std::vector<Command> list;
    for (uint64_t i = 0; i < count; ++i) {
        Command command;
        command.type = static_cast<uint8_t>(reader.ReadBits(8));
        command.player = static_cast<PlayerId>(reader.ReadBits(8));
        command.flags = static_cast<uint8_t>(reader.ReadBits(8));
        const uint64_t sequence = reader.ReadVarUint();
        command.target = reader.ReadVarUint();
        const int64_t x = reader.ReadVarInt();
        const int64_t y = reader.ReadVarInt();
        const int64_t z = reader.ReadVarInt();
        const uint64_t units = reader.ReadVarUint();
        if (reader.Failed() || sequence > UINT32_MAX || command.target > EntityIds::kMax || units > kMaxUnits) return false;
        for (const int64_t v : {x, y, z}) {
            if (v > kCommandPointLimit || v < -kCommandPointLimit) return false;
        }
        command.sequence = static_cast<uint32_t>(sequence);
        command.point = {static_cast<int32_t>(x), static_cast<int32_t>(y), static_cast<int32_t>(z)};
        command.units.reserve(static_cast<std::size_t>(units));
        EntityIds::Id previous = EntityIds::kNone;
        for (uint64_t unit = 0; unit < units; ++unit) {
            const uint64_t value = reader.ReadVarUint();
            if (reader.Failed()) return false;
            // The first is an id from 1; the rest are the gap after the one before, less the 1 it cannot be under.
            if (unit == 0) {
                if (value == EntityIds::kNone || value > EntityIds::kMax) return false;
                previous = value;
            } else {
                if (previous >= EntityIds::kMax || value > EntityIds::kMax - previous - 1) return false;
                previous += value + 1;
            }
            command.units.push_back(previous);
        }
        list.push_back(std::move(command));
    }
    if (!reader.FinishedCleanly()) return false;
    out = std::move(list);
    return true;
}

bool DecodeFrom(PlayerId player, const uint8_t* data, std::size_t size, std::vector<Command>& out) {
    if (!Decode(data, size, out)) return false;
    for (const Command& command : out) {
        if (command.player != player) {
            out.clear();
            return false;
        }
    }
    return true;
}

uint64_t CurrentTick(const entt::registry& registry) {
    const SimulationClock* clock = registry.ctx().find<SimulationClock>();
    return clock && clock->runTick > 0 ? clock->runTick - 1 : 0;
}

} // namespace Commands

bool CommandBuffer::Submit(uint64_t tick, Command command) {
    if (tick < m_next || m_count >= kMaxPending) {
        ++m_refused;
        return false;
    }
    Commands::Canonicalise(command);
    m_pending[tick].push_back(std::move(command));
    ++m_count;
    return true;
}

std::vector<Command> CommandBuffer::Take(uint64_t tick) {
    std::vector<Command> taken;
    while (!m_pending.empty() && m_pending.begin()->first < tick) {
        const std::size_t lost = m_pending.begin()->second.size();
        m_refused += lost;
        m_count -= lost;
        m_pending.erase(m_pending.begin());
    }
    if (!m_pending.empty() && m_pending.begin()->first == tick) {
        taken = std::move(m_pending.begin()->second);
        m_count -= taken.size();
        m_pending.erase(m_pending.begin());
    }
    m_next = std::max(m_next, tick + 1);
    Commands::SortAndDeduplicate(taken);
    return taken;
}

void CommandBuffer::Clear() {
    m_pending.clear();
    m_count = 0;
}

} // namespace Supersonic

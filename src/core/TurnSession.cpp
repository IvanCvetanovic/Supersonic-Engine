#include "core/TurnSession.hpp"
#include "core/AssetIO.hpp"

#include "core/GlobalState.hpp"
#include "core/RandomService.hpp"
#include "core/ScriptPluginApi.h"
#include "core/StateHash.hpp"
#include "core/TimeControl.hpp"
#include "core/net/BitStream.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <span>

namespace Supersonic {

namespace {

constexpr int32_t kSpeedUnitsPerOne = 16;    // Speed's point.x is the dial in 1/16
constexpr uint8_t kMaxSlot = 15;              // the session's own limit is 16 players
constexpr uint32_t kSeedBits = 30;            // a point's axis holds 30 bits of a seed (below kCommandPointLimit)
constexpr uint64_t kSeedMask = (uint64_t{1} << kSeedBits) - 1;
const char* const kDroppedKey = "lockstep.dropped";
const char* const kAiKey = "lockstep.ai";

uint32_t maskOf(const entt::registry& registry, const char* name) {
    const GlobalState* state = GlobalState::Find(registry);
    return state != nullptr ? static_cast<uint32_t>(state->GetFloat(name)) : 0u;
}

constexpr uint32_t kRingBudget = 128;         // ticksPerTurn * (delayTurns + 2): what every player may be ahead of the slowest, inside the exchange's ring of 256
constexpr std::size_t kTurnHeaderBytes = 64;  // the flags, two hashes and the lengths, out of a turn's bytes
constexpr uint8_t kHasHashes = 1;
constexpr uint8_t kHasCommands = 2;

void setBit(entt::registry& registry, const char* name, uint8_t slot) {
    GlobalState& state = GlobalState::Of(registry);
    // Sixteen bits are exact in a float.
    state.SetFloat(name, static_cast<float>(maskOf(registry, name) | (uint32_t{1} << slot)));
}

} // namespace

Command MakeSessionCommand(SessionCommand kind, PlayerId player, uint32_t sequence) {
    Command command;
    command.type = static_cast<uint8_t>(kind);
    command.player = player;
    command.sequence = sequence;
    return command;
}

Command MakeSpeedCommand(PlayerId player, uint32_t sequence, float scale) {
    Command command = MakeSessionCommand(SessionCommand::Speed, player, sequence);
    const float held = std::isnan(scale) ? 1.0f : std::clamp(scale, 1.0f / kSpeedUnitsPerOne, TimeControl::kMaxScale);
    command.point.x = static_cast<int32_t>(std::lround(held * kSpeedUnitsPerOne));
    return command;
}

Command MakeDelayCommand(uint32_t sequence, uint32_t turns) {
    Command command = MakeSessionCommand(SessionCommand::Delay, 0, sequence);
    command.point.x = static_cast<int32_t>(std::min<uint32_t>(turns, static_cast<uint32_t>(kCommandPointLimit)));
    return command;
}

Command MakeSeedCommand(uint64_t seed) {
    Command command = MakeSessionCommand(SessionCommand::Seed, 0, 0);
    command.point = {static_cast<int32_t>(seed & kSeedMask), static_cast<int32_t>((seed >> kSeedBits) & kSeedMask), static_cast<int32_t>(seed >> (2 * kSeedBits))};
    return command;
}

uint64_t SeedOf(const Command& command) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(command.point.x)) & kSeedMask) | ((static_cast<uint64_t>(static_cast<uint32_t>(command.point.y)) & kSeedMask) << kSeedBits) |
           (static_cast<uint64_t>(static_cast<uint32_t>(command.point.z)) << (2 * kSeedBits));
}

Command MakeDropCommand(uint8_t slot, DropPolicy policy) {
    Command command = MakeSessionCommand(SessionCommand::Drop, 0, 0);
    command.point.x = slot;
    command.point.y = static_cast<int32_t>(policy);
    return command;
}

std::size_t ApplySessionCommands(entt::registry& registry, std::vector<Command>& commands) {
    std::size_t ignored = 0;
    std::vector<Command> rest;
    rest.reserve(commands.size());
    for (Command& command : commands) {
        if (!IsSessionCommand(command.type)) {
            rest.push_back(std::move(command));
            continue;
        }
        switch (static_cast<SessionCommand>(command.type)) {
        case SessionCommand::Pause: TimeControl::Get(registry).SetWorldHeld(true); break;
        case SessionCommand::Resume: TimeControl::Get(registry).SetWorldHeld(false); break;
        case SessionCommand::Speed: {
            const int32_t units = std::clamp<int32_t>(command.point.x, 1, static_cast<int32_t>(TimeControl::kMaxScale) * kSpeedUnitsPerOne);
            TimeControl::Get(registry).SetScale(static_cast<float>(units) / kSpeedUnitsPerOne);
            break;
        }
        case SessionCommand::Delay:
            if (command.player != 0) ++ignored;
            break;
        case SessionCommand::Seed:
            if (command.player != 0) ++ignored;
            else RandomService::Get(registry).Reseed(SeedOf(command));
            break;
        case SessionCommand::Drop: {
            const int32_t slot = command.point.x;
            if (command.player != 0 || slot < 1 || slot > kMaxSlot || command.point.y < 0 || command.point.y > static_cast<int32_t>(DropPolicy::Ai)) {
                ++ignored;
                break;
            }
            setBit(registry, kDroppedKey, static_cast<uint8_t>(slot));
            if (command.point.y == static_cast<int32_t>(DropPolicy::Ai)) setBit(registry, kAiKey, static_cast<uint8_t>(slot));
            break;
        }
        default: ++ignored; break;
        }
    }
    commands = std::move(rest);
    return ignored;
}

bool IsPlayerDropped(const entt::registry& registry, PlayerId player) {
    return player <= kMaxSlot && (maskOf(registry, kDroppedKey) & (uint32_t{1} << player)) != 0;
}

bool IsPlayerAi(const entt::registry& registry, PlayerId player) {
    return player <= kMaxSlot && (maskOf(registry, kAiKey) & (uint32_t{1} << player)) != 0;
}

// ---- what one player says for one turn ----------------------------------------------------------------------------------------

std::size_t TurnCommandBytes(uint32_t ticksPerTurn) {
    const std::size_t all = static_cast<std::size_t>(ticksPerTurn) * Net::kMaxPayloadBytes;
    return all > kTurnHeaderBytes ? all - kTurnHeaderBytes : 0;
}

bool EncodeTurnPacket(const TurnPacket& packet, uint32_t ticksPerTurn, std::vector<std::vector<uint8_t>>& chunks) {
    chunks.clear();
    if (ticksPerTurn == 0 || packet.hashes.size() > kMaxTurnHashes) return false;
    std::vector<uint8_t> bytes;
    if (!packet.hashes.empty() || !packet.commands.empty()) {
        std::vector<uint8_t> commands;
        if (!packet.commands.empty() && !Commands::Encode(packet.commands, commands, TurnCommandBytes(ticksPerTurn))) return false;
        Net::BitWriter writer(static_cast<std::size_t>(ticksPerTurn) * Net::kMaxPayloadBytes);
        writer.WriteBits((packet.hashes.empty() ? 0u : kHasHashes) | (commands.empty() ? 0u : kHasCommands), 8);
        if (!packet.hashes.empty()) {
            writer.WriteBits(packet.hashes.size(), 8);
            for (const TurnHash& h : packet.hashes) {
                writer.WriteVarUint(h.turn);
                writer.WriteBits(h.hash & 0xFFFFFFFFull, 32);
                writer.WriteBits(h.hash >> 32, 32);
            }
        }
        if (!commands.empty()) {
            writer.WriteVarUint(commands.size());
            writer.AlignToByte();
            writer.WriteBytes(commands.data(), commands.size());
        }
        if (writer.Failed()) return false;
        bytes = writer.Bytes();
    }
    chunks.assign(ticksPerTurn, {});
    for (std::size_t i = 0; i * Net::kMaxPayloadBytes < bytes.size(); ++i) {
        if (i >= ticksPerTurn) {
            chunks.clear();
            return false;
        }
        const std::size_t from = i * Net::kMaxPayloadBytes;
        chunks[i].assign(bytes.begin() + static_cast<std::ptrdiff_t>(from), bytes.begin() + static_cast<std::ptrdiff_t>(std::min(bytes.size(), from + Net::kMaxPayloadBytes)));
    }
    return true;
}

bool DecodeTurnPacket(PlayerId from, const std::vector<std::vector<uint8_t>>& chunks, TurnPacket& out) {
    out = TurnPacket{};
    std::vector<uint8_t> bytes;
    bool ended = false;
    for (const std::vector<uint8_t>& chunk : chunks) {
        if (chunk.size() > Net::kMaxPayloadBytes || (ended && !chunk.empty())) return false;
        if (chunk.size() < Net::kMaxPayloadBytes) ended = true;
        bytes.insert(bytes.end(), chunk.begin(), chunk.end());
    }
    if (bytes.empty()) return true;
    TurnPacket packet;
    Net::BitReader reader(bytes.data(), bytes.size());
    const uint64_t flags = reader.ReadBits(8);
    if (flags == 0 || (flags & ~static_cast<uint64_t>(kHasHashes | kHasCommands)) != 0) return false;
    if ((flags & kHasHashes) != 0) {
        const uint64_t count = reader.ReadBits(8);
        if (count == 0 || count > kMaxTurnHashes) return false;
        for (uint64_t i = 0; i < count; ++i) {
            TurnHash h;
            h.turn = reader.ReadVarUint();
            const uint64_t low = reader.ReadBits(32);
            h.hash = low | (reader.ReadBits(32) << 32);
            packet.hashes.push_back(h);
        }
    }
    if ((flags & kHasCommands) != 0) {
        const uint64_t length = reader.ReadVarUint();
        reader.AlignToByte();
        if (reader.Failed() || length == 0 || length > bytes.size()) return false;
        std::vector<uint8_t> commands(static_cast<std::size_t>(length));
        reader.ReadBytes(commands.data(), commands.size());
        if (reader.Failed() || !Commands::DecodeFrom(from, commands.data(), commands.size(), packet.commands) || packet.commands.empty()) return false;
    }
    if (reader.Failed() || !reader.FinishedCleanly()) return false;
    out = std::move(packet);
    return true;
}

// ---- what is agreed before the start -----------------------------------------------------------------------------------------

namespace {
constexpr uint64_t kTermsSeed = 0x4853313654455231ull;   // "HS16TER1": the layout of what is mixed; change it when the layout changes
constexpr uint64_t kFileSeed = 0x4853313646494C45ull;    // "HS16FILE"
}

std::string EngineVersion() {
    return std::to_string(SUPERSONIC_SCRIPT_API_VERSION) + "." + std::to_string(SUPERSONIC_SCRIPT_API_MINOR);
}

uint64_t SessionTerms::Hash() const {
    StateHash::Mixer mix(kTermsSeed);
    // A text's length goes before it, so that where one field ends is part of the number.
    mix.U64(scene.size());
    mix.Text(scene);
    mix.U64(sceneHash);
    mix.U64(engine.size());
    mix.Text(engine);
    mix.U64(settings);
    mix.U64(ticksPerTurn);
    mix.U64(delayTurns);
    mix.U64(checkTurns);
    mix.U64(static_cast<uint64_t>(dropPolicy));
    return mix.Value();
}

SessionTerms TermsOf(const TurnConfig& config, std::string scene, uint64_t sceneHash, uint64_t settings) {
    SessionTerms terms;
    terms.scene = std::move(scene);
    terms.sceneHash = sceneHash;
    terms.engine = EngineVersion();
    terms.settings = settings;
    terms.ticksPerTurn = config.ticksPerTurn;
    terms.delayTurns = config.delayTurns;
    terms.checkTurns = config.checkTurns;
    terms.dropPolicy = config.dropPolicy;
    return terms;
}

std::optional<uint64_t> HashFile(const std::string& path) {
    const std::unique_ptr<std::istream> opened = AssetIO::Open(path, std::ios::binary);
    if (!opened) return std::nullopt;
    std::istream& in = *opened;
    StateHash::Mixer mix(kFileSeed);
    std::vector<char> block(65536);
    uint64_t size = 0;
    while (in) {
        in.read(block.data(), static_cast<std::streamsize>(block.size()));
        const std::streamsize got = in.gcount();
        if (got <= 0) break;
        mix.Bytes(block.data(), static_cast<std::size_t>(got));
        size += static_cast<uint64_t>(got);
    }
    if (in.bad()) return std::nullopt;
    mix.U64(size);
    return mix.Value();
}

// ---- the session -------------------------------------------------------------------------------------------------------------

class TurnSession::Gate final : public TickInputProvider {
public:
    explicit Gate(TurnSession& session) : m_session(session) {}
    bool BeginTick(entt::registry& registry, uint64_t runTick) override { return m_session.beginTick(registry, runTick); }
    const char* Kind() const override { return "turns"; }

private:
    TurnSession& m_session;
};

TurnSession::TurnSession(Net::Transport& transport, const Net::NetTimeSource& time, TurnConfig config) : m_config(std::move(config)) {
    const TurnConfig& c = m_config;
    if (c.ticksPerTurn < 1 || c.ticksPerTurn > kMaxTicksPerTurn) {
        m_problem = "ticksPerTurn must be 1 to 32";
    } else if (c.delayTurns < 1 || c.delayTurns > maxDelay()) {
        m_problem = "delayTurns must be at least 1, with ticksPerTurn * (delayTurns + 2) at most 128";
    }
    if (!m_problem.empty()) return;
    m_delay = c.delayTurns;
    Net::LockstepConfig link = c.link;
    link.inputDelayTicks = 0;   // the delay is in turns, and is the session's
    link.silenceMicros = c.dropAfterMicros;
    m_link = std::make_unique<Net::LockstepSession>(transport, time, m_queue, link, [this](uint64_t tick, const std::vector<std::vector<uint8_t>>& payloads) {
        compose(tick, payloads);
        return Input::TickInput{};
    });
    if (!m_link->Valid()) m_problem = m_link->Problem();
}

TurnSession::~TurnSession() = default;

std::unique_ptr<TickInputProvider> TurnSession::Provider() {
    return std::make_unique<Gate>(*this);
}

uint32_t TurnSession::maxDelay() const {
    const uint32_t turns = kRingBudget / m_config.ticksPerTurn;
    return turns > 2 ? turns - 2 : 0;
}

uint64_t TurnSession::TurnOf(uint64_t tick) const {
    const uint64_t start = m_config.link.startTick;
    return tick < start ? 0 : (tick - start) / m_config.ticksPerTurn;
}

bool TurnSession::beginTick(entt::registry& registry, uint64_t runTick) {
    if (!Valid()) return false;
    const uint64_t start = m_config.link.startTick;
    // Before the agreed start nothing is awaited and nothing is said.
    if (runTick < start) {
        FeedTick(registry, Input::TickInput{});
        return true;
    }
    const uint64_t turn = TurnOf(runTick);
    const bool first = (runTick - start) % m_config.ticksPerTurn == 0;
    if (m_link->Removed() || (m_desync.found && turn >= m_desync.foundAtTurn)) {
        m_waiting = TurnWaiting{};
        return false;
    }
    if (first && m_turns.count(turn) == 0) {
        m_waiting = TurnWaiting{true, turn, missingFor(turn)};
        return false;
    }
    if (!m_queue.BeginTick(registry, runTick)) return false;
    m_waiting = TurnWaiting{};
    return true;
}

uint32_t TurnSession::missingFor(uint64_t turn) const {
    const uint64_t end = m_config.link.startTick + (turn + 1) * m_config.ticksPerTurn;
    uint32_t missing = 0;
    for (uint8_t slot = 0; slot < m_config.link.playerCount; ++slot) {
        const uint64_t said = slot == m_config.link.localSlot ? m_link->NextLocalTick() : m_link->NextNeeded(slot);
        // Nothing is awaited from a dropped player past its cut.
        const std::optional<uint64_t> cut = m_link->DroppedFrom(slot);
        if (said < (cut ? std::min(end, *cut) : end)) missing |= uint32_t{1} << slot;
    }
    return missing;
}

std::string TurnSession::StatusLine() const {
    if (Removed()) return "this player was removed from the match";
    if (m_desync.found) {
        return "turn " + std::to_string(m_desync.foundAtTurn) + ": the players' states differ at turn " + std::to_string(m_desync.turn) + " (tick " + std::to_string(m_desync.tick) +
               "), the match is stopped";
    }
    if (!m_waiting.waiting) return {};
    std::string who;
    for (uint8_t slot = 0; slot < m_config.link.playerCount; ++slot) {
        if ((m_waiting.missingSlots & (uint32_t{1} << slot)) == 0 || slot == m_config.link.localSlot) continue;
        who += (who.empty() ? " player " : ", ") + std::to_string(slot);
    }
    return "turn " + std::to_string(m_waiting.turn) + (who.empty() ? ": waiting" : ": waiting for" + who);
}

void TurnSession::compose(uint64_t tick, const std::vector<std::vector<uint8_t>>& payloads) {
    const uint64_t offset = tick - m_config.link.startTick;
    const uint64_t turn = offset / m_config.ticksPerTurn;
    const std::size_t index = static_cast<std::size_t>(offset % m_config.ticksPerTurn);
    // Ticks are composed in order. The exchange composes one again when the provider would not take it, so a turn is assembled once.
    if (turn < m_assembled) return;
    m_composing.resize(m_config.ticksPerTurn);
    m_composing[index] = payloads;
    // The last tick of the turn: every player has said all of it.
    if (index + 1 == m_config.ticksPerTurn) {
        assemble(turn);
        m_assembled = turn + 1;
    }
}

void TurnSession::assemble(uint64_t turn) {
    Turn assembled;
    for (uint8_t slot = 0; slot < m_config.link.playerCount; ++slot) {
        // A dropped player says nothing from the turn its cut is in; that turn carries the Drop, which every peer makes for itself.
        const std::optional<uint64_t> cut = m_link->DroppedFrom(slot);
        if (cut && TurnOf(*cut) <= turn) {
            if (TurnOf(*cut) == turn) assembled.commands.push_back(MakeDropCommand(slot, static_cast<DropPolicy>(m_link->DroppedPolicy(slot))));
            continue;
        }
        std::vector<std::vector<uint8_t>> chunks;
        for (const auto& payloads : m_composing) chunks.push_back(payloads.empty() ? std::vector<uint8_t>{} : payloads[slot]);
        TurnPacket packet;
        if (!DecodeTurnPacket(slot, chunks, packet)) {
            ++m_counters.packetsMalformed;
            continue;
        }
        for (Command& command : packet.commands) {
            const SessionCommand kind = static_cast<SessionCommand>(command.type);
            const bool hostOnly = kind == SessionCommand::Delay || (kind == SessionCommand::Seed && turn == 0);
            const bool never = kind == SessionCommand::Drop || (kind == SessionCommand::Seed && turn != 0);
            if (never || (hostOnly && slot != 0)) {
                ++m_counters.commandsForbidden;
                continue;
            }
            assembled.commands.push_back(std::move(command));
        }
        for (const TurnHash& h : packet.hashes) {
            // Of a turn that is checked, not already compared, and not one that has not begun.
            if (m_config.checkTurns == 0 || h.turn % m_config.checkTurns != 0 || h.turn >= turn || (m_anyCompared && h.turn <= m_comparedThrough)) continue;
            m_reports[h.turn].emplace(slot, h.hash);
        }
    }
    Commands::SortAndDeduplicate(assembled.commands);
    m_turns[turn] = std::move(assembled);
    ++m_counters.turnsAssembled;
    check(turn);
}

void TurnSession::check(uint64_t turn) {
    // Every peer assembles the same turns from the same packets, so every peer compares the same hashes at the same turn and stops at the same place.
    for (auto it = m_reports.begin(); it != m_reports.end() && !m_desync.found;) {
        const uint64_t checked = it->first;
        const std::map<uint8_t, uint64_t>& said = it->second;
        bool complete = true;
        std::vector<uint64_t> hashes(m_config.link.playerCount, 0);
        const uint64_t* one = nullptr;
        bool alike = true;
        for (uint8_t slot = 0; slot < m_config.link.playerCount; ++slot) {
            const auto found = said.find(slot);
            if (found == said.end()) {
                // A player that has been dropped by this turn will say no more.
                const std::optional<uint64_t> cut = m_link->DroppedFrom(slot);
                if (!cut || TurnOf(*cut) > turn) complete = false;
                continue;
            }
            hashes[slot] = found->second;
            if (one == nullptr) one = &found->second;
            else if (*one != found->second) alike = false;
        }
        if (!complete) {
            ++it;
            continue;
        }
        ++m_counters.checksCompared;
        m_comparedThrough = std::max(m_comparedThrough, checked);
        m_anyCompared = true;
        if (!alike) {
            m_desync.found = true;
            m_desync.turn = checked;
            m_desync.tick = m_config.link.startTick + checked * m_config.ticksPerTurn;
            m_desync.foundAtTurn = turn;
            m_desync.hashes = std::move(hashes);
            const auto mine = m_breakdowns.find(checked);
            if (mine != m_breakdowns.end()) {
                std::ofstream out(m_config.desyncDumpPath, std::ios::binary | std::ios::trunc);
                out << "lockstep desync: player " << static_cast<int>(m_config.link.localSlot) << ", turn " << checked << "\n" << StateHash::Dump(mine->second);
                out.close();
                if (out) m_desync.dumpPath = m_config.desyncDumpPath;
            }
        }
        m_breakdowns.erase(m_breakdowns.begin(), m_breakdowns.upper_bound(checked));
        it = m_reports.erase(it);
    }
    while (m_reports.size() > kKeptChecks) m_reports.erase(m_reports.begin());
}

void TurnSession::hashTurn(const entt::registry& registry, uint64_t turn) {
    if (m_config.checkTurns == 0 || turn % m_config.checkTurns != 0 || m_desync.found) return;
    TurnHash h;
    h.turn = turn;
    if (m_config.desyncDumpPath.empty()) {
        h.hash = StateHash::Compute(registry);
    } else {
        StateHash::StateBreakdown breakdown = StateHash::Breakdown(registry);
        breakdown.tick = m_config.link.startTick + turn * m_config.ticksPerTurn;
        h.hash = breakdown.total;
        m_breakdowns[turn] = std::move(breakdown);
        // As many as can wait for the others' word: a hash is heard `delay` turns and more after it is taken.
        while (m_breakdowns.size() > m_delay / m_config.checkTurns + kKeptChecks) m_breakdowns.erase(m_breakdowns.begin());
    }
    m_hashesOut.push_back(h);
}

std::vector<Command> TurnSession::Due(const entt::registry& registry, uint64_t tick) {
    const uint64_t start = m_config.link.startTick;
    if (!Valid() || tick < start || (tick - start) % m_config.ticksPerTurn != 0) return {};
    const uint64_t turn = TurnOf(tick);
    const auto found = m_turns.find(turn);
    if (found == m_turns.end()) return {};
    // Before anything of this turn has changed the world.
    hashTurn(registry, turn);
    std::vector<Command> commands = std::move(found->second.commands);
    m_turns.erase(m_turns.begin(), std::next(found));
    for (const Command& command : commands) {
        // The turns between saying and doing are each peer's own schedule; the host says, everyone follows.
        if (command.type == static_cast<uint8_t>(SessionCommand::Delay) && command.player == 0)
            m_delay = static_cast<uint32_t>(std::clamp<int64_t>(command.point.x, 1, maxDelay()));
    }
    return commands;
}

bool TurnSession::Submit(Command command) {
    if (!Valid()) return false;
    const bool session = IsSessionCommand(command.type);
    const SessionCommand kind = static_cast<SessionCommand>(command.type);
    const bool allowed = !session || kind == SessionCommand::Pause || kind == SessionCommand::Resume || kind == SessionCommand::Speed || (kind == SessionCommand::Delay && m_config.link.localSlot == 0);
    command.player = m_config.link.localSlot;
    command.sequence = m_sequence + 1;
    Commands::Canonicalise(command);
    std::vector<uint8_t> alone;
    if (!allowed || m_pending.size() >= kMaxPending || !Commands::Encode(std::span<const Command>(&command, 1), alone, TurnCommandBytes(m_config.ticksPerTurn))) {
        ++m_counters.commandsRefused;
        return false;
    }
    ++m_sequence;
    ++m_counters.commandsSubmitted;
    m_pending.push_back(std::move(command));
    return true;
}

void TurnSession::commit(uint64_t turn) {
    TurnPacket packet;
    while (!m_hashesOut.empty() && packet.hashes.size() < kMaxTurnHashes) {
        packet.hashes.push_back(m_hashesOut.front());
        m_hashesOut.pop_front();
    }
    if (turn == 0 && m_config.link.localSlot == 0 && m_config.seed) packet.commands.push_back(MakeSeedCommand(*m_config.seed));
    // As many waiting commands as fit, in the order they were given; the rest wait for the next turn.
    while (!m_pending.empty() && packet.commands.size() < Commands::kMaxPerPayload) {
        packet.commands.push_back(m_pending.front());
        std::vector<uint8_t> bytes;
        if (!Commands::Encode(packet.commands, bytes, TurnCommandBytes(m_config.ticksPerTurn))) {
            packet.commands.pop_back();
            break;
        }
        m_pending.pop_front();
    }
    std::vector<std::vector<uint8_t>> chunks;
    if (!EncodeTurnPacket(packet, m_config.ticksPerTurn, chunks)) chunks.assign(m_config.ticksPerTurn, {});
    for (std::vector<uint8_t>& chunk : chunks) m_outbox.push_back(std::move(chunk));
    ++m_counters.turnsCommitted;
}

void TurnSession::flush() {
    // The exchange takes a chunk for each tick in order; a refusal is flow control, and the next Pump tries again.
    while (!m_outbox.empty() && m_link->PushLocal(m_outbox.front())) m_outbox.pop_front();
}

void TurnSession::Pump(uint64_t runTick) {
    if (!Valid()) return;
    const uint64_t horizon = TurnOf(runTick) + m_delay;
    while (m_nextCommit <= horizon && m_outbox.size() <= static_cast<std::size_t>(m_config.ticksPerTurn) * 2) commit(m_nextCommit++);
    flush();
    m_link->Pump(runTick);
    flush();
    m_link->Flush();
    if (!m_waiting.waiting) return;
    m_waiting.missingSlots = missingFor(m_waiting.turn);
    // The host gives up on a player the run waits for that has been quiet too long.
    if (m_config.dropAfterMicros == 0 || m_config.link.localSlot != 0) return;
    const uint32_t silent = m_link->Report().silentSlots;
    uint32_t gone = m_waiting.missingSlots & silent;
    // A drop is agreed by every other player, and what some lack of the dropped one comes from the others: while the run waits for a player being
    // dropped, anybody silent holds it, missing or not.
    for (uint8_t slot = 1; slot < m_config.link.playerCount; ++slot)
        if (m_link->Dropping(slot) && (m_waiting.missingSlots & (uint32_t{1} << slot)) != 0) gone = silent;
    for (uint8_t slot = 1; slot < m_config.link.playerCount; ++slot)
        if ((gone & (uint32_t{1} << slot)) != 0) RequestDrop(slot, m_config.dropPolicy);
}

} // namespace Supersonic

#include "core/TurnSession.hpp"

#include "core/GlobalState.hpp"
#include "core/RandomService.hpp"
#include "core/TimeControl.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <cmath>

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

} // namespace Supersonic

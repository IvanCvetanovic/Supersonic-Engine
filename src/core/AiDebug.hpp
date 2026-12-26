#pragma once

#include "core/AiWorld.hpp"

#include <entt/entity/registry.hpp>

#include <cstdint>
#include <string>
#include <string_view>

// AI DEBUGGING (card HS9): what an agent is thinking, as text and in the world. Everything here reads and nothing writes: a const world and a const
// registry, no random number, no pool made, nothing in a hash or a checkpoint. The history itself is core/AiTrace.hpp (AiWorld::Trace).
namespace Supersonic::AiDebug {

// One agent as it stands: its tree with each node's last answer, or its states with the current one marked, and its blackboard. "" for no such agent.
std::string Describe(const AiWorld& world, uint64_t id);

// The history of every watched agent, ascending by id, oldest think first. Each think carries the AI world's tick and the run tick, so that a line of it
// names a tick of a replay: after `run` ticks the world is the one the think left. `label` heads it (the world's published name).
std::string Dump(const AiWorld& world, std::string_view label = {});
// Every published world (AiWorld::Publish), by name.
std::string Dump(const entt::registry& registry);

// Writes `text` whole or not at all (core/AtomicFile). Says where in the log (category "Ai"), or why not, and answers whether it was written.
bool WriteDump(const std::string& path, const std::string& text);

} // namespace Supersonic::AiDebug

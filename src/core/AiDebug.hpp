#pragma once

#include "core/AiWorld.hpp"
#include "core/CrowdAvoidance.hpp"
#include "core/DebugDraw.hpp"
#include "core/NavSystem.hpp"
#include "core/WorldShapes.hpp"

#include <entt/entity/registry.hpp>

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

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

// The last `last` thinks of one watched agent, as Dump writes them. "" when it has none.
std::string History(const AiWorld& world, uint64_t id, size_t last);

// Writes `text` whole or not at all (core/AtomicFile). Says where in the log (category "Ai"), or why not, and answers whether it was written.
bool WriteDump(const std::string& path, const std::string& text);

// ---- in the world -------------------------------------------------------------------------------------------------------------------------

// The overlay's settings, for a game that wants other than these: put one in the registry's context. Optional.
struct Settings {
    NavBounds::Plane plane{NavBounds::Plane::XZ};   // the plane the units move in
    float lift{0.05f};                              // lines are drawn this far above it (+y for XZ, +z for XY)
    float velocitySeconds{0.5f};                    // a velocity arrow is this many seconds of travel
    std::string rangeKey{"perception.range"};       // a Float key: a cone (or circle) this far, when above 0
    std::string angleKey{"perception.angle"};       // a Float key: the cone's whole angle in degrees; absent, or not in (0, 360), a circle
    const CrowdStore* crowd{nullptr};               // the game's, for the velocity each unit wanted before it avoided the others
    float labelHeight{2.0f};                        // a label floats this far above the agent (+y)
};

// The lines of the agents, into the list draw.throughGeometry says: of every watched agent, or of every agent of every published world when none is
// watched anywhere. Reads only. Returns the lines added. Called by DebugDraw::Emit when draw.ai is on.
uint32_t Emit(const entt::registry& registry, WorldShapes& shapes, const DebugDrawSettings& draw, const DebugDrawPalette& palette = {});

struct Label {
    uint64_t id{0};
    glm::vec3 position{0.0f};
    std::string text;   // "name | brain: what it is doing [Status]"
};

// Labels for the watched agents, by world name then id: text for the screen, not entities (an entity is in the state hash).
std::vector<Label> CollectLabels(const entt::registry& registry);

} // namespace Supersonic::AiDebug

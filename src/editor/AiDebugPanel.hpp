#pragma once

#include "core/UICanvas.hpp"

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <string>

struct ImDrawList;

namespace Supersonic {

// The editor's AI Debugger (card HS9): the agents of every published AI world (AiWorld::Publish), a "trace" box for each (AiTrace), the chosen one's
// tree or states and blackboard, its recent thinks and a button that writes every history to a file. It reads the registry only (a const registry), and
// the one thing it changes is what is traced, which is not state.
class AiDebugPanel {
public:
    void Open() { m_open = true; }
    void Close() { m_open = false; }
    bool IsOpen() const { return m_open; }

    // The hierarchy's selection, every frame: an entity selected that is (or becomes) an agent is chosen once; after that the panel's own choice stands.
    void Follow(const entt::registry& registry, entt::entity selected);
    void Select(std::string world, uint64_t agent);
    const std::string& World() const { return m_world; }
    uint64_t Agent() const { return m_agent; }

    // The "trace" box: watches or unwatches an agent of a published world. False when there is no such agent.
    bool Watch(const entt::registry& registry, const std::string& world, uint64_t agent, bool on);

    // The "write" button: every published world's histories to `path`. A sentence for the status bar; `isError` says it failed.
    std::string WriteTrace(const entt::registry& registry, const std::string& path, bool& isError) const;

    // The window; a status sentence when something happened worth saying, else empty.
    std::string OnImGuiRender(const entt::registry& registry, bool& isError);

private:
    bool m_open{false};
    std::string m_world;
    uint64_t m_agent{0};
    entt::entity m_followed{entt::null};   // the hierarchy's selection last seen, and whether it has been taken as the choice
    bool m_taken{false};
    char m_path[256]{"ai_trace.txt"};
};

// The watched agents' labels (AiDebug::CollectLabels) as text over the picture, when the AI debug draw is on (DebugDrawSettings::ai). `viewProj` and
// `screen` are those the game's own UI is drawn with. Returns how many were drawn.
size_t DrawAiLabels(const entt::registry& registry, const glm::mat4& viewProj, const UIRect& screen, ImDrawList& list);

} // namespace Supersonic

#include "editor/AiDebugPanel.hpp"

#include "core/AiDebug.hpp"
#include "core/AiWorld.hpp"
#include "core/Components.hpp"
#include "core/DebugDraw.hpp"
#include "core/EntityIds.hpp"

#include <imgui.h>

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace Supersonic {

namespace {

constexpr size_t kRecentThinks = 8;

AiWorld* worldNamed(const std::vector<std::pair<std::string, AiWorld*>>& worlds, const std::string& name) {
    for (const auto& [at, world] : worlds) {
        if (at == name) return world;
    }
    return nullptr;
}

std::string agentLine(const entt::registry& registry, const AiWorld& world, uint64_t id) {
    std::string line = "#" + std::to_string(id);
    const entt::entity entity = EntityIds::Find(registry, id);
    if (entity != entt::null) {
        if (const auto* tag = registry.try_get<TagComponent>(entity); tag != nullptr && !tag->tag.empty()) line = tag->tag + " " + line;
    }
    AiAgentView view;
    if (world.Inspect(id, view)) line += "  " + std::string(view.brainName);
    return line;
}

} // namespace

void AiDebugPanel::Follow(const entt::registry& registry, entt::entity selected) {
    if (selected != m_followed) {
        m_followed = selected;
        m_taken = false;
    }
    if (m_taken) return;
    if (selected == entt::null || !registry.valid(selected)) return;
    const uint64_t id = EntityIds::Of(registry, selected);
    if (id == 0) return;
    for (const auto& [name, world] : AiWorld::Published(registry)) {
        if (world->Has(id)) {
            Select(name, id);
            m_taken = true;
            return;
        }
    }
}

void AiDebugPanel::Select(std::string world, uint64_t agent) {
    m_world = std::move(world);
    m_agent = agent;
}

bool AiDebugPanel::Watch(const entt::registry& registry, const std::string& world, uint64_t agent, bool on) {
    AiWorld* found = worldNamed(AiWorld::Published(registry), world);
    if (found == nullptr) return false;
    if (!on) return found->Trace().Unwatch(agent);
    return found->Has(agent) && found->Trace().Watch(agent);
}

std::string AiDebugPanel::WriteTrace(const entt::registry& registry, const std::string& path, bool& isError) const {
    isError = !AiDebug::WriteDump(path, AiDebug::Dump(registry));
    return (isError ? "Could not write the AI trace to " : "Wrote the AI trace to ") + path;
}

std::string AiDebugPanel::OnImGuiRender(const entt::registry& registry, bool& isError) {
    isError = false;
    std::string said;
    if (!m_open) return said;
    ImGui::SetNextWindowPos(ImVec2(40.0f, 200.0f), ImGuiCond_FirstUseEver);   // below the viewport's gizmo toolbar
    ImGui::SetNextWindowSize(ImVec2(520.0f, 640.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("AI Debugger", &m_open)) {
        ImGui::End();
        return said;
    }
    const auto worlds = AiWorld::Published(registry);
    if (worlds.empty()) {
        ImGui::TextWrapped("No AI world is published. A game publishes its world with AiWorld::Publish.");
        ImGui::End();
        return said;
    }
    if (worldNamed(worlds, m_world) == nullptr) m_world = worlds.front().first;
    if (ImGui::BeginCombo("World", m_world.c_str())) {
        for (const auto& [name, world] : worlds) {
            if (ImGui::Selectable(name.c_str(), name == m_world)) m_world = name;
        }
        ImGui::EndCombo();
    }
    AiWorld& world = *worldNamed(worlds, m_world);

    // The agents, each with its "trace" box. Clipped: a strategy game has thousands.
    const std::vector<uint64_t> agents = world.Agents();
    ImGui::Text("%zu agent(s)", agents.size());
    if (ImGui::BeginChild("agents", ImVec2(0.0f, 180.0f), ImGuiChildFlags_Borders)) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(agents.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const uint64_t id = agents[static_cast<size_t>(i)];
                ImGui::PushID(reinterpret_cast<const void*>(static_cast<uintptr_t>(id)));
                bool watched = world.Trace().Watching(id);
                if (ImGui::Checkbox("##trace", &watched)) Watch(registry, m_world, id, watched);
                ImGui::SameLine();
                if (ImGui::Selectable(agentLine(registry, world, id).c_str(), id == m_agent)) m_agent = id;
                ImGui::PopID();
            }
        }
    }
    ImGui::EndChild();

    if (const std::string state = AiDebug::Describe(world, m_agent); !state.empty()) {
        ImGui::Separator();
        ImGui::TextUnformatted(state.c_str(), state.c_str() + state.size());
        const std::string history = AiDebug::History(world, m_agent, kRecentThinks);
        if (!history.empty() && ImGui::CollapsingHeader("Recent thinks", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::TextUnformatted(history.c_str(), history.c_str() + history.size());
        }
    }

    ImGui::Separator();
    ImGui::InputText("File", m_path, sizeof(m_path));
    if (ImGui::Button("Write trace")) said = WriteTrace(registry, m_path, isError);
    ImGui::End();
    return said;
}

size_t DrawAiLabels(const entt::registry& registry, const glm::mat4& viewProj, const UIRect& screen, ImDrawList& list) {
    const DebugDrawSettings* settings = registry.ctx().find<const DebugDrawSettings>();
    if (settings == nullptr || !settings->ai) return 0;
    size_t drawn = 0;
    list.PushClipRect(ImVec2(screen.min.x, screen.min.y), ImVec2(screen.max.x, screen.max.y), true);
    for (const AiDebug::Label& label : AiDebug::CollectLabels(registry)) {
        // A label's id is its agent's stable id (core/EntityIds.hpp): "selected only" keeps the selection's, as it keeps its lines.
        if (settings->selectedOnly && !settings->Shows(registry, EntityIds::Find(registry, label.id))) continue;
        glm::vec3 at(0.0f);
        if (!UICanvas::ProjectToScreen(viewProj, label.position, screen, at)) continue;
        const ImVec2 size = ImGui::CalcTextSize(label.text.c_str());
        const ImVec2 corner(at.x - size.x * 0.5f, at.y - size.y);
        list.AddRectFilled(ImVec2(corner.x - 2.0f, corner.y - 1.0f), ImVec2(corner.x + size.x + 2.0f, corner.y + size.y + 1.0f), IM_COL32(0, 0, 0, 150));
        list.AddText(corner, IM_COL32(230, 230, 230, 255), label.text.c_str());
        ++drawn;
    }
    list.PopClipRect();
    return drawn;
}

} // namespace Supersonic

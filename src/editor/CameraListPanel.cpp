#include "editor/CameraListPanel.hpp"

#include "core/CameraViews.hpp"
#include "core/Components.hpp"

namespace Supersonic {

namespace {

const char* clearModeName(CameraClearMode mode) {
    switch (mode) {
        case CameraClearMode::Colour: return "Colour";
        case CameraClearMode::DepthOnly: return "Depth only";
        case CameraClearMode::None: return "None";
    }
    return "";
}

} // namespace

std::vector<CameraListPanel::Row> CameraListPanel::Rows(const entt::registry& registry) {
    std::vector<Row> rows;
    for (const CameraViews::ListedCamera& listed : CameraViews::List(registry)) {
        const CameraComponent& camera = registry.get<CameraComponent>(listed.entity);
        Row row;
        row.entity = listed.entity;
        const TagComponent* tag = registry.try_get<TagComponent>(listed.entity);
        row.name = tag != nullptr && !tag->tag.empty() ? tag->tag : "Entity " + std::to_string(entt::to_integral(listed.entity));
        row.role = CameraViews::RoleName(listed.role);
        row.enabled = camera.enabled;
        row.priority = camera.priority;
        row.clearMode = clearModeName(camera.clearMode);
        row.layers = CameraViews::LayerList(camera.renderLayerMask);
        rows.push_back(std::move(row));
    }
    return rows;
}

entt::entity CameraListPanel::OnImGuiRender(const entt::registry& registry, entt::entity selected) {
    m_rowPositions.clear();
    if (!m_open) return entt::null;

    entt::entity clicked = entt::null;
    ImGui::SetNextWindowSize(ImVec2(520.0f, 240.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Cameras", &m_open)) {
        const std::vector<Row> rows = Rows(registry);
        if (rows.empty()) ImGui::TextDisabled("The scene has no camera.");
        if (!rows.empty() && ImGui::BeginTable("cameras", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
            ImGui::TableSetupColumn("Camera");
            ImGui::TableSetupColumn("Role");
            ImGui::TableSetupColumn("Priority");
            ImGui::TableSetupColumn("Clear");
            ImGui::TableSetupColumn("Layers");
            ImGui::TableHeadersRow();
            for (const Row& row : rows) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(static_cast<int>(entt::to_integral(row.entity)));
                if (ImGui::Selectable(row.name.c_str(), row.entity == selected, ImGuiSelectableFlags_SpanAllColumns)) clicked = row.entity;
                const ImVec2 from = ImGui::GetItemRectMin();
                const ImVec2 to = ImGui::GetItemRectMax();
                m_rowPositions.emplace_back((from.x + to.x) * 0.5f, (from.y + to.y) * 0.5f);
                ImGui::PopID();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row.role.c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%d", row.priority);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row.clearMode.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row.layers.c_str());
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
    return clicked;
}

} // namespace Supersonic

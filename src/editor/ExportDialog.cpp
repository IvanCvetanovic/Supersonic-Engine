#include "editor/ExportDialog.hpp"

#include <imgui.h>

#include <utility>

namespace Supersonic {

namespace {
constexpr const char* kTitle = "Export";
}

void ExportDialog::Open() {
    m_model.Reload();
    m_selected = 0;
    m_open = true;
    m_requestOpen = true;
}

std::string ExportDialog::OnImGuiRender(const std::string& openScene, bool& isError) {
    isError = false;
    if (m_requestOpen) {
        ImGui::OpenPopup(kTitle);
        m_requestOpen = false;
    }
    std::string said;
    if (!m_open || !ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        m_open = false;
        return said;
    }

    bool close = false;
    switch (m_model.State()) {
        case ExportPresetsLoad::Broken:
            ImGui::TextUnformatted("export_presets.json cannot be used, and was not changed:");
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 520.0f);
            ImGui::TextUnformatted(m_model.Error().c_str());
            ImGui::PopTextWrapPos();
            break;
        case ExportPresetsLoad::Missing:
            ImGui::TextUnformatted("This project has no export_presets.json.");
            if (ImGui::Button("Create default preset")) {
                std::string error;
                if (m_model.CreateDefault(openScene, error)) {
                    said = "Wrote export_presets.json.";
                } else {
                    said = error;
                    isError = true;
                }
            }
            break;
        case ExportPresetsLoad::Loaded:
            if (m_model.Presets().empty()) ImGui::TextUnformatted("export_presets.json lists no preset.");
            if (ImGui::BeginTable("##presets", 3, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit)) {
                ImGui::TableSetupColumn("Preset");
                ImGui::TableSetupColumn("Platform");
                ImGui::TableSetupColumn("Output");
                ImGui::TableHeadersRow();
                for (std::size_t i = 0; i < m_model.Presets().size(); ++i) {
                    const ExportPreset& preset = m_model.Presets()[i];
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    if (ImGui::Selectable(preset.name.c_str(), m_selected == i,
                                          ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_DontClosePopups)) {
                        m_selected = i;
                    }
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(preset.platform.empty() ? HostExportPlatform() : preset.platform.c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(preset.output.c_str());
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            break;
    }

    ImGui::Separator();
    if (m_model.State() == ExportPresetsLoad::Loaded && !m_model.Presets().empty()) {
        if (ImGui::Button("Export", ImVec2(120, 0))) {
            const PackageReport report = m_model.Run(m_selected, openScene);
            said = report.message;
            isError = report.status != PackageReport::Status::Packaged;
            close = true;
        }
        ImGui::SameLine();
    }
    if (ImGui::Button("Close", ImVec2(120, 0))) close = true;
    if (close) {
        ImGui::CloseCurrentPopup();
        m_open = false;
    }
    ImGui::EndPopup();
    return said;
}

} // namespace Supersonic

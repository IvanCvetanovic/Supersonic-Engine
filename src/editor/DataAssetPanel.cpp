#include "editor/DataAssetPanel.hpp"

#include "core/AssetDatabase.hpp"
#include "core/AssetWatcher.hpp"
#include "core/EntityIds.hpp"

#include <imgui.h>

#include <algorithm>
#include <cstdint>

namespace Supersonic {

namespace {

constexpr float kLimit = 1.0e9f;
constexpr ImGuiSliderFlags kClamp = ImGuiSliderFlags_AlwaysClamp;

// A text box over a std::string that grows with what is typed.
int resizeText(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* text = static_cast<std::string*>(data->UserData);
        text->resize(static_cast<std::size_t>(data->BufTextLen));
        data->Buf = text->data();
    }
    return 0;
}

bool inputText(const char* label, std::string& text) {
    return ImGui::InputText(label, text.data(), text.capacity() + 1, ImGuiInputTextFlags_CallbackResize, &resizeText, &text);
}

// The widget of one value's kind. True when `value` was changed this frame.
bool drawValue(const char* label, DataValue& value) {
    switch (KindOf(value)) {
        case DataKind::Bool: return ImGui::Checkbox(label, &std::get<bool>(value));
        case DataKind::Int: return ImGui::DragInt(label, &std::get<int>(value));
        case DataKind::Float: return ImGui::DragFloat(label, &std::get<float>(value), 0.05f, -kLimit, kLimit, "%.3f", kClamp);
        case DataKind::String: return inputText(label, std::get<std::string>(value));
        case DataKind::Vec2: return ImGui::DragFloat2(label, &std::get<glm::vec2>(value).x, 0.05f, -kLimit, kLimit, "%.3f", kClamp);
        case DataKind::Vec3: return ImGui::DragFloat3(label, &std::get<glm::vec3>(value).x, 0.05f, -kLimit, kLimit, "%.3f", kClamp);
        case DataKind::Vec4: return ImGui::DragFloat4(label, &std::get<glm::vec4>(value).x, 0.05f, -kLimit, kLimit, "%.3f", kClamp);
        case DataKind::Entity: {
            EntityRef& ref = std::get<EntityRef>(value);
            const bool changed = ImGui::InputScalar(label, ImGuiDataType_U64, &ref.id);
            ref.id = std::min<uint64_t>(ref.id, EntityIds::kMax);
            return changed;
        }
        case DataKind::Asset: {
            AssetLink& link = std::get<AssetLink>(value);
            std::string path = link.path;
            const bool entered = ImGui::InputText(label, path.data(), path.capacity() + 1,
                                                  ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_EnterReturnsTrue, &resizeText, &path);
            bool changed = entered || ImGui::IsItemDeactivatedAfterEdit();
            if (ImGui::BeginDragDropTarget()) {
                for (const char* payloadType : { "SUPERSONIC_DATA", "SUPERSONIC_TEXTURE", "SUPERSONIC_MESH", "SUPERSONIC_AUDIO", "SUPERSONIC_MATERIAL",
                                                 "SUPERSONIC_PREFAB", "SUPERSONIC_SCENE", "SUPERSONIC_CUE", "SUPERSONIC_SURFACES" }) {
                    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(payloadType)) {
                        path.assign(static_cast<const char*>(payload->Data));
                        changed = true;
                        break;
                    }
                }
                ImGui::EndDragDropTarget();
            }
            // The identity follows the path: the old file's GUID would win over a new path.
            if (!changed || path == link.path) return false;
            link = AssetLink{AssetDatabase::Instance().GuidForPath(path), path};
            return true;
        }
    }
    return false;
}

}  // namespace

bool DataAssetPanel::Open(const std::string& path, std::string& error) {
    if (!m_document.Open(path, error)) return false;
    m_open = true;
    if (m_watcher) m_watcher->Watch(m_document.Path());
    return true;
}

std::string DataAssetPanel::OnImGuiRender(bool& isError) {
    isError = false;
    std::string status;
    if (!m_open || !m_document.IsOpen()) return status;
    const auto fail = [&](const std::string& why) {
        status = why;
        isError = true;
    };

    bool open = true;
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(std::max(0.0f, display.x - 520.0f), 190.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(480.0f, std::min(520.0f, std::max(240.0f, display.y - 220.0f))), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Data Asset", &open)) {
        ImGui::TextUnformatted(m_document.Path().c_str());
        ImGui::TextDisabled("type: %s", m_document.Asset().type.c_str());

        ImGui::BeginDisabled(!m_document.CanUndo());
        if (ImGui::SmallButton("Undo")) m_document.Undo();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!m_document.CanRedo());
        if (ImGui::SmallButton("Redo")) m_document.Redo();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!m_document.Dirty() && !m_document.ChangedOnDisk());
        if (ImGui::SmallButton("Save")) {
            std::string error;
            if (m_document.Save(error)) status = "Saved " + m_document.Path();
            else fail(error);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Revert")) {
            std::string error;
            if (!m_document.Revert(error)) fail(error);
        }
        ImGui::EndDisabled();
        if (m_document.Dirty()) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "(unsaved)");
        }
        if (m_document.ChangedOnDisk()) {
            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "The file changed on disk and was not taken: Revert reads it.");
        }
        for (const std::string& warning : m_document.Warnings()) {
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "%s", warning.c_str());
        }
        ImGui::Separator();

        for (std::size_t i = 0; i < m_document.Asset().fields.size(); ++i) {
            const DataAsset::Field& field = m_document.Asset().fields[i];
            ImGui::PushID(static_cast<int>(i));
            DataValue value = field.value;
            if (drawValue(field.name.c_str(), value)) m_document.Set(i, std::move(value));
            // A drag or a typed run is one step; it ends when the widget is let go.
            if (ImGui::IsItemDeactivated()) m_document.EndGesture();
            ImGui::PopID();
        }
    }
    ImGui::End();
    if (!open) m_open = false;
    return status;
}

}  // namespace Supersonic

#include "editor/SurfaceInspector.hpp"

#include <string>
#include <vector>

#include "imgui.h"

#include "core/SurfaceTable.hpp"

namespace Supersonic {
namespace SurfaceInspector {

namespace {

int growText(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* text = static_cast<std::string*>(data->UserData);
        text->resize(static_cast<size_t>(data->BufTextLen));
        data->Buf = text->data();
    }
    return 0;
}

// A text box applied when Enter is pressed or the box is left, never at every key (the reason the inspector's path boxes are: each prefix of a path would be looked for as a file).
bool textBox(const char* label, std::string& value) {
    std::string text = value;
    const bool entered = ImGui::InputText(label, text.data(), text.capacity() + 1, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackResize, &growText, &text);
    if ((entered || ImGui::IsItemDeactivatedAfterEdit()) && text != value) {
        value = text;
        return true;
    }
    return false;
}

// A path box that also takes a file dragged from the content browser.
bool pathField(const char* label, const char* payload, std::string& value) {
    bool changed = textBox(label, value);
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* dropped = ImGui::AcceptDragDropPayload(payload)) {
            value.assign(static_cast<const char*>(dropped->Data));
            changed = true;
        }
        ImGui::EndDragDropTarget();
    }
    return changed;
}

std::string titleOf(const SurfaceEntry& entry) { return entry.name + " (" + std::to_string(entry.id) + ")"; }

} // namespace

bool DrawChoice(entt::registry& registry, PhysicsMaterialComponent& material) {
    bool changed = false;
    SurfaceTable& table = SurfaceLibrary::For(registry).Table();
    const SurfaceEntry* current = table.Find(material.surface);
    std::string preview = current != nullptr ? titleOf(*current) : material.surface == kDefaultSurface ? std::string("default (0)") : "id " + std::to_string(material.surface) + " (not in the table)";

    if (ImGui::BeginCombo("Surface##surface", preview.c_str())) {
        const auto pick = [&](const std::string& label, SurfaceId id) {
            if (ImGui::Selectable(label.c_str(), material.surface == id)) {
                material.surface = id;
                changed = true;
            }
        };
        if (table.Find(kDefaultSurface) == nullptr) pick("default (0)", kDefaultSurface);
        for (const SurfaceEntry& entry : table.Entries()) pick(titleOf(entry), entry.id);
        ImGui::EndCombo();
    }
    changed = ImGui::InputScalar("Surface Id##surface", ImGuiDataType_U16, &material.surface) || changed;
    return changed;
}

bool DrawTable(entt::registry& registry) {
    bool changed = false;
    if (!ImGui::TreeNode("Surface table##surfaces")) return false;

    SurfaceLibrary& library = SurfaceLibrary::For(registry);
    std::string path = library.Path();
    if (pathField("File##surfaces", "SUPERSONIC_SURFACES", path) && !path.empty()) {
        library.SetPath(path);
        changed = true;
    }

    SurfaceTable& table = library.Table();
    if (!library.Error().empty()) ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.2f, 1.0f), "%s", library.Error().c_str());

    // A copy to walk, because editing and removing change the table's vector.
    const std::vector<SurfaceEntry> entries = table.Entries();
    for (const SurfaceEntry& entry : entries) {
        ImGui::PushID(static_cast<int>(entry.id));
        // The id after ### keeps the node open while its name is typed.
        if (ImGui::TreeNode("entry", "%s", titleOf(entry).c_str())) {
            SurfaceEntry edited = entry;
            bool edit = textBox("Name##surface", edited.name);
            edit = pathField("Impact Effect##surface", "SUPERSONIC_PREFAB", edited.impactEffect) || edit;
            edit = pathField("Decal##surface", "SUPERSONIC_MATERIAL", edited.decal) || edit;
            edit = pathField("Footstep Cue##surface", "SUPERSONIC_CUE", edited.footstepCue) || edit;
            edit = pathField("Impact Cue##surface", "SUPERSONIC_CUE", edited.impactCue) || edit;
            edit = ImGui::DragFloat("Penetration##surface", &edited.penetration, 0.01f, 0.0f, 1.0e9f) || edit;
            if (edited.penetration < 0.0f) edited.penetration = 0.0f;
            edit = ImGui::DragFloat("Decal Size##surface", &edited.decalSize, 0.005f, 0.0f, 1.0e9f) || edit;
            if (edited.decalSize < 0.0f) edited.decalSize = 0.0f;
            const std::uint32_t none = 0u;
            edit = ImGui::DragScalar("Decal Ticks##surface", ImGuiDataType_U32, &edited.decalTicks, 5.0f, &none, nullptr, "%u") || edit;
            if (edit) changed = table.Set(edited) || changed;   // a name in use or an empty one is refused and the box goes back
            if (ImGui::Button("Remove##surface")) changed = table.Remove(entry.id) || changed;
            ImGui::TreePop();
        }
        ImGui::PopID();
    }

    // Both off while a file that the table was not read from is at the path: an entry added could not be saved, and saving would cost the file.
    const bool canSave = library.CanSave();
    ImGui::BeginDisabled(!canSave);
    if (ImGui::Button("Add##surfaces")) {
        for (int n = 1;; ++n) {
            if (table.Add("surface " + std::to_string(n)) != nullptr) break;
            if (n > static_cast<int>(table.Entries().size()) + 1) break;   // every id is taken
        }
        changed = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Save##surfaces")) {
        std::string error;
        if (!library.Save(error)) ImGui::OpenPopup("Surface table save##surfaces");
        changed = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Reload##surfaces")) {
        library.Reload();
        changed = true;
    }
    if (ImGui::BeginPopup("Surface table save##surfaces")) {
        ImGui::TextUnformatted("The surface table could not be written; see the log.");
        ImGui::EndPopup();
    }
    if (!canSave) ImGui::TextUnformatted("Add and Save are off: the file is not what this table was read from. Fix or remove it, then Reload.");
    ImGui::TextDisabled("Edits are in memory until Save. The engine plays and spawns nothing from this table: a game reads it.");
    ImGui::TreePop();
    return changed;
}

} // namespace SurfaceInspector
} // namespace Supersonic

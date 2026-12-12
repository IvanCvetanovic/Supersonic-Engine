#include "editor/InputMapPanel.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "core/AssetWatcher.hpp"
#include "core/InputNames.hpp"
#include "imgui.h"

namespace Supersonic {

void InputMapPanel::reset() {
    m_working = InputMap{};
    m_onDisk = InputMap{};
    m_dirty = false;
    m_changedOnDisk = false;
    CancelListen();
}

bool InputMapPanel::Open(const std::string& path, std::string& error) {
    InputMap loaded;
    if (!InputMap::Load(path, loaded, error)) return false;
    reset();
    m_path = path;
    m_working = loaded;
    m_onDisk = loaded;
    m_open = true;
    if (m_watcher) m_watcher->Watch(path);
    return true;
}

void InputMapPanel::Close() {
    CancelListen();
    m_open = false;
}

bool InputMapPanel::Save(std::string& error) {
    if (m_path.empty()) {
        error = "no file is open";
        return false;
    }
    if (!InputMap::Save(m_working, m_path, error)) return false;
    m_onDisk = m_working;
    m_dirty = false;
    m_changedOnDisk = false;
    if (m_watcher) m_watcher->Acknowledge(m_path);
    return true;
}

bool InputMapPanel::ApplyToRunning(std::string& error) {
    if (!Input::ApplyMap(m_working)) {
        error = "the bindings cannot change while a replay is running";
        return false;
    }
    return true;
}

void InputMapPanel::OnFileChanged(const std::string& path) {
    if (!m_open || path != m_path) return;
    if (m_dirty) {
        m_changedOnDisk = true;
        return;
    }
    std::string error;
    InputMap reloaded;
    if (!InputMap::Load(m_path, reloaded, error)) {
        // A file somebody left half written or wrong: the copy stays, and the panel says the disk has moved on.
        m_changedOnDisk = true;
        return;
    }
    m_working = reloaded;
    m_onDisk = reloaded;
    m_changedOnDisk = false;
}

bool InputMapPanel::Reload(std::string& error) {
    InputMap reloaded;
    if (!InputMap::Load(m_path, reloaded, error)) return false;
    CancelListen();
    m_working = reloaded;
    m_onDisk = reloaded;
    m_dirty = false;
    m_changedOnDisk = false;
    return true;
}

void InputMapPanel::Listen(bool isAxis, std::size_t bindingIndex, int sourceIndex, SourcePart part) {
    ListenFilter filter;
    // An action takes all four; an axis takes keys by the side, pad buttons by the side, and pad axes.
    filter.mouseButtons = !isAxis;
    Input::BeginListening(filter);
    m_listening = true;
    m_listenAxis = isAxis;
    m_listenBinding = bindingIndex;
    m_listenSource = sourceIndex;
    m_listenPart = part;
}

void InputMapPanel::CancelListen() {
    if (m_listening) Input::CancelListening();
    m_listening = false;
}

std::string InputMapPanel::Pump() {
    if (!m_listening) return {};
    InputSource heard;
    if (Input::PollListened(heard)) {
        m_listening = false;
        std::string why;
        if (!AdoptListenedSource(m_working, m_listenAxis, m_listenBinding, m_listenSource, m_listenPart, heard, why)) return why;
        m_dirty = true;
        return {};
    }
    // Escape (or anything that disarmed it from outside) ended the listen without an answer.
    if (!Input::Listening()) m_listening = false;
    return {};
}

namespace {

const char* kShapeNames[] = {"Axial (cross-shaped dead zone)", "Radial (circular dead zone)"};

bool stickControls(const char* label, StickProcessing& stick) {
    bool changed = false;
    ImGui::PushID(label);
    if (ImGui::TreeNode(label)) {
        int shape = stick.shape == StickProcessing::Shape::Radial ? 1 : 0;
        if (ImGui::Combo("Shape", &shape, kShapeNames, 2)) {
            stick.shape = shape == 1 ? StickProcessing::Shape::Radial : StickProcessing::Shape::Axial;
            changed = true;
        }
        changed |= ImGui::SliderFloat("Dead zone", &stick.deadzone, 0.0f, 0.95f, "%.2f");
        if (stick.saturation <= stick.deadzone) stick.saturation = std::min(1.0f, stick.deadzone + 0.05f);
        changed |= ImGui::SliderFloat("Saturation", &stick.saturation, stick.deadzone + 0.01f, 1.0f, "%.2f");
        changed |= ImGui::SliderFloat("Curve exponent", &stick.exponent, 0.25f, 8.0f, "%.2f");
        ImGui::TreePop();
    }
    ImGui::PopID();
    return changed;
}

} // namespace

std::string InputMapPanel::OnImGuiRender(bool& isError) {
    isError = false;
    if (!m_open) return {};

    std::string status;
    const auto fail = [&](const std::string& message) {
        status = message;
        isError = true;
    };

    if (m_listening) {
        const std::string why = Pump();
        if (!why.empty()) fail(why);
    }

    bool open = true;
    // First opened on the right, below the viewport's own readout: the viewport draws its toolbar (top left) and its frame readout (top
    // right) over whatever floats above them, which covered the Save button in the first pictures of this window.
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(std::max(0.0f, display.x - 600.0f), 190.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(560.0f, std::min(640.0f, std::max(240.0f, display.y - 220.0f))), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Input Map", &open)) {
        ImGui::End();
        if (!open) Close();
        return status;
    }

    ImGui::TextUnformatted(m_path.c_str());
    if (m_dirty) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "(unsaved)");
    }
    if (m_changedOnDisk) {
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "The file changed on disk while this copy has unsaved edits.");
        ImGui::SameLine();
        if (ImGui::SmallButton("Reload from disk")) {
            std::string error;
            if (!Reload(error)) fail(error);
        }
    }

    if (ImGui::Button("Save")) {
        std::string error;
        if (Save(error)) status = "Saved " + m_path + ".";
        else fail(error);
    }
    ImGui::SameLine();
    if (ImGui::Button("Apply to running game")) {
        std::string error;
        if (ApplyToRunning(error)) status = "Applied. The running bindings are this copy.";
        else fail(error);
    }

    if (m_listening) {
        ImGui::TextColored(ImVec4(0.4f, 0.9f, 1.0f, 1.0f), "Press the control you want... (Esc cancels)");
        ImGui::SameLine();
        if (ImGui::SmallButton("Cancel")) CancelListen();
    }
    ImGui::Separator();

    bool changed = false;
    if (ImGui::CollapsingHeader("Sticks")) {
        changed |= stickControls("Left stick", m_working.sticks[0]);
        changed |= stickControls("Right stick", m_working.sticks[1]);
    }

    for (int pass = 0; pass < 2; ++pass) {
        const bool isAxis = pass == 1;
        std::vector<InputBinding>& list = isAxis ? m_working.axes : m_working.actions;
        const std::string header = std::string(isAxis ? "Axes (" : "Actions (") + std::to_string(list.size()) + ")###" + (isAxis ? "axes" : "actions");
        if (!ImGui::CollapsingHeader(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) continue;
        ImGui::PushID(pass);
        int removeBinding = -1;
        for (std::size_t b = 0; b < list.size(); ++b) {
            InputBinding& binding = list[b];
            ImGui::PushID(static_cast<int>(b));
            const bool node = ImGui::TreeNodeEx(binding.name.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
            ImGui::SameLine();
            if (ImGui::SmallButton("Delete")) removeBinding = static_cast<int>(b);
            if (node) {
                int removeSource = -1;
                for (std::size_t s = 0; s < binding.sources.size(); ++s) {
                    InputSource& source = binding.sources[s];
                    ImGui::PushID(static_cast<int>(s));
                    ImGui::BulletText("%s", DescribeInputSource(source, isAxis).c_str());
                    ImGui::SameLine();
                    if (source.kind == InputSource::Kind::KeyPair || source.kind == InputSource::Kind::PadButtonPair) {
                        if (ImGui::SmallButton("Set +")) Listen(isAxis, b, static_cast<int>(s), SourcePart::Positive);
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Set -")) Listen(isAxis, b, static_cast<int>(s), SourcePart::Negative);
                    } else if (ImGui::SmallButton("Rebind")) {
                        Listen(isAxis, b, static_cast<int>(s), SourcePart::Whole);
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Remove")) removeSource = static_cast<int>(s);
                    if (isAxis && source.kind == InputSource::Kind::PadAxis) {
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(70);
                        if (ImGui::DragFloat("##scale", &source.value, 0.05f, -16.0f, 16.0f, "x%.2f")) changed = true;
                    }
                    const std::vector<std::string> clashes = m_working.Conflicts(source, binding.name);
                    if (!clashes.empty()) {
                        std::string text = "Also used by:";
                        for (const std::string& name : clashes) text += " " + name;
                        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "      %s", text.c_str());
                    }
                    ImGui::PopID();
                }
                if (removeSource >= 0) {
                    binding.sources.erase(binding.sources.begin() + removeSource);
                    changed = true;
                }
                // One button for both lists: what is heard decides the kind (on an axis a key or a pad button starts a pair with the
                // positive side set, which Set - then completes; a pad axis is a stick or a trigger).
                if (ImGui::SmallButton("Add source")) Listen(isAxis, b, -1, isAxis ? SourcePart::Positive : SourcePart::Whole);
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        if (removeBinding >= 0) {
            list.erase(list.begin() + removeBinding);
            changed = true;
        }
        ImGui::SetNextItemWidth(160);
        ImGui::InputText(isAxis ? "##newaxis" : "##newaction", m_newName, sizeof m_newName);
        ImGui::SameLine();
        if (ImGui::SmallButton(isAxis ? "Add axis" : "Add action")) {
            const std::string name = m_newName;
            const bool taken = std::any_of(list.begin(), list.end(), [&](const InputBinding& b) { return b.name == name; });
            if (name.empty()) fail("Name the new binding first.");
            else if (taken) fail("There is already a binding called " + name + ".");
            else if (name.size() > InputMap::kMaxNameLength) fail("A name can be at most " + std::to_string(InputMap::kMaxNameLength) + " characters.");
            else if (list.size() >= InputMap::kMaxBindings) fail("A map can hold at most " + std::to_string(InputMap::kMaxBindings) + " bindings of a kind.");
            else {
                list.push_back(InputBinding{name, {}});
                m_newName[0] = '\0';
                changed = true;
            }
        }
        ImGui::PopID();
    }

    if (changed) m_dirty = true;
    ImGui::End();
    if (!open) Close();
    return status;
}

} // namespace Supersonic

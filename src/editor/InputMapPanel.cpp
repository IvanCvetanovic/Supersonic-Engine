#include "editor/InputMapPanel.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#include "core/AssetWatcher.hpp"
#include "core/InputNames.hpp"
#include "imgui.h"

namespace Supersonic {

void InputMapPanel::reset() {
    // (The working copy is not cleared here: Open, the only caller, replaces it with what it loaded on the next line.)
    m_dirty = false;
    m_changedOnDisk = false;
    CancelListen();
}

bool InputMapPanel::Open(const std::string& path, std::string& error) {
    // Edits that were not saved are the person's, and neither a toggle of the window nor a click on another file may lose them: the
    // file the copy is of is shown again as it is, and another file waits until the copy is saved or reverted.
    if (m_dirty && !m_path.empty()) {
        if (path == m_path) {
            m_open = true;
            return true;
        }
        error = m_path + " has unsaved edits: save or revert them before opening " + path + ".";
        return false;
    }
    InputMap loaded;
    if (!InputMap::Load(path, loaded, error)) return false;
    reset();
    m_path = path;
    m_working = loaded;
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
    m_dirty = false;
    m_changedOnDisk = false;
    if (m_watcher) m_watcher->Acknowledge(m_path);
    return true;
}

bool InputMapPanel::ApplyToRunning(std::string& error) {
    if (!Input::ApplyMap(m_working)) {
        error = "the bindings cannot change inside a replayed tick (a frame between ticks of a replay may apply them: a replayed tick reads the names its recording holds)";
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
    CancelListen();
    m_working = reloaded;
    m_changedOnDisk = false;
}

bool InputMapPanel::Reload(std::string& error) {
    InputMap reloaded;
    if (!InputMap::Load(m_path, reloaded, error)) return false;
    CancelListen();
    m_working = reloaded;
    m_dirty = false;
    m_changedOnDisk = false;
    return true;
}

void InputMapPanel::Listen(bool isAxis, std::size_t bindingIndex, int sourceIndex, SourcePart part) {
    // A binding or a source that is not there is nothing to listen for.
    const std::vector<InputBinding>& list = isAxis ? m_working.axes : m_working.actions;
    if (bindingIndex >= list.size() || sourceIndex < -1 || (sourceIndex >= 0 && static_cast<std::size_t>(sourceIndex) >= list[bindingIndex].sources.size())) {
        CancelListen();
        return;
    }
    m_listenName = list[bindingIndex].name;
    m_listenWas = sourceIndex >= 0 ? list[bindingIndex].sources[static_cast<std::size_t>(sourceIndex)] : InputSource{};
    ListenFilter filter;
    // An action takes all four; an axis takes keys by the side, pad buttons by the side, and pad axes.
    filter.mouseButtons = !isAxis;
    m_listenFilter = filter;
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

bool InputMapPanel::RemoveBinding(bool isAxis, std::size_t index) {
    std::vector<InputBinding>& list = isAxis ? m_working.axes : m_working.actions;
    if (index >= list.size()) return false;
    CancelListen();
    list.erase(list.begin() + static_cast<std::ptrdiff_t>(index));
    m_dirty = true;
    return true;
}

bool InputMapPanel::RemoveSource(bool isAxis, std::size_t bindingIndex, std::size_t sourceIndex) {
    std::vector<InputBinding>& list = isAxis ? m_working.axes : m_working.actions;
    if (bindingIndex >= list.size() || sourceIndex >= list[bindingIndex].sources.size()) return false;
    CancelListen();
    std::vector<InputSource>& sources = list[bindingIndex].sources;
    sources.erase(sources.begin() + static_cast<std::ptrdiff_t>(sourceIndex));
    m_dirty = true;
    return true;
}

bool InputMapPanel::AddBinding(bool isAxis, const std::string& name, std::string& why) {
    std::vector<InputBinding>& list = isAxis ? m_working.axes : m_working.actions;
    const bool taken = std::any_of(list.begin(), list.end(), [&](const InputBinding& b) { return b.name == name; });
    if (name.empty()) why = "Name the new binding first.";
    else if (taken) why = "There is already a binding called " + name + ".";
    else if (name.size() > InputMap::kMaxNameLength) why = "A name can be at most " + std::to_string(InputMap::kMaxNameLength) + " characters.";
    else if (list.size() >= InputMap::kMaxBindings) why = "A map can hold at most " + std::to_string(InputMap::kMaxBindings) + " bindings of a kind.";
    else if (!InputMap::IsPlainName(name)) why = "A name cannot have a control character in it (a line break or the like).";
    else {
        CancelListen();
        list.push_back(InputBinding{name, {}});
        m_dirty = true;
        return true;
    }
    return false;
}

std::string InputMapPanel::Pump(bool pointerOverPanel) {
    if (!m_listening) return {};
    InputSource heard;
    if (Input::PollListened(heard)) {
        // A mouse button pressed with the pointer on this window is a click on one of its buttons (Cancel, Remove, Delete, another
        // Rebind) and not the control that was wanted: the listen goes on, and a mouse button is pressed elsewhere (the viewport).
        if (heard.kind == InputSource::Kind::MouseButton && pointerOverPanel) {
            Input::BeginListening(m_listenFilter);   // the same listen again: what is held now (this click) is ignored until it is let go
            return {};
        }
        m_listening = false;
        // The list the listen was armed on may have moved under it (an edit that did not go through this class): bind only to
        // the binding and the source it was armed for.
        const std::vector<InputBinding>& list = m_listenAxis ? m_working.axes : m_working.actions;
        const bool same = m_listenBinding < list.size() && list[m_listenBinding].name == m_listenName &&
                          (m_listenSource < 0 || (static_cast<std::size_t>(m_listenSource) < list[m_listenBinding].sources.size() &&
                                                  list[m_listenBinding].sources[static_cast<std::size_t>(m_listenSource)] == m_listenWas));
        if (!same) return "The list changed while listening for " + m_listenName + ", so nothing was bound.";
        std::string why;
        if (!AdoptListenedSource(m_working, m_listenAxis, m_listenBinding, m_listenSource, m_listenPart, heard, why)) return why;
        m_dirty = true;
        return {};
    }
    // Escape (or anything that disarmed it from outside) ended the listen without an answer.
    if (!Input::Listening()) m_listening = false;
    return {};
}

StickReading ReadStick(int slot, Stick stick) {
    StickReading reading;
    const RawPadState& pad = Input::PadDevice(slot);
    if (!pad.connected) return reading;
    const int x = stick == Stick::Left ? Pad::LeftX : Pad::RightX;
    const StickProcessing settings = Input::GetStickProcessing(stick);
    reading.connected = true;
    reading.raw = glm::vec2(pad.axes[x], pad.axes[x + 1]);
    reading.processed = glm::vec2(Input::PadAxisValue(slot, x), Input::PadAxisValue(slot, x + 1));
    reading.deadzone = settings.deadzone;
    reading.radial = settings.shape == StickProcessing::Shape::Radial;
    reading.inDeadzone = reading.processed.x == 0.0f && reading.processed.y == 0.0f;
    return reading;
}

std::string DescribePadButtonsDown(int slot) {
    const RawPadState& pad = Input::PadDevice(slot);
    if (!pad.connected) return "no pad";
    std::string text;
    for (int button = 0; button < Pad::ButtonCount; ++button) {
        if (!pad.buttons[button]) continue;
        const char* name = InputNames::PadButtonName(button);
        if (!text.empty()) text += ", ";
        text += name ? name : std::to_string(button);
    }
    return text.empty() ? "none" : text;
}

namespace {

// One stick as a picture: the travel as a circle, the dead zone as a ring in its shape (a circle for Radial, a square for Axial) at its size,
// a grey dot where the device is and a green one where a binding reads it (dim while that is nothing).
void drawStick(const char* label, const StickReading& stick) {
    constexpr float kRadius = 34.0f;
    ImGui::BeginGroup();
    ImGui::TextUnformatted(label);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 centre(origin.x + kRadius + 3.0f, origin.y + kRadius + 3.0f);
    ImGui::Dummy(ImVec2(kRadius * 2.0f + 6.0f, kRadius * 2.0f + 6.0f));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 grey = IM_COL32(150, 150, 150, 255);
    const ImU32 amber = IM_COL32(255, 200, 80, 255);
    draw->AddCircle(centre, kRadius, grey);
    const float zone = stick.deadzone * kRadius;
    if (stick.radial) draw->AddCircle(centre, zone, amber);
    else draw->AddRect(ImVec2(centre.x - zone, centre.y - zone), ImVec2(centre.x + zone, centre.y + zone), amber);
    draw->AddCircleFilled(ImVec2(centre.x + stick.raw.x * kRadius, centre.y + stick.raw.y * kRadius), 3.0f, grey);
    draw->AddCircleFilled(ImVec2(centre.x + stick.processed.x * kRadius, centre.y + stick.processed.y * kRadius), 4.0f,
                          stick.inDeadzone ? IM_COL32(90, 140, 90, 255) : IM_COL32(80, 230, 100, 255));
    ImGui::Text("%.2f %.2f", static_cast<double>(stick.processed.x), static_cast<double>(stick.processed.y));
    ImGui::EndGroup();
}

void drawPad(int slot) {
    const RawPadState& pad = Input::PadDevice(slot);
    if (!pad.connected) {
        ImGui::TextDisabled("Pad %d: free", slot + 1);
        return;
    }
    ImGui::Text("Pad %d (slot %d)%s", slot + 1, slot, Input::PadCanRumble(slot) ? ", rumble" : "");
    drawStick("Left", ReadStick(slot, Stick::Left));
    ImGui::SameLine();
    drawStick("Right", ReadStick(slot, Stick::Right));
    ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::ProgressBar(Input::PadAxisValue(slot, Pad::LeftTrigger), ImVec2(110.0f, 0.0f), "LT");
    ImGui::ProgressBar(Input::PadAxisValue(slot, Pad::RightTrigger), ImVec2(110.0f, 0.0f), "RT");
    ImGui::EndGroup();
    ImGui::TextWrapped("Down: %s", DescribePadButtonsDown(slot).c_str());
}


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
        const std::string why = Pump(m_pointerOver);
        if (!why.empty()) fail(why);
    }

    bool open = true;
    // First opened on the right, below the viewport's own readout: the viewport draws its toolbar (top left) and its frame readout (top
    // right) over whatever floats above them, which covered the Save button in the first pictures of this window.
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(std::max(0.0f, display.x - 600.0f), 190.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(560.0f, std::min(640.0f, std::max(240.0f, display.y - 220.0f))), ImGuiCond_FirstUseEver);
    const bool visible = ImGui::Begin("Input Map", &open);
    // Whether the pointer is over this window (a collapsed one too: its title bar has buttons), for the next frame's Pump.
    m_pointerOver = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    if (!visible) {
        ImGui::End();
        if (!open) Close();
        return status;
    }

    ImGui::TextUnformatted(m_path.c_str());
    if (m_dirty) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "(unsaved)");
        ImGui::SameLine();
        if (ImGui::SmallButton("Revert")) {
            std::string error;
            if (!Reload(error)) fail(error);
        }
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
        ImGui::TextColored(ImVec4(0.4f, 0.9f, 1.0f, 1.0f), "Press the control you want... (Esc cancels; a mouse button must be pressed outside this window)");
        ImGui::SameLine();
        if (ImGui::SmallButton("Cancel")) CancelListen();
    }
    ImGui::Separator();

    bool changed = false;
    // The input debugger: every slot's sticks (with their dead zone), triggers and buttons as the running game reads them.
    {
        int connected = 0;
        for (int slot = 0; slot < Pad::kMaxPads; ++slot) connected += Input::PadDevice(slot).connected ? 1 : 0;
        const std::string header = "Pads (" + std::to_string(connected) + " connected)###pads";
        ImGui::SetNextItemOpen(m_padsOpen, ImGuiCond_Once);
        if (ImGui::CollapsingHeader(header.c_str())) {
            for (int slot = 0; slot < Pad::kMaxPads; ++slot) {
                ImGui::PushID(slot);
                drawPad(slot);
                ImGui::PopID();
            }
        }
    }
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
        // One index of the copy for the whole list: asking the map about each source drew a frame in time quadratic in its size.
        const ConflictIndex conflicts(m_working);
        int removeBinding = -1;
        std::pair<std::size_t, std::size_t> removeSourceAt{list.size(), 0};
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
                    const std::vector<std::string> clashes = conflicts.Of(source, binding.name);
                    if (!clashes.empty()) {
                        std::string text = "Also used by:";
                        for (const std::string& name : clashes) text += " " + name;
                        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "      %s", text.c_str());
                    }
                    ImGui::PopID();
                }
                if (removeSource >= 0) removeSourceAt = {b, static_cast<std::size_t>(removeSource)};
                // One button for both lists: what is heard decides the kind (on an axis a key or a pad button starts a pair with the
                // positive side set, which Set - then completes; a pad axis is a stick or a trigger).
                if (ImGui::SmallButton("Add source")) Listen(isAxis, b, -1, isAxis ? SourcePart::Positive : SourcePart::Whole);
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        if (removeSourceAt.first < list.size()) RemoveSource(isAxis, removeSourceAt.first, removeSourceAt.second);
        if (removeBinding >= 0) RemoveBinding(isAxis, static_cast<std::size_t>(removeBinding));
        ImGui::SetNextItemWidth(160);
        ImGui::InputText(isAxis ? "##newaxis" : "##newaction", m_newName, sizeof m_newName);
        ImGui::SameLine();
        if (ImGui::SmallButton(isAxis ? "Add axis" : "Add action")) {
            std::string why;
            if (AddBinding(isAxis, m_newName, why)) m_newName[0] = '\0';
            else fail(why);
        }
        ImGui::PopID();
    }

    if (changed) m_dirty = true;
    ImGui::End();
    if (!open) Close();
    return status;
}

} // namespace Supersonic

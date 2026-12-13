#pragma once

#include <cstddef>
#include <string>

#include "core/Input.hpp"
#include "core/InputMap.hpp"

namespace Supersonic {

class AssetWatcher;

// The editor's Input Map panel (S12): one .inputmap file open for editing, a working copy of it that is the panel's own (so a half
// edit never reaches the running game), what the player would press for each action and axis, a listen button that
// rebinds by pressing the control, the conflicts of what is being bound, the two sticks' processing, and Save and Apply.
//
// The model is plain data and plain functions (everything below the ImGui section) so that the rules - what a heard control
// becomes in an axis, when the file on disk replaces the copy, what Save refuses - are tests that need no window; the ImGui
// code only calls them.
class InputMapPanel {
public:
    // Non-owning. Opening a file watches it, so an edit in another program is noticed (OnFileChanged).
    void SetAssetWatcher(AssetWatcher* watcher) { m_watcher = watcher; }

    // Loads `path` into the working copy and shows the panel. False, with `error`, for a file that is missing or refused: the
    // copy that was open stays.
    bool Open(const std::string& path, std::string& error);
    void Close();
    bool IsOpen() const { return m_open; }
    const std::string& Path() const { return m_path; }

    // The working copy, and whether it differs from the file it was read from or last written to. A caller that edits the
    // copy calls MarkDirty.
    InputMap& Working() { return m_working; }
    const InputMap& Working() const { return m_working; }
    bool Dirty() const { return m_dirty; }
    void MarkDirty() { m_dirty = true; }

    // Writes the copy to its file (the file is made whole or left alone: InputMap::Save) and clears Dirty. The write is
    // acknowledged to the watcher so the panel does not read its own save back as an outside change.
    bool Save(std::string& error);

    // Makes the copy the live bindings (Input::ApplyMap). False while a replay runs.
    bool ApplyToRunning(std::string& error);

    // The file changed on disk (the AssetWatcher's callback, for the path the panel opened): a clean copy is reloaded; a dirty one
    // is kept and ChangedOnDisk says so, so an edit in progress is never replaced under the person's hands. Reload takes the
    // file's version over the copy on request.
    void OnFileChanged(const std::string& path);
    bool ChangedOnDisk() const { return m_changedOnDisk; }
    bool Reload(std::string& error);

    // --- Listening: one rebind at a time -------------------------------------------------------------------------------
    //
    // Listen arms Input::BeginListening for one binding's source; Pump (once a frame, from the ImGui code) asks Input::PollListened and
    // puts what it heard into the copy (AdoptListenedSource). A listen ends when it hears something or is cancelled. Returns the
    // sentence to show when what was heard did not suit.
    void Listen(bool isAxis, std::size_t bindingIndex, int sourceIndex, SourcePart part);
    bool Listening() const { return m_listening; }
    // Whether the pointer was over the panel's window at its last frame (what a mouse button heard is judged by, one frame later).
    bool PointerOver() const { return m_pointerOver; }
    std::string Pump(bool pointerOverPanel = false);
    void CancelListen();

    // The edits of the lists, which end a listen (its indices would point at something else) and mark the copy edited. False, with
    // `why` for AddBinding, when nothing was done.
    bool RemoveBinding(bool isAxis, std::size_t index);
    bool RemoveSource(bool isAxis, std::size_t bindingIndex, std::size_t sourceIndex);
    bool AddBinding(bool isAxis, const std::string& name, std::string& why);

    // The "Pads" section of the window (the live monitor) starts closed; a host that wants it in a picture, and a test, open it before the first frame
    // is drawn (ImGui keeps a header's state from then on).
    void SetPadMonitorOpen(bool open) { m_padsOpen = open; }

    // The ImGui window. Returns a status sentence when something happened worth saying (a save, a refusal), else empty; `isError`
    // says whether it was a failure.
    std::string OnImGuiRender(bool& isError);

private:
    void reset();

    AssetWatcher* m_watcher{nullptr};
    bool m_open{false};
    std::string m_path;
    InputMap m_working;
    bool m_dirty{false};
    bool m_changedOnDisk{false};

    bool m_listening{false};
    bool m_listenAxis{false};
    std::size_t m_listenBinding{0};
    int m_listenSource{-1};
    SourcePart m_listenPart{SourcePart::Whole};
    std::string m_listenName;      // the binding the listen was armed for, to notice a list that changed under it
    InputSource m_listenWas;       // and the source it was asked to replace
    ListenFilter m_listenFilter;   // what the listen hears, kept so that a click on the panel can arm the same listen again
    bool m_pointerOver{false};     // the pointer was over this window at the last frame (from ImGui, for a mouse button heard)

    bool m_padsOpen{false};

    char m_newName[64]{};
};

// --- The pad monitor: the panel's "Pads" section, which is also the input debugger ---------------------------------------
//
// What the panel draws for each slot, as plain functions of the live snapshot (Input::PadDevice, PadAxisValue and GetStickProcessing: FRAME level,
// so a replayed tick does not change them) so that what a picture would show is a number a suite can hold.

// One stick of one pad. `raw` is what the device reports, up negative as GLFW has it (which is also up the screen); `processed` is what a binding reads
// after the stick's dead zone, saturation and curve; `deadzone` and `radial` are the live stick's own settings, so that the ring is drawn at its size
// and in its shape (a circle for Radial, a square for Axial); `inDeadzone` is true while nothing of the stick reaches a binding.
struct StickReading {
    bool connected{false};
    glm::vec2 raw{0.0f};
    glm::vec2 processed{0.0f};
    float deadzone{0.0f};
    bool radial{false};
    bool inDeadzone{true};
};
StickReading ReadStick(int slot, Stick stick);

// The names of the pad buttons held on a slot, "A, LeftBumper" in button order; "none" when nothing is held and "no pad" for an empty slot.
std::string DescribePadButtonsDown(int slot);

} // namespace Supersonic

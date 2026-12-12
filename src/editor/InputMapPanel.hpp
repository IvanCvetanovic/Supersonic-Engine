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
    std::string Pump();
    void CancelListen();

    // The ImGui window. Returns a status sentence when something happened worth saying (a save, a refusal), else empty; `isError`
    // says whether it was a failure.
    std::string OnImGuiRender(bool& isError);

private:
    void reset();

    AssetWatcher* m_watcher{nullptr};
    bool m_open{false};
    std::string m_path;
    InputMap m_working;
    InputMap m_onDisk;       // what the file said when it was last read or written
    bool m_dirty{false};
    bool m_changedOnDisk{false};

    bool m_listening{false};
    bool m_listenAxis{false};
    std::size_t m_listenBinding{0};
    int m_listenSource{-1};
    SourcePart m_listenPart{SourcePart::Whole};

    char m_newName[64]{};
};

} // namespace Supersonic

#pragma once

// The editor's working copy of one .dataasset file (card HU16): its fields edited, undone and redone, saved and read again. No ImGui: the
// window is editor/DataAssetPanel.hpp, so that what an edit, an undo and a save do is held by tests that need no window.
//
// The record types a file can name are the ones the running program registered (core/DataSchema.hpp), so the engine's own editor opens only
// what a game compiled into its editor knows.

#include "core/DataAsset.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace Supersonic {

class DataAssetDocument {
public:
    static constexpr std::size_t kMaxUndo = 128;

    // Reads `path` into the working copy. False, with why, for a file that cannot be read, or while another one holds edits nobody saved;
    // whatever was open stays. Opening the file already open keeps the copy.
    bool Open(const std::string& path, std::string& error);
    void Close();   // drops the copy and its history

    bool IsOpen() const { return m_open; }
    const std::string& Path() const { return m_path; }
    const DataAsset& Asset() const { return m_working; }
    // What the last read got wrong: a field the type does not have, a value of another kind.
    const std::vector<std::string>& Warnings() const { return m_warnings; }

    // Puts `value` into field `field` of the copy. The sets of one field before EndGesture (a drag) are one undo step. False, changing
    // nothing, for a field that is not there, a value of another kind, a number that is not finite, or the value the field already holds.
    bool Set(std::size_t field, DataValue value);
    void EndGesture() { m_gesture = kNone; }
    bool Undo();
    bool Redo();
    bool CanUndo() const { return !m_undo.empty(); }
    bool CanRedo() const { return !m_redo.empty(); }

    // The copy differs from what the file held when it was last read or written.
    bool Dirty() const { return m_open && m_working.fields != m_saved.fields; }
    bool Save(std::string& error);
    // The file on disk, over the copy and its history.
    bool Revert(std::string& error);
    // The asset watcher says `path` changed. A copy with no edits takes the new file and drops its history; one with edits keeps them and
    // ChangedOnDisk says so. A file that holds what was last read or written (the panel's own save) changes nothing.
    void OnFileChanged(const std::string& path);
    bool ChangedOnDisk() const { return m_changedOnDisk; }

private:
    static constexpr std::size_t kNone = static_cast<std::size_t>(-1);
    void take(DataAsset asset, std::vector<std::string> warnings);

    bool m_open{false};
    std::string m_path;
    DataAsset m_working;
    DataAsset m_saved;
    std::vector<std::string> m_warnings;
    std::vector<std::vector<DataAsset::Field>> m_undo;
    std::vector<std::vector<DataAsset::Field>> m_redo;
    std::size_t m_gesture{kNone};
    bool m_changedOnDisk{false};
};

}  // namespace Supersonic

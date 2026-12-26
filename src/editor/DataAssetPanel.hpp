#pragma once

// The editor's Data Asset window (card HU16): one .dataasset open, a widget for each field of its type, Undo, Redo, Save and Revert. The
// rules are editor/DataAssetDocument.hpp's; this draws them.

#include "editor/DataAssetDocument.hpp"

#include <string>

namespace Supersonic {

class AssetWatcher;

class DataAssetPanel {
public:
    // Non-owning. Opening a file watches it, so a save in another program is noticed (OnFileChanged).
    void SetAssetWatcher(AssetWatcher* watcher) { m_watcher = watcher; }

    // DataAssetDocument::Open, and the window shown. False, with why.
    bool Open(const std::string& path, std::string& error);
    void Close() { m_open = false; }
    bool IsOpen() const { return m_open; }
    void OnFileChanged(const std::string& path) { m_document.OnFileChanged(path); }
    DataAssetDocument& Document() { return m_document; }

    // The ImGui window. A sentence when something happened worth saying (a save, a refusal), else empty; `isError` says whether it
    // was a failure.
    std::string OnImGuiRender(bool& isError);

private:
    AssetWatcher* m_watcher{nullptr};
    DataAssetDocument m_document;
    bool m_open{false};
};

}  // namespace Supersonic

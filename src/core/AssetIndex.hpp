#pragma once

// THE FILE LIST OF A FOLDER THAT CANNOT BE LISTED (HU12, ARCHITECTURE.md 8ac).
//
// An APK's assets can be opened by name, but AAssetDir lists a folder's files only, never its folders. So `SupersonicPack index` (core/PackTool.hpp) writes
// supersonic.assetindex, one logical path a line, into the folder that becomes the APK's assets, and the Android source (platform/android) lists and stats folders
// from it. Pure, so it is tested on every machine.

#include <cstddef>
#include <string>
#include <vector>

namespace Supersonic {

class AssetIndex {
public:
    // One logical path a line ('\n', a '\r' before it dropped, empty lines skipped, a path named twice taken once). False with `error`, and `out` empty, for a line
    // that is not a logical path or a file that is also a folder.
    static bool Parse(const std::string& text, AssetIndex& out, std::string& error);

    bool HasFile(const std::string& logical) const;
    bool HasFolder(const std::string& logical) const;   // "" is the root, always there
    // The files directly in `folder`, or every file below it, sorted by bytes.
    void ListFiles(const std::string& folder, bool recursive, std::vector<std::string>& out) const;
    std::size_t size() const { return m_paths.size(); }

private:
    std::vector<std::string> m_paths;   // sorted by bytes, each once
};

} // namespace Supersonic

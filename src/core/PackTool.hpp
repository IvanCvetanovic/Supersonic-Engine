#pragma once

// THE PACK TOOL'S LOGIC (HU12, ARCHITECTURE.md 8ac): what `SupersonicPack` does, in the library so that a suite runs it and the packager shares it.
//
//   SupersonicPack create <pack> <root> [<subtree>...]   every file under root (or under each subtree of it), by its path relative to root
//   SupersonicPack list <pack>                           size, CRC-32 and path of each file
//   SupersonicPack verify <pack>                         reads every file and checks its CRC-32
//   SupersonicPack index <root> [<subtree>...]           writes root/supersonic.assetindex, the list of files an APK's listing needs
//
// A link to a file or a folder is what it holds, as in a package; a link loop or a link to nothing fails. Exit status 0 done, 1 failed (nothing written over), 2 a usage error.

#include <filesystem>
#include <ostream>
#include <string>
#include <vector>

#include "core/PackFile.hpp"

namespace Supersonic {

// Beside the assets in an APK: one logical path per line, sorted by bytes (platform/android/AndroidAssetSource.hpp).
inline constexpr const char* kAssetIndexName = "supersonic.assetindex";

// The files of `root`, or of each of `subtrees` in it, as a pack would name them, sorted by bytes. A file at `skip` (the pack being written, when it is inside the root)
// and the index file are left out. False with `error` for a root or a subtree that is not a folder, a subtree that is not a logical path, a file name no pack can hold,
// a link loop, or an entry that is not a file or a folder.
bool CollectPackInputs(const std::filesystem::path& root, const std::vector<std::string>& subtrees, const std::filesystem::path& skip,
                       std::vector<PackInput>& out, std::string& error);

// `args` without the program's name. The exit status.
int RunPackTool(const std::vector<std::string>& args, std::ostream& out, std::ostream& err);

} // namespace Supersonic

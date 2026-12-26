#pragma once

// Export presets: what a package of a project holds and where it goes, said in a file (export_presets.json at the project
// root) rather than in the packager's source.
//
// The file is read STRICTLY. A key nobody knows, a value of the wrong JSON type, a key said twice or a rule below broken is
// an error that names the preset, never a default quietly taken: a preset that silently meant something else ships the wrong
// files, and the person finds out when somebody else runs the folder.
//
//     { "Version": 1,
//       "Presets": [
//         { "Name": "Release", "Output": "dist/Release", "Platform": "linux",
//           "StartupScene": "assets/scenes/MainScene.scene", "Title": "My Game",
//           "Width": 1280, "Height": 720, "Fullscreen": false,
//           "InputMap": "assets/input/default.inputmap", "Fonts": "assets/fonts/fonts.json",
//           "Trees": ["shaders", "scenes", "textures"], "Exclude": ["assets/shaders/**/*.frag"],
//           "Executable": "build/Release/MyGame", "Libraries": "build/Release",
//           "CopyLibraries": true, "WriteManifest": true, "RequireTrees": false, "Notices": true,
//           "Pack": "game.sspk" } ] }
//
// "Pack" (HU12) names one file beside the program that holds what would otherwise be loose under assets/ and cache/ (core/PackFile.hpp).
//
// Every path in it is RELATIVE to the project root, with '/' separators, so that the file means the same on every machine
// that has the project. It holds nothing but data: the editor's Export dialog and the command line read it, and no part of
// it is in the simulation, a scene or a hash.

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Supersonic {

// The asset folders a package holds when nothing says otherwise: what "Package Standalone Game" has always copied, and what a
// preset with no "Trees" holds. ONE list, used by the packager and the preset, so that the two cannot drift apart.
inline constexpr const char* kDefaultExportTrees[] = {"shaders", "scenes", "textures", "models", "materials",
                                                     "audio",   "prefabs", "branding", "input",   "fonts"};

inline constexpr const char* kExportPresetsFilename = "export_presets.json";
inline constexpr int kExportPresetsVersion = 1;
inline constexpr std::size_t kMaxPresetName = 64;   // bytes

struct ExportPreset {
    std::string name;      // what the dialog and `--preset` name it by; unique, case-sensitive
    std::string output;    // the folder to write, relative to the project root
    std::string platform;  // "windows", "linux" or "macos"; empty is the machine that exports
    std::string startupScene;   // empty: the scene the caller has open
    std::string title;          // empty: the output folder's name
    int width{0};               // both or neither; 0 is not written
    int height{0};
    bool fullscreen{false};
    std::string inputMap;       // empty: the package's game applies no map
    std::string fonts;          // empty: the table that is loaded, else assets/fonts/fonts.json if it is there
    std::vector<std::string> trees;    // folders of assets/; empty is kDefaultExportTrees
    std::vector<std::string> exclude;  // patterns on the path inside the package (MatchExportPattern)
    std::string executable;     // empty: the running program
    std::string libraries;      // empty: the executable's folder
    bool copyLibraries{true};
    bool writeManifest{true};
    bool requireTrees{false};   // a listed tree that is missing refuses the export
    bool notices{true};         // the licence texts in licenses/ (PackageOptions::notices)
    std::string pack;           // a file name: assets/ and cache/ go into that one pack (PackageOptions::packName); empty: loose files

    bool operator==(const ExportPreset&) const = default;
};

// Whether `path` is one a preset, a package manifest or a clean-up may use under the project or the output folder: '/' between
// the parts, no root, no ':' (so no drive letter), no backslash, no control character, and no empty, "." or ".." part. A part
// that is not ASCII is fine. `why` says which rule a refusal broke.
bool IsExportRelativePath(std::string_view path, std::string* why = nullptr);

// The path of a UTF-8 string, and back with '/' separators. Through std::u8string: MSVC reads a narrow string in the ANSI code
// page, and a preset file is UTF-8 whatever the machine's code page is.
std::filesystem::path ExportPathFromUtf8(std::string_view utf8);
std::string ExportPathToUtf8(const std::filesystem::path& path);

// Whether the package-relative `path` ('/' separators) is matched by `pattern`: '*' and '?' stop at '/', "**" does not, and
// "**/" also matches nothing, so "**/*.frag" holds for a .frag at the top as well. '?' is one character, not one byte.
// Case-sensitive, and the whole path must match.
bool MatchExportPattern(std::string_view pattern, std::string_view path);

// Reads the text of an export_presets.json. False with `error` (which names the preset, counted from 0, and the key) when the
// document is not what the header of this file says; `out` is then empty.
bool ParseExportPresets(const std::string& text, std::vector<ExportPreset>& out, std::string& error);

// The text a preset file is written as. A key that holds its default is not written, so a second serialisation of what was
// parsed from the first is byte for byte the same.
std::string SerializeExportPresets(const std::vector<ExportPreset>& presets);

// Whether the file was read, was not there, or is there and cannot be used. "Not there" and "broken" are different answers:
// the dialog offers to create the first and never overwrites the second.
enum class ExportPresetsLoad { Loaded, Missing, Broken };
ExportPresetsLoad LoadExportPresets(const std::filesystem::path& file, std::vector<ExportPreset>& out, std::string& error);

// Writes the file through AtomicFile, so a save that fails leaves the previous one. False with `error`.
bool SaveExportPresets(const std::filesystem::path& file, const std::vector<ExportPreset>& presets, std::string& error);

// The preset a project that has none starts from: "Release" into dist/Release, the ten default trees written out so that
// they can be edited, no excludes, and `InputMap` set only where `projectRoot` holds assets/input/default.inputmap (the map
// the editor applies by convention and a packaged game otherwise does without).
ExportPreset DefaultExportPreset(const std::string& title, const std::string& startupScene,
                                 const std::filesystem::path& projectRoot = ".");

} // namespace Supersonic

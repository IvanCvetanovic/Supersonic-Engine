#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "core/SceneSerializer.hpp"

namespace Supersonic {

// Everything a package is made of and where it goes (X5). Every relative path, `projectRoot` included, is read from the working
// directory; the others are read from `projectRoot`. `strict` is what an export preset runs with; the one-click package runs without it.
struct PackageOptions {
    std::filesystem::path projectRoot{"."};   // assets/, cache/gltf and every relative name resolve here
    std::filesystem::path outputFolder;
    std::filesystem::path executable;         // empty: the running program
    std::filesystem::path libraryFolder;      // empty: the executable's folder
    std::string startupScene;
    std::string title;                        // empty: the output folder's name
    std::string inputMap;
    std::string fontTable;
    std::vector<std::string> fontFiles;
    int width{0};
    int height{0};
    bool fullscreen{false};
    bool copyLibraries{true};
    bool writeManifest{true};
    bool requireTrees{false};
    bool strict{false};                       // the refusals below, the marker and package.manifest.json
    std::vector<std::string> trees;           // folders of assets/; empty: the default ten (kDefaultExportTrees)
    std::vector<std::string> excludes;        // MatchExportPattern on the path inside the package; the notices are never left out by it

    // The licence texts (S33): LICENSE, THIRD_PARTY_LICENSES.md and the files of licences/ go to licenses/ in the package. They come from `noticesRoot`
    // when it is set, else from the engine checkout the build names (ConfiguredAssetRoot), else from the project root, and only from a folder that
    // holds licences/index.tsv: a game's own LICENSE never ships as the engine's. No such folder, or a file the index names that is not there, is a
    // Partial result that says so.
    bool notices{true};
    std::filesystem::path noticesRoot;

    // HU12: when not empty, everything that would be a loose file under assets/ or cache/ goes into one pack of this name beside the program, and game.manifest
    // says "Pack". A plain file name (GameRuntime::IsPackName).
    std::string packName;
};

// One file of a package: its place in the folder ('/' separators), its size and "fnv1a64:<16 hex>" of its bytes.
struct PackagedFile {
    std::string path;
    std::uint64_t bytes{0};
    std::string hash;
};

struct PackageReport {
    enum class Status { Packaged, Partial, Refused };   // Refused: nothing was written
    Status status{Status::Refused};
    std::string folder;                                 // the output folder, absolute
    std::string message;                                // what the editor's status bar says
    std::vector<PackagedFile> files;                    // everything written, sorted by path, byte order
    std::uint64_t bytes{0};
    std::vector<std::string> skipped;                   // trees that are not there, as package paths
    std::vector<std::string> notes;                     // what went wrong; a refusal's or a partial result's reason first
};

class GamePackager {
public:
    // Plans the whole package from what is on the disk (writing nothing, and making every refusal it can), then writes it.
    //
    // Refusals. The first two hold always: the executable is missing; the output folder cannot be made. The others only when
    // `strict`: the output is empty, is the project root, is or lies inside its assets/, src/ or cache/gltf/, or is the
    // executable's or the library folder; a named library folder is not there; the output exists, is not empty and holds no
    // package.manifest.json of ours; (with writeManifest) no startup scene, or a scene, input map, font table or face that is
    // not among the files to be packaged (an exclude that drops one is refused this way); requireTrees and a tree missing;
    // nothing to go under assets/shaders/, without which the packaged program would not take the folder for its own; a link loop.
    //
    // The game.manifest it writes is made from the options, except SkinPaletteMatrices, which is read from the project's own game.manifest
    // (at projectRoot, only one that says "Game": true): no preset and no one-click option can say it.
    //
    // A strict export also writes package.manifest.json at the top of the folder: every file it wrote except itself, with its
    // size and hash, and no time, path or host name, so two exports of the same files give the same bytes. It is written first
    // with "Complete": false and at the end with true. A file the last one listed and this one does not write is removed, a
    // regular file only, never through a link; one that was never listed (a log, a save) is left alone.
    static PackageReport Package(const PackageOptions& options);

    // Locates the running executable rather than guessing a build layout, and
    // reports failure instead of printing SUCCESS over an empty folder.
    // startupScene is the scene the packaged game boots. It used to be a
    // literal in the .cpp, so "package the current scene" shipped whatever was
    // last written to MainScene.scene no matter which scene was open - and said
    // it had succeeded.
    static SerializationResult PackageStandaloneGame(const std::string& outputFolder,
                                                     const std::string& startupScene);

    // Whether a library beside the executable is the script plugin: its stem is exactly GameScripts, so a hot-reload copy of it is not.
    static bool IsScriptPlugin(const std::filesystem::path& library);
};

} // namespace Supersonic

#include "editor/GamePackager.hpp"

#include "core/StringTable.hpp"
#include "core/AtomicFile.hpp"
#include "core/ExportPreset.hpp"
#include "core/AssetIO.hpp"
#include "core/GameRuntime.hpp"
#include "core/PackFile.hpp"
#include "core/Json.hpp"
#include "core/JsonWriter.hpp"
#include "core/UIFonts.hpp"
#include "platform/ExecutablePath.hpp"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <system_error>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace Supersonic {

namespace {

// How deep below a tree's folder a package follows. An asset tree is a handful deep; this is what stands between a link into a folder above it and a
// walk that never ends (which is caught by identity first).
constexpr int kMaxTreeDepth = 32;

constexpr const char* kConventionalFontTable = "assets/fonts/fonts.json";

// One file to write, from where, to its place in the package.
struct Item {
    fs::path source;
    std::string to;   // '/' separators, UTF-8
};

// One asset tree (or cache/gltf, or the files the project names by hand): what it holds, and what is wrong with it.
struct Group {
    std::string skipNote;                   // " (skipped missing assets/audio)"
    std::vector<std::string> directories;   // package paths, made even when empty, as a recursive copy makes them
    std::vector<Item> files;
    std::vector<std::string> problems;      // each as " (...)"; a strict export refuses on them, a plain one says them
};

// The `relative` name as a path under `root`. A root of "." is left out of the path, so that the names a package is made of are the ones it was given.
fs::path resolveIn(const fs::path& root, const fs::path& relative) {
    if (relative.is_absolute() || root.empty() || root == fs::path(".")) return relative;
    return root / relative;
}

// The text of a path in a message: what the plain package has always said, and UTF-8 for a preset's, which a status bar and a JSON line can show.
std::string shown(const fs::path& path, bool strict) {
    if (strict) return ExportPathToUtf8(path);
    try {
        return path.string();
    } catch (const std::exception&) {
        return ExportPathToUtf8(path);   // a name the system's code page cannot hold
    }
}

std::string nameOf(const std::string& named) {
    return ExportPathToUtf8(fs::path(named).lexically_normal());
}

// A name as the manifest holds it: the narrow string the runtime opens it with (the code page on Windows), as StartupScene is written. Not nameOf, which is
// the package's UTF-8.
std::string manifestNameOf(const std::string& named) {
    return fs::path(named).lexically_normal().generic_string();
}

void walkTree(const fs::path& folder, const std::string& at, std::vector<fs::path>& chain, Group& group) {
    std::error_code ec;
    std::vector<fs::path> entries;
    for (auto it = fs::directory_iterator(folder, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        entries.push_back(it->path());
    }
    if (ec) group.problems.push_back(" (could not read " + at + ": " + ec.message() + ")");
    std::sort(entries.begin(), entries.end());

    for (const fs::path& entry : entries) {
        const std::string to = at + "/" + ExportPathToUtf8(entry.filename());
        std::error_code statError;
        // Follows links, as a recursive copy does: a linked file or folder is packaged as what it holds.
        const fs::file_status status = fs::status(entry, statError);
        if (fs::is_directory(status)) {
            if (static_cast<int>(chain.size()) > kMaxTreeDepth) {
                group.problems.push_back(" (folders nested too deep at " + to + ")");
                continue;
            }
            // By identity, not by name: two folders linked into each other grow without bound while only their depth is watched.
            const bool loop = std::any_of(chain.begin(), chain.end(), [&](const fs::path& above) {
                std::error_code same;
                return fs::equivalent(entry, above, same);
            });
            if (loop) {
                group.problems.push_back(" (a link loop at " + to + ")");
                continue;
            }
            group.directories.push_back(to);
            chain.push_back(entry);
            walkTree(entry, to, chain, group);
            chain.pop_back();
        } else if (fs::is_regular_file(status)) {
            group.files.push_back({entry, to});
        } else {
            group.problems.push_back(" (cannot copy " + to + ": it is not a file or a folder)");
        }
    }
}

// A folder under the project root, walked. One that is not there is noted, not an error.
Group planTree(const fs::path& root, const fs::path& relative) {
    Group group;
    const fs::path from = resolveIn(root, relative);
    const std::string at = ExportPathToUtf8(relative);
    std::error_code ec;
    if (!fs::exists(from, ec)) {
        std::string named = at;
        try {
            named = relative.string();   // as the plain package has always said it
        } catch (const std::exception&) {
        }
        group.skipNote = " (skipped missing " + named + ")";
        return group;
    }
    if (!fs::is_directory(from, ec)) {
        group.problems.push_back(" (failed copying " + at + ": it is not a folder)");
        return group;
    }
    group.directories.push_back(at);
    std::vector<fs::path> chain{from};
    walkTree(from, at, chain, group);
    return group;
}

// A file the project names (the input map, the font table, a face), to the same place under the output. A path outside assets/ is not shipped, and the
// note says so: a game that starts without the face it was authored with would otherwise look like a game with the wrong font.
bool planNamed(const fs::path& root, const std::string& named, const char* what, Group& group) {
    const fs::path relative = fs::path(named).lexically_normal();
    const std::string text = ExportPathToUtf8(relative);
    if (relative.is_absolute() || text.rfind("assets/", 0) != 0) {
        group.problems.push_back(std::string(" (the ") + what + " '" + named + "' is not under assets/, so it was not packaged)");
        return false;
    }
    const fs::path source = resolveIn(root, relative);
    std::error_code ec;
    if (!fs::is_regular_file(source, ec)) {
        group.problems.push_back(std::string(" (the ") + what + " '" + named + "' is not there, so it was not packaged)");
        return false;
    }
    group.files.push_back({source, text});
    return true;
}

// Every data asset and its identity, wherever it is under assets/ (HU16): a component's reference names one by its place, and the trees an export lists were
// written before there were any. Nothing else in such a folder is taken, and what else is wrong there is not this export's business.
Group planDataAssets(const fs::path& root) {
    std::error_code ec;
    if (!fs::is_directory(resolveIn(root, "assets"), ec)) return {};
    Group group = planTree(root, "assets");
    const auto dataAsset = [](const std::string& path) { return path.ends_with(".dataasset") || path.ends_with(".dataasset.meta"); };
    std::erase_if(group.files, [&](const Item& item) { return !dataAsset(item.to); });
    std::erase_if(group.problems, [](const std::string& problem) { return problem.find(".dataasset") == std::string::npos; });
    group.directories.clear();
    return group;
}

// The project's own game.manifest, at its root, or an empty one. A file that does not say "Game": true is not read, as at run time.
GameManifest projectManifest(const fs::path& root) {
    std::ifstream file(resolveIn(root, GameRuntime::kManifestFilename), std::ios::binary);
    if (!file.is_open()) return GameManifest{};
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return GameRuntime::Parse(text);
}

// The string tables a game shows its keys in (HU4): the project's manifest names a folder, or assets/lang holds tables of the engine's. A game with none reports
// nothing, so that a package of a project without tables is the one it always was. `manifestStrings` is set when the package's manifest has to name the folder,
// and `tablesAt` to the folder, in the package's spelling, when there are tables to read.
Group planStrings(const fs::path& root, std::string& manifestStrings, std::string& tablesAt) {
    const GameManifest manifest = projectManifest(root);
    const std::string folder = GameRuntime::ResolveStringsFolder(
        manifest, std::string(),
        [&root](const std::string& path) {
            std::error_code ec;
            return fs::exists(resolveIn(root, fs::path(path)), ec);
        },
        [&root](const std::string& path) { return StringTable::IsTableFile(resolveIn(root, fs::path(path)).string()); });
    if (folder.empty()) return {};
    const fs::path relative = fs::path(folder).lexically_normal();
    const std::string at = ExportPathToUtf8(relative);
    Group group;
    if (relative.is_absolute() || at.rfind("assets/", 0) != 0) {
        group.problems.push_back(" (the string table folder '" + folder + "' is not under assets/, so it was not packaged)");
        return group;
    }
    group = planTree(root, relative);
    if (!group.skipNote.empty()) {
        group.skipNote.clear();
        group.problems.push_back(" (the string table folder '" + folder + "' is not there, so it was not packaged)");
        return group;
    }
    if (nameOf(folder) != GameRuntime::kConventionalStringsFolder) manifestStrings = manifestNameOf(folder);
    tablesAt = nameOf(folder);
    return group;
}

// The tables as the game will read them (StringTable::LoadFolder: every *.json directly in the folder, one table a language), from the files the package will hold.
// "" when they are right, else the first file that is not: a game whose tables cannot be read stops at startup.
std::string tableProblem(const fs::path& root, const std::string& folder, const std::set<std::string>& planned) {
    StringTable table;
    const std::string under = folder + "/";
    for (const std::string& path : planned) {
        if (path.rfind(under, 0) != 0 || path.find('/', under.size()) != std::string::npos) continue;
        const fs::path relative = ExportPathFromUtf8(path);
        if (relative.extension() != ".json") continue;
        std::ifstream file(resolveIn(root, relative), std::ios::binary);
        std::string problem = "it cannot be opened";
        if (file.is_open()) {
            const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            (void)table.Add(text, problem);
        }
        if (!problem.empty()) return path.substr(under.size()) + ": " + problem;
    }
    return {};
}

// The joint palette size (HK1) the project's own game.manifest, at its root, asks for, else the default, and which way its HUD reads (HU5: projectUiDirection).
// They are the manifest keys neither an export preset nor the one-click package can say, so a package would otherwise lose them without a word; every other key is
// what the caller asked for. A file that does not say "Game": true is not read, as at run time.
std::uint32_t projectPaletteMatrices(const fs::path& root) { return projectManifest(root).skinPaletteMatrices; }
std::string projectUiDirection(const fs::path& root) { return projectManifest(root).uiDirection; }

// Whether `path` (which need not exist) is `folder`, or, unless `itself`, lies inside it: comparing what the folders ARE and never their spelling.
bool isWithin(const fs::path& path, const fs::path& folder, bool itself) {
    std::error_code ec;
    fs::path at = fs::weakly_canonical(fs::absolute(path, ec), ec);
    if (ec || at.empty()) at = fs::absolute(path, ec);
    while (true) {
        std::error_code same;
        if (fs::equivalent(at, folder, same)) return true;
        const fs::path parent = at.parent_path();
        if (itself || parent.empty() || parent == at) return false;
        at = parent;
    }
}

constexpr const char* kPackageManifest = "package.manifest.json";

// What a folder's package manifest says it is: nothing to go by, a manifest of ours with the paths it lists, or one a newer engine wrote.
enum class Previous { NotOurs, Ours, Newer };

Previous readPreviousExport(const fs::path& folder, std::vector<std::string>& paths) {
    std::ifstream file(folder / kPackageManifest, std::ios::binary);
    if (!file.is_open()) return Previous::NotOurs;
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    Json::Parser parser(text);
    Json::Value root;
    if (!parser.Parse(root) || !root.IsObject() || root["Generator"].AsString() != "SupersonicEngine") return Previous::NotOurs;
    const double version = root["Version"].AsNumber();
    if (version > 1.0) return Previous::Newer;
    if (version != 1.0) return Previous::NotOurs;
    for (const Json::Value& entry : root["Files"].AsArray()) paths.push_back(entry["Path"].AsString());
    return Previous::Ours;
}

// Removes a file an earlier export wrote at `path` (a path in the folder, checked), and only that: a regular file, never reached through a link or a
// junction (MSVC calls a junction its own type, so the test is "is a real folder"). Then the folders it leaves empty. False when it is there and cannot go.
bool removeStale(const fs::path& out, const std::string& path, std::string& problem) {
    if (!IsExportRelativePath(path)) return true;
    const fs::path relative = ExportPathFromUtf8(path);
    std::error_code ec;
    fs::path at = out;
    std::vector<fs::path> folders;
    for (auto part = relative.begin(); part != relative.end(); ++part) {
        at /= *part;
        if (std::next(part) == relative.end()) break;
        if (fs::symlink_status(at, ec).type() != fs::file_type::directory) return true;
        folders.push_back(at);
    }
    if (fs::symlink_status(at, ec).type() != fs::file_type::regular) return true;
    fs::remove(at, ec);
    if (ec) {
        problem = " (could not remove " + path + ": " + ec.message() + ")";
        return false;
    }
    for (auto folder = folders.rbegin(); folder != folders.rend(); ++folder) {
        std::error_code emptied;
        if (!fs::is_empty(*folder, emptied) || emptied || !fs::remove(*folder, emptied)) break;
    }
    return true;
}

// The text of a package manifest. No time, no host name, no absolute path and no engine version, so that two exports of the same files are the same
// bytes. `complete` false lists only the paths: what an export that stops half way may have written, and what it was going to.
std::string packageManifestText(const std::vector<PackagedFile>& files, bool complete) {
    Json::Writer writer;
    writer.BeginObject();
    writer.Key("Generator").String("SupersonicEngine");
    writer.Key("Version").Int(1);
    writer.Key("Complete").Bool(complete);
    writer.Key("Files").BeginArray();
    for (const PackagedFile& file : files) {
        writer.BeginObject();
        writer.Key("Path").String(file.path);
        if (complete) {
            writer.Key("Size").Int(static_cast<long long>(file.bytes));
            writer.Key("Hash").String(file.hash);
        }
        writer.EndObject();
    }
    writer.EndArray();
    writer.EndObject();
    return writer.Take();
}

// ASCII lower case, for names a file system may match without case.
std::string lowered(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

// Why the output folder of a strict export may not be written, or "" when it may.
std::string outputRefusal(const PackageOptions& options, const fs::path& out, const fs::path& executable, const fs::path& libraries,
                          std::vector<std::string>& previous) {
    if (options.outputFolder.empty()) return "the output folder is empty";
    const std::string where = "the output folder " + ExportPathToUtf8(out);
    const fs::path root = options.projectRoot.empty() ? fs::path(".") : options.projectRoot;

    std::error_code ec;
    if (isWithin(out, root, true)) return where + " is the project root";
    for (const char* source : {"assets", "src", "cache/gltf"}) {
        if (isWithin(out, root / source, false)) return where + " is inside the project's " + source + "/";
    }
    const fs::path programFolder = executable.parent_path().empty() ? fs::path(".") : executable.parent_path();
    if (isWithin(out, programFolder, true)) return where + " is the program's own folder";
    if (!libraries.empty() && isWithin(out, libraries, true)) return where + " is the library folder";

    if (fs::is_directory(out, ec) && !fs::is_empty(out, ec)) {
        const Previous found = readPreviousExport(out, previous);
        if (found == Previous::Newer) return ExportPathToUtf8(out / kPackageManifest) + " was written by a newer engine";
        if (found == Previous::NotOurs) {
            return ExportPathToUtf8(out) + " is not empty and holds no package.manifest.json of ours: delete it or choose another folder";
        }
    }
    return {};
}

// FNV-1a of the file's bytes, as AssetDatabase::HashFile computes it (0 for a file that cannot be read). Over a path and not a narrow name, so that a
// folder whose name the system's code page cannot hold hashes too.
std::uint64_t hashOf(const fs::path& file) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream.is_open()) return 0;
    std::uint64_t hash = 1469598103934665603ull;
    char buffer[64 * 1024];
    while (stream.read(buffer, sizeof(buffer)) || stream.gcount() > 0) {
        for (std::streamsize i = 0; i < stream.gcount(); ++i) {
            hash ^= static_cast<unsigned char>(buffer[i]);
            hash *= 1099511628211ull;
        }
    }
    return hash == 0 ? 1 : hash;
}

std::string hashText(std::uint64_t hash) {
    char text[32];
    std::snprintf(text, sizeof(text), "fnv1a64:%016llx", static_cast<unsigned long long>(hash));
    return text;
}

// `text` written to `file` through AtomicFile, so a failure leaves what was there. AtomicFile takes a narrow name; a folder whose name the system's code
// page cannot hold (Windows only) is written directly, as the plain package always wrote it.
bool writeText(const fs::path& file, const std::string& text, bool binary) {
    std::string narrow;
    try {
        narrow = file.string();
    } catch (const std::exception&) {
        std::ofstream direct(file, binary ? std::ios::out | std::ios::binary : std::ios::out);
        direct << text;
        direct.close();
        return !direct.fail();
    }
    AtomicFile atomic(narrow, binary);
    if (!atomic.IsOpen()) return false;
    atomic.Stream() << text;
    return atomic.Commit();
}

PackageReport refuse(PackageReport report, const std::string& reason, const std::string& message) {
    report.status = PackageReport::Status::Refused;
    report.message = message.empty() ? "Nothing was packaged: " + reason : message;
    report.notes.insert(report.notes.begin(), reason);
    return report;
}

// The licence texts (S33): LICENSE, THIRD_PARTY_LICENSES.md and the files of licences/, to licenses/ in the package. They come from the folder
// named, else the engine checkout the build names, else the project root, and only from one that holds licences/index.tsv, so that a game's own
// LICENSE is never shipped as the engine's. What is missing is a problem of the group, which makes the package partial.
Group planNotices(const fs::path& root, const fs::path& named) {
    Group group;
    const fs::path index = fs::path("licences") / "index.tsv";
    std::error_code ec;

    const std::vector<fs::path> candidates = named.empty() ? std::vector<fs::path>{ConfiguredAssetRoot(), root}
                                                           : std::vector<fs::path>{resolveIn(root, named)};
    fs::path from;
    for (const fs::path& candidate : candidates) {
        if (!candidate.empty() && fs::is_regular_file(candidate / index, ec)) {
            from = candidate;
            break;
        }
    }
    if (from.empty()) {
        group.problems.push_back(" (no third-party notices: there is no licences/index.tsv in " + ExportPathToUtf8(candidates.back()) + ")");
        return group;
    }
    const auto missing = [&](const std::string& name) {
        group.problems.push_back(" (no third-party notices file " + name + " in " + ExportPathToUtf8(from) + ")");
    };

    // Every file the index says it makes.
    std::set<std::string> listed;
    std::ifstream in(from / index, std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        while (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && line.front() != '#') listed.insert(line.substr(0, line.find('\t')));
    }
    for (const std::string& name : listed) {
        if (!fs::is_regular_file(from / "licences" / ExportPathFromUtf8(name), ec)) missing("licences/" + name);
    }

    for (const char* top : {"LICENSE", "THIRD_PARTY_LICENSES.md"}) {
        if (fs::is_regular_file(from / top, ec)) group.files.push_back({from / top, std::string("licenses/") + top});
        else missing(top);
    }
    std::vector<fs::path> texts;
    for (auto it = fs::directory_iterator(from / "licences", ec); it != fs::directory_iterator() && !ec; it.increment(ec)) {
        std::error_code entryError;
        if (it->is_regular_file(entryError) && !entryError) texts.push_back(it->path());
    }
    std::sort(texts.begin(), texts.end());
    for (const fs::path& text : texts) group.files.push_back({text, "licenses/" + ExportPathToUtf8(text.filename())});
    return group;
}

} // namespace

bool GamePackager::IsScriptPlugin(const std::filesystem::path& library) {
    return library.stem() == "GameScripts";
}

PackageReport GamePackager::Package(const PackageOptions& options) {
    PackageReport report;
    std::error_code ec;
    const bool strict = options.strict;
    const fs::path root = options.projectRoot.empty() ? fs::path(".") : options.projectRoot;

    // ---- The plan: what will be written, read from the disk. Nothing is written until every refusal has had its say. ----

    const fs::path exe = options.executable.empty() ? ExecutablePath() : resolveIn(root, options.executable);
    if (exe.empty() || !fs::exists(exe, ec)) {
        const std::string reason = options.executable.empty() ? std::string("Could not locate the running executable")
                                                              : "Could not find the executable " + shown(exe, strict);
        return refuse(report, reason, reason + "; nothing was packaged.");
    }
    const fs::path out = resolveIn(root, options.outputFolder);
    const fs::path libraryFolder = options.libraryFolder.empty() ? exe.parent_path() : resolveIn(root, options.libraryFolder);

    std::vector<std::string> previous;   // the paths an earlier export into this folder listed
    if (strict) {
        const std::string why = outputRefusal(options, out, exe, options.libraryFolder.empty() ? fs::path() : libraryFolder, previous);
        if (!why.empty()) return refuse(report, why, {});
        if (!options.libraryFolder.empty() && !fs::is_directory(libraryFolder, ec)) {
            return refuse(report, "the library folder " + ExportPathToUtf8(libraryFolder) + " is not there", {});
        }
    }

    // Any runtime libraries sitting beside the program. Stepped with the error_code overload: the range-for increments through the throwing one, so an
    // entry that cannot be stat'd (a file removed mid-walk, a broken permission) took the whole packaging run - and the editor - down.
    std::vector<fs::path> libraries;
    if (options.copyLibraries) {
        for (auto it = fs::directory_iterator(libraryFolder.empty() ? fs::path(".") : libraryFolder, ec);
             it != fs::directory_iterator() && !ec; it.increment(ec)) {
            std::error_code entryError;
            if (!it->is_regular_file(entryError) || entryError) continue;
            const fs::path& p = it->path();
            const std::string ext = p.extension().string();
            if (ext != ".dll" && ext != ".so" && ext != ".dylib") continue;
            // Hot reload works by loading a numbered copy of the script plugin, so a build tree accumulates GameScripts.loaded1.dll and friends. Those
            // are scratch files; shipping them puts a stale copy of the game's scripts in the release folder.
            if (p.stem().string().find(".loaded") != std::string::npos) continue;
            libraries.push_back(p);
        }
        std::sort(libraries.begin(), libraries.end());
        ec.clear();
    }

    // Everything a scene can reference, not just shaders and scenes. A packaged game used to start with no textures, no models, no audio, no materials
    // and no prefabs - every one of which a scene file names by path and expects to find.
    std::vector<std::string> trees = options.trees;
    if (trees.empty()) trees.assign(std::begin(kDefaultExportTrees), std::end(kDefaultExportTrees));

    std::vector<Group> groups;
    std::vector<std::string> missingTrees;
    for (const std::string& tree : trees) {
        groups.push_back(planTree(root, fs::path("assets") / tree));
        if (!groups.back().skipNote.empty()) {
            report.skipped.push_back(ExportPathToUtf8(fs::path("assets") / tree));
            missingTrees.push_back(report.skipped.back());
        }
    }

    // Textures extracted out of .glb files. These are not under assets/ - they are generated, so they live in the gitignored cache - but a scene that
    // uses an embedded texture serialises a cache/gltf/... path into its material, and the game will look for exactly that path beside its own
    // executable.
    //
    // The game can regenerate them: the .glb ships, and the mesh resolves before the texture does. But only if the install directory is WRITABLE, and a
    // game installed under Program Files is not - at which point the extraction fails and TextureRegistry caches the failure as a checkerboard,
    // permanently. Shipping them costs a few kilobytes and makes the packaged folder work without needing to write to itself.
    groups.push_back(planTree(root, fs::path("cache") / "gltf"));
    if (!groups.back().skipNote.empty()) report.skipped.push_back("cache/gltf");

    groups.push_back(planDataAssets(root));

    // The files the project names: the input map, and the UI font table the editor loaded with the faces it names (S13), or a packaged game starts
    // without them and every label falls back to the default font (and the folder would look right to anyone who never saw the original).
    Group named;
    std::string manifestInputMap;
    std::string manifestFontTable;
    if (!options.inputMap.empty() && planNamed(root, options.inputMap, "input map", named)) {
        manifestInputMap = manifestNameOf(options.inputMap);
    }
    if (!options.fontTable.empty() && planNamed(root, options.fontTable, "font file", named)) {
        // assets/fonts is copied above; a table anywhere else under assets/ is named in the manifest, or the runtime would not look for it.
        if (nameOf(options.fontTable) != kConventionalFontTable) manifestFontTable = manifestNameOf(options.fontTable);
        for (const std::string& face : options.fontFiles) planNamed(root, face, "font file", named);
    }
    groups.push_back(std::move(named));
    std::string manifestStrings;
    std::string tablesAt;
    groups.push_back(planStrings(root, manifestStrings, tablesAt));

    // Excludes drop files from the trees and cache/gltf (and from the named files, which live in them), never the program, the libraries or the manifest.
    std::set<std::string> planned;
    for (Group& group : groups) {
        std::erase_if(group.files, [&](const Item& item) {
            return std::any_of(options.excludes.begin(), options.excludes.end(),
                               [&](const std::string& pattern) { return MatchExportPattern(pattern, item.to); });
        });
        // A named file a tree already holds is copied once.
        std::erase_if(group.files, [&](const Item& item) { return !planned.insert(item.to).second; });
    }

    if (!tablesAt.empty()) {
        const std::string problem = tableProblem(root, tablesAt, planned);
        if (!problem.empty()) groups.back().problems.push_back(" (the string tables cannot be read: " + problem + ")");
    }

    if (strict) {
        if (options.requireTrees && !missingTrees.empty()) {
            return refuse(report, missingTrees.front() + " is not there, and the export requires every tree it lists", {});
        }
        for (const Group& group : groups) {
            if (group.problems.empty()) continue;
            const std::string& problem = group.problems.front();   // " (...)", as a plain package's message puts it
            return refuse(report, problem.substr(2, problem.size() - 3), {});
        }
        // What the manifest names must be in the folder.
        std::vector<std::pair<const char*, std::string>> wanted;
        if (options.writeManifest) {
            if (options.startupScene.empty()) return refuse(report, "there is no startup scene to package", {});
            wanted.push_back({"startup scene", options.startupScene});
        }
        wanted.push_back({"input map", options.inputMap});
        wanted.push_back({"font table", options.fontTable});
        if (!options.fontTable.empty()) {
            for (const std::string& face : options.fontFiles) wanted.push_back({"font face", face});
        }
        for (const auto& [what, name] : wanted) {
            if (name.empty() || planned.count(nameOf(name)) != 0) continue;
            return refuse(report, std::string("the ") + what + " " + name + " is not among the files to be packaged", {});
        }
        if (!manifestStrings.empty() && std::none_of(planned.begin(), planned.end(), [&](const std::string& path) { return path.rfind(manifestStrings + "/", 0) == 0; })) {
            return refuse(report, "the string table folder " + manifestStrings + " is not among the files to be packaged", {});
        }
        if (std::none_of(planned.begin(), planned.end(), [](const std::string& path) { return path.rfind("assets/shaders/", 0) == 0; })) {
            return refuse(report, "nothing would be written under assets/shaders/, without which the packaged program does not take the folder for its own",
                          {});
        }
    }

    // After the refusals: a licence text that is missing makes the package partial, it does not refuse it. No exclude reaches them.
    if (options.notices) {
        groups.push_back(planNotices(root, options.noticesRoot));
        for (const Item& item : groups.back().files) planned.insert(item.to);
    }

    // HU12: with a pack, what would be a loose file under assets/ or cache/ goes into the one pack instead. The program, its libraries, the licence texts and the two
    // manifests stay loose.
    std::vector<PackInput> packed;
    if (!options.packName.empty()) {
        std::string why;
        if (!GameRuntime::IsPackName(options.packName, &why)) return refuse(report, "the pack name '" + options.packName + "' is not a plain file name: " + why, {});
        const std::string wanted = lowered(options.packName);
        std::vector<fs::path> beside = libraries;
        beside.push_back(exe);
        for (const fs::path& file : beside) {
            if (lowered(ExportPathToUtf8(file.filename())) == wanted) {
                return refuse(report, "the pack name '" + options.packName + "' is the name of the program or one of its libraries", {});
            }
        }
        const auto inPack = [](const std::string& path) { return path == "assets" || path == "cache" || path.rfind("assets/", 0) == 0 || path.rfind("cache/", 0) == 0; };
        for (Group& group : groups) {
            std::erase_if(group.files, [&](const Item& item) {
                if (!inPack(item.to)) return false;
                packed.push_back({item.to, item.source});
                planned.erase(item.to);
                return true;
            });
            std::erase_if(group.directories, inPack);
        }
        for (const PackInput& input : packed) {
            std::string logical;
            if (!AssetIO::LogicalPath(input.path, logical) || logical != input.path) {
                return refuse(report, "a pack cannot hold the file '" + input.path + "'", {});
            }
        }
        planned.insert(options.packName);
        if (!options.writeManifest) report.notes.push_back("no game.manifest names the pack " + options.packName + ": the program's own manifest must");
    }

    // The marker that stops the copied binary from starting the editor. Without it the packaged folder was an editor that happened to have a game's
    // assets next to it.
    std::string manifestText;
    if (options.writeManifest) {
        GameManifest manifest;
        manifest.isGame = true;
        // The window takes UTF-8, as a preset's Title is, and a folder of an export preset may hold a name no code page does. The one-click keeps the
        // bytes it always wrote: a title names the player's folder.
        manifest.title = !options.title.empty()   ? options.title
                         : out.filename().empty() ? std::string("Supersonic Game")
                         : strict                 ? ExportPathToUtf8(out.filename())
                                                  : out.filename().string();
        manifest.startupScene = options.startupScene;
        manifest.width = static_cast<std::uint32_t>(options.width > 0 ? options.width : 0);
        manifest.height = static_cast<std::uint32_t>(options.height > 0 ? options.height : 0);
        manifest.fullscreen = options.fullscreen;
        manifest.inputMap = manifestInputMap;
        manifest.fontTable = manifestFontTable;
        manifest.strings = manifestStrings;
        manifest.pack = options.packName;
        manifest.skinPaletteMatrices = projectPaletteMatrices(root);
        manifest.uiDirection = projectUiDirection(root);
        // A packaged game loads the script plugin only when its manifest asks (S30), so the packager asks when it ships one.
        manifest.scriptPlugin = std::any_of(libraries.begin(), libraries.end(), [](const fs::path& library) { return IsScriptPlugin(library); });
        manifestText = GameRuntime::Serialize(manifest);
    }

    // ---- The execution. ---------------------------------------------------------------------------------------------------

    fs::create_directories(out, ec);
    if (ec) {
        const std::string reason = "Could not create " + shown(out, strict) + ": " + ec.message();
        return refuse(report, reason, reason);
    }
    report.folder = ExportPathToUtf8(fs::absolute(out, ec));

    std::string note;
    bool ok = true;
    std::vector<std::string> written;   // package paths
    const auto failed = [&](const std::string& problem) {
        ok = false;
        note += problem;
        report.notes.push_back(problem.substr(2, problem.size() - 3));
    };
    // What was written, read back: its size and its hash. On every return past here, an early partial one too (the report's "files" is everything written).
    const auto inventory = [&] {
        std::sort(written.begin(), written.end());
        for (const std::string& path : written) {
            const fs::path file = out / ExportPathFromUtf8(path);
            std::error_code sizeError;
            const std::uintmax_t size = fs::file_size(file, sizeError);
            const std::uint64_t hash = hashOf(file);
            if (sizeError || hash == 0) {
                failed(" (could not read back " + path + ")");
                continue;
            }
            report.files.push_back({path, static_cast<std::uint64_t>(size), hashText(hash)});
            report.bytes += static_cast<std::uint64_t>(size);
        }
    };
    const auto partial = [&](const std::string& message) {
        inventory();
        report.status = PackageReport::Status::Partial;
        report.message = message;
        report.notes.insert(report.notes.begin(), message);
        return report;
    };

    // The marker goes first, saying the export is not complete and listing what the last one wrote and what this one means to, so that an export that
    // stops half way is still "ours" and can be run again. Then what the last one wrote and this one does not is removed - BEFORE anything is written,
    // so that a file that became a folder is no obstacle, and a name that differs only in case (one file, on a disk that ignores it) is written again.
    if (strict) {
        std::set<std::string> meant(planned.begin(), planned.end());
        meant.insert(ExportPathToUtf8(exe.filename()));
        for (const fs::path& library : libraries) meant.insert(ExportPathToUtf8(library.filename()));
        if (options.writeManifest) meant.insert(GameRuntime::kManifestFilename);
        std::set<std::string> listed = meant;
        listed.insert(previous.begin(), previous.end());
        listed.erase(kPackageManifest);
        std::vector<PackagedFile> pending;
        for (const std::string& path : listed) pending.push_back({path, 0, {}});
        if (!writeText(out / kPackageManifest, packageManifestText(pending, false), /*binary=*/true)) {
            const std::string reason = "Could not write " + std::string(kPackageManifest) + " to " + shown(out, strict);
            return refuse(report, reason, reason);
        }
        for (const std::string& path : previous) {
            std::string problem;
            if (meant.count(path) == 0 && path != kPackageManifest && !removeStale(out, path, problem)) failed(problem);
        }
    }

    // The program. Without it the output folder is unrunnable, which is exactly what an unconditional "SUCCESS!" concealed.
    fs::copy_file(exe, out / exe.filename(), fs::copy_options::overwrite_existing, ec);
    if (ec) return partial("Failed to copy " + shown(exe.filename(), strict) + ": " + ec.message());
    written.push_back(ExportPathToUtf8(exe.filename()));

    for (const fs::path& library : libraries) {
        std::error_code copyError;
        fs::copy_file(library, out / library.filename(), fs::copy_options::overwrite_existing, copyError);
        // Reported, not fatal, and not silent: a game whose script plugin failed to copy, the one library it cannot run without, is a partial package.
        if (copyError) failed(" (failed copying " + shown(library.filename(), strict) + ": " + copyError.message() + ")");
        else written.push_back(ExportPathToUtf8(library.filename()));
    }

    for (const Group& group : groups) {
        note += group.skipNote;
        for (const std::string& problem : group.problems) failed(problem);
        for (const std::string& directory : group.directories) {
            std::error_code dirError;
            fs::create_directories(out / ExportPathFromUtf8(directory), dirError);   // a failure shows in the copies below
        }
        for (const Item& item : group.files) {
            const fs::path to = out / ExportPathFromUtf8(item.to);
            std::error_code copyError;
            fs::create_directories(to.parent_path(), copyError);
            fs::copy_file(item.source, to, fs::copy_options::overwrite_existing, copyError);
            if (copyError) failed(" (failed copying " + item.to + ": " + copyError.message() + ")");
            else written.push_back(item.to);
        }
    }

    if (!options.packName.empty()) {
        std::string problem;
        bool wrote = false;
        try {
            wrote = WritePack(packed, out / ExportPathFromUtf8(options.packName), problem);
        } catch (const std::exception& error) {
            problem = error.what();
        }
        if (wrote) written.push_back(options.packName);
        else failed(" (could not write the pack " + options.packName + ": " + problem + ")");
    }

    if (options.writeManifest) {
        // Text mode, so that its bytes are what they were.
        if (!writeText(out / GameRuntime::kManifestFilename, manifestText, /*binary=*/false)) {
            return partial("Could not write " + std::string(GameRuntime::kManifestFilename) + " to " + shown(out, strict) +
                           "; the copy would have started the editor.");
        }
        written.push_back(GameRuntime::kManifestFilename);
    }

    inventory();

    if (strict && ok && !writeText(out / kPackageManifest, packageManifestText(report.files, true), /*binary=*/true)) {
        failed(" (could not write " + std::string(kPackageManifest) + ")");
    }

    const std::string absolute = shown(fs::absolute(out, ec), strict);
    if (!ok) {
        report.status = PackageReport::Status::Partial;
        report.message = "Packaged partially to " + absolute + note;
        return report;
    }
    report.status = PackageReport::Status::Packaged;
    report.message = "Packaged " + shown(exe.filename(), strict) + " to " + absolute + note;
    return report;
}

SerializationResult GamePackager::PackageStandaloneGame(const std::string& outputFolder,
                                                        const std::string& startupScene) {
    PackageOptions options;
    options.outputFolder = outputFolder;
    options.startupScene = startupScene;
    // The project's input map, when it has one, as the default export preset does (DefaultExportPreset): a packaged game
    // applies only the map its manifest names, so without this an edited map was copied into the package and ignored.
    std::error_code ec;
    if (fs::is_regular_file("assets/input/default.inputmap", ec)) options.inputMap = "assets/input/default.inputmap";
    options.fontTable = UIFonts::TablePath();
    options.fontFiles = UIFonts::Files();
    const PackageReport report = Package(options);
    return { report.status == PackageReport::Status::Packaged, report.message };
}

} // namespace Supersonic

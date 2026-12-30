// Export presets (X5): the file that says what a package of a project holds and where it goes (src/core/ExportPreset.hpp).
//
// The file is read strictly, and this suite is where that is held: every rule of a preset refused by name, one wrong JSON type
// per key, a version from a newer engine, the path rules that keep an output and a clean-up inside the folders they name, the
// exclude patterns, and that writing what was read gives the same bytes back.
//
// The second half is what a preset asks of the packager (editor/ExportRunner.hpp): every key reaching its option, the scene and the fonts a preset does
// not name, one end-to-end export into a scratch project, and the dialog's model refusing to write over a file that is there.
//
// Nothing here needs a device or the repository's assets: every case works on text, or on a scratch folder of its own.

#include "TestHarness.hpp"

#include "core/ExportPreset.hpp"
#include "core/GameRuntime.hpp"
#include "core/Json.hpp"
#include "core/LaunchOptions.hpp"
#include "core/UIFonts.hpp"
#include "editor/ExportCommand.hpp"
#include "editor/ExportDialog.hpp"
#include "editor/ExportRunner.hpp"

#include <imgui.h>
#include <imgui_internal.h>   // FindWindowByName, HoveredId: where the dialog's buttons are, with no backend

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace Supersonic;

namespace {

fs::path scratchRoot() {
    return fs::temp_directory_path() / "supersonic_exportpreset_test";
}

void cleanup() {
    std::error_code ec;
    fs::remove_all(scratchRoot(), ec);
}

std::string readAll(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) return {};
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

void writeAll(const fs::path& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream(path, std::ios::binary) << text;
}

// A file with one preset of the given members, which follow "Name" and "Output".
std::string onePreset(const std::string& members) {
    std::string text = "{\"Version\": 1, \"Presets\": [{\"Name\": \"A\", \"Output\": \"dist/A\"";
    if (!members.empty()) text += ", " + members;
    return text + "}]}";
}

// Parses and returns whether it was accepted; the error is left in `error`.
bool parses(const std::string& text, std::string& error) {
    std::vector<ExportPreset> presets;
    error.clear();
    return ParseExportPresets(text, presets, error);
}

// The refusal of `text` names all of `words`.
void refused(const std::string& text, const std::vector<std::string>& words, const char* what) {
    std::vector<ExportPreset> presets = {ExportPreset{}};
    std::string error;
    const bool ok = ParseExportPresets(text, presets, error);
    CHECK_MSG(!ok, std::string(what) + " is refused: " + text);
    CHECK_MSG(ok || presets.empty(), std::string(what) + " leaves no preset behind");
    for (const std::string& word : words) {
        CHECK_MSG(error.find(word) != std::string::npos, std::string(what) + ": the message names \"" + word + "\": " + error);
    }
}

} // namespace

// ---- The format -------------------------------------------------------------------------------------------------------

static void testAMinimalPresetTakesItsDefaults() {
    std::vector<ExportPreset> presets;
    std::string error;
    CHECK_MSG(ParseExportPresets("{\"Version\": 1, \"Presets\": [{\"Name\": \"A\", \"Output\": \"dist/A\"}]}", presets, error),
              error);
    CHECK_EQ(presets.size(), size_t{1});
    if (presets.size() != 1) return;
    const ExportPreset& p = presets[0];
    CHECK(p.name == "A" && p.output == "dist/A");
    CHECK(p.platform.empty() && p.startupScene.empty() && p.title.empty() && p.inputMap.empty() && p.fonts.empty());
    CHECK(p.width == 0 && p.height == 0 && !p.fullscreen);
    CHECK(p.trees.empty() && p.exclude.empty() && p.executable.empty() && p.libraries.empty());
    CHECK(p.copyLibraries && p.writeManifest && !p.requireTrees);

    // A file with no preset at all is a file: the dialog shows an empty list.
    CHECK_MSG(ParseExportPresets("{\"Version\": 1, \"Presets\": []}", presets, error) && presets.empty(), error);
}

static void testEveryKeyRoundTripsAndASecondWriteIsTheSameBytes() {
    const std::string text = R"({ "Version": 1, "Presets": [
      { "Name": "Release", "Output": "dist/Release", "Platform": "windows",
        "StartupScene": "assets/scenes/MainScene.scene", "Title": "My \"Game\"",
        "Width": 1280, "Height": 720, "Fullscreen": true,
        "InputMap": "assets/input/default.inputmap", "Fonts": "assets/fonts/fonts.json",
        "Trees": ["shaders", "scenes", "textures"], "Exclude": ["assets/shaders/**/*.frag", "assets/scenes/Test?.scene"],
        "Executable": "build/Release/MyGame", "Libraries": "build/Release",
        "CopyLibraries": false, "WriteManifest": false, "RequireTrees": true, "Notices": false, "Pack": "game.sspk" },
      { "Name": "release", "Output": "dist/Ünicode folder é" } ] })";

    std::vector<ExportPreset> first;
    std::string error;
    CHECK_MSG(ParseExportPresets(text, first, error), error);
    CHECK_EQ(first.size(), size_t{2});
    if (first.size() != 2) return;

    const ExportPreset& p = first[0];
    CHECK(p.name == "Release" && p.output == "dist/Release" && p.platform == "windows");
    CHECK(p.startupScene == "assets/scenes/MainScene.scene" && p.title == "My \"Game\"");
    CHECK(p.width == 1280 && p.height == 720 && p.fullscreen);
    CHECK(p.inputMap == "assets/input/default.inputmap" && p.fonts == "assets/fonts/fonts.json");
    CHECK((p.trees == std::vector<std::string>{"shaders", "scenes", "textures"}));
    CHECK((p.exclude == std::vector<std::string>{"assets/shaders/**/*.frag", "assets/scenes/Test?.scene"}));
    CHECK(p.executable == "build/Release/MyGame" && p.libraries == "build/Release");
    CHECK(!p.copyLibraries && !p.writeManifest && p.requireTrees && !p.notices && first[1].notices);
    CHECK(p.pack == "game.sspk" && first[1].pack.empty());
    // Names are compared case-sensitively, so these two are two presets, and a name that is not ASCII is kept as written.
    CHECK(first[1].name == "release" && first[1].output == "dist/\xC3\x9Cnicode folder \xC3\xA9");

    const std::string written = SerializeExportPresets(first);
    std::vector<ExportPreset> second;
    CHECK_MSG(ParseExportPresets(written, second, error), error + " in " + written);
    CHECK_MSG(second == first, "what was written reads back as what was read: " + written);
    CHECK_MSG(SerializeExportPresets(second) == written, "a second write is byte for byte the first: " + SerializeExportPresets(second));

    // And a preset of defaults writes no key that says nothing.
    const std::string minimal = SerializeExportPresets({first[1]});
    CHECK_MSG(minimal.find("Fullscreen") == std::string::npos && minimal.find("Trees") == std::string::npos &&
                  minimal.find("Width") == std::string::npos && minimal.find("CopyLibraries") == std::string::npos &&
                  minimal.find("Platform") == std::string::npos && minimal.find("Notices") == std::string::npos && minimal.find("Pack") == std::string::npos,
              "a default is not written: " + minimal);
}

static void testAnUnknownKeyIsRefusedByName() {
    refused("{\"Version\": 1, \"Presets\": [], \"Extra\": 1}", {"Extra"}, "an unknown top-level key");
    refused(onePreset("\"Widht\": 10"), {"preset 0", "Widht"}, "a misspelt key");
    refused("{\"Version\": 1, \"Presets\": [{\"Name\": \"A\", \"Output\": \"a\"}, {\"Name\": \"B\", \"Output\": \"b\", \"Notes\": \"x\"}]}",
            {"preset 1", "Notes"}, "a key in the second preset");
    // A key said twice would otherwise take the last of the two, and the first would be silently meant for nothing.
    refused(onePreset("\"Title\": \"one\", \"Title\": \"two\""), {"Title"}, "a key said twice");
    refused("{\"Version\": 1, \"Version\": 2, \"Presets\": []}", {"Version"}, "the version said twice");
}

static void testEveryKeyRefusesTheWrongType() {
    struct Row {
        const char* key;
        const char* value;
    };
    // One wrong JSON type for every key: AsString, AsNumber and AsBool answer their fallback for these, silently.
    const std::vector<Row> rows = {
        {"Platform", "1"},          {"StartupScene", "true"},   {"Title", "3"},           {"Width", "\"1280\""},
        {"Height", "true"},         {"Fullscreen", "\"true\""}, {"InputMap", "[]"},       {"Fonts", "{}"},
        {"Trees", "\"shaders\""},   {"Trees", "[1]"},           {"Exclude", "{}"},        {"Exclude", "[\"a\", 2]"},
        {"Executable", "false"},    {"Libraries", "0"},         {"CopyLibraries", "0"},   {"WriteManifest", "\"no\""},
        {"RequireTrees", "1"},      {"Fullscreen", "null"},   {"Notices", "\"yes\""},
        {"Pack", "true"},
    };
    for (const Row& row : rows) {
        std::string members = std::string("\"") + row.key + "\": " + row.value;
        if (std::string(row.key) == "Width") members += ", \"Height\": 720";
        if (std::string(row.key) == "Height") members += ", \"Width\": 1280";
        refused(onePreset(members), {row.key}, (std::string(row.key) + " of the wrong type").c_str());
    }
    refused("{\"Version\": 1, \"Presets\": [{\"Name\": 1, \"Output\": \"a\"}]}", {"Name"}, "a Name that is a number");
    refused("{\"Version\": 1, \"Presets\": [{\"Name\": \"a\", \"Output\": false}]}", {"Output"}, "an Output that is a bool");
    refused("{\"Version\": 1, \"Presets\": {}}", {"Presets"}, "Presets that is not a list");
    refused("{\"Version\": 1, \"Presets\": [3]}", {"preset 0"}, "a preset that is not an object");
    refused("{\"Version\": 1}", {"Presets"}, "a file with no Presets");
    refused("[]", {"object"}, "a document that is not an object");
    refused("{\"Version\": 1, \"Presets\": [", {}, "a document cut short");
}

static void testTheVersionIsOneOrTheFileIsRefused() {
    std::string error;
    CHECK(parses("{\"Version\": 1, \"Presets\": []}", error));
    refused("{\"Version\": 2, \"Presets\": []}", {"newer engine"}, "a version from the future");
    refused("{\"Version\": 0, \"Presets\": []}", {"Version"}, "version 0");
    refused("{\"Version\": 1.5, \"Presets\": []}", {"Version"}, "version 1.5");
    refused("{\"Version\": \"1\", \"Presets\": []}", {"Version"}, "a version in quotes");
    refused("{\"Presets\": []}", {"Version"}, "no version");
    // A newer file may have keys this reader has never heard of: it is told apart by its version first, not by its keys.
    refused("{\"Version\": 3, \"Presets\": [], \"Targets\": []}", {"newer engine"}, "a newer file with a new key");
    // A number no integer type holds is named as it is, not as whatever a cast made of it.
    refused("{\"Version\": 1e300, \"Presets\": []}", {"Version 1e+300", "newer engine"}, "a version past every integer");
    refused("{\"Version\": 2, \"Presets\": []}", {"Version 2 ", "newer engine"}, "a version from the future, named");
}

static void testNamesAndOutputs() {
    refused("{\"Version\": 1, \"Presets\": [{\"Output\": \"a\"}]}", {"preset 0", "Name"}, "no Name");
    refused("{\"Version\": 1, \"Presets\": [{\"Name\": \"a\"}]}", {"preset 0", "Output"}, "no Output");
    refused("{\"Version\": 1, \"Presets\": [{\"Name\": \"\", \"Output\": \"a\"}]}", {"Name"}, "an empty Name");
    refused("{\"Version\": 1, \"Presets\": [{\"Name\": \"a\\tb\", \"Output\": \"a\"}]}", {"Name"}, "a Name with a tab");
    refused("{\"Version\": 1, \"Presets\": [{\"Name\": \"a\\u007f\", \"Output\": \"a\"}]}", {"Name"}, "a Name with a DEL");
    const std::string long64(64, 'n');
    std::string error;
    CHECK_MSG(parses("{\"Version\": 1, \"Presets\": [{\"Name\": \"" + long64 + "\", \"Output\": \"a\"}]}", error), error);
    refused("{\"Version\": 1, \"Presets\": [{\"Name\": \"" + long64 + "n\", \"Output\": \"a\"}]}", {"Name", "64"},
            "a Name of 65 bytes");
    refused("{\"Version\": 1, \"Presets\": [{\"Name\": \"A\", \"Output\": \"a\"}, {\"Name\": \"A\", \"Output\": \"b\"}]}",
            {"preset 1", "Name"}, "two presets of one name");

    for (const char* output : {"/abs/path", "..", "../out", "dist/..", "dist/../out", ".", "./dist", "dist/.",
                               "dist\\\\Release", "C:/x", "C:x", "", "dist//x", "dist/x/", "dist/a\\u0001b"}) {
        refused(std::string("{\"Version\": 1, \"Presets\": [{\"Name\": \"A\", \"Output\": \"") + output + "\"}]}", {"Output"},
                (std::string("the output '") + output + "'").c_str());
    }
    // Non-ASCII is a folder name like any other.
    CHECK_MSG(parses("{\"Version\": 1, \"Presets\": [{\"Name\": \"A\", \"Output\": \"dist/\\u00dcn\\u00efcode folder \\u00e9\"}]}", error),
              error);
}

static void testSizesAreBothOrNeitherAndInRange() {
    std::string error;
    CHECK_MSG(parses(onePreset("\"Width\": 64, \"Height\": 16384"), error), error);
    refused(onePreset("\"Width\": 1280"), {"Width", "Height"}, "a width with no height");
    refused(onePreset("\"Height\": 720"), {"Width", "Height"}, "a height with no width");
    refused(onePreset("\"Width\": 63, \"Height\": 720"), {"Width"}, "a width below 64");
    refused(onePreset("\"Width\": 1280, \"Height\": 16385"), {"Height"}, "a height above 16384");
    refused(onePreset("\"Width\": 1280.5, \"Height\": 720"), {"Width"}, "a width that is not an integer");
    refused(onePreset("\"Width\": -1280, \"Height\": 720"), {"Width"}, "a negative width");
    refused(onePreset("\"Width\": 0, \"Height\": 0"), {"Width"}, "zero by zero");
}

static void testThePlatformsAndTheTrees() {
    std::string error;
    for (const char* platform : {"windows", "linux", "macos"}) {
        CHECK_MSG(parses(onePreset(std::string("\"Platform\": \"") + platform + "\""), error), error);
    }
    refused(onePreset("\"Platform\": \"android\""), {"Platform", "not implemented"}, "android");
    refused(onePreset("\"Platform\": \"ios\""), {"Platform", "not implemented"}, "ios");
    refused(onePreset("\"Platform\": \"Linux\""), {"Platform"}, "a platform in another case");
    refused(onePreset("\"Platform\": \"\""), {"Platform"}, "an empty platform");
    refused(onePreset("\"Platform\": \"amiga\""), {"Platform"}, "a platform nobody has");

    CHECK_MSG(parses(onePreset("\"Trees\": [\"levels\", \"\\u00e9t\\u00e9\"]"), error), error);
    for (const char* tree : {"a/b", "..", ".", "", "a\\\\b", "C:", "/x"}) {
        refused(onePreset(std::string("\"Trees\": [\"") + tree + "\"]"), {"Trees"}, tree);
    }
    refused(onePreset("\"Trees\": [\"shaders\", \"shaders\"]"), {"Trees"}, "a tree twice");
    refused(onePreset("\"Trees\": []"), {"Trees"}, "an empty list of trees");
}

static void testTheNamedFilesAreUnderAssetsAndThePathsAreRelative() {
    std::string error;
    for (const char* key : {"StartupScene", "InputMap", "Fonts"}) {
        const std::string name = key;
        CHECK_MSG(parses(onePreset("\"" + name + "\": \"assets/x/y\""), error), error);
        refused(onePreset("\"" + name + "\": \"scenes/x\""), {key, "assets/"}, (name + " outside assets").c_str());
        refused(onePreset("\"" + name + "\": \"assets\""), {key}, (name + " that is the folder").c_str());
        refused(onePreset("\"" + name + "\": \"assets/../x\""), {key}, (name + " that climbs out").c_str());
        refused(onePreset("\"" + name + "\": \"/assets/x\""), {key}, (name + " that is absolute").c_str());
        refused(onePreset("\"" + name + "\": \"\""), {key}, (name + " that is empty").c_str());
    }
    for (const char* key : {"Executable", "Libraries"}) {
        const std::string name = key;
        CHECK_MSG(parses(onePreset("\"" + name + "\": \"build/x\""), error), error);
        refused(onePreset("\"" + name + "\": \"/usr/bin/x\""), {key}, (name + " that is absolute").c_str());
        refused(onePreset("\"" + name + "\": \"build\\\\x\""), {key}, (name + " with a backslash").c_str());
        refused(onePreset("\"" + name + "\": \"\""), {key}, (name + " that is empty").c_str());
    }
    for (const char* pattern : {"", "assets\\\\x", "/assets/x"}) {
        refused(onePreset(std::string("\"Exclude\": [\"") + pattern + "\"]"), {"Exclude"}, pattern);
    }
}

// ---- Paths and patterns -----------------------------------------------------------------------------------------------

static void testAPackIsAPlainFileName() {
    for (const char* good : {"game.sspk", "data", "Level 2.pak", "\\u00e9t\\u00e9.sspk"}) {
        std::vector<ExportPreset> presets;
        std::string error;
        CHECK_MSG(ParseExportPresets(onePreset(std::string("\"Pack\": \"") + good + "\""), presets, error), std::string(good) + ": " + error);
    }
    for (const char* bad : {"", "a/b", "a\\\\b", "..", ".", ".hidden", "c:x", "a\\u0001b", "game.manifest", "GAME.Manifest", "package.manifest.json", "licenses", "Assets", "cache"}) {
        refused(onePreset(std::string("\"Pack\": \"") + bad + "\""), {"preset 0", "Pack"}, (std::string("a pack named '") + bad + "'").c_str());
    }
    refused(onePreset("\"Pack\": \"" + std::string(129, 'p') + "\""), {"Pack"}, "a pack name of 129 bytes");
}

static void testTheRelativePathRules() {
    for (const char* good : {"a", "a/b", "dist/Release", ".hidden", "a/.meta", "...", "a b/c", "\xC3\x9C/x"}) {
        std::string why;
        CHECK_MSG(IsExportRelativePath(good, &why), std::string(good) + ": " + why);
    }
    for (const char* bad : {"", "/a", "a/", "a//b", ".", "..", "a/./b", "a/../b", "a\\b", "c:/a", "a:b", "a\nb"}) {
        std::string why;
        CHECK_MSG(!IsExportRelativePath(bad, &why), std::string("'") + bad + "' is not a relative path");
        CHECK_MSG(!why.empty(), std::string("and the rule it broke is said for '") + bad + "'");
    }
    CHECK(!IsExportRelativePath(std::string_view("a\0b", 3)));

    // A UTF-8 name goes to a path and back unchanged, with '/' between the parts.
    const std::string name = "dist/\xC3\x9Cnicode folder \xC3\xA9";
    CHECK_MSG(ExportPathToUtf8(ExportPathFromUtf8(name)) == name, ExportPathToUtf8(ExportPathFromUtf8(name)));
    CHECK(ExportPathToUtf8(ExportPathFromUtf8(name).filename()) == "\xC3\x9Cnicode folder \xC3\xA9");
}

static void testTheExcludePatterns() {
    struct Row {
        const char* pattern;
        const char* path;
        bool matches;
    };
    const std::vector<Row> rows = {
        {"assets/scenes/a.scene", "assets/scenes/a.scene", true},
        {"assets/scenes/a.scene", "assets/scenes/b.scene", false},
        {"a.scene", "assets/scenes/a.scene", false},          // the whole path, not its end
        {"assets/scenes", "assets/scenes/a.scene", false},    // nor its start
        {"assets/*/a.scene", "assets/scenes/a.scene", true},
        {"assets/*.scene", "assets/scenes/a.scene", false},   // '*' does not cross '/'
        {"assets/**.scene", "assets/scenes/a.scene", true},   // "**" does
        {"assets/**", "assets/scenes/deep/a.scene", true},
        {"assets/**", "assets", false},
        {"**/*.frag", "assets/shaders/shader.frag", true},
        {"**/*.frag", "top.frag", true},                      // "**/" also matches nothing
        {"**/*.frag", "assets/shaders/frag.spv", false},
        {"assets/**/*.frag", "assets/a.frag", true},
        {"assets/shaders/**/*.frag", "assets/shaders/x/y/z.frag", true},
        {"assets/s?enes/a", "assets/scenes/a", true},
        {"assets?scenes", "assets/scenes", false},            // '?' is one character that is not '/'
        {"a?c", "ac", false},
        {"a*c", "ac", true},
        {"a?c", "a\xC3\xA9"
                "c",
         true},                                               // one character, two bytes
        {"A.scene", "a.scene", false},                        // case-sensitive
        {"*", "a", true},
        {"*", "a/b", false},
        {"**", "a/b", true},
        {"***", "a/b", true},
    };
    for (const Row& row : rows) {
        CHECK_MSG(MatchExportPattern(row.pattern, row.path) == row.matches,
                  std::string("'") + row.pattern + "' on '" + row.path + "' should " + (row.matches ? "" : "not ") + "match");
    }
    // Many stars on a long path end, and answer: a backtracking matcher would not come back from this one.
    const std::string path(400, 'a');
    CHECK(!MatchExportPattern("*a*a*a*a*a*a*a*a*a*a*a*a*a*a*a*ab", path));
    CHECK(MatchExportPattern("**a**a**a**a**a**a**a**a**a**a**a**a**a**a", path));
}

// ---- The file -------------------------------------------------------------------------------------------------------

static void testTheFileIsMissingBrokenOrLoaded() {
    cleanup();
    const fs::path file = scratchRoot() / kExportPresetsFilename;
    std::vector<ExportPreset> presets;
    std::string error;

    CHECK(LoadExportPresets(file, presets, error) == ExportPresetsLoad::Missing);

    writeAll(file, "{\"Version\": 1, \"Presets\": [");
    error.clear();
    CHECK(LoadExportPresets(file, presets, error) == ExportPresetsLoad::Broken);
    CHECK_MSG(!error.empty() && error.find(kExportPresetsFilename) != std::string::npos, "the message names the file: " + error);

    std::error_code ec;
    fs::remove(file, ec);
    fs::create_directories(file, ec);   // there, and not a file
    CHECK(LoadExportPresets(file, presets, error) == ExportPresetsLoad::Broken);
    fs::remove_all(file, ec);

    const ExportPreset one = DefaultExportPreset("Game", "assets/scenes/a.scene", scratchRoot());
    CHECK_MSG(SaveExportPresets(file, {one}, error), error);
    CHECK(readAll(file) == SerializeExportPresets({one}));
    CHECK(LoadExportPresets(file, presets, error) == ExportPresetsLoad::Loaded);
    CHECK_MSG(presets.size() == 1 && presets[0] == one, "what was saved is what is read");

    error.clear();
    CHECK_MSG(!SaveExportPresets(scratchRoot() / "no" / "such" / "folder" / kExportPresetsFilename, {one}, error) && !error.empty(),
              "a save that cannot happen says so");
    cleanup();
}

static void testTheDefaultPreset() {
    cleanup();
    fs::create_directories(scratchRoot() / "assets" / "input");

    const ExportPreset bare = DefaultExportPreset("My Game", "assets/scenes/a.scene", scratchRoot());
    CHECK(bare.name == "Release" && bare.output == "dist/Release" && bare.title == "My Game");
    CHECK(bare.startupScene == "assets/scenes/a.scene");
    CHECK_MSG(bare.inputMap.empty(), "with no default input map there is none to name");
    CHECK(bare.exclude.empty() && bare.platform.empty() && bare.fonts.empty() && bare.executable.empty());
    CHECK(bare.copyLibraries && bare.writeManifest && !bare.requireTrees && bare.notices && !bare.fullscreen && bare.width == 0);
    CHECK((bare.trees == std::vector<std::string>{"shaders", "scenes", "textures", "models", "materials", "audio",
                                                  "prefabs", "branding", "input", "fonts"}));

    writeAll(scratchRoot() / "assets" / "input" / "default.inputmap", "{}");
    const ExportPreset mapped = DefaultExportPreset("My Game", "", scratchRoot());
    CHECK(mapped.inputMap == "assets/input/default.inputmap" && mapped.startupScene.empty());

    // And what it says is a file the parser accepts.
    std::vector<ExportPreset> read;
    std::string error;
    CHECK_MSG(ParseExportPresets(SerializeExportPresets({bare, ExportPreset(mapped)}), read, error) == false,
              "two presets named Release are one name too many");
    CHECK_MSG(ParseExportPresets(SerializeExportPresets({mapped}), read, error) && read.size() == 1 && read[0] == mapped, error);
    cleanup();
}

// ---- From a preset to the packager (X5, step 5) -----------------------------------------------------------------------

static std::string relativeName(const std::string& name) {
    return fs::path(name).lexically_normal().generic_string();
}

static std::vector<std::string> relativeNames(const std::vector<std::string>& names) {
    std::vector<std::string> out;
    for (const std::string& name : names) out.push_back(relativeName(name));
    return out;
}

static void testEveryKeyOfAPresetReachesItsOption() {
    cleanup();
    UIFonts::Reset();
    const fs::path root = scratchRoot() / "project";
    writeAll(root / "assets" / "ui" / "table.json", "{\"Fonts\": {\"body\": [\"B.ttf\", \"C.ttf\"]}}");

    ExportPreset p;
    p.name = "All";
    p.output = "dist/\xC3\x9Cll";
    p.platform = HostExportPlatform();
    p.startupScene = "assets/scenes/S.scene";
    p.title = "Title";
    p.width = 640;
    p.height = 480;
    p.fullscreen = true;
    p.inputMap = "assets/input/x.inputmap";
    p.fonts = "assets/ui/table.json";
    p.trees = {"shaders", "levels"};
    p.exclude = {"**/*.frag"};
    p.executable = "build/game";
    p.libraries = "build/lib";
    p.copyLibraries = false;
    p.writeManifest = false;
    p.requireTrees = true;
    p.notices = false;
    p.pack = "game.sspk";

    PackageOptions o;
    std::string error;
    CHECK_MSG(PackageOptionsFor(p, root, "assets/scenes/Open.scene", o, error), error);
    CHECK(o.strict);
    CHECK(o.projectRoot == root);
    CHECK(o.outputFolder == ExportPathFromUtf8("dist/\xC3\x9Cll"));
    CHECK_MSG(o.startupScene == "assets/scenes/S.scene", "the preset's scene wins over the open one: " + o.startupScene);
    CHECK(o.title == "Title" && o.width == 640 && o.height == 480 && o.fullscreen);
    CHECK(o.inputMap == "assets/input/x.inputmap" && o.fontTable == "assets/ui/table.json");
    CHECK_MSG((relativeNames(o.fontFiles) == std::vector<std::string>{"assets/ui/B.ttf", "assets/ui/C.ttf"}),
              "the faces are the table's, from the project root");
    CHECK((o.trees == std::vector<std::string>{"shaders", "levels"}) && (o.excludes == std::vector<std::string>{"**/*.frag"}));
    CHECK(o.executable == fs::path("build/game") && o.libraryFolder == fs::path("build/lib"));
    CHECK(!o.copyLibraries && !o.writeManifest && o.requireTrees && !o.notices && o.noticesRoot.empty());
    CHECK_MSG(o.packName == "game.sspk", "the preset's pack reaches the packager: " + o.packName);
    CHECK_MSG(!UIFonts::Has("body") && UIFonts::TablePath().empty(), "reading a preset's table defines no face");

    // A preset that names no scene takes the open one, given from the project root even when it was opened by its whole path.
    ExportPreset bare;
    bare.name = "Bare";
    bare.output = "out";
    CHECK(PackageOptionsFor(bare, root, "assets/scenes/Open.scene", o, error));
    CHECK_MSG(o.startupScene == "assets/scenes/Open.scene", o.startupScene);
    CHECK(PackageOptionsFor(bare, root, (root / "assets" / "scenes" / "Open.scene").string(), o, error));
    CHECK_MSG(relativeName(o.startupScene) == "assets/scenes/Open.scene", o.startupScene);
    CHECK(o.executable.empty() && o.libraryFolder.empty() && o.trees.empty() && o.copyLibraries && o.writeManifest && !o.requireTrees && o.notices);
    CHECK_MSG(o.fontTable.empty() && o.fontFiles.empty(), "no table anywhere is no table");
    CHECK(o.packName.empty());

    // With none named: the table at the conventional path, then the loaded one, which wins over it.
    writeAll(root / "assets" / "fonts" / "fonts.json", "{\"Fonts\": {\"body\": [\"A.ttf\"]}}");
    CHECK(PackageOptionsFor(bare, root, "", o, error));
    CHECK_MSG(relativeName(o.fontTable) == "assets/fonts/fonts.json" && relativeNames(o.fontFiles) == std::vector<std::string>{"assets/fonts/A.ttf"},
              o.fontTable);
    writeAll(scratchRoot() / "loaded" / "mine.json", "{\"Fonts\": {\"title\": [\"Mine.ttf\"]}}");
    CHECK(UIFonts::LoadTable((scratchRoot() / "loaded" / "mine.json").string()).ok);
    CHECK(PackageOptionsFor(bare, root, "", o, error));
    CHECK_MSG(o.fontTable == UIFonts::TablePath() && o.fontFiles == UIFonts::Files(), "the loaded table: " + o.fontTable);
    UIFonts::Reset();
    cleanup();
}

static void testAPresetForAnotherPlatformNeedsItsOwnProgram() {
    const std::string other = std::string(HostExportPlatform()) == "windows" ? "linux" : "windows";
    CHECK(std::string(HostExportPlatform()) == "windows" || std::string(HostExportPlatform()) == "linux" ||
          std::string(HostExportPlatform()) == "macos");
    ExportPreset p;
    p.name = "Other";
    p.output = "out";
    p.platform = other;
    PackageOptions o;
    std::string error;
    CHECK(!PackageOptionsFor(p, ".", "", o, error));
    CHECK_MSG(error.find(other) != std::string::npos && error.find("Executable") != std::string::npos, error);
    p.executable = "build/other/game";
    CHECK_MSG(PackageOptionsFor(p, ".", "", o, error), "with a program of its own it can be packaged here: " + error);
}

static void testReadingAFontTableDefinesNothing() {
    cleanup();
    UIFonts::Reset();
    const fs::path table = scratchRoot() / "f" / "fonts.json";
    writeAll(table, "{\"Fonts\": {\"a\": [\"x.ttf\", \"y.ttf\"], \"b\": [\"y.ttf\", \"z.ttf\"]}}");
    const UIFonts::Table read = UIFonts::ReadTable(table.string());
    CHECK_MSG(read.ok && read.hasFonts, read.message);
    CHECK_EQ(read.faces.size(), size_t{2});
    const std::string folder = table.parent_path().generic_string();
    CHECK((read.Files() == std::vector<std::string>{folder + "/x.ttf", folder + "/y.ttf", folder + "/z.ttf"}));
    CHECK(!UIFonts::Has("a") && !UIFonts::Has("b") && UIFonts::TablePath().empty());

    writeAll(table, "{\"Fonts\": {\"a\": [\"x.ttf\"], \"b\": []}}");
    const UIFonts::Table bad = UIFonts::ReadTable(table.string());
    CHECK_MSG(!bad.ok && bad.hasFonts && bad.faces.size() == 1 && bad.message.find("'b'") != std::string::npos, bad.message);
    CHECK(!UIFonts::ReadTable((scratchRoot() / "none.json").string()).hasFonts);
    cleanup();
}

static fs::path makeGameProject() {
    const fs::path root = scratchRoot() / "game";
    writeAll(root / "assets" / "shaders" / "a.spv", "spv");
    writeAll(root / "assets" / "scenes" / "Main.scene", "scene");
    writeAll(root / "assets" / "input" / "default.inputmap", "map");
    writeAll(root / "bin" / "game", "program");
    // The licence texts a complete package carries: what an export of this project takes, since no engine checkout is named.
    writeAll(root / "LICENSE", "licence");
    writeAll(root / "THIRD_PARTY_LICENSES.md", "list");
    writeAll(root / "licences" / "index.tsv", "A.txt\tsrc\t-\t-\tOne\n");
    writeAll(root / "licences" / "A.txt", "text");
    return root;
}

static void testTheModelRunsAPresetFromTheFile() {
    cleanup();
    UIFonts::Reset();
    const fs::path root = makeGameProject();
    ExportModel model(root);
    model.Reload();
    CHECK(model.State() == ExportPresetsLoad::Missing && model.Presets().empty());
    CHECK(model.File() == root / kExportPresetsFilename);

    std::string error;
    CHECK_MSG(model.CreateDefault("assets/scenes/Main.scene", error), error);
    CHECK(model.State() == ExportPresetsLoad::Loaded);
    CHECK_EQ(model.Presets().size(), size_t{1});
    if (model.Presets().size() != 1) return;
    CHECK_MSG(model.Presets()[0].title == "game" && model.Presets()[0].startupScene == "assets/scenes/Main.scene" &&
                  model.Presets()[0].inputMap == "assets/input/default.inputmap",
              "the default is named after the project's folder: " + readAll(model.File()));

    const std::string first = readAll(model.File());
    error.clear();
    CHECK_MSG(!model.CreateDefault("assets/scenes/Other.scene", error) && !error.empty(), "a file that is there is not written over");
    CHECK(readAll(model.File()) == first);

    // End to end: a preset with a program of its own into the project's dist/.
    std::vector<ExportPreset> presets = model.Presets();
    presets[0].executable = "bin/game";
    CHECK_MSG(SaveExportPresets(model.File(), presets, error), error);
    model.Reload();
    const PackageReport report = model.Run(0, "");
    CHECK_MSG(report.status == PackageReport::Status::Packaged, report.message);
    CHECK(readAll(root / "dist" / "Release" / "game") == "program");
    CHECK(readAll(root / "dist" / "Release" / "licenses" / "A.txt") == "text");
    CHECK(fs::exists(root / "dist" / "Release" / "package.manifest.json"));
    GameManifest expected;
    expected.isGame = true;
    expected.title = "game";
    expected.startupScene = "assets/scenes/Main.scene";
    expected.inputMap = "assets/input/default.inputmap";
    CHECK_MSG(readAll(root / "dist" / "Release" / GameRuntime::kManifestFilename) == ::test::textModeBytes(GameRuntime::Serialize(expected)),
              readAll(root / "dist" / "Release" / GameRuntime::kManifestFilename));

    CHECK_MSG(model.Run(7, "").status == PackageReport::Status::Refused, "an index that is not there is refused");

    // A broken file is reported, never written over, and nothing runs from it.
    writeAll(model.File(), "{\"Version\": 1, \"Presets\": [");
    model.Reload();
    CHECK_MSG(model.State() == ExportPresetsLoad::Broken && model.Presets().empty() && !model.Error().empty(), model.Error());
    error.clear();
    CHECK(!model.CreateDefault("", error) && !error.empty());
    CHECK(readAll(model.File()) == "{\"Version\": 1, \"Presets\": [");
    const PackageReport broken = model.Run(0, "");
    CHECK_MSG(broken.status == PackageReport::Status::Refused && !broken.message.empty(), broken.message);
    cleanup();
}

// The names the editor and the command line give as whole paths (the font table that is loaded, the open scene, --package-scene) are the project's own, also
// when the project is reached through a link: a shell's $PWD keeps the link while the program's working directory is the folder behind it.
static void testAWholeNameInsideTheProjectIsTheProjects() {
    cleanup();
    UIFonts::Reset();
    const fs::path root = makeGameProject();
    writeAll(root / "assets" / "ui" / "table.json", "{\"Fonts\": {\"body\": [\"B.ttf\"]}}");
    writeAll(root / "assets" / "ui" / "B.ttf", "face");
    writeAll(root / kExportPresetsFilename,
             onePreset("\"StartupScene\": \"assets/scenes/Main.scene\", \"Executable\": \"bin/game\""));

    ExportModel model(root);
    model.Reload();
    const fs::path out = root / "dist" / "A";
    const auto manifestSays = [&](const char* text) {
        return readAll(out / GameRuntime::kManifestFilename).find(text) != std::string::npos;
    };

    // The table loaded by its whole path (--fonts <project>/assets/ui/table.json) is packaged, and named in the manifest from the project.
    CHECK(UIFonts::LoadTable((root / "assets" / "ui" / "table.json").string()).ok);
    PackageReport report = model.Run(0, "");
    CHECK_MSG(report.status == PackageReport::Status::Packaged, report.message);
    CHECK(readAll(out / "assets" / "ui" / "B.ttf") == "face");
    CHECK_MSG(manifestSays("\"Fonts\": \"assets/ui/table.json\""), readAll(out / GameRuntime::kManifestFilename));
    UIFonts::Reset();

    std::error_code ec;
    const fs::path link = scratchRoot() / "link";
    fs::create_directory_symlink(root, link, ec);
    if (ec) {
        ::test::notChecked("a symlink cannot be made here: a project reached through a link");
        cleanup();
        return;
    }
    CHECK(UIFonts::LoadTable((link / "assets" / "ui" / "table.json").string()).ok);
    report = model.Run(0, "");
    CHECK_MSG(report.status == PackageReport::Status::Packaged, "a loaded table named through the link: " + report.message);
    UIFonts::Reset();

    // The scene, named through the link: the command line's and the editor's open one.
    const std::string linkedScene = (link / "assets" / "scenes" / "Main.scene").string();
    const ExportCommand::Outcome outcome =
        ExportCommand::Run(ExportCommand::Line{"dist/l", "", linkedScene, false}, root, root / "bin" / "game");
    CHECK_MSG(outcome.exitCode == 0, outcome.json);
    CHECK(readAll(root / "dist" / "l" / GameRuntime::kManifestFilename).find("\"assets/scenes/Main.scene\"") != std::string::npos);
    writeAll(root / kExportPresetsFilename, onePreset("\"Executable\": \"bin/game\""));
    model.Reload();
    report = model.Run(0, linkedScene);
    CHECK_MSG(report.status == PackageReport::Status::Packaged, "the open scene named through the link: " + report.message);
    CHECK_MSG(manifestSays("\"assets/scenes/Main.scene\""), readAll(out / GameRuntime::kManifestFilename));

    // What is outside the project stays outside it, through a link or not.
    writeAll(scratchRoot() / "elsewhere.scene", "scene");
    report = model.Run(0, (link / ".." / "elsewhere.scene").string());
    CHECK_MSG(report.status == PackageReport::Status::Refused, report.message);
    cleanup();
}

// Every name the manifest holds opens in the package as the runtime opens it (the narrow string, which is the code page on Windows), and a title taken from
// the folder is UTF-8, which the window takes. Only a system whose code page is not UTF-8 can tell the two apart: on Linux this holds either way.
static void testTheManifestNamesAreTheOnesTheRuntimeOpens() {
    cleanup();
    UIFonts::Reset();
    const fs::path root = makeGameProject();
    const std::string e = "\xC3\xA9";   // e with an acute, in UTF-8
    writeAll(root / ExportPathFromUtf8("assets/scenes/" + e + ".scene"), "scene");
    writeAll(root / ExportPathFromUtf8("assets/input/" + e + ".inputmap"), "map");
    writeAll(root / ExportPathFromUtf8("assets/ui/" + e + "/table.json"), "{\"Fonts\": {\"body\": [\"B.ttf\"]}}");
    writeAll(root / ExportPathFromUtf8("assets/ui/" + e + "/B.ttf"), "face");
    writeAll(root / kExportPresetsFilename,
             "{\"Version\": 1, \"Presets\": [{\"Name\": \"A\", \"Output\": \"dist/Jeu " + e + "t" + e + "\", \"Executable\": \"bin/game\", "
             "\"StartupScene\": \"assets/scenes/" + e + ".scene\", \"InputMap\": \"assets/input/" + e + ".inputmap\", "
             "\"Fonts\": \"assets/ui/" + e + "/table.json\", \"Trees\": [\"shaders\", \"scenes\"]}]}");
    ExportModel model(root);
    model.Reload();
    const PackageReport report = model.Run(0, "");
    CHECK_MSG(report.status == PackageReport::Status::Packaged, report.message);

    const fs::path out = root / ExportPathFromUtf8("dist/Jeu " + e + "t" + e);
    const GameManifest manifest = GameRuntime::Parse(readAll(out / GameRuntime::kManifestFilename));
    CHECK(manifest.isGame);
    CHECK_MSG(manifest.title == "Jeu " + e + "t" + e, manifest.title);
    for (const std::string& name : {manifest.startupScene, manifest.inputMap, manifest.fontTable}) {
        CHECK_MSG(!name.empty() && fs::is_regular_file(out / fs::path(name)), "the runtime opens '" + name + "' in the package");
    }
    cleanup();
}

// ---- The command line (S33) -----------------------------------------------------------------------------------------

static void testTheCommandsGrammar() {
    using ExportCommand::Line;
    const char* argv[] = {"engine", "--package", "out dir", "--preset", "Release"};
    CHECK((ExportCommand::Arguments(5, argv) == std::vector<std::string>{"--package", "out dir", "--preset", "Release"}));
    CHECK(ExportCommand::Wants({"--hidden", "--package", "x"}) && !ExportCommand::Wants({"--preset", "x"}) && !ExportCommand::Wants({}));

    Line line;
    std::string error;
    CHECK_MSG(ExportCommand::Parse({"--package", "dist/x", "--preset", "Release", "--package-scene", "assets/scenes/a.scene"}, line, error), error);
    CHECK(line.folder == "dist/x" && line.preset == "Release" && line.scene == "assets/scenes/a.scene" && !line.help);
    CHECK_MSG(ExportCommand::Parse({"--help", "--package", "x"}, line, error) && line.help, error);

    struct Row {
        std::vector<std::string> arguments;
        const char* says;
    };
    const std::vector<Row> refused_ = {
        {{"--package"}, "--package needs a folder"},
        {{"--package", "--preset", "x"}, "--package needs a folder"},
        {{"--package", ""}, "--package needs a folder"},
        {{"--package", "a", "--preset"}, "--preset needs a name"},
        {{"--package", "a", "--package-scene"}, "--package-scene needs a scene"},
        {{"--package", "a", "--package", "b"}, "--package is given twice"},
        {{"--package", "a", "--preset", "x", "--preset", "y"}, "--preset is given twice"},
        {{"--package", "a", "--frames", "5"}, "--frames"},
        {{"--package", "a", "--record", "r"}, "--record"},
        {{"--package", "a", "--replay", "r"}, "--replay"},
        {{"--package", "a", "--screenshot", "s.png"}, "--screenshot"},
        {{"--package", "a", "stray"}, "stray"},
    };
    for (const Row& row : refused_) {
        error.clear();
        CHECK_MSG(!ExportCommand::Parse(row.arguments, line, error) && error.find(row.says) != std::string::npos,
                  std::string("refused saying \"") + row.says + "\": " + error);
    }
    // And the game's own command line does not learn the flag.
    const char* game[] = {"game", "--package", "x"};
    CHECK(!LaunchOptions::Parse(3, game).ok);
    const std::string usage = ExportCommand::Usage();
    CHECK(usage.find("--package <dir>") != std::string::npos && usage.find("--preset <name>") != std::string::npos &&
          usage.find("--package-scene <scene>") != std::string::npos);
    CHECK_MSG(std::string(LaunchOptions::Usage()).find("--package") == std::string::npos, "the shared usage does not mention it");
}

static Json::Value oneLine(const ExportCommand::Outcome& outcome) {
    CHECK_MSG(outcome.json.find('\n') == std::string::npos, "one line: " + outcome.json);
    Json::Value root;
    std::string error;
    CHECK_MSG(Json::Parse(outcome.json, root, error) && root.IsObject(), error + " in " + outcome.json);
    return root;
}

static std::string firstNote(const Json::Value& root) {
    return root.IsObject() && root.Has("notes") && !root["notes"].AsArray().empty() ? root["notes"].AsArray()[0].AsString("") : std::string();
}

static void testTheCommandPackages() {
    cleanup();
    UIFonts::Reset();
    const fs::path root = makeGameProject();
    const fs::path program = root / "bin" / "game";

    // No preset file: the default preset, into the folder named, the scene from the line.
    ExportCommand::Line line;
    line.folder = "dist/a";
    line.scene = "assets/scenes/Main.scene";
    ExportCommand::Outcome outcome = ExportCommand::Run(line, root, program);
    Json::Value json = oneLine(outcome);
    CHECK_MSG(outcome.exitCode == 0 && json["ok"].AsBool(false) && outcome.reason.empty(), outcome.json);
    CHECK_MSG(json["folder"].AsString("") == ExportPathToUtf8(fs::absolute(root / "dist" / "a")), outcome.json);
    CHECK(json["files"].AsNumber(0) >= 5 && json["bytes"].AsNumber(0) > 0 && json["notes"].AsArray().empty());
    CHECK_MSG(json["skipped"].IsArray() && !json["skipped"].AsArray().empty(), "the trees this project has not: " + outcome.json);
    GameManifest expected;
    expected.isGame = true;
    expected.title = "a";
    expected.startupScene = "assets/scenes/Main.scene";
    expected.inputMap = "assets/input/default.inputmap";
    CHECK_MSG(readAll(root / "dist" / "a" / GameRuntime::kManifestFilename) == ::test::textModeBytes(GameRuntime::Serialize(expected)),
              readAll(root / "dist" / "a" / GameRuntime::kManifestFilename));
    CHECK(readAll(root / "dist" / "a" / "game") == "program");

    // A scene given as a whole path inside the project is named from the project, as the dialog names the open scene.
    ExportCommand::Line whole;
    whole.folder = "dist/w";
    whole.scene = (root / "assets" / "scenes" / "Main.scene").string();
    outcome = ExportCommand::Run(whole, root, program);
    CHECK_MSG(outcome.exitCode == 0, outcome.json);
    expected.title = "w";
    CHECK_MSG(readAll(root / "dist" / "w" / GameRuntime::kManifestFilename) == ::test::textModeBytes(GameRuntime::Serialize(expected)),
              readAll(root / "dist" / "w" / GameRuntime::kManifestFilename));

    // Partial: the licence texts missing is exit 1, something written, ok false, the reason first.
    std::error_code ec;
    fs::remove_all(root / "licences", ec);
    line.folder = (root / "dist" / "b").string();   // absolute is fine here
    outcome = ExportCommand::Run(line, root, program);
    json = oneLine(outcome);
    CHECK_MSG(outcome.exitCode == 1 && !json["ok"].AsBool(true) && !outcome.reason.empty(), outcome.json);
    CHECK_MSG(firstNote(json).find("licences/index.tsv") != std::string::npos, outcome.json);
    CHECK(fs::exists(root / "dist" / "b" / "game"));

    // Refused: exit 2, nothing written.
    const auto refusedRun = [&](const ExportCommand::Line& asked, const std::string& says, const char* what) {
        const fs::path out = root / asked.folder;
        const bool there = fs::exists(out);
        const ExportCommand::Outcome o = ExportCommand::Run(asked, root, program);
        const Json::Value j = oneLine(o);
        CHECK_MSG(o.exitCode == 2 && !j["ok"].AsBool(true), std::string(what) + ": " + o.json);
        CHECK_MSG(o.reason.find(says) != std::string::npos && firstNote(j).find(says) != std::string::npos, std::string(what) + ": " + o.json);
        CHECK_MSG(fs::exists(out) == there, std::string(what) + ": nothing is left behind");
    };
    ExportCommand::Line none;
    none.folder = "dist/none";
    refusedRun(none, "--package-scene", "no scene");
    ExportCommand::Line inside = line;
    inside.folder = "assets/x";
    refusedRun(inside, "assets", "inside assets/");
    ExportCommand::Line foreign = line;
    foreign.folder = "bin";
    refusedRun(foreign, "bin", "a folder somebody else filled");
    ExportCommand::Line named = line;
    named.folder = "dist/n";
    named.preset = "Nightly";
    refusedRun(named, "export_presets.json", "a preset with no file");
    writeAll(root / kExportPresetsFilename, "{\"Version\": 1, \"Presets\": [");
    refusedRun(named, "export_presets.json", "a broken file");
    writeAll(root / kExportPresetsFilename, "{\"Version\": 1, \"Presets\": [{\"Name\": \"Nightly\", \"Output\": \"ignored\", "
                                            "\"StartupScene\": \"assets/scenes/Main.scene\", \"Title\": \"N\", \"Notices\": false}]}");
    ExportCommand::Line missing = named;
    missing.preset = "Weekly";
    refusedRun(missing, "Weekly", "a preset that is not there");

    // The preset: its own scene and title, --package replacing its Output; --package-scene replacing its StartupScene.
    outcome = ExportCommand::Run(ExportCommand::Line{"dist/n", "Nightly", "", false}, root, program);
    CHECK_MSG(outcome.exitCode == 0, outcome.json);
    CHECK(!fs::exists(root / "ignored"));
    CHECK(readAll(root / "dist" / "n" / GameRuntime::kManifestFilename).find("\"N\"") != std::string::npos);
    writeAll(root / "assets" / "scenes" / "Other.scene", "other");
    outcome = ExportCommand::Run(ExportCommand::Line{"dist/o", "Nightly", "assets/scenes/Other.scene", false}, root, program);
    CHECK_MSG(outcome.exitCode == 0, outcome.json);
    CHECK(readAll(root / "dist" / "o" / GameRuntime::kManifestFilename).find("Other.scene") != std::string::npos);

    const ExportCommand::Outcome refusedLine = ExportCommand::Refused("unknown \"thing\"");
    CHECK(refusedLine.exitCode == 2 && firstNote(oneLine(refusedLine)) == "unknown \"thing\"");
}

// The dialog itself, drawn in an ImGui context with no backend: every state draws without an assertion, says nothing until a button is pressed, and
// reads and writes nothing by being drawn. (What its buttons do is the next case.)
static void testTheDialogDrawsEveryState() {
    cleanup();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 720.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.IniFilename = nullptr;

    const fs::path root = makeGameProject();
    ExportDialog dialog(root);
    const auto frames = [&](int count) {
        std::string said;
        for (int i = 0; i < count; ++i) {
            ImGui::NewFrame();
            bool isError = false;
            said += dialog.OnImGuiRender("assets/scenes/Main.scene", isError);
            ImGui::Render();
        }
        return said;
    };
    const auto vertices = [] {
        int total = 0;
        const ImDrawData* data = ImGui::GetDrawData();
        for (int n = 0; n < data->CmdListsCount; ++n) total += data->CmdLists[n]->VtxBuffer.Size;
        return total;
    };
    CHECK_MSG(frames(2).empty() && !dialog.IsOpen() && vertices() == 0, "a closed dialog draws nothing");

    for (const char* text : {static_cast<const char*>(nullptr), "{\"Version\": 1, \"Presets\": [", "{\"Version\": 1, \"Presets\": []}",
                             "{\"Version\": 1, \"Presets\": [{\"Name\": \"A\", \"Output\": \"a\"}, {\"Name\": \"B\", \"Output\": \"b\", \"Platform\": \"linux\"}]}"}) {
        std::error_code ec;
        fs::remove(root / kExportPresetsFilename, ec);
        if (text != nullptr) writeAll(root / kExportPresetsFilename, text);
        const std::string before = readAll(root / kExportPresetsFilename);
        dialog.Open();
        CHECK(frames(3).empty());
        CHECK_MSG(dialog.IsOpen() && vertices() > 0, text == nullptr ? "with no file it draws" : text);
        CHECK(readAll(root / kExportPresetsFilename) == before);
        CHECK(fs::exists(root / kExportPresetsFilename) == (text != nullptr));
    }
    ImGui::DestroyContext();
    cleanup();
}

// The dialog's buttons, clicked: the file is made, a preset chosen in the list is the one Export runs, and Close runs nothing. The items are found by
// walking the pointer over the window and asking ImGui what is under it.
static void testTheDialogsButtonsDoWhatTheySay() {
    cleanup();
    UIFonts::Reset();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 720.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.IniFilename = nullptr;

    const fs::path root = makeGameProject();
    ExportDialog dialog(root);
    const auto frames = [&](int count) {
        std::string said;
        for (int i = 0; i < count; ++i) {
            ImGui::NewFrame();
            bool isError = false;
            said += dialog.OnImGuiRender("assets/scenes/Main.scene", isError);
            ImGui::Render();
        }
        return said;
    };
    const auto hovered = [&](const ImVec2& at) {
        io.AddMousePosEvent(at.x, at.y);
        frames(2);
        return ImGui::GetCurrentContext()->HoveredId;
    };
    const auto click = [&](const ImVec2& at) {
        io.AddMousePosEvent(at.x, at.y);
        std::string said = frames(2);
        io.AddMouseButtonEvent(0, true);
        said += frames(1);
        io.AddMouseButtonEvent(0, false);
        said += frames(2);
        return said;
    };
    // The items down the dialog's left side, top to bottom, each with its middle.
    const auto itemsDown = [&] {
        struct Found {
            ImGuiID id;
            float top, bottom;
        };
        std::vector<Found> found;
        const ImGuiWindow* window = ImGui::FindWindowByName("Export");
        if (window == nullptr) return std::vector<std::pair<ImGuiID, ImVec2>>();
        const float x = window->Pos.x + 24.0f;
        for (float y = window->Pos.y; y < window->Pos.y + window->Size.y; y += 2.0f) {
            const ImGuiID id = hovered(ImVec2(x, y));
            if (id == 0) continue;
            if (!found.empty() && found.back().id == id) found.back().bottom = y;
            else found.push_back({id, y, y});
        }
        std::vector<std::pair<ImGuiID, ImVec2>> items;
        for (const Found& item : found) items.push_back({item.id, ImVec2(x, (item.top + item.bottom) * 0.5f)});
        return items;
    };
    const auto exportId = [] { return ImGui::FindWindowByName("Export")->GetID("Export"); };

    // No file: the one item is "Create default preset", and clicking it writes the file.
    dialog.Open();
    frames(3);
    std::vector<std::pair<ImGuiID, ImVec2>> items = itemsDown();
    CHECK_MSG(items.size() >= 1 && items.front().first == ImGui::FindWindowByName("Export")->GetID("Create default preset"),
              "the first item with no file: " + std::to_string(items.size()));
    if (!items.empty()) {
        CHECK_MSG(click(items.front().second) == "Wrote export_presets.json.", "the button says what it did");
        CHECK(fs::exists(root / kExportPresetsFilename) && dialog.IsOpen());
    }

    // Two presets: B's row is clicked and Export runs B, not A.
    const std::string common = "\"Executable\": \"bin/game\", \"StartupScene\": \"assets/scenes/Main.scene\", \"Trees\": [\"shaders\", \"scenes\"]";
    writeAll(root / kExportPresetsFilename, "{\"Version\": 1, \"Presets\": [{\"Name\": \"A\", \"Output\": \"dist/A\", " + common +
                                                 "}, {\"Name\": \"B\", \"Output\": \"dist/B\", " + common + "}]}");
    dialog.Open();
    frames(3);
    items = itemsDown();
    std::size_t at = 0;
    while (at < items.size() && items[at].first != exportId()) ++at;
    CHECK_MSG(at >= 2 && at < items.size(), "the rows are above Export: " + std::to_string(at) + " of " + std::to_string(items.size()));
    if (at >= 2 && at < items.size()) {
        CHECK_MSG(click(items[at - 1].second).empty() && dialog.IsOpen(), "choosing a row runs nothing");
        CHECK(!fs::exists(root / "dist"));
        const std::string said = click(items[at].second);
        CHECK_MSG(said.find("Packaged") == 0 && !dialog.IsOpen(), said);
        CHECK(fs::exists(root / "dist" / "B" / "game") && !fs::exists(root / "dist" / "A"));

        // Opened again, the first is the choice; and Close runs nothing.
        std::error_code ec;
        fs::remove_all(root / "dist", ec);
        dialog.Open();
        frames(3);
        const ImGuiID close = ImGui::FindWindowByName("Export")->GetID("Close");
        ImVec2 where = items[at].second;
        while (hovered(where) != close && where.x < items[at].second.x + 600.0f) where.x += 8.0f;
        CHECK_MSG(hovered(where) == close, "Close is beside Export");
        CHECK_MSG(click(where).empty() && !dialog.IsOpen() && !fs::exists(root / "dist"), "Close runs nothing");
        dialog.Open();
        frames(3);
        const std::string again = click(items[at].second);
        CHECK_MSG(again.find("Packaged") == 0 && fs::exists(root / "dist" / "A" / "game") && !fs::exists(root / "dist" / "B"), again);
    }
    ImGui::DestroyContext();
    cleanup();
}

static void runTests() {
    const ::test::OwnTempFolder ownTemp("exportpreset");
    testAMinimalPresetTakesItsDefaults();
    testEveryKeyRoundTripsAndASecondWriteIsTheSameBytes();
    testAnUnknownKeyIsRefusedByName();
    testEveryKeyRefusesTheWrongType();
    testTheVersionIsOneOrTheFileIsRefused();
    testNamesAndOutputs();
    testSizesAreBothOrNeitherAndInRange();
    testThePlatformsAndTheTrees();
    testTheNamedFilesAreUnderAssetsAndThePathsAreRelative();
    testAPackIsAPlainFileName();
    testTheRelativePathRules();
    testTheExcludePatterns();
    testTheFileIsMissingBrokenOrLoaded();
    testTheDefaultPreset();
    testEveryKeyOfAPresetReachesItsOption();
    testAPresetForAnotherPlatformNeedsItsOwnProgram();
    testReadingAFontTableDefinesNothing();
    testTheModelRunsAPresetFromTheFile();
    testAWholeNameInsideTheProjectIsTheProjects();
    testTheManifestNamesAreTheOnesTheRuntimeOpens();
    testTheDialogDrawsEveryState();
    testTheDialogsButtonsDoWhatTheySay();
    testTheCommandsGrammar();
    testTheCommandPackages();
}

TEST_MAIN("test_exportpreset", 660)

// Tests for "Package Standalone Game".
//
// This is the feature with the worst failure history in the repository and it
// had no test at all. Its own header records the two bugs: it once printed
// SUCCESS over an empty folder, and it wrote a hardcoded scene literal into
// every manifest, so "package the current scene" shipped whatever was last
// saved to MainScene.scene no matter which scene was actually open.
//
// Both are the same shape of bug - a packaging step that reports success it has
// not earned - and neither is visible until someone else runs the folder. CI's
// output check only proves the binaries exist.
//
// It touches no Vulkan entry point: it is a file copy, a directory walk and a
// manifest write, which is why it can be tested here at all.

#include "TestHarness.hpp"

#include "editor/GamePackager.hpp"
#include "core/AssetDatabase.hpp"
#include "core/AssetIO.hpp"
#include "core/PackFile.hpp"
#include "core/ExportPreset.hpp"
#include "core/GameRuntime.hpp"
#include "core/Json.hpp"
#include "core/UIFonts.hpp"
#include "platform/ExecutablePath.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace Supersonic;

namespace {

fs::path scratchRoot() {
    return fs::temp_directory_path() / "supersonic_packaging_test";
}

std::string readFile(const fs::path& p) {
    std::ifstream file(p, std::ios::binary);
    if (!file.is_open()) return {};
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

// The licence texts of the engine in a scratch root: what licences/index.tsv names, and the two files at the top.
static void putNotices(const fs::path& root) {
    const auto put = [](const fs::path& path, const std::string& text) {
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        std::ofstream(path, std::ios::binary) << text;
    };
    put(root / "LICENSE", "engine licence");
    put(root / "THIRD_PARTY_LICENSES.md", "the list");
    put(root / "licences" / "index.tsv", "# comment\nA.txt\tsrc\t-\t-\tOne\nB.txt\tsrc\t1\t2\tTwo\nB.txt\tsrc\t4\t5\tTwo\n");
    put(root / "licences" / "A.txt", "text a");
    put(root / "licences" / "B.txt", "text b");
}

void cleanup() {
    std::error_code ec;
    fs::remove_all(scratchRoot(), ec);
}

} // namespace

// The bug the header names: the startup scene was a literal in the .cpp, so
// every package booted MainScene regardless of what was open.
static void testTheManifestNamesTheSceneItWasGiven() {
    cleanup();
    const fs::path out = scratchRoot() / "GameRelease";

    const auto result = GamePackager::PackageStandaloneGame(
        out.string(), "assets/scenes/Level7.scene");

    CHECK_MSG(result.ok, result.message);

    const fs::path manifestPath = out / GameRuntime::kManifestFilename;
    CHECK_MSG(fs::exists(manifestPath),
              "without a manifest the copied binary starts the editor");

    const GameManifest manifest = GameRuntime::Parse(readFile(manifestPath));
    CHECK_MSG(manifest.isGame,
              "the marker is the only thing telling the binary it is a game");
    CHECK_MSG(manifest.startupScene == "assets/scenes/Level7.scene",
              "the packaged scene must be the one asked for, not a literal");
    CHECK_MSG(manifest.title == "GameRelease",
              "the title comes from the output folder");

    cleanup();
}

// ---- What the one-click package holds (X5, step 1) ------------------------------------------------------------------------
//
// Written against the packager as it was, BEFORE export presets rebuilt it, so that "the one-click ships what it shipped" is
// held by the files themselves and not by a list copied out of the packager. The trees are named HERE, on purpose: an edit
// that drops one from the packager's list is exactly what this must see.

static const char* const kShippedTrees[] = {"shaders", "scenes", "textures", "models", "materials",
                                            "audio",   "prefabs", "branding", "input",   "fonts"};

// Every regular file under `folder`, named relative to `base` with '/', following links as a copy does.
static std::set<std::string> filesUnder(const fs::path& base, const fs::path& folder) {
    std::set<std::string> found;
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) return found;
    for (auto it = fs::recursive_directory_iterator(folder, fs::directory_options::follow_directory_symlink, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code entry;
        if (it->is_regular_file(entry)) found.insert(it->path().lexically_relative(base).generic_string());
    }
    return found;
}

// The project's files a package is made of: the ten asset trees and the textures extracted out of .glb files.
static std::set<std::string> projectFilesShipped() {
    std::set<std::string> files;
    for (const char* tree : kShippedTrees) {
        const std::set<std::string> in = filesUnder(".", fs::path("assets") / tree);
        files.insert(in.begin(), in.end());
    }
    const std::set<std::string> cache = filesUnder(".", fs::path("cache") / "gltf");
    files.insert(cache.begin(), cache.end());
    return files;
}

static void testTheOneClickShipsEveryProjectFileAndNothingElse() {
    cleanup();
    const fs::path out = scratchRoot() / "GameRelease";

    // Taken before AND after: other suites write scratch into cache/gltf while this one runs, so a file that was there
    // throughout must be in the package and a file in the package must have been there at some point.
    const std::set<std::string> before = projectFilesShipped();
    const auto result = GamePackager::PackageStandaloneGame(out.string(), "assets/scenes/MainScene.scene");
    CHECK_MSG(result.ok, result.message);
    const std::set<std::string> after = projectFilesShipped();

    std::set<std::string> shipped = filesUnder(out, out / "assets");
    const std::set<std::string> shippedCache = filesUnder(out, out / "cache");
    shipped.insert(shippedCache.begin(), shippedCache.end());

    std::string missing, extra;
    size_t compared = 0;
    for (const std::string& file : before) {
        if (after.count(file) == 0) continue;
        ++compared;
        if (shipped.count(file) == 0) missing += " " + file;
        else if (readFile(out / file) != readFile(file)) missing += " " + file + "(changed)";
    }
    for (const std::string& file : shipped) {
        if (before.count(file) == 0 && after.count(file) == 0) extra += " " + file;
    }
    CHECK_MSG(missing.empty(), "every file of the ten trees and cache/gltf is in the package, unchanged; missing:" + missing);
    CHECK_MSG(extra.empty(), "and nothing else is under the package's assets and cache:" + extra);
    CHECK_MSG(compared > 20, "and there were files to compare (this project has shaders, scenes, textures and models)");

    // The manifest, byte for byte: what a game that shipped before presets existed reads.
    GameManifest expected;
    expected.isGame = true;
    expected.title = "GameRelease";
    expected.startupScene = "assets/scenes/MainScene.scene";
    // The project's own input map is named, or a game whose map was edited plays with the built-in bindings.
    expected.inputMap = "assets/input/default.inputmap";
    // S30: the manifest asks for the script plugin exactly when one is among the libraries shipped, which is when one sits beside this suite.
    std::error_code beside;
    for (const char* name : {"GameScripts.so", "GameScripts.dll", "GameScripts.dylib"})
        expected.scriptPlugin = expected.scriptPlugin || fs::exists(fs::path(ExecutablePath()).parent_path() / name, beside);
    const std::string written = readFile(out / GameRuntime::kManifestFilename);
    CHECK_MSG(written == ::test::textModeBytes(GameRuntime::Serialize(expected)), "the manifest is what Serialize makes of those keys:\n" + written);

    // The licence texts (S33), from this checkout: the one-click ships them too.
    CHECK_MSG(readFile(out / "licenses" / "LICENSE") == readFile("LICENSE"), "licenses/LICENSE is the engine's");
    CHECK_MSG(readFile(out / "licenses" / "THIRD_PARTY_LICENSES.md") == readFile("THIRD_PARTY_LICENSES.md"), "and the list");
    std::set<std::string> texts = filesUnder("licences", "licences");
    CHECK_MSG(texts.size() > 10, "licences/ holds the texts");
    for (const std::string& text : texts) {
        CHECK_MSG(readFile(out / "licenses" / text) == readFile(fs::path("licences") / text), "licenses/" + text);
    }

    cleanup();
}

// The other bug: SUCCESS printed over a folder with no executable in it.
static void testTheBinaryIsActuallyThere() {
    cleanup();
    const fs::path out = scratchRoot() / "WithBinary";

    const auto result = GamePackager::PackageStandaloneGame(
        out.string(), "assets/scenes/MainScene.scene");
    CHECK_MSG(result.ok, result.message);

    // The running executable is this test binary, which is the point: the
    // packager locates whatever is running rather than guessing a build layout.
    bool foundExecutable = false;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(out, ec)) {
        if (!entry.is_regular_file()) continue;
        if (entry.path().filename() == GameRuntime::kManifestFilename) continue;
        const std::string ext = entry.path().extension().string();
        if (ext == ".dll" || ext == ".so" || ext == ".dylib") continue;
        foundExecutable = true;
    }
    CHECK_MSG(foundExecutable, "a package with no binary in it is not a package");
    // Named, so that any other top-level file cannot stand in for the executable.
    const fs::path running = fs::path(ExecutablePath()).filename();
    CHECK_MSG(fs::is_regular_file(out / running), "the running executable's own file is in the package: " + running.string());

    cleanup();
}

// A packaged folder must be readable by the loader that will open it. These two
// have disagreed before, which is why kManifestFilename is shared rather than
// spelled out in each.
static void testTheManifestRoundTripsThroughTheLoader() {
    cleanup();
    const fs::path out = scratchRoot() / "RoundTrip";

    const auto result = GamePackager::PackageStandaloneGame(
        out.string(), "assets/scenes/Boss.scene");
    CHECK_MSG(result.ok, result.message);

    const GameManifest parsed =
        GameRuntime::Parse(readFile(out / GameRuntime::kManifestFilename));
    const GameManifest reparsed = GameRuntime::Parse(GameRuntime::Serialize(parsed));

    CHECK(reparsed.isGame == parsed.isGame);
    CHECK(reparsed.startupScene == parsed.startupScene);
    CHECK(reparsed.title == parsed.title);

    cleanup();
}

// Packaging twice over the same folder must overwrite rather than fail, because
// that is what pressing the button twice does.
static void testPackagingIsRepeatable() {
    cleanup();
    const fs::path out = scratchRoot() / "Twice";

    const auto first = GamePackager::PackageStandaloneGame(
        out.string(), "assets/scenes/One.scene");
    CHECK_MSG(first.ok, first.message);

    const auto second = GamePackager::PackageStandaloneGame(
        out.string(), "assets/scenes/Two.scene");
    CHECK_MSG(second.ok, second.message);

    const GameManifest manifest =
        GameRuntime::Parse(readFile(out / GameRuntime::kManifestFilename));
    CHECK_MSG(manifest.startupScene == "assets/scenes/Two.scene",
              "the second package must replace the first, not be ignored by it");

    cleanup();
}

// A path that cannot be created has to be reported as a failure. Reporting
// success here is the exact class of bug this whole suite exists for.
static void testAnImpossibleDestinationFails() {
    cleanup();

    // An existing FILE where the output directory should go: create_directories
    // cannot produce a directory at that path.
    const fs::path root = scratchRoot();
    std::error_code ec;
    fs::create_directories(root, ec);

    const fs::path blocker = root / "blocked";
    { std::ofstream file(blocker); file << "not a directory"; }

    const auto result = GamePackager::PackageStandaloneGame(
        (blocker / "inside").string(), "assets/scenes/MainScene.scene");

    CHECK_MSG(!result.ok, "packaging into a path that cannot exist must not report success");
    CHECK_MSG(!result.message.empty(), "and must say what went wrong");

    cleanup();
}

// A runtime library that fails to copy used to call ec.clear() and carry on, so
// a game missing the one plugin it cannot run without was announced as packaged
// successfully. It is a partial package now, and it says which file.
//
// Deterministic rather than dependent on what happens to sit beside this
// binary: it plants a probe library next to the executable so there is
// certainly one to copy, then puts a DIRECTORY at the destination name, which
// copy_file cannot overwrite. An earlier draft searched for an existing .dll
// and returned early when it found none - which is exactly the soft pass the
// TestHarness check floor exists to catch, and it passed vacuously here.
static void testAFailedRuntimeLibraryCopyIsNotASuccess() {
    cleanup();
    const fs::path out = scratchRoot() / "Partial";
    std::error_code ec;
    fs::create_directories(out, ec);

    const fs::path exeDir = fs::path(ExecutablePath()).parent_path();
    const fs::path probe = exeDir / "supersonic_packaging_probe.dll";
    { std::ofstream file(probe, std::ios::binary); file << "probe"; }

    // The destination name is taken by something copy_file cannot write over.
    fs::create_directories(out / probe.filename(), ec);

    const auto result = GamePackager::PackageStandaloneGame(
        out.string(), "assets/scenes/MainScene.scene");

    CHECK_MSG(!result.ok, "a library that did not copy must not report a clean package");
    CHECK_MSG(result.message.find(probe.filename().string()) != std::string::npos,
              "and must name the file that failed: " + result.message);

    fs::remove(probe, ec);
    cleanup();
}

// The same probe, unobstructed, must land in the package - otherwise the test
// above would pass just as well against a packager that copied nothing at all.
static void testRuntimeLibrariesAreCopied() {
    cleanup();
    const fs::path out = scratchRoot() / "WithLibs";
    std::error_code ec;

    const fs::path exeDir = fs::path(ExecutablePath()).parent_path();
    const fs::path probe = exeDir / "supersonic_packaging_probe.dll";
    { std::ofstream file(probe, std::ios::binary); file << "probe"; }

    const auto result = GamePackager::PackageStandaloneGame(
        out.string(), "assets/scenes/MainScene.scene");

    CHECK_MSG(result.ok, result.message);
    CHECK_MSG(fs::exists(out / probe.filename()),
              "a runtime library beside the binary belongs in the package");

    fs::remove(probe, ec);
    cleanup();
}

// Hot reload loads numbered copies of the script plugin, so a build tree fills
// up with GameScripts.loaded1.dll and friends. Shipping those puts a stale copy
// of the game's scripts in the release folder.
static void testScratchHotReloadCopiesAreNotShipped() {
    cleanup();
    const fs::path out = scratchRoot() / "NoScratch";
    std::error_code ec;

    const fs::path exeDir = fs::path(ExecutablePath()).parent_path();
    const fs::path scratch = exeDir / "supersonic_probe.loaded7.dll";
    { std::ofstream file(scratch, std::ios::binary); file << "stale"; }

    const auto result = GamePackager::PackageStandaloneGame(
        out.string(), "assets/scenes/MainScene.scene");

    CHECK_MSG(result.ok, result.message);
    CHECK_MSG(!fs::exists(out / scratch.filename()),
              "a hot-reload scratch copy must not be shipped");

    fs::remove(scratch, ec);
    cleanup();
}

// A packaged game loads the script plugin only when its manifest asks (S30), so the packager asks when it ships one, and an editor-packaged game keeps its scripts.
static void testAPackagedGameAsksForTheScriptPluginItShips() {
    CHECK(GamePackager::IsScriptPlugin("GameScripts.so") && GamePackager::IsScriptPlugin("GameScripts.dll") && GamePackager::IsScriptPlugin("x/GameScripts.dylib"));
    CHECK_MSG(!GamePackager::IsScriptPlugin("GameScripts.loaded41-1.so") && !GamePackager::IsScriptPlugin("MyGameScripts.so") &&
                  !GamePackager::IsScriptPlugin("libgame.so"),
              "only the plugin itself: not a copy of it, not another library");

    cleanup();
    std::error_code ec;
    const fs::path exeDir = fs::path(ExecutablePath()).parent_path();
    // A plugin under another platform's extension: the engine does not load it, so no suite running beside this one is disturbed.
#if defined(_WIN32)
    const fs::path probe = exeDir / "GameScripts.dylib";
#else
    const fs::path probe = exeDir / "GameScripts.dll";
#endif
    bool realOneBeside = false;
    for (const char* name : {"GameScripts.so", "GameScripts.dll", "GameScripts.dylib"}) realOneBeside = realOneBeside || fs::exists(exeDir / name, ec);

    const auto without = GamePackager::PackageStandaloneGame((scratchRoot() / "NoPlugin").string(), "assets/scenes/MainScene.scene");
    CHECK_MSG(without.ok, without.message);
    CHECK_MSG(GameRuntime::Parse(readFile(scratchRoot() / "NoPlugin" / GameRuntime::kManifestFilename)).scriptPlugin == realOneBeside,
              std::string("the key is written exactly when a plugin is shipped (one beside the test already: ") + (realOneBeside ? "yes" : "no") + ")");

    { std::ofstream file(probe, std::ios::binary); file << "probe"; }
    const auto with = GamePackager::PackageStandaloneGame((scratchRoot() / "WithPlugin").string(), "assets/scenes/MainScene.scene");
    CHECK_MSG(with.ok, with.message);
    CHECK_MSG(GameRuntime::Parse(readFile(scratchRoot() / "WithPlugin" / GameRuntime::kManifestFilename)).scriptPlugin, "a shipped plugin is asked for");
    fs::remove(probe, ec);
    cleanup();
}

// Textures extracted out of a .glb live in cache/, not assets/, because they
// are generated. But a scene that uses one serialises a cache/gltf/... path
// into its material, and the packaged game looks for exactly that path beside
// its own executable.
//
// It could regenerate them - the .glb ships and the mesh resolves first - but
// only where the install directory is writable, which under Program Files it is
// not. The failure there is permanent: TextureRegistry caches a failed load as
// a checkerboard.
static void testExtractedGlbTexturesAreShipped() {
    cleanup();
    const fs::path out = scratchRoot() / "WithCache";
    std::error_code ec;

    // The packager copies whatever is in cache/gltf relative to the working
    // directory, which for a test run is the project root.
    const fs::path cacheDir = fs::path("cache") / "gltf";
    fs::create_directories(cacheDir, ec);
    const fs::path probe = cacheDir / "supersonic_packaging_probe-image0.png";
    { std::ofstream file(probe, std::ios::binary); file << "png-ish"; }

    const auto result = GamePackager::PackageStandaloneGame(
        out.string(), "assets/scenes/MainScene.scene");
    CHECK_MSG(result.ok, result.message);

    CHECK_MSG(fs::exists(out / "cache" / "gltf" / probe.filename()),
              "a texture extracted from a .glb has to travel with the game that "
              "serialised its path");

    fs::remove(probe, ec);
    cleanup();
}

// A packaged game that ships assets WITHOUT their sidecars resolves every
// reference by path, which is the behaviour asset identity exists to replace -
// and it would do it silently, in somebody else's build, which is this feature's
// signature failure. Worse, running --import-assets in that tree would mint
// fresh identities that disagree with the project's.
//
// Nothing filters them out today: the assets tree is copied wholesale, and the
// extension list further up this file gates the RUNTIME LIBRARIES next to the
// executable, not this. That is exactly the sort of thing that stops being true
// without anyone noticing, so it is asserted rather than reasoned about.
static void testAPackagedGameShipsAssetIdentities() {
    cleanup();
    const fs::path out = scratchRoot() / "GameRelease";

    const auto result = GamePackager::PackageStandaloneGame(
        out.string(), "assets/scenes/MainScene.scene");
    CHECK_MSG(result.ok, result.message);

    size_t sidecars = 0;
    std::error_code ec;
    const fs::path textures = out / "assets" / "textures";
    if (fs::is_directory(textures, ec)) {
        for (const auto& entry : fs::directory_iterator(textures, ec)) {
            if (entry.is_regular_file(ec) && entry.path().extension() == ".meta") ++sidecars;
        }
    }

    // The project has three textures, each with an identity. If the source tree
    // has not been imported there is nothing to ship and nothing to assert, so
    // the check is on the RATIO rather than a bare count.
    size_t sourceSidecars = 0;
    if (fs::is_directory("assets/textures", ec)) {
        for (const auto& entry : fs::directory_iterator("assets/textures", ec)) {
            if (entry.is_regular_file(ec) && entry.path().extension() == ".meta") ++sourceSidecars;
        }
    }

    CHECK_MSG(sidecars == sourceSidecars,
              "every .meta in the source tree has to reach the packaged one, or a "
              "shipped build resolves nothing by identity");
    CHECK_MSG(sourceSidecars > 0,
              "and the project itself must have identities, or this proves nothing");

    cleanup();
}

// The string tables a game shows its keys in must travel with it (HU4), as its fonts do: a package without them shows keys where its labels were. assets/lang is
// not one of the default trees, so that a project without tables reports nothing new; a folder the project's own game.manifest names is named in the manifest.
static void testAPackagedGameCarriesItsStrings() {
    cleanup();
    struct Back {
        fs::path was = fs::current_path();
        ~Back() {
            std::error_code ec;
            fs::current_path(was, ec);
            UIFonts::Reset();
        }
    } back;

    const fs::path project = scratchRoot() / "project";
    std::error_code ec;
    for (const char* folder : {"lang", "text", "fonts"}) fs::create_directories(project / "assets" / folder, ec);
    const auto write = [](const fs::path& path, const std::string& text) { std::ofstream(path, std::ios::binary) << text; };
    putNotices(project);
    fs::current_path(project, ec);
    CHECK_MSG(!ec, "the scratch project is entered");
    UIFonts::Reset();
    const auto package = [&](const std::string& name) { return GamePackager::PackageStandaloneGame((scratchRoot() / name).string(), "assets/scenes/MainScene.scene"); };
    const auto manifestOf = [&](const std::string& name) { return readFile(scratchRoot() / name / GameRuntime::kManifestFilename); };
    const auto shipped = [&](const std::string& name, const char* file) { return readFile(scratchRoot() / name / "assets" / file); };

    const std::string english = R"({"language": "en", "strings": {"menu.play": "Play"}})";
    const std::string german = R"({"language": "de", "strings": {"menu.play": "Spielen"}})";

    // A game's own tables, in a format of its own, at assets/lang: not the engine's, so not carried, as before.
    write(project / "assets" / "lang" / "en.json", R"({"menu.play": "Play"})");
    const auto own = package("Own");
    CHECK_MSG(own.ok, own.message);
    CHECK_MSG(!fs::exists(scratchRoot() / "Own" / "assets" / "lang"), "a game's own tables are left as they were");
    CHECK_MSG(manifestOf("Own").find("\"Strings\"") == std::string::npos, manifestOf("Own"));

    // The engine's tables there: carried, and the manifest needs no key for the conventional folder.
    write(project / "assets" / "lang" / "en.json", english);
    write(project / "assets" / "lang" / "de.json", german);
    const auto conventional = package("Conventional");
    CHECK_MSG(conventional.ok, conventional.message);
    CHECK_MSG(shipped("Conventional", "lang/en.json") == english && shipped("Conventional", "lang/de.json") == german, "both tables are in the package");
    CHECK_MSG(manifestOf("Conventional").find("\"Strings\"") == std::string::npos, manifestOf("Conventional"));

    // The project's own manifest names another folder: that one is carried and named.
    write(project / "assets" / "text" / "en.json", english);
    write(project / GameRuntime::kManifestFilename, R"({"Game": true, "Strings": "assets/text"})");
    const auto named = package("Named");
    CHECK_MSG(named.ok, named.message);
    CHECK_MSG(shipped("Named", "text/en.json") == english, "the named folder is carried");
    CHECK_MSG(GameRuntime::Parse(manifestOf("Named")).strings == "assets/text", manifestOf("Named"));

    // A named folder that is not there is not a success: the game would start showing keys.
    write(project / GameRuntime::kManifestFilename, R"({"Game": true, "Strings": "assets/nowhere"})");
    const auto missing = package("Missing");
    CHECK_MSG(!missing.ok && missing.message.find("assets/nowhere") != std::string::npos, "its package fails and names the folder: " + missing.message);

    fs::current_path(back.was, ec);
    cleanup();
}

// The UI fonts a game was authored with must travel with it (S13). A packaged game that started without its faces would draw every label in the default font and the
// folder would look right to anyone who had never seen the original, so the packager copies the table the editor loaded and every face it names, names the table in
// the manifest when it is not at the conventional path, and refuses to say it succeeded when a face is somewhere it cannot copy from.
// A scratch PROJECT: the packager reads `assets/` relative to the working directory, so the case moves there and back (and puts back the editor's own table).
static void testAPackagedGameCarriesItsFonts() {
    cleanup();
    struct Back {
        fs::path was = fs::current_path();
        ~Back() {
            std::error_code ec;
            fs::current_path(was, ec);
            UIFonts::Reset();
        }
    } back;

    const fs::path project = scratchRoot() / "project";
    std::error_code ec;
    fs::create_directories(project / "assets" / "fonts", ec);
    fs::create_directories(project / "assets" / "ui", ec);
    fs::create_directories(project / "elsewhere", ec);
    const auto write = [](const fs::path& path, const std::string& text) { std::ofstream(path, std::ios::binary) << text; };
    write(project / "assets" / "fonts" / "Body.ttf", "body-face");
    write(project / "assets" / "fonts" / "Fallback.ttf", "fallback-face");
    write(project / "assets" / "ui" / "Odd.ttf", "face-in-another-folder-of-assets");
    write(project / "elsewhere" / "Loose.ttf", "face-outside-assets");
    putNotices(project);   // the licence texts a complete package carries (testAPackageCarriesTheNotices)
    fs::current_path(project, ec);
    CHECK_MSG(!ec, "the scratch project is entered");

    const auto package = [&](const std::string& name) { return GamePackager::PackageStandaloneGame((scratchRoot() / name).string(), "assets/scenes/MainScene.scene"); };
    const auto manifestOf = [&](const std::string& name) { return readFile(scratchRoot() / name / GameRuntime::kManifestFilename); };

    // No table loaded: nothing about fonts anywhere, and the manifest is the one it always was.
    UIFonts::Reset();
    const auto none = package("NoFonts");
    CHECK_MSG(none.ok, none.message);
    CHECK_MSG(manifestOf("NoFonts").find("\"Fonts\":") == std::string::npos && !fs::exists(scratchRoot() / "NoFonts" / "assets" / "fonts" / "fonts.json"),
              "a project with no table ships none, and its manifest has no Fonts key");
    CHECK_MSG(readFile(scratchRoot() / "NoFonts" / "assets" / "fonts" / "Body.ttf") == "body-face",
              "but a font file lying in assets/fonts that no table names is carried with the assets, as every other asset folder is");

    // A table at the conventional path: shipped by the copy of assets/fonts, and the manifest says nothing (the runtime finds it there).
    write(project / "assets" / "fonts" / "fonts.json", "{\"Fonts\": {\"body\": [\"Body.ttf\", \"Fallback.ttf\"]}}");
    UIFonts::Reset();
    CHECK_MSG(UIFonts::LoadTable("assets/fonts/fonts.json").ok, "the table loads");
    const auto conventional = package("Conventional");
    CHECK_MSG(conventional.ok, conventional.message);
    const fs::path shipped = scratchRoot() / "Conventional" / "assets" / "fonts";
    CHECK_MSG(fs::exists(shipped / "fonts.json") && readFile(shipped / "Body.ttf") == "body-face" && readFile(shipped / "Fallback.ttf") == "fallback-face",
              "the table and both faces are in the packaged assets");
    CHECK_MSG(manifestOf("Conventional").find("\"Fonts\":") == std::string::npos, "and the manifest needs no key for the conventional path");

    // A table somewhere else under assets/, naming a face in yet another folder of assets/: all three are copied, and the manifest names the table.
    write(project / "assets" / "ui" / "ui_fonts.json", "{\"Fonts\": {\"title\": [\"Odd.ttf\"]}}");
    UIFonts::Reset();
    CHECK_MSG(UIFonts::LoadTable("assets/ui/ui_fonts.json").ok, "that table loads");
    const auto elsewhere = package("Elsewhere");
    CHECK_MSG(elsewhere.ok, elsewhere.message);
    CHECK_MSG(fs::exists(scratchRoot() / "Elsewhere" / "assets" / "ui" / "ui_fonts.json") && readFile(scratchRoot() / "Elsewhere" / "assets" / "ui" / "Odd.ttf") == "face-in-another-folder-of-assets",
              "the table and its face are copied from where they are");
    CHECK_MSG(manifestOf("Elsewhere").find("\"Fonts\": \"assets/ui/ui_fonts.json\"") != std::string::npos, "and the manifest names the table: " + manifestOf("Elsewhere"));
    const GameManifest reread = GameRuntime::Parse(manifestOf("Elsewhere"));
    CHECK_MSG(reread.fontTable == "assets/ui/ui_fonts.json", "which the runtime reads back");

    // A face outside assets/ cannot be shipped: the package says so and does not call itself a success, because the game would start without it.
    write(project / "assets" / "ui" / "loose_fonts.json", "{\"Fonts\": {\"title\": [\"../../elsewhere/Loose.ttf\"]}}");
    UIFonts::Reset();
    CHECK_MSG(UIFonts::LoadTable("assets/ui/loose_fonts.json").ok, "a table naming a face outside assets/ loads");
    const auto loose = package("Loose");
    CHECK_MSG(!loose.ok && loose.message.find("Loose.ttf") != std::string::npos, "its package fails and names the face: " + loose.message);

    // And a table that is itself outside assets/ (a --fonts for one run) is not shipped either.
    write(project / "elsewhere" / "table.json", "{\"Fonts\": {\"title\": [\"Loose.ttf\"]}}");
    UIFonts::Reset();
    CHECK_MSG(UIFonts::LoadTable("elsewhere/table.json").ok, "a table outside assets/ loads");
    const auto outside = package("Outside");
    CHECK_MSG(!outside.ok && outside.message.find("table.json") != std::string::npos, "its package fails and names the table: " + outside.message);

    // A face the table names under assets/ that is not there is not a success either: the package would start without it.
    write(project / "assets" / "ui" / "missing_fonts.json", "{\"Fonts\": {\"title\": [\"Absent.ttf\"]}}");
    UIFonts::Reset();
    CHECK_MSG(UIFonts::LoadTable("assets/ui/missing_fonts.json").ok, "a table naming a face that is not there loads (the loader reads no font)");
    const auto missing = package("Missing");
    CHECK_MSG(!missing.ok && missing.message.find("Absent.ttf") != std::string::npos, "its package fails and names the face: " + missing.message);

    fs::current_path(back.was, ec);
    cleanup();
}

// The packaged folder has to be one the RUNTIME will recognise.
//
// A game anchors its working directory to its own folder so it survives being
// launched from a shortcut, and it does that only when the assets are actually
// beside it. That test and this packager are two descriptions of one layout,
// written in different files, and nothing held them together: drop "shaders"
// from the packager's copy list and every packaged game keeps packaging
// successfully, keeps passing every other test in this suite, and dies on
// startup on a missing .spv.
//
// So rather than restating the list here - which is a copy, and copies drift -
// this packages for real and asks the runtime's own predicate about the result.
static void testAPackagedFolderIsOneTheRuntimeWillAnchorTo() {
    cleanup();
    const fs::path out = scratchRoot() / "Anchorable";

    const auto result = GamePackager::PackageStandaloneGame(
        out.string(), "assets/scenes/MainScene.scene");
    CHECK_MSG(result.ok, result.message);

    CHECK_MSG(LooksLikeAPackagedFolder(out),
              "the packager wrote a folder the runtime does not recognise as a "
              "packaged game; it will refuse to anchor and die on a missing shader");

    // And the negative that gives the positive its meaning. An empty directory
    // called `assets` is the case that actually shipped broken: it appears
    // beside a build output for ordinary reasons, so a check for the NAME
    // alone anchored the editor into its own build folder.
    const fs::path decoy = scratchRoot() / "Decoy";
    std::error_code ec;
    fs::create_directories(decoy / "assets", ec);
    CHECK_MSG(!LooksLikeAPackagedFolder(decoy),
              "a bare `assets` directory is not a packaged game, and treating it "
              "as one is what broke running a game out of its build tree");

    CHECK_MSG(!LooksLikeAPackagedFolder(scratchRoot() / "NoSuchFolder"),
              "a folder that is not there cannot be anchored to");
    CHECK_MSG(!LooksLikeAPackagedFolder({}),
              "an unknown executable directory must not anchor to the filesystem root");

    cleanup();
}


// ---- Options, plan and execute (X5, step 3) --------------------------------------------------------------------------------
//
// Every case below packages a small project of its own, in the scratch folder, with a made-up executable and libraries: never
// the repository's cache/, which four suites share under a lock.

static void put(const fs::path& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream(path, std::ios::binary) << text;
}

// A project with two shader folders (sources and .spv), a scene, a texture, an input map, an extracted texture, a program and
// two libraries beside it (one of them a hot-reload copy) and a second library folder.
static fs::path makeProject(const std::string& name) {
    const fs::path root = scratchRoot() / name;
    std::error_code ec;
    fs::remove_all(root, ec);
    put(root / "assets" / "shaders" / "basic.frag", "frag-source");
    put(root / "assets" / "shaders" / "basic.frag.spv", "frag-binary");
    put(root / "assets" / "shaders" / "sub" / "deep.frag", "deep-source");
    put(root / "assets" / "shaders" / "sub" / "deep.spv", "deep-binary");
    put(root / "assets" / "scenes" / "Main.scene", "scene");
    put(root / "assets" / "textures" / "t.png", "texture");
    put(root / "assets" / "input" / "default.inputmap", "map");
    put(root / "cache" / "gltf" / "emb.png", "extracted");
    put(root / "bin" / "game", "program");
    put(root / "bin" / "libplug.so", "library");
    put(root / "bin" / "GameScripts.loaded1.so", "stale");
    put(root / "bin" / "notes.txt", "not a library");
    put(root / "libs" / "libother.so", "other library");
    return root;
}

static PackageOptions optionsFor(const fs::path& root) {
    PackageOptions options;
    options.projectRoot = root;
    options.outputFolder = "out";
    options.executable = "bin/game";
    options.startupScene = "assets/scenes/Main.scene";
    options.strict = true;
    options.notices = false;   // the licence texts have their own cases (testAPackageCarriesTheNotices)
    return options;
}

// Everything under `folder`, folders and files, with the files' bytes; a folder that is not there says so.
static std::map<std::string, std::string> snapshot(const fs::path& folder) {
    std::map<std::string, std::string> all;
    std::error_code ec;
    if (!fs::exists(folder, ec)) return {{"<absent>", ""}};
    if (!fs::is_directory(folder, ec)) return {{"<file>", readFile(folder)}};
    for (auto it = fs::recursive_directory_iterator(folder, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code entry;
        all[it->path().lexically_relative(folder).generic_string()] = it->is_regular_file(entry) ? readFile(it->path()) : "<dir>";
    }
    return all;
}

static std::set<std::string> listed(const PackageReport& report) {
    std::set<std::string> paths;
    for (const PackagedFile& file : report.files) paths.insert(file.path);
    return paths;
}

static std::string describe(const PackageReport& report) {
    std::string text = report.message;
    for (const std::string& note : report.notes) text += " | " + note;
    return text;
}

static bool mentions(const PackageReport& report, const std::string& word) {
    return describe(report).find(word) != std::string::npos;
}

// The export is refused, says `words`, and leaves the output folder as it was (absent stays absent).
static void refusedPackage(const PackageOptions& options, const std::vector<std::string>& words, const char* what) {
    const fs::path out = options.outputFolder.empty() ? fs::path() : options.projectRoot / options.outputFolder;
    const std::map<std::string, std::string> before = out.empty() ? std::map<std::string, std::string>() : snapshot(out);
    const PackageReport report = GamePackager::Package(options);
    CHECK_MSG(report.status == PackageReport::Status::Refused, std::string(what) + " is refused: " + describe(report));
    for (const std::string& word : words) {
        CHECK_MSG(mentions(report, word), std::string(what) + ": the message says \"" + word + "\": " + describe(report));
    }
    CHECK_MSG(report.files.empty(), std::string(what) + ": nothing is listed as written");
    if (!out.empty()) CHECK_MSG(snapshot(out) == before, std::string(what) + ": the output folder is as it was");
}

static std::set<std::string> manifestPaths(const fs::path& folder);

// A package whose tables the game cannot read would stop at startup (HU4), so the packager reads what it will ship: a preset's export is refused, writing nothing, and
// the plain package says it is not whole. A file the export leaves out is not read, and a folder a preset lists among its trees is read all the same.
static void testAPackageWhoseStringTablesCannotBeReadIsNotASuccess() {
    cleanup();
    const fs::path root = makeProject("strings");
    const std::string english = R"({"language": "en", "strings": {"menu.play": "Play"}})";
    const std::string german = R"({"language": "de", "strings": {"menu.play": "Spielen"}})";
    put(root / "assets" / "lang" / "en.json", english);
    put(root / "assets" / "lang" / "de.json", R"({"language": "de", "strings": {"menu.play": "Spielen",}})");
    refusedPackage(optionsFor(root), {"de.json", "expected string"}, "a translation with a trailing comma");
    PackageOptions asTree = optionsFor(root);
    asTree.trees = {"shaders", "scenes", "textures", "lang"};
    refusedPackage(asTree, {"de.json", "expected string"}, "the same, with the folder among the preset's trees");

    PackageOptions plain = optionsFor(root);
    plain.strict = false;
    plain.outputFolder = "plain";
    const PackageReport loose = GamePackager::Package(plain);
    CHECK_MSG(loose.status == PackageReport::Status::Partial && mentions(loose, "de.json"), "the plain package is not whole: " + describe(loose));

    PackageOptions without = optionsFor(root);
    without.outputFolder = "without";
    without.excludes = {"assets/lang/de.json"};
    const PackageReport left = GamePackager::Package(without);
    CHECK_MSG(left.status == PackageReport::Status::Packaged, "a file that is left out is not read: " + describe(left));

    put(root / "assets" / "lang" / "de.json", german);
    put(root / "assets" / "lang" / "en.json", R"({"language": "en", "strings": {"menu.play": "Play",}})");
    refusedPackage(optionsFor(root), {"en.json", "expected string"}, "the English table itself with a trailing comma");
    put(root / "assets" / "lang" / "en.json", english);
    put(root / "assets" / "lang" / "also.json", german);
    refusedPackage(optionsFor(root), {"there is already a table of de"}, "two tables of one language");
    fs::remove(root / "assets" / "lang" / "also.json");
    PackageOptions right = optionsFor(root);
    right.outputFolder = "right";
    const PackageReport fine = GamePackager::Package(right);
    CHECK_MSG(fine.status == PackageReport::Status::Packaged, describe(fine));
    cleanup();
}

static void testAPackageCarriesTheNotices() {
    cleanup();
    const std::vector<std::string> shipped = {"licenses/A.txt", "licenses/B.txt", "licenses/LICENSE", "licenses/THIRD_PARTY_LICENSES.md", "licenses/index.tsv"};
    const fs::path root = makeProject("notices");
    putNotices(root);
    PackageOptions options = optionsFor(root);
    options.notices = true;
    // An exclude never strips a licence text.
    options.excludes = {"**/*.txt", "**/LICENSE"};
    options.title = "Notices";   // else the folder's name, which differs between the two exports compared below

    PackageReport report = GamePackager::Package(options);
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));
    const fs::path out = root / "out";
    CHECK(readFile(out / "licenses" / "LICENSE") == "engine licence");
    CHECK(readFile(out / "licenses" / "THIRD_PARTY_LICENSES.md") == "the list");
    CHECK(readFile(out / "licenses" / "A.txt") == "text a" && readFile(out / "licenses" / "B.txt") == "text b");
    CHECK(readFile(out / "licenses" / "index.tsv") == readFile(root / "licences" / "index.tsv"));
    for (const std::string& path : shipped) {
        CHECK_MSG(std::any_of(report.files.begin(), report.files.end(), [&](const PackagedFile& f) { return f.path == path; }),
                  path + " is in the report");
        CHECK_MSG(manifestPaths(out).count(path) == 1, path + " is listed in package.manifest.json");
    }

    // Two exports are identical.
    PackageOptions second = options;
    second.outputFolder = "again";
    CHECK(GamePackager::Package(second).status == PackageReport::Status::Packaged);
    CHECK(snapshot(out) == snapshot(root / "again"));

    // Opted out: no folder, and success; and the next export of a folder that had them removes them.
    options.notices = false;
    report = GamePackager::Package(options);
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));
    CHECK_MSG(!fs::exists(out / "licenses"), "opted out, the last export's licence texts are removed");

    // A file the index names that is not there, or one of the two at the top: partial, naming it.
    options.notices = true;
    fs::remove(root / "licences" / "B.txt");
    report = GamePackager::Package(options);
    CHECK_MSG(report.status == PackageReport::Status::Partial && mentions(report, "B.txt"), describe(report));
    CHECK_MSG(readFile(out / "licenses" / "A.txt") == "text a", "what is there is still shipped");
    put(root / "licences" / "B.txt", "text b");
    fs::remove(root / "LICENSE");
    report = GamePackager::Package(options);
    CHECK_MSG(report.status == PackageReport::Status::Partial && mentions(report, "LICENSE"), describe(report));
    put(root / "LICENSE", "engine licence");
    CHECK(GamePackager::Package(options).status == PackageReport::Status::Packaged);

    // A named root wins over the project root, whose own LICENSE is the game's.
    const fs::path engine = scratchRoot() / "engine";
    std::error_code ec;
    fs::remove_all(engine, ec);
    putNotices(engine);
    put(engine / "LICENSE", "the engine's own");
    put(root / "LICENSE", "the game's own");
    options.noticesRoot = engine;
    report = GamePackager::Package(options);
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));
    CHECK(readFile(out / "licenses" / "LICENSE") == "the engine's own");

    // A root that holds no index gives nothing: a game's LICENSE never ships as the engine's.
    options.noticesRoot.clear();
    fs::remove_all(root / "licences", ec);
    report = GamePackager::Package(options);
    CHECK_MSG(report.status == PackageReport::Status::Partial && mentions(report, "licences/index.tsv"), describe(report));
    CHECK_MSG(!fs::exists(out / "licenses"), "no licence text at all, and the game's own LICENSE not among them");
    options.noticesRoot = root / "nowhere";
    report = GamePackager::Package(options);
    CHECK_MSG(report.status == PackageReport::Status::Partial && mentions(report, "nowhere"), describe(report));
}

static void testAnExportHonoursItsExecutableAndLibraries() {
    cleanup();
    const fs::path root = makeProject("libs");

    const PackageReport report = GamePackager::Package(optionsFor(root));
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));
    const fs::path out = root / "out";
    CHECK(readFile(out / "game") == "program");
    CHECK_MSG(fs::exists(out / "libplug.so"), "the libraries beside the named program are copied");
    CHECK_MSG(!fs::exists(out / "GameScripts.loaded1.so"), "and not the hot-reload copy");
    CHECK_MSG(!fs::exists(out / "notes.txt") && !fs::exists(out / "libother.so"), "nothing else, and not another folder's");
    CHECK_MSG(report.folder == ExportPathToUtf8(fs::absolute(out)), report.folder);

    // A named library folder wins over the executable's.
    PackageOptions other = optionsFor(root);
    other.outputFolder = "out2";
    other.libraryFolder = "libs";
    const PackageReport second = GamePackager::Package(other);
    CHECK_MSG(second.status == PackageReport::Status::Packaged, describe(second));
    CHECK_MSG(fs::exists(root / "out2" / "libother.so") && !fs::exists(root / "out2" / "libplug.so"),
              "the library folder that was named is the one copied");

    // And no library at all when asked.
    PackageOptions none = optionsFor(root);
    none.outputFolder = "out3";
    none.copyLibraries = false;
    const PackageReport third = GamePackager::Package(none);
    CHECK_MSG(third.status == PackageReport::Status::Packaged, describe(third));
    CHECK_MSG(!fs::exists(root / "out3" / "libplug.so") && fs::exists(root / "out3" / "game"), "CopyLibraries false copies none");
    cleanup();
}

static void testAnExportWithoutAManifestWritesNone() {
    cleanup();
    const fs::path root = makeProject("bare");
    PackageOptions options = optionsFor(root);
    options.writeManifest = false;
    options.startupScene.clear();   // nothing would name it
    const PackageReport report = GamePackager::Package(options);
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));
    CHECK_MSG(!fs::exists(root / "out" / GameRuntime::kManifestFilename), "no game.manifest");
    CHECK_MSG(listed(report).count(GameRuntime::kManifestFilename) == 0, "and none listed");
    cleanup();
}

static void testAnExportWritesTheManifestItWasAskedFor() {
    cleanup();
    const fs::path root = makeProject("manifest");
    PackageOptions options = optionsFor(root);
    options.title = "My \"Game\"";
    options.width = 1280;
    options.height = 720;
    options.fullscreen = true;
    options.inputMap = "assets/input/default.inputmap";
    const PackageReport report = GamePackager::Package(options);
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));

    GameManifest expected;
    expected.isGame = true;
    expected.title = "My \"Game\"";
    expected.startupScene = "assets/scenes/Main.scene";
    expected.width = 1280;
    expected.height = 720;
    expected.fullscreen = true;
    expected.inputMap = "assets/input/default.inputmap";
    const std::string written = readFile(root / "out" / GameRuntime::kManifestFilename);
    CHECK_MSG(written == ::test::textModeBytes(GameRuntime::Serialize(expected)), written);
    CHECK_MSG(readFile(root / "out" / "assets" / "input" / "default.inputmap") == "map", "and the map it names is in the package");

    // A map in a folder of assets/ that is not one of the trees is copied by itself.
    put(root / "assets" / "controls" / "pad.inputmap", "pad");
    PackageOptions elsewhere = optionsFor(root);
    elsewhere.outputFolder = "out2";
    elsewhere.inputMap = "assets/controls/pad.inputmap";
    const PackageReport second = GamePackager::Package(elsewhere);
    CHECK_MSG(second.status == PackageReport::Status::Packaged, describe(second));
    CHECK_MSG(readFile(root / "out2" / "assets" / "controls" / "pad.inputmap") == "pad", "the map is carried");
    CHECK_MSG(listed(second).count("assets/controls/pad.inputmap") == 1, "and listed");
    // With no title it is the output folder's name.
    CHECK_MSG(readFile(root / "out2" / GameRuntime::kManifestFilename).find("\"Title\": \"out2\"") != std::string::npos,
              readFile(root / "out2" / GameRuntime::kManifestFilename));
    cleanup();
}

// The one setting a game.manifest may hold that neither an export preset nor the one-click package can say: the joint palette's size (HK1). It is taken from the
// project's own manifest, at its root; the other keys stay the packager's own, and a file that does not say "Game": true says nothing, as at run time.
static void testAPackageCarriesTheProjectsPaletteSize() {
    cleanup();
    const fs::path root = makeProject("palette");
    put(root / GameRuntime::kManifestFilename, "{\"Game\": true, \"Title\": \"Hand\", \"Width\": 640, \"Height\": 360, \"SkinPaletteMatrices\": 20000}\n");
    const PackageReport report = GamePackager::Package(optionsFor(root));
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));
    GameManifest expected;
    expected.isGame = true;
    expected.title = "out";
    expected.startupScene = "assets/scenes/Main.scene";
    expected.skinPaletteMatrices = 20000;
    std::string written = readFile(root / "out" / GameRuntime::kManifestFilename);
    CHECK_MSG(written == ::test::textModeBytes(GameRuntime::Serialize(expected)), "the export carries the palette size and nothing else from the project's manifest: " + written);
    CHECK_MSG(written.find("\"SkinPaletteMatrices\": 20000") != std::string::npos, written);

    // A file that is not a game manifest says nothing, and the package is the one it always was.
    put(root / GameRuntime::kManifestFilename, "{\"Game\": false, \"SkinPaletteMatrices\": 20000}\n");
    const PackageReport second = GamePackager::Package(optionsFor(root));
    CHECK_MSG(second.status == PackageReport::Status::Packaged, describe(second));
    written = readFile(root / "out" / GameRuntime::kManifestFilename);
    CHECK_MSG(written.find("SkinPaletteMatrices") == std::string::npos, written);

    // And the one-click package, which packages the working directory.
    put(root / GameRuntime::kManifestFilename, "{\"Game\": true, \"SkinPaletteMatrices\": 30000}\n");
    putNotices(root);
    struct Back {
        fs::path was = fs::current_path();
        ~Back() {
            std::error_code ec;
            fs::current_path(was, ec);
        }
    };
    {
        const Back back;
        std::error_code ec;
        fs::current_path(root, ec);
        CHECK_MSG(!ec, "the scratch project is entered");
        UIFonts::Reset();
        const auto click = GamePackager::PackageStandaloneGame((root / "click").string(), "assets/scenes/Main.scene");
        CHECK_MSG(click.ok, click.message);
        written = readFile(root / "click" / GameRuntime::kManifestFilename);
        CHECK_MSG(GameRuntime::Parse(written).skinPaletteMatrices == 30000u, "the one-click package carries it too: " + written);
    }
    cleanup();
}

// The other one (HU5): which way the HUD reads. A package would otherwise lose it, and an Arabic game packaged would read left to right.
static void testAPackageCarriesTheProjectsUiDirection() {
    cleanup();
    const fs::path root = makeProject("direction");
    put(root / GameRuntime::kManifestFilename, "{\"Game\": true, \"UIDirection\": \"language\"}\n");
    const PackageReport report = GamePackager::Package(optionsFor(root));
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));
    const std::string written = readFile(root / "out" / GameRuntime::kManifestFilename);
    CHECK_MSG(GameRuntime::Parse(written).uiDirection == "language", "the export carries the direction: " + written);
    cleanup();
}

static void testExcludesDropFilesFromTheTrees() {
    cleanup();
    const fs::path root = makeProject("exclude");

    PackageOptions options = optionsFor(root);
    options.excludes = {"**/*.frag"};
    const PackageReport report = GamePackager::Package(options);
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));
    const fs::path out = root / "out";
    CHECK_MSG(!fs::exists(out / "assets" / "shaders" / "basic.frag") && !fs::exists(out / "assets" / "shaders" / "sub" / "deep.frag"),
              "the sources are dropped, at every depth");
    CHECK_MSG(fs::exists(out / "assets" / "shaders" / "basic.frag.spv") && fs::exists(out / "assets" / "shaders" / "sub" / "deep.spv"),
              "and the binaries kept");

    // '*' stops at '/': this drops the top source and not the one below.
    PackageOptions shallow = optionsFor(root);
    shallow.outputFolder = "out2";
    shallow.excludes = {"assets/shaders/*.frag", "assets/*.png"};
    const PackageReport second = GamePackager::Package(shallow);
    CHECK_MSG(second.status == PackageReport::Status::Packaged, describe(second));
    CHECK_MSG(!fs::exists(root / "out2" / "assets" / "shaders" / "basic.frag"), "the top source is dropped");
    CHECK_MSG(fs::exists(root / "out2" / "assets" / "shaders" / "sub" / "deep.frag") && fs::exists(root / "out2" / "assets" / "textures" / "t.png"),
              "and nothing a folder further down");

    // The extracted textures are filtered too, and the program, the libraries and the manifest never are.
    PackageOptions all = optionsFor(root);
    all.outputFolder = "out3";
    all.excludes = {"cache/**", "bin/**", "game", "*.so", "game.manifest"};
    const PackageReport third = GamePackager::Package(all);
    CHECK_MSG(third.status == PackageReport::Status::Packaged, describe(third));
    CHECK_MSG(!fs::exists(root / "out3" / "cache" / "gltf" / "emb.png"), "cache/gltf is filtered");
    CHECK_MSG(fs::exists(root / "out3" / "game") && fs::exists(root / "out3" / "libplug.so") &&
                  fs::exists(root / "out3" / GameRuntime::kManifestFilename),
              "the program, the libraries and the manifest are not");
    cleanup();
}

static void testAMissingTreeIsSkippedOrRefused() {
    cleanup();
    const fs::path root = makeProject("trees");
    PackageOptions options = optionsFor(root);
    const PackageReport report = GamePackager::Package(options);
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));
    CHECK_MSG(std::find(report.skipped.begin(), report.skipped.end(), "assets/audio") != report.skipped.end(),
              "a tree that is not there is said to be skipped");
    // The message names the folder as the system writes it (the skipped list above is in the manifest's form).
    CHECK_MSG(report.message.find("(skipped missing " + (fs::path("assets") / "audio").string() + ")") != std::string::npos, report.message);

    PackageOptions strictTrees = optionsFor(root);
    strictTrees.outputFolder = "out2";
    strictTrees.requireTrees = true;
    refusedPackage(strictTrees, {"assets/models"}, "a required tree that is missing");

    strictTrees.trees = {"shaders", "scenes", "textures"};
    const PackageReport named = GamePackager::Package(strictTrees);
    CHECK_MSG(named.status == PackageReport::Status::Packaged, describe(named));
    CHECK_MSG(!fs::exists(root / "out2" / "assets" / "input"), "only the named trees are copied");
    cleanup();
}

static void testTheReportListsWhatWasWritten() {
    cleanup();
    const fs::path root = makeProject("list");
    const PackageReport report = GamePackager::Package(optionsFor(root));
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));

    std::vector<std::string> paths;
    for (const PackagedFile& file : report.files) paths.push_back(file.path);
    std::vector<std::string> sorted = paths;
    std::sort(sorted.begin(), sorted.end());
    CHECK_MSG(paths == sorted && !paths.empty(), "the list is sorted by path");

    std::set<std::string> onDisk = filesUnder(root / "out", root / "out");
    onDisk.erase("package.manifest.json");
    CHECK_MSG(listed(report) == onDisk, "and it is every file that was written");

    std::uint64_t total = 0;
    for (const PackagedFile& file : report.files) {
        const fs::path written = root / "out" / file.path;
        std::error_code ec;
        CHECK_MSG(file.bytes == fs::file_size(written, ec), file.path + " has its size");
        char expected[32];
        std::snprintf(expected, sizeof(expected), "fnv1a64:%016llx",
                      static_cast<unsigned long long>(AssetDatabase::HashFile(written.string())));
        CHECK_MSG(file.hash == expected, file.path + " has its hash: " + file.hash + " against " + expected);
        total += file.bytes;
    }
    CHECK_EQ(report.bytes, total);
    cleanup();
}

static void testAStrictExportRefusesWhatItCanSee() {
    cleanup();
    const fs::path root = makeProject("refusals");
    put(root / "src" / "main.cpp", "source");

    // 1. No program.
    PackageOptions missing = optionsFor(root);
    missing.executable = "bin/nothing";
    refusedPackage(missing, {"nothing"}, "a missing executable");

    // 2. An output that cannot be made.
    put(root / "blocker", "a file");
    PackageOptions blocked = optionsFor(root);
    blocked.outputFolder = "blocker/inside";
    refusedPackage(blocked, {"blocker"}, "an output under a file");
    PackageOptions onAFile = optionsFor(root);
    onAFile.outputFolder = "blocker";
    refusedPackage(onAFile, {"blocker"}, "an output that is a file");
    // The plain package refuses it the same way, having written nothing: not a partial one.
    PackageOptions plainBlocked = blocked;
    plainBlocked.strict = false;
    refusedPackage(plainBlocked, {"Could not create", "blocker"}, "an output under a file, for the plain package");

    // 3. An output where nothing may be written.
    for (const char* output : {".", "assets", "assets/out", "assets/scenes", "src/out", "cache/gltf/out", "bin"}) {
        PackageOptions options = optionsFor(root);
        options.outputFolder = output;
        refusedPackage(options, {"output"}, output);
    }
    PackageOptions libraries = optionsFor(root);
    libraries.libraryFolder = "libs";
    libraries.outputFolder = "libs";
    refusedPackage(libraries, {"output"}, "the library folder as the output");
    PackageOptions empty = optionsFor(root);
    empty.outputFolder.clear();
    refusedPackage(empty, {"output"}, "an empty output");
    // Not a prefix of a name: assets2 is not inside assets/.
    PackageOptions neighbour = optionsFor(root);
    neighbour.outputFolder = "assets2";
    const PackageReport allowed = GamePackager::Package(neighbour);
    CHECK_MSG(allowed.status == PackageReport::Status::Packaged, "assets2 is not assets: " + describe(allowed));
    std::error_code ec;
    fs::create_directory_symlink(root / "assets", root / "link", ec);
    if (ec) {
        ::test::notChecked("a symlink cannot be made here: an output reached through a link into assets/");
    } else {
        PackageOptions linked = optionsFor(root);
        linked.outputFolder = "link/out";
        refusedPackage(linked, {"output"}, "an output reached through a link into assets/");
    }
    PackageOptions gone = optionsFor(root);
    gone.libraryFolder = "nowhere";
    refusedPackage(gone, {"nowhere"}, "a named library folder that is not there");

    // 4. A folder that is somebody's.
    put(root / "theirs" / "letter.txt", "do not touch");
    PackageOptions foreign = optionsFor(root);
    foreign.outputFolder = "theirs";
    refusedPackage(foreign, {"theirs", "delete"}, "a folder that is not ours and not empty");
    put(root / "marked" / "package.manifest.json", "{\"Generator\":\"someone else\"}");
    PackageOptions otherTool = optionsFor(root);
    otherTool.outputFolder = "marked";
    refusedPackage(otherTool, {"marked"}, "a folder with another tool's manifest");
    fs::create_directories(root / "empty", ec);
    PackageOptions intoEmpty = optionsFor(root);
    intoEmpty.outputFolder = "empty";
    const PackageReport fine = GamePackager::Package(intoEmpty);
    CHECK_MSG(fine.status == PackageReport::Status::Packaged, "an empty folder is free: " + describe(fine));

    // 5. What the manifest names must be in the package.
    PackageOptions noScene = optionsFor(root);
    noScene.startupScene.clear();
    refusedPackage(noScene, {"startup scene"}, "no startup scene");
    PackageOptions wrongScene = optionsFor(root);
    wrongScene.startupScene = "assets/scenes/Gone.scene";
    refusedPackage(wrongScene, {"Gone.scene"}, "a startup scene that is not there");
    PackageOptions excluded = optionsFor(root);
    excluded.excludes = {"assets/scenes/**"};
    refusedPackage(excluded, {"Main.scene"}, "a startup scene an exclude drops");
    PackageOptions noMap = optionsFor(root);
    noMap.inputMap = "assets/input/absent.inputmap";
    refusedPackage(noMap, {"absent.inputmap"}, "an input map that is not there");
    PackageOptions droppedMap = optionsFor(root);
    droppedMap.inputMap = "assets/input/default.inputmap";
    droppedMap.excludes = {"**/*.inputmap"};
    refusedPackage(droppedMap, {"default.inputmap"}, "an input map an exclude drops");
    PackageOptions noTable = optionsFor(root);
    noTable.fontTable = "assets/fonts/fonts.json";
    refusedPackage(noTable, {"fonts.json"}, "a font table that is not there");
    put(root / "assets" / "ui" / "fonts.json", "{}");
    PackageOptions noFace = optionsFor(root);
    noFace.fontTable = "assets/ui/fonts.json";
    noFace.fontFiles = {"assets/ui/Absent.ttf"};
    refusedPackage(noFace, {"Absent.ttf"}, "a face that is not there");
    PackageOptions looseFace = optionsFor(root);
    looseFace.fontTable = "assets/ui/fonts.json";
    put(root / "elsewhere" / "Loose.ttf", "face");
    looseFace.fontFiles = {"elsewhere/Loose.ttf"};
    refusedPackage(looseFace, {"Loose.ttf"}, "a face outside assets/");

    // 7. Without assets/shaders/ the packaged program would not take the folder for its own.
    PackageOptions noShaders = optionsFor(root);
    noShaders.trees = {"scenes", "textures"};
    refusedPackage(noShaders, {"assets/shaders"}, "no shaders among the trees");
    PackageOptions allShaders = optionsFor(root);
    allShaders.excludes = {"assets/shaders/**"};
    refusedPackage(allShaders, {"assets/shaders"}, "every shader excluded");

    // And none of 3 to 7 applies to the one-click's way of packaging.
    PackageOptions loose = optionsFor(root);
    loose.strict = false;
    loose.trees = {"textures"};
    loose.startupScene = "assets/scenes/Gone.scene";
    const PackageReport anyway = GamePackager::Package(loose);
    CHECK_MSG(anyway.status == PackageReport::Status::Packaged, "the plain package takes it as it is: " + describe(anyway));
    CHECK_MSG(!fs::exists(root / "out" / "package.manifest.json"), "and writes no package manifest");
    cleanup();
}

static void testLinksInsideATreeAreCopiedAsContents() {
    cleanup();
    const fs::path root = makeProject("links");
    put(root / "elsewhere" / "real.png", "real contents");
    put(root / "elsewhere" / "folder" / "inner.png", "inner contents");
    std::error_code file, folder;
    fs::create_symlink(root / "elsewhere" / "real.png", root / "assets" / "textures" / "linked.png", file);
    fs::create_directory_symlink(root / "elsewhere" / "folder", root / "assets" / "textures" / "linkedFolder", folder);
    if (file || folder) {
        ::test::notChecked("a symlink cannot be made here: links inside an asset tree");
        cleanup();
        return;
    }
    const PackageReport report = GamePackager::Package(optionsFor(root));
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));
    const fs::path textures = root / "out" / "assets" / "textures";
    CHECK_MSG(!fs::is_symlink(textures / "linked.png") && readFile(textures / "linked.png") == "real contents", "the link's file is copied");
    CHECK_MSG(!fs::is_symlink(textures / "linkedFolder") && readFile(textures / "linkedFolder" / "inner.png") == "inner contents",
              "and the linked folder's files");

    // A link that leads back to a folder it is in ends in a refusal, not in a hang.
    std::error_code loop;
    fs::create_directory_symlink(root / "assets" / "textures", root / "assets" / "textures" / "loop", loop);
    CHECK(!loop);
    PackageOptions looping = optionsFor(root);
    looping.outputFolder = "out2";
    refusedPackage(looping, {"loop"}, "a link loop");
    // Two links into each other, which would grow without bound if only the depth were watched.
    fs::remove(root / "assets" / "textures" / "loop", loop);
    fs::create_directories(root / "assets" / "textures" / "a", loop);
    fs::create_directories(root / "assets" / "textures" / "b", loop);
    fs::create_directory_symlink(root / "assets" / "textures" / "b", root / "assets" / "textures" / "a" / "toB", loop);
    fs::create_directory_symlink(root / "assets" / "textures" / "a", root / "assets" / "textures" / "b" / "toA", loop);
    refusedPackage(looping, {"loop"}, "two folders linked into each other");

    // The plain package reports it and goes on, as a failed copy does.
    PackageOptions plain = optionsFor(root);
    plain.outputFolder = "out3";
    plain.strict = false;
    const PackageReport partial = GamePackager::Package(plain);
    CHECK_MSG(partial.status == PackageReport::Status::Partial && mentions(partial, "loop"), describe(partial));
    CHECK_MSG(fs::exists(root / "out3" / "assets" / "scenes" / "Main.scene"), "and the rest is packaged");

    // Nothing is followed without end.
    fs::remove_all(root / "assets" / "textures" / "a", loop);
    fs::remove_all(root / "assets" / "textures" / "b", loop);
    fs::path deep = root / "assets" / "textures";
    for (int i = 0; i < 40; ++i) deep /= "d";
    put(deep / "bottom.png", "deep");
    refusedPackage(looping, {"deep"}, "folders nested past the limit");
    cleanup();
}

// ---- The package manifest and the clean-up (X5, step 4) --------------------------------------------------------------------

static Json::Value parsedManifest(const fs::path& folder) {
    const std::string text = readFile(folder / "package.manifest.json");
    Json::Parser parser(text);
    Json::Value root;
    CHECK_MSG(parser.Parse(root), "package.manifest.json parses: " + text);
    return root;
}

static std::set<std::string> manifestPaths(const fs::path& folder) {
    const Json::Value root = parsedManifest(folder);
    std::set<std::string> paths;
    for (const Json::Value& file : root["Files"].AsArray()) paths.insert(file["Path"].AsString());
    return paths;
}

static std::string fnvOf(const fs::path& file) {
    char text[32];
    std::snprintf(text, sizeof(text), "fnv1a64:%016llx", static_cast<unsigned long long>(AssetDatabase::HashFile(file.string())));
    return text;
}

static void testTwoExportsAreByteForByteTheSame() {
    cleanup();
    const fs::path root = makeProject("twins");
    PackageOptions first = optionsFor(root);
    first.title = "Twins";
    PackageOptions second = first;
    second.outputFolder = "out2";
    CHECK(GamePackager::Package(first).status == PackageReport::Status::Packaged);
    const PackageReport report = GamePackager::Package(second);
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));
    const std::string one = readFile(root / "out" / "package.manifest.json");
    CHECK_MSG(!one.empty() && one == readFile(root / "out2" / "package.manifest.json"), "the two package manifests are identical:\n" + one);
    CHECK_MSG(one.find('\r') == std::string::npos && one.find(root.string()) == std::string::npos,
              "binary, and no absolute path in it:\n" + one);

    const Json::Value manifest = parsedManifest(root / "out");
    CHECK(manifest["Generator"].AsString() == "SupersonicEngine");
    CHECK(manifest["Version"].AsNumber() == 1.0);
    CHECK_MSG(manifest["Complete"].IsBool() && manifest["Complete"].AsBool(), "complete");
    CHECK_EQ(manifest["Files"].AsArray().size(), report.files.size());
    for (std::size_t i = 0; i < report.files.size() && i < manifest["Files"].AsArray().size(); ++i) {
        const Json::Value& entry = manifest["Files"].AsArray()[i];
        const fs::path file = root / "out" / entry["Path"].AsString();
        std::error_code ec;
        CHECK_MSG(entry["Path"].AsString() == report.files[i].path, "in the report's order: " + entry["Path"].AsString());
        CHECK_MSG(entry["Size"].AsNumber() == static_cast<double>(fs::file_size(file, ec)), entry["Path"].AsString() + " size");
        CHECK_MSG(entry["Hash"].AsString() == fnvOf(file), entry["Path"].AsString() + " hash");
    }
    CHECK_MSG(manifestPaths(root / "out").count("package.manifest.json") == 0, "it does not list itself");

    // Into the same folder again: it is ours, and the same bytes come out.
    const PackageReport again = GamePackager::Package(first);
    CHECK_MSG(again.status == PackageReport::Status::Packaged, "a folder this packager filled is exported into again: " + describe(again));
    CHECK_MSG(readFile(root / "out" / "package.manifest.json") == one, "and the manifest is the same");
    cleanup();
}

static void testAnExportRemovesWhatTheLastOneWroteAndThisOneDoesNot() {
    cleanup();
    const fs::path root = makeProject("stale");
    CHECK(GamePackager::Package(optionsFor(root)).status == PackageReport::Status::Packaged);
    const fs::path out = root / "out";
    // Files nobody listed: a log, a save, a hot-reload copy a run of the package made.
    put(out / "supersonic.log", "log");
    put(out / "saves" / "one.sav", "save");
    put(out / "assets" / "scenes" / "Made.scene", "made in the package");
    put(out / "GameScripts.loaded3.so", "reload");

    PackageOptions fewer = optionsFor(root);
    fewer.excludes = {"**/*.frag"};
    fewer.writeManifest = false;
    const PackageReport report = GamePackager::Package(fewer);
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));
    CHECK_MSG(!fs::exists(out / "assets" / "shaders" / "basic.frag") && !fs::exists(out / "assets" / "shaders" / "sub" / "deep.frag"),
              "what an earlier export wrote and this one does not is gone");
    CHECK_MSG(!fs::exists(out / GameRuntime::kManifestFilename), "the manifest too, when it is not written now");
    CHECK_MSG(readFile(out / "supersonic.log") == "log" && readFile(out / "saves" / "one.sav") == "save" &&
                  readFile(out / "assets" / "scenes" / "Made.scene") == "made in the package" &&
                  readFile(out / "GameScripts.loaded3.so") == "reload",
              "and a file that was never listed is left alone");
    CHECK_MSG(manifestPaths(out).count("assets/shaders/basic.frag") == 0, "and no longer listed");

    // A file that became a folder, and a folder that became a file, are exported as they are now.
    fs::remove(root / "assets" / "textures" / "t.png");
    put(root / "assets" / "textures" / "t.png" / "inside.png", "now a folder");
    const PackageReport turned = GamePackager::Package(optionsFor(root));
    CHECK_MSG(turned.status == PackageReport::Status::Packaged, describe(turned));
    CHECK(readFile(out / "assets" / "textures" / "t.png" / "inside.png") == "now a folder");
    fs::remove_all(root / "assets" / "textures" / "t.png");
    put(root / "assets" / "textures" / "t.png", "a file again");
    const PackageReport back = GamePackager::Package(optionsFor(root));
    CHECK_MSG(back.status == PackageReport::Status::Packaged, describe(back));
    CHECK(readFile(out / "assets" / "textures" / "t.png") == "a file again");
    cleanup();
}

static void testAFailedCopyIsPartialAndARetryFinishesIt() {
    cleanup();
    const fs::path root = makeProject("retry");
    CHECK(GamePackager::Package(optionsFor(root)).status == PackageReport::Status::Packaged);
    const fs::path out = root / "out";

    // A directory where a file is to go, which copy_file cannot write over, and a file that is no longer part of the export.
    fs::remove(out / "libplug.so");
    put(out / "libplug.so" / "occupant", "in the way");
    PackageOptions fewer = optionsFor(root);
    fewer.excludes = {"**/*.frag"};
    const PackageReport report = GamePackager::Package(fewer);
    CHECK_MSG(report.status == PackageReport::Status::Partial && mentions(report, "libplug.so"), describe(report));
    const Json::Value manifest = parsedManifest(out);
    CHECK_MSG(manifest["Complete"].IsBool() && !manifest["Complete"].AsBool(), "an export that did not finish says so");
    CHECK_MSG(manifestPaths(out).count("assets/shaders/basic.frag") == 1 && manifestPaths(out).count("libplug.so") == 1,
              "and lists what the last one wrote and what this one meant to");

    // The obstacle gone, the same export goes through: the folder is still ours.
    fs::remove_all(out / "libplug.so");
    const PackageReport retry = GamePackager::Package(fewer);
    CHECK_MSG(retry.status == PackageReport::Status::Packaged, describe(retry));
    CHECK_MSG(parsedManifest(out)["Complete"].AsBool() && !fs::exists(out / "assets" / "shaders" / "basic.frag") &&
                  readFile(out / "libplug.so") == "library",
              "complete, with the stale file gone");
    cleanup();
}

// An export that stops at the manifest has written everything before it, and the report says so: the files and their size, which a --package line prints.
static void testAManifestThatCannotBeWrittenStillListsWhatWasWritten() {
    cleanup();
    const fs::path root = makeProject("nomanifest");
    CHECK(GamePackager::Package(optionsFor(root)).status == PackageReport::Status::Packaged);
    const std::set<std::string> everything = listed(GamePackager::Package(optionsFor(root)));

    // A directory where the manifest is to go: the last thing an export writes. Strict into a folder of ours, and plain into a new one.
    PackageOptions plain = optionsFor(root);
    plain.strict = false;
    plain.outputFolder = "plain";
    for (const PackageOptions& options : {optionsFor(root), plain}) {
        const fs::path out = root / options.outputFolder;
        fs::remove(out / "game.manifest");
        put(out / "game.manifest" / "occupant", "in the way");
        const PackageReport report = GamePackager::Package(options);
        CHECK_MSG(report.status == PackageReport::Status::Partial && mentions(report, "game.manifest"), describe(report));
        std::set<std::string> expected = everything;
        expected.erase("game.manifest");
        CHECK_MSG(listed(report) == expected, "every file that was written: " + std::to_string(report.files.size()));
        std::uint64_t total = 0;
        for (const PackagedFile& file : report.files) {
            CHECK_MSG(file.bytes == fs::file_size(out / fs::path(file.path)) && !file.hash.empty(), file.path);
            total += file.bytes;
        }
        CHECK_MSG(total > 0 && report.bytes == total, std::to_string(report.bytes));
    }
    cleanup();
}

// A file the project names that a tree holds as well (the input map in assets/input, a font table and its face in assets/fonts) is copied and listed once.
static void testANamedFileATreeHoldsIsPackagedOnce() {
    cleanup();
    const fs::path root = makeProject("once");
    put(root / "assets" / "fonts" / "fonts.json", "{}");
    put(root / "assets" / "fonts" / "A.ttf", "face");
    PackageOptions options = optionsFor(root);
    options.inputMap = "assets/input/default.inputmap";
    options.fontTable = "assets/fonts/fonts.json";
    options.fontFiles = {"assets/fonts/A.ttf", "assets/fonts/A.ttf"};
    const PackageReport report = GamePackager::Package(options);
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));
    const Json::Value manifest = parsedManifest(root / "out");
    for (const char* path : {"assets/input/default.inputmap", "assets/fonts/fonts.json", "assets/fonts/A.ttf"}) {
        const auto inReport = std::count_if(report.files.begin(), report.files.end(), [&](const PackagedFile& file) { return file.path == path; });
        std::size_t inManifest = 0;
        for (const Json::Value& file : manifest["Files"].AsArray()) inManifest += file["Path"].AsString() == path ? 1 : 0;
        CHECK_MSG(inReport == 1 && inManifest == 1, std::string(path) + " once: " + std::to_string(inReport) + ", " + std::to_string(inManifest));
    }
    cleanup();
}

static void testTheCleanUpStaysInsideItsOwnFolder() {
    cleanup();
    const fs::path root = makeProject("inside");
    CHECK(GamePackager::Package(optionsFor(root)).status == PackageReport::Status::Packaged);
    const fs::path out = root / "out";

    // Listed paths that are not paths in the folder delete nothing.
    put(root / "sentinel", "outside");
    put(out / "keep.txt", "inside");
    std::error_code link, fileLink;
    put(root / "elsewhere" / "inner.txt", "behind a link");
    fs::create_directory_symlink(root / "elsewhere", out / "linked", link);
    put(root / "elsewhere" / "other.txt", "a link's target");
    fs::create_symlink(root / "elsewhere" / "other.txt", out / "pointer.txt", fileLink);
    fs::create_directories(out / "listedFolder" / "inner");
    std::string list = "{\"Generator\":\"SupersonicEngine\",\"Version\":1,\"Complete\":true,\"Files\":[";
    for (const char* path : {"../sentinel", "assets/../../sentinel", "/etc/passwd", "linked/inner.txt", "pointer.txt",
                             "listedFolder", "package.manifest.json"}) {
        list += std::string("{\"Path\":\"") + path + "\"},";
    }
    list += "{\"Path\":" + std::string("\"") + (root / "sentinel").generic_string() + "\"}]}";
    put(out / "package.manifest.json", list);

    const PackageReport report = GamePackager::Package(optionsFor(root));
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));
    CHECK_MSG(readFile(root / "sentinel") == "outside", "nothing above the folder is deleted");
    CHECK_MSG(readFile(out / "keep.txt") == "inside", "nor what is not listed");
    CHECK_MSG(fs::exists(out / "listedFolder" / "inner"), "a listed folder is not a file, and stays");
    if (link) {
        ::test::notChecked("a symlink cannot be made here: a folder link in the output");
    } else {
        CHECK_MSG(readFile(root / "elsewhere" / "inner.txt") == "behind a link" && fs::is_symlink(out / "linked"),
                  "a link in the output is not followed");
    }
    if (fileLink) {
        ::test::notChecked("a symlink cannot be made here: a file link in the output");
    } else {
        CHECK_MSG(fs::is_symlink(out / "pointer.txt") && readFile(root / "elsewhere" / "other.txt") == "a link's target",
                  "and a listed link is not a file to delete");
    }

    // A manifest from a newer engine is not one this packager may work from.
    put(out / "package.manifest.json", "{\"Generator\":\"SupersonicEngine\",\"Version\":2,\"Files\":[]}");
    refusedPackage(optionsFor(root), {"newer"}, "a newer package manifest");
    cleanup();
}

// Data assets (HU16): a component may name one in any folder under assets/, so every one ships with its identity, whatever trees the export lists. What else is
// in such a folder does not, an exclude still drops one, and one a listed tree holds is copied once.
static void testDataAssetsShipFromAnyFolderUnderAssets() {
    cleanup();
    const fs::path root = makeProject("data");
    put(root / "assets" / "data" / "units" / "soldier.dataasset", "soldier");
    put(root / "assets" / "data" / "units" / "soldier.dataasset.meta", "identity");
    put(root / "assets" / "data" / "units" / "notes.json", "not one");
    put(root / "assets" / "data" / "draft.dataasset", "draft");
    put(root / "assets" / "scenes" / "loot.dataasset", "loot");
    std::error_code ec;
    fs::create_symlink(root / "nowhere", root / "assets" / "data" / "stray.txt", ec);   // not ours, in a folder no tree names

    PackageOptions options = optionsFor(root);
    options.trees = {"shaders", "scenes"};
    options.excludes = {"assets/data/draft.dataasset"};
    const PackageReport report = GamePackager::Package(options);
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));
    const fs::path out = root / "out";
    CHECK_MSG(readFile(out / "assets" / "data" / "units" / "soldier.dataasset") == "soldier" &&
                  readFile(out / "assets" / "data" / "units" / "soldier.dataasset.meta") == "identity",
              "a data asset and its identity travel from a folder no tree names");
    CHECK_MSG(!fs::exists(out / "assets" / "data" / "units" / "notes.json"), "and nothing else from that folder");
    CHECK_MSG(!fs::exists(out / "assets" / "data" / "draft.dataasset"), "an exclude still drops one");
    CHECK_MSG(std::count_if(report.files.begin(), report.files.end(),
                            [](const PackagedFile& file) { return file.path == "assets/scenes/loot.dataasset"; }) == 1,
              "one a listed tree holds is copied once");

    // A data asset that cannot be copied is said, as a file of a tree is.
    if (!ec) {
        fs::create_symlink(root / "nowhere", root / "assets" / "data" / "gone.dataasset", ec);
        PackageOptions broken = optionsFor(root);
        broken.outputFolder = "out2";
        refusedPackage(broken, {"assets/data/gone.dataasset"}, "a data asset that leads nowhere");
    }
    cleanup();
}

// ---- HU12: a package whose assets are in one pack ----------------------------------------------------------------------------------

// The files under `folder`/assets and `folder`/cache, by their path in the package.
static std::map<std::string, std::string> looseAssets(const fs::path& folder) {
    std::map<std::string, std::string> all;
    for (const char* top : {"assets", "cache"}) {
        std::error_code ec;
        if (!fs::is_directory(folder / top, ec)) continue;
        for (auto it = fs::recursive_directory_iterator(folder / top, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            std::error_code entry;
            if (it->is_regular_file(entry)) all[it->path().lexically_relative(folder).generic_string()] = readFile(it->path());
        }
    }
    return all;
}

// Every file of the pack at `pack`, by its path; empty when it cannot be opened or a file does not read.
static std::map<std::string, std::string> packedAssets(const fs::path& pack) {
    std::string error;
    const std::shared_ptr<const PackSource> source = PackSource::OpenFile(pack, error);
    std::map<std::string, std::string> all;
    if (!source) return all;
    for (const PackEntry& entry : source->Entries()) {
        std::vector<std::uint8_t> bytes;
        if (!source->Read(entry.path, bytes, error)) return {};
        all[entry.path] = std::string(bytes.begin(), bytes.end());
    }
    return all;
}

static void testAPackedExportPutsTheAssetsInOnePack() {
    cleanup();
    const fs::path root = makeProject("packed");
    putNotices(root);
    PackageOptions loose = optionsFor(root);
    loose.outputFolder = "loose";
    loose.notices = true;
    loose.title = "Packed";
    CHECK_MSG(GamePackager::Package(loose).status == PackageReport::Status::Packaged, "the loose export, which the packed one is compared with");

    PackageOptions options = loose;
    options.outputFolder = "out";
    options.packName = "game.sspk";
    const PackageReport report = GamePackager::Package(options);
    CHECK_MSG(report.status == PackageReport::Status::Packaged, describe(report));
    const fs::path out = root / "out";

    const std::map<std::string, std::string> wanted = looseAssets(root / "loose");
    CHECK_MSG(wanted.size() >= 8 && wanted.count("cache/gltf/emb.png") == 1, "the loose export holds what is to be packed: " + std::to_string(wanted.size()));
    CHECK_MSG(packedAssets(out / "game.sspk") == wanted, "the pack holds exactly what the loose export holds under assets/ and cache/, byte for byte");
    std::error_code ec;
    CHECK_MSG(!fs::exists(out / "assets", ec) && !fs::exists(out / "cache", ec), "and nothing of it is loose");
    CHECK_MSG(readFile(out / "game") == "program" && readFile(out / "libplug.so") == "library", "the program and its libraries stay beside the pack");
    CHECK_MSG(fs::exists(out / "licenses" / "LICENSE", ec) && fs::exists(out / "licenses" / "A.txt", ec), "so do the licence texts");

    const GameManifest manifest = GameRuntime::Parse(readFile(out / GameRuntime::kManifestFilename));
    CHECK_MSG(manifest.isGame && manifest.pack == "game.sspk" && manifest.startupScene == "assets/scenes/Main.scene", "the manifest names the pack: " + manifest.pack);
    CHECK_MSG(GameRuntime::Parse(readFile(root / "loose" / GameRuntime::kManifestFilename)).pack.empty() &&
                  readFile(root / "loose" / GameRuntime::kManifestFilename).find("Pack\"") == std::string::npos,
              "a loose export's manifest says nothing of a pack");

    const std::set<std::string> listed = manifestPaths(out);
    CHECK_MSG(listed.count("game.sspk") == 1 && std::none_of(listed.begin(), listed.end(), [](const std::string& path) { return path.rfind("assets/", 0) == 0; }),
              "the package manifest lists the pack and no file in it");
    CHECK_EQ(listed.size(), report.files.size());

    // Twice is byte for byte once.
    PackageOptions again = options;
    again.outputFolder = "out2";
    CHECK(GamePackager::Package(again).status == PackageReport::Status::Packaged);
    CHECK_MSG(!readFile(out / "game.sspk").empty() && readFile(out / "game.sspk") == readFile(root / "out2" / "game.sspk"), "two packs of one project are identical");

    // Back to loose in the same folder, and packed again: each export takes away what the other wrote.
    PackageOptions back = options;
    back.packName.clear();
    CHECK_MSG(GamePackager::Package(back).status == PackageReport::Status::Packaged, "loose again");
    CHECK_MSG(!fs::exists(out / "game.sspk", ec) && looseAssets(out) == wanted, "the pack is gone and the files are loose");
    CHECK_MSG(GamePackager::Package(options).status == PackageReport::Status::Packaged, "packed again");
    CHECK_MSG(fs::exists(out / "game.sspk", ec) && looseAssets(out).empty(), "the loose files the last export wrote are gone");

    // A name that is not a plain file name, or that the program or a library has, writes nothing.
    for (const char* name : {"assets", "../x.sspk", "sub/x.sspk", "game.manifest", "game", "libplug.so"}) {
        PackageOptions refused = options;
        refused.outputFolder = "refused";
        refused.packName = name;
        refusedPackage(refused, {"pack"}, name);
    }
    cleanup();
}

static void testAPackedGameMountsItsPack() {
    cleanup();
    const fs::path root = makeProject("mounted");
    PackageOptions options = optionsFor(root);
    options.packName = "game.sspk";
    CHECK(GamePackager::Package(options).status == PackageReport::Status::Packaged);
    const fs::path out = root / "out";

    std::string error;
    {
        AssetIO::ScopedMount mount;
        bool shaders = false;
        CHECK_MSG(GameRuntime::MountPack("game.sspk", out, mount, shaders, error), error);
        CHECK_MSG(shaders && mount.id() != 0, "it holds assets/shaders and is mounted");
        CHECK_MSG(AssetIO::Mounted("assets/scenes/Main.scene") && AssetIO::Mounted("cache/gltf/emb.png"), "its files are read through the mounts");
    }
    CHECK_MSG(!AssetIO::HasMounts(), "the mount ends with the object that holds it");

    const auto fails = [&](const std::string& name, const std::string& word, const char* what) {
        AssetIO::ScopedMount mount;
        bool shaders = false;
        std::string why;
        CHECK_MSG(!GameRuntime::MountPack(name, out, mount, shaders, why), std::string(what) + " does not mount");
        CHECK_MSG(why.find(word) != std::string::npos, std::string(what) + ": the reason says '" + word + "': " + why);
        CHECK_MSG(!AssetIO::HasMounts(), std::string(what) + " leaves nothing mounted");
    };
    fails("missing.sspk", "missing.sspk", "a pack that is not there");
    fails("../game.sspk", "plain file name", "a name that climbs out");
    put(out / "broken.sspk", "SSPKnot a pack at all, and longer than a header of forty bytes");
    fails("broken.sspk", "broken.sspk", "a file that is no pack");

    // A pack without the shaders is mounted, and does not make its folder the game's own.
    std::string why;
    CHECK_MSG(WritePack({{"assets/scenes/Only.scene", root / "assets" / "scenes" / "Main.scene"}}, out / "small.sspk", why), why);
    AssetIO::ScopedMount mount;
    bool shaders = true;
    CHECK_MSG(GameRuntime::MountPack("small.sspk", out, mount, shaders, why), why);
    CHECK_MSG(!shaders, "no assets/shaders in it");
    cleanup();
}

static void runTests() {
    testAPackagedGameCarriesItsFonts();
    testAPackagedGameCarriesItsStrings();
    testAPackageWhoseStringTablesCannotBeReadIsNotASuccess();
    testAPackagedFolderIsOneTheRuntimeWillAnchorTo();
    testTheManifestNamesTheSceneItWasGiven();
    testAPackagedGameShipsAssetIdentities();
    testTheBinaryIsActuallyThere();
    testTheOneClickShipsEveryProjectFileAndNothingElse();
    testTheManifestRoundTripsThroughTheLoader();
    testPackagingIsRepeatable();
    testAnImpossibleDestinationFails();
    testRuntimeLibrariesAreCopied();
    testAFailedRuntimeLibraryCopyIsNotASuccess();
    testScratchHotReloadCopiesAreNotShipped();
    testAPackagedGameAsksForTheScriptPluginItShips();
    testExtractedGlbTexturesAreShipped();
    testAPackageCarriesTheNotices();
    testAnExportHonoursItsExecutableAndLibraries();
    testAnExportWithoutAManifestWritesNone();
    testAnExportWritesTheManifestItWasAskedFor();
    testAPackageCarriesTheProjectsPaletteSize();
    testAPackageCarriesTheProjectsUiDirection();
    testExcludesDropFilesFromTheTrees();
    testAMissingTreeIsSkippedOrRefused();
    testTheReportListsWhatWasWritten();
    testAStrictExportRefusesWhatItCanSee();
    testLinksInsideATreeAreCopiedAsContents();
    testTwoExportsAreByteForByteTheSame();
    testAnExportRemovesWhatTheLastOneWroteAndThisOneDoesNot();
    testAFailedCopyIsPartialAndARetryFinishesIt();
    testAManifestThatCannotBeWrittenStillListsWhatWasWritten();
    testANamedFileATreeHoldsIsPackagedOnce();
    testTheCleanUpStaysInsideItsOwnFolder();
    testDataAssetsShipFromAnyFolderUnderAssets();
    testAPackedExportPutsTheAssetsInOnePack();
    testAPackedGameMountsItsPack();
}

// The floor is the count (GCC 13.3 and Clang 18.1.3 agree, Linux x64): a floor far under what a suite makes lets a block of cases fall out of runTests() and stay green. Raised in step with the cases, never lowered.
TEST_MAIN("test_packaging", 500)

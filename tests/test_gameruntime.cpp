// Regression tests for the packaged-game manifest.
//
// The manifest is the only thing separating a shipped game from the editor:
// the binary is identical, and packaging is a copy rather than a build. If it
// does not parse, the player gets an editor - which is precisely what
// packaging used to produce every time.
//
// And the window it declares, then changes while it runs: fullscreen from the
// manifest or a flag, and the requests a layer makes through WindowControl,
// which are latched and applied a frame later rather than acted on inside the
// tick that made them.

#include "TestHarness.hpp"
#include "core/FrameRateControl.hpp"
#include "core/DynamicResolution.hpp"
#include "core/FramePerf.hpp"
#include "core/PerfOverlay.hpp"
#include "core/Profiler.hpp"
#include "core/RenderScaleControl.hpp"
#include "core/FrameLimiter.hpp"
#include "core/FramePacer.hpp"
#include "core/GameRuntime.hpp"
#include "core/ShadowQualityControl.hpp"
#include "core/Input.hpp"
#include "core/Log.hpp"
#include "core/PresentChoice.hpp"
#include "core/WindowControl.hpp"
#include "renderer/DeviceChoice.hpp"
#include "renderer/SceneLimits.hpp"
#include "platform/ExecutablePath.hpp"
#include "platform/PreciseSleep.hpp"

#include <limits>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <random>
#include <regex>
#include <sstream>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace Supersonic;

static void testRoundTrip() {
    GameManifest source;
    source.isGame = true;
    source.title = "Bug Hunt";
    source.startupScene = "assets/scenes/Level1.scene";

    const GameManifest parsed = GameRuntime::Parse(GameRuntime::Serialize(source));

    CHECK(parsed.isGame);
    CHECK(parsed.title == "Bug Hunt");
    CHECK(parsed.startupScene == "assets/scenes/Level1.scene");
}

static void testTitleWithQuotesSurvives() {
    // A game folder is named by the user and becomes the title, so it is
    // free-form text. Writing it raw produced a manifest that would not parse,
    // and an unparseable manifest silently starts the editor.
    GameManifest source;
    source.isGame = true;
    source.title = R"(My "Great" Game \ 2)";

    const GameManifest parsed = GameRuntime::Parse(GameRuntime::Serialize(source));
    CHECK(parsed.isGame);
    CHECK_MSG(parsed.title == source.title, "an escaped title must round-trip: got " + parsed.title);
}

static void testAbsentGameKeyIsNotAGame() {
    // The key marks a game, not the file's existence. A stray manifest in a
    // build tree must not turn the editor into a game with no way back.
    const GameManifest parsed = GameRuntime::Parse(R"({"Title": "Nope"})");
    CHECK_MSG(!parsed.isGame, "a manifest without \"Game\": true is not a game");
}

static void testFalseGameKeyIsNotAGame() {
    const GameManifest parsed = GameRuntime::Parse(R"({"Game": false, "Title": "Nope"})");
    CHECK(!parsed.isGame);
}

static void testGarbageIsNotAGame() {
    // Better to start the editor than to start a game with no scene: the
    // editor can at least be used to repackage.
    CHECK(!GameRuntime::Parse("this is not json").isGame);
    CHECK(!GameRuntime::Parse("").isGame);
    CHECK(!GameRuntime::Parse("[1, 2, 3]").isGame);
}

static void testDefaultsFillIn() {
    // A hand-written manifest naming only the flag still has to boot.
    const GameManifest parsed = GameRuntime::Parse(R"({"Game": true})");
    CHECK(parsed.isGame);
    CHECK_MSG(!parsed.startupScene.empty(), "a game with no named scene must still have one to try");
    CHECK(!parsed.title.empty());
}


// --- A game's declared window size ----------------------------------------

static void testAManifestCanDeclareItsWindow() {
    const auto manifest = GameRuntime::Parse(
        R"({ "Game": true, "Title": "Wolf Brigade", "Width": 1920, "Height": 1080 })");
    CHECK(manifest.isGame);
    CHECK_EQ(manifest.width, uint32_t{1920});
    CHECK_EQ(manifest.height, uint32_t{1080});
}

static void testAManifestThatSaysNothingLeavesTheDefault() {
    // Every manifest written before this one, and they must keep meaning what
    // they meant. Zero is the caller's cue to use its own default rather than a
    // size this parser invented.
    const auto manifest = GameRuntime::Parse(R"({ "Game": true, "Title": "Old" })");
    CHECK(manifest.isGame);
    CHECK_EQ(manifest.width, uint32_t{0});
    CHECK_EQ(manifest.height, uint32_t{0});
}

static void testHalfASizeIsNotASize() {
    // A manifest naming only a width would otherwise get that width against the
    // default height, which is an aspect ratio nobody chose - and it would look
    // like the engine ignoring the number rather than like the half-written
    // manifest it is.
    const auto wide = GameRuntime::Parse(R"({ "Game": true, "Width": 1920 })");
    CHECK_EQ(wide.width, uint32_t{0});
    CHECK_EQ(wide.height, uint32_t{0});

    const auto tall = GameRuntime::Parse(R"({ "Game": true, "Height": 1080 })");
    CHECK_EQ(tall.width, uint32_t{0});
    CHECK_EQ(tall.height, uint32_t{0});
}

static void testAnUnusableSizeFallsBackRatherThanOpeningIt() {
    for (const char* text : {R"({ "Game": true, "Width": 8, "Height": 8 })",
                             R"({ "Game": true, "Width": 99999, "Height": 1080 })",
                             R"({ "Game": true, "Width": -1920, "Height": -1080 })"}) {
        const auto manifest = GameRuntime::Parse(text);
        CHECK_MSG(manifest.isGame, "it is still a game");
        CHECK_MSG(manifest.width == 0 && manifest.height == 0,
                  std::string("and an unusable size is declined: ") + text);
    }
}

static void testTheSizeSurvivesTheRoundTripThePackagerUses() {
    GameManifest manifest;
    manifest.isGame = true;
    manifest.title = "Wolf Brigade";
    manifest.startupScene = "assets/scenes/Lane.scene";
    manifest.width = 1920;
    manifest.height = 1080;

    const auto reparsed = GameRuntime::Parse(GameRuntime::Serialize(manifest));
    CHECK(reparsed.isGame);
    CHECK_MSG(reparsed.title == manifest.title, "the title survives");
    CHECK_MSG(reparsed.startupScene == manifest.startupScene, "and the scene");
    CHECK_EQ(reparsed.width, uint32_t{1920});
    CHECK_EQ(reparsed.height, uint32_t{1080});
}

static void testAGameThatStatedNoSizeGetsTheManifestItAlwaysDid() {
    // Packaging a game that never asked for a size must not start writing keys
    // into its manifest saying the thing their absence already said.
    GameManifest manifest;
    manifest.isGame = true;
    manifest.title = "Plain";

    const std::string text = GameRuntime::Serialize(manifest);
    CHECK_MSG(text.find("Width") == std::string::npos,
              "no Width key: " + text);
    CHECK_MSG(text.find("Height") == std::string::npos,
              "no Height key: " + text);

    const auto reparsed = GameRuntime::Parse(text);
    CHECK(reparsed.isGame);
    CHECK_EQ(reparsed.width, uint32_t{0});
}

// --- The input map's manifest key (S12) -------------------------------------

static void testTheInputMapKeyIsReadAndWrittenOnlyWhenSet() {
    // Absent, the manifest names no map: every manifest written before S12 reads exactly as it did.
    const auto old = GameRuntime::Parse(R"({ "Game": true, "Title": "Old" })");
    CHECK_MSG(old.isGame && old.inputMap.empty(), "no InputMap key is no map");

    const auto named = GameRuntime::Parse(R"({ "Game": true, "InputMap": "assets/input/default.inputmap" })");
    CHECK_MSG(named.inputMap == "assets/input/default.inputmap", "the key is read");

    // A value that is not a string is no path, and says nothing.
    CHECK_MSG(GameRuntime::Parse(R"({ "Game": true, "InputMap": 7 })").inputMap.empty(), "a number is no path");
    CHECK_MSG(GameRuntime::Parse(R"({ "Game": true, "InputMap": null })").inputMap.empty(), "nor is null");

    // Written only when set, so a manifest written before this change comes out byte for byte the same.
    GameManifest plain;
    plain.isGame = true;
    plain.title = "Plain";
    const std::string before = GameRuntime::Serialize(plain);
    CHECK_MSG(before.find("InputMap") == std::string::npos, "an unset map writes no key: " + before);
    CHECK_MSG(before ==
                  "{\n  \"Game\": true,\n  \"Title\": \"Plain\",\n  \"StartupScene\": \"assets/scenes/MainScene.scene\"\n}\n",
              "and the text is the one the writer always made: " + before);

    GameManifest with = plain;
    with.inputMap = "assets/input/my \"quoted\" map.inputmap";
    const std::string text = GameRuntime::Serialize(with);
    CHECK_MSG(text.find("\"InputMap\"") != std::string::npos, "a set map is written: " + text);
    CHECK_MSG(GameRuntime::Parse(text).inputMap == with.inputMap, "and reads back, escapes and all");
    CHECK_MSG(GameRuntime::Parse(text).title == "Plain", "the other keys are as they were");

    // A manifest that is not a game ignores the key, like every other.
    CHECK_MSG(GameRuntime::Parse(R"({ "Game": false, "InputMap": "x" })").inputMap.empty(), "no game, no map");
}

static void testTheScriptPluginKeyIsReadForAGameAndWrittenOnlyWhenSet() {
    CHECK_MSG(!GameRuntime::Parse(R"({ "Game": true })").scriptPlugin, "a game that says nothing does not ask for the plugin");
    CHECK_MSG(GameRuntime::Parse(R"({ "Game": true, "ScriptPlugin": true })").scriptPlugin, "the key is read");
    CHECK(!GameRuntime::Parse(R"({ "Game": true, "ScriptPlugin": false })").scriptPlugin);
    CHECK_MSG(!GameRuntime::Parse(R"({ "Game": true, "ScriptPlugin": "yes" })").scriptPlugin, "a value that is not true or false says nothing");
    CHECK_MSG(!GameRuntime::Parse(R"({ "Game": false, "ScriptPlugin": true })").scriptPlugin, "no game, no key");

    GameManifest plain;
    plain.isGame = true;
    plain.title = "Plain";
    const std::string before = GameRuntime::Serialize(plain);
    CHECK_MSG(before == "{\n  \"Game\": true,\n  \"Title\": \"Plain\",\n  \"StartupScene\": \"assets/scenes/MainScene.scene\"\n}\n",
              "a manifest that asks for nothing is written as it always was: " + before);
    GameManifest asks = plain;
    asks.scriptPlugin = true;
    const std::string text = GameRuntime::Serialize(asks);
    CHECK_MSG(text.find("\"ScriptPlugin\": true") != std::string::npos, "a set key is written: " + text);
    CHECK_MSG(GameRuntime::Parse(text).scriptPlugin, "and reads back");

    // Everything that is not a game loads a plugin that is there; a game only when it asks.
    for (const bool isGame : {false, true}) {
        for (const bool asked : {false, true}) {
            GameManifest manifest;
            manifest.isGame = isGame;
            manifest.scriptPlugin = asked;
            CHECK_MSG(GameRuntime::WantsScriptPlugin(manifest) == (!isGame || asked),
                      std::string(isGame ? "a game" : "not a game") + (asked ? " that asks" : " that does not ask"));
        }
    }
}

// --- Which of the three answers wins --------------------------------------

static void testTheFlagBeatsTheManifestWhichBeatsTheDefault() {
    // The precedence, and it is a rule no suite could reach while it lived
    // inline in SupersonicApp - which no test can construct, because it needs a
    // device, a window and a swapchain.
    GameManifest declared;
    declared.isGame = true;
    declared.width = 1920;
    declared.height = 1080;

    uint32_t w = 0;
    uint32_t h = 0;

    // Nothing stated anywhere.
    GameRuntime::ResolveWindowSize(GameManifest{}, 0, 0, w, h);
    CHECK_EQ(w, GameManifest::kDefaultWidth);
    CHECK_EQ(h, GameManifest::kDefaultHeight);

    // The game says so.
    GameRuntime::ResolveWindowSize(declared, 0, 0, w, h);
    CHECK_EQ(w, uint32_t{1920});
    CHECK_EQ(h, uint32_t{1080});

    // The flag says otherwise, and wins - which is what makes a measurement at
    // another resolution repeatable instead of a source edit.
    GameRuntime::ResolveWindowSize(declared, 800, 600, w, h);
    CHECK_EQ(w, uint32_t{800});
    CHECK_EQ(h, uint32_t{600});

    // And the flag alone, over the default.
    GameRuntime::ResolveWindowSize(GameManifest{}, 800, 600, w, h);
    CHECK_EQ(w, uint32_t{800});
    CHECK_EQ(h, uint32_t{600});
}

static void testHalfAnOverrideIsNotAnOverride() {
    // Same rule as the manifest's, for the same reason: a width against
    // somebody else's height is an aspect ratio nobody chose.
    GameManifest declared;
    declared.isGame = true;
    declared.width = 1920;
    declared.height = 1080;

    uint32_t w = 0;
    uint32_t h = 0;
    GameRuntime::ResolveWindowSize(declared, 800, 0, w, h);
    CHECK_EQ(w, uint32_t{1920});
    CHECK_EQ(h, uint32_t{1080});

    GameRuntime::ResolveWindowSize(declared, 0, 600, w, h);
    CHECK_EQ(w, uint32_t{1920});
    CHECK_EQ(h, uint32_t{1080});
}


// --- Fullscreen, declared and overridden ------------------------------------

static void testAManifestCanAskForFullscreen() {
    const auto manifest = GameRuntime::Parse(
        R"({ "Game": true, "Title": "Penumbra", "Width": 1024, "Height": 768, "Fullscreen": true })");
    CHECK(manifest.isGame);
    CHECK_MSG(manifest.fullscreen, "the key is read");
    CHECK_MSG(manifest.width == 1024 && manifest.height == 768,
              "and the size beside it is still the size, the one it comes back to");
}

static void testAManifestThatSaysNothingIsWindowed() {
    // Every manifest written before the key existed.
    CHECK(!GameRuntime::Parse(R"({ "Game": true, "Title": "Old" })").fullscreen);
    CHECK(!GameRuntime::Parse(R"({ "Game": true, "Fullscreen": false })").fullscreen);

    // Read only once the file is a game's, like every key but Game: a stray
    // manifest in a build tree must not take the editor fullscreen.
    const auto stray = GameRuntime::Parse(R"({ "Fullscreen": true })");
    CHECK(!stray.isGame);
    CHECK_MSG(!stray.fullscreen, "a file that is not a game's asks for nothing");
}

static void testFullscreenSurvivesTheRoundTripThePackagerUses() {
    GameManifest manifest;
    manifest.isGame = true;
    manifest.title = "Penumbra";
    manifest.width = 1024;
    manifest.height = 768;
    manifest.fullscreen = true;

    const auto reparsed = GameRuntime::Parse(GameRuntime::Serialize(manifest));
    CHECK(reparsed.isGame);
    CHECK(reparsed.fullscreen);
    CHECK_EQ(reparsed.width, uint32_t{1024});
    CHECK_EQ(reparsed.height, uint32_t{768});
}

static void testAWindowedGameGetsTheManifestItAlwaysDid() {
    // Byte for byte, not merely "no Fullscreen key": this literal is what
    // Serialize wrote before the key existed, and a packaged windowed game
    // must go on shipping exactly it.
    GameManifest manifest;
    manifest.isGame = true;
    manifest.title = "Plain";

    const std::string expected = "{\n"
                                 "  \"Game\": true,\n"
                                 "  \"Title\": \"Plain\",\n"
                                 "  \"StartupScene\": \"assets/scenes/MainScene.scene\"\n"
                                 "}\n";
    const std::string text = GameRuntime::Serialize(manifest);
    CHECK_MSG(text == expected, "a windowed game's manifest is unchanged: " + text);
}

static void testAManifestNamesAStringsFolderOnlyWhenItHasOneAndTheRunPicksItByTheRules() {
    // The "Strings" key of game.manifest (HU4): written only when set, so every manifest written before it serialises byte for byte as it did.
    GameManifest plain;
    plain.isGame = true;
    plain.title = "Plain";
    CHECK_MSG(GameRuntime::Serialize(plain).find("Strings") == std::string::npos, "a manifest with no folder has no key: " + GameRuntime::Serialize(plain));
    CHECK_MSG(GameRuntime::Parse(GameRuntime::Serialize(plain)).strings.empty(), "and reads back with none");
    GameManifest shipped = plain;
    shipped.strings = "assets/text \"ui\"";
    const std::string shippedText = GameRuntime::Serialize(shipped);
    CHECK_MSG(shippedText.find("\"Strings\": \"assets/text \\\"ui\\\"\"") != std::string::npos, "written under \"Strings\", escaped: " + shippedText);
    CHECK_MSG(GameRuntime::Parse(shippedText).strings == shipped.strings, "and read back as it was");
    CHECK_MSG(GameRuntime::Parse("{\"Game\": true, \"Strings\": 7}").strings.empty(), "a key of the wrong type is no folder, not a crash");

    // Which folder a run loads: the manifest's key (beside the executable first), else assets/lang when its en.json is there AND is one of the engine's tables.
    const auto there = [](std::vector<std::string> paths) {
        return std::function<bool(const std::string&)>([paths](const std::string& path) { return std::find(paths.begin(), paths.end(), path) != paths.end(); });
    };
    const auto tables = [](bool engines) { return std::function<bool(const std::string&)>([engines](const std::string&) { return engines; }); };
    GameManifest none;
    CHECK_MSG(GameRuntime::ResolveStringsFolder(none, "", there({}), tables(true)).empty(), "no key and no en.json is no folder");
    CHECK_MSG(GameRuntime::ResolveStringsFolder(none, "", there({"assets/lang/en.json"}), tables(true)) == "assets/lang", "the convention");
    CHECK_MSG(GameRuntime::ResolveStringsFolder(none, "", there({"assets/lang/en.json"}), tables(false)).empty(), "a game's own file of that name is not ours");
    GameManifest keyed;
    keyed.strings = "text";
    CHECK_MSG(GameRuntime::ResolveStringsFolder(keyed, "", there({"assets/lang/en.json", "text"}), tables(true)) == "text", "the key beats the convention");
    CHECK_MSG(GameRuntime::ResolveStringsFolder(keyed, "/opt/game", there({"/opt/game/text"}), tables(true)) == "/opt/game/text", "beside the executable first");
    CHECK_MSG(GameRuntime::ResolveStringsFolder(keyed, "/opt/game", there({}), tables(true)) == "text",
              "a named folder that is nowhere comes back as written, so the load that fails names it");
}

static void testAManifestNamesTheUiDirectionOnlyWhenItHasOneAndTheFlagWins() {
    // The "UIDirection" key of game.manifest (HU5): written only when set, so every manifest written before it serialises byte for byte as it did.
    GameManifest plain;
    plain.isGame = true;
    plain.title = "Plain";
    CHECK_MSG(GameRuntime::Serialize(plain).find("UIDirection") == std::string::npos, "a manifest with no direction has no key: " + GameRuntime::Serialize(plain));
    CHECK(GameRuntime::Parse(GameRuntime::Serialize(plain)).uiDirection.empty());
    for (const char* word : {"ltr", "rtl", "language"}) {
        GameManifest shipped = plain;
        shipped.uiDirection = word;
        const std::string text = GameRuntime::Serialize(shipped);
        CHECK_MSG(text.find(std::string("\"UIDirection\": \"") + word + "\"") != std::string::npos, text);
        CHECK_MSG(GameRuntime::Parse(text).uiDirection == word, "read back as it was: " + text);
    }
    CHECK_MSG(GameRuntime::Parse("{\"Game\": true, \"UIDirection\": \"upwards\"}").uiDirection.empty(), "a word it does not know is not set");
    CHECK(GameRuntime::Parse("{\"Game\": true, \"UIDirection\": true}").uiDirection.empty());

    GameManifest keyed;
    keyed.uiDirection = "rtl";
    CHECK(GameRuntime::ResolveUIDirection(plain, "").empty());
    CHECK(GameRuntime::ResolveUIDirection(keyed, "") == "rtl");
    CHECK_MSG(GameRuntime::ResolveUIDirection(keyed, "ltr") == "ltr", "the flag wins");
    CHECK(GameRuntime::ResolveUIDirection(plain, "language") == "language");
}

static void testAManifestNamesAFontTableOnlyWhenItHasOneAndTheRunPicksItByTheRules() {
    // The "Fonts" key of game.manifest (S13): written only when set, so every manifest written before it serialises byte for byte as it did.
    GameManifest plain;
    plain.isGame = true;
    plain.title = "Plain";
    const std::string plainText = GameRuntime::Serialize(plain);
    CHECK_MSG(plainText == "{\n"
                           "  \"Game\": true,\n"
                           "  \"Title\": \"Plain\",\n"
                           "  \"StartupScene\": \"assets/scenes/MainScene.scene\"\n"
                           "}\n",
              "a manifest with no font table is the one it always was: " + plainText);
    CHECK_MSG(GameRuntime::Parse(plainText).fontTable.empty(), "and reads back with none");

    GameManifest shipped = plain;
    shipped.fontTable = "assets/fonts/ui \"body\".json";
    const std::string shippedText = GameRuntime::Serialize(shipped);
    CHECK_MSG(shippedText.find("\"Fonts\": \"assets/fonts/ui \\\"body\\\".json\"") != std::string::npos, "a table is written under \"Fonts\", escaped: " + shippedText);
    CHECK_MSG(GameRuntime::Parse(shippedText).fontTable == shipped.fontTable, "and read back as it was");
    GameManifest unrelated = GameRuntime::Parse("{\"Game\": true, \"Fonts\": 7}");
    CHECK_MSG(unrelated.fontTable.empty(), "a key of the wrong type is no table, not a crash");

    // Which table a run loads: the first of --fonts, the manifest's key (beside the executable first), assets/fonts/fonts.json when it is there.
    const auto there = [](std::vector<std::string> files) {
        return std::function<bool(const std::string&)>([files](const std::string& path) { return std::find(files.begin(), files.end(), path) != files.end(); });
    };
    GameManifest none;
    CHECK_MSG(GameRuntime::ResolveFontTable(none, "", "", there({})).empty(), "no flag, no key and no convention file is no table");
    CHECK_MSG(GameRuntime::ResolveFontTable(none, "", "", there({"assets/fonts/fonts.json"})) == "assets/fonts/fonts.json", "the convention is used when the file is there");
    GameManifest keyed;
    keyed.fontTable = "ui/fonts.json";
    CHECK_MSG(GameRuntime::ResolveFontTable(keyed, "", "", there({"assets/fonts/fonts.json", "ui/fonts.json"})) == "ui/fonts.json", "the manifest's key beats the convention");
    CHECK_MSG(GameRuntime::ResolveFontTable(keyed, "", "game", there({"game/ui/fonts.json", "ui/fonts.json"})) == "game/ui/fonts.json", "and is looked for in the game's folder first");
    CHECK_MSG(GameRuntime::ResolveFontTable(keyed, "", "game", there({"ui/fonts.json"})) == "ui/fonts.json", "then as written");
    CHECK_MSG(GameRuntime::ResolveFontTable(keyed, "", "game", there({"assets/fonts/fonts.json"})) == "ui/fonts.json",
              "a key whose file is nowhere is still the answer (the load names it), and the convention does not quietly stand in for a typo");
    CHECK_MSG(GameRuntime::ResolveFontTable(keyed, "once.json", "game", there({"game/ui/fonts.json", "assets/fonts/fonts.json"})) == "once.json",
              "--fonts beats both, and is used as given even when it is not there");
    CHECK_MSG(GameRuntime::ResolveFontTable(keyed, "", "game", nullptr) == "ui/fonts.json", "with no way to ask whether a file is there the manifest's key is used as written");
    CHECK_MSG(GameRuntime::ResolveFontTable(none, "", "game", nullptr).empty(), "and the convention is not guessed at");
}

static void testTheWindowedFlagBeatsTheFullscreenFlagWhichBeatsTheManifest() {
    GameManifest windowed;
    windowed.isGame = true;
    GameManifest fullscreen = windowed;
    fullscreen.fullscreen = true;

    // Nobody says anything: the manifest answers.
    CHECK(!GameRuntime::ResolveFullscreen(windowed, false, false));
    CHECK(GameRuntime::ResolveFullscreen(fullscreen, false, false));

    // --fullscreen over a windowed game.
    CHECK(GameRuntime::ResolveFullscreen(windowed, true, false));

    // --windowed over a fullscreen game, which is the one a headless capture
    // needs: without it, a run with --frames covers the desk it runs on.
    CHECK_MSG(!GameRuntime::ResolveFullscreen(fullscreen, false, true),
              "--windowed must beat a fullscreen manifest");
}

// --hidden, as the window starts. SupersonicApp made this decision inline, so
// the two terms that keep a hidden run from switching a monitor or sizing
// itself to one had never been checked by anything.
static void testAHiddenRunStartsWindowedAndUnfitted() {
    GameManifest fullscreen;
    fullscreen.isGame = true;
    fullscreen.fullscreen = true;
    GameManifest fitted;
    fitted.isGame = true;
    fitted.fitWindowToMonitor = 0.85f;

    LaunchOptions plain;
    LaunchOptions hidden;
    hidden.hidden = true;

    // The controls: without --hidden the manifest answers, so the flag is the
    // only thing the hidden cases below change.
    CHECK(GameRuntime::ResolveStartWindow(fullscreen, plain).fullscreen);
    CHECK_EQ(GameRuntime::ResolveStartWindow(fitted, plain).fitFraction, 0.85f);
    CHECK(!GameRuntime::ResolveStartWindow(fitted, plain).fullscreen);

    // A game that ships fullscreen starts in a window when hidden.
    const GameRuntime::StartWindow hiddenFullscreen =
        GameRuntime::ResolveStartWindow(fullscreen, hidden);
    CHECK_MSG(!hiddenFullscreen.fullscreen, "--hidden never covers a monitor");
    CHECK_EQ(hiddenFullscreen.fitFraction, 0.0f);

    // And a fitted one keeps the size it was created at.
    CHECK_MSG(GameRuntime::ResolveStartWindow(fitted, hidden).fitFraction == 0.0f,
              "--hidden fits nothing: the capture's size is the command line's");

    // Both at once: still a plain window.
    GameManifest both = fitted;
    both.fullscreen = true;
    const GameRuntime::StartWindow hiddenBoth = GameRuntime::ResolveStartWindow(both, hidden);
    CHECK(!hiddenBoth.fullscreen && hiddenBoth.fitFraction == 0.0f);

    // The rules that were there before --hidden, unchanged: --window names the
    // size and fits nothing, a fullscreen start fits nothing, and --windowed
    // over a fitted fullscreen manifest fits it.
    LaunchOptions sized;
    sized.windowWidth = 1920;
    sized.windowHeight = 1061;
    CHECK_EQ(GameRuntime::ResolveStartWindow(fitted, sized).fitFraction, 0.0f);
    CHECK_EQ(GameRuntime::ResolveStartWindow(both, plain).fitFraction, 0.0f);
    CHECK(GameRuntime::ResolveStartWindow(both, plain).fullscreen);
    LaunchOptions windowed;
    windowed.windowed = true;
    CHECK_EQ(GameRuntime::ResolveStartWindow(both, windowed).fitFraction, 0.85f);

    // What the three-argument form answers is what ResolveStartWindow answers
    // when --hidden is not given, so a caller of either agrees with the other.
    CHECK(GameRuntime::ResolveFullscreen(fullscreen, false, false) ==
          GameRuntime::ResolveStartWindow(fullscreen, plain).fullscreen);
}


// --- The window a game changes while it runs ---------------------------------
//
// WindowControl latches requests in a class with no platform behind it, so the
// deferral - the whole design, since a request comes from inside a tick - is
// checked here against a stand-in window. The GLFW half cannot run in a suite.
namespace {

class StandInWindow final : public WindowControl {
public:
    bool IsFullscreen() const override { return fullscreen; }
    glm::uvec2 WindowSize() const override { return size; }
    std::vector<DisplayMode> DisplayModes() const override { return modes; }
    DisplayMode DesktopMode() const override { return desktop; }

    bool fullscreen{false};
    glm::uvec2 size{1280u, 720u};
    // No monitor unless a check gives it one.
    std::vector<DisplayMode> modes;
    DisplayMode desktop;
};

// A 1080p monitor at 144 Hz on the desktop, which offers 800x600 only at 60
// and 75 Hz, and 1280x720 at 60 and 144 Hz. Filled in rather than returned: a
// WindowControl cannot be copied.
void PutOnADesktopMonitor(StandInWindow& window) {
    window.modes = {{800, 600, 60},    {800, 600, 75},     {1280, 720, 60},
                    {1280, 720, 144},  {1920, 1080, 60},   {1920, 1080, 144}};
    window.desktop = {1920, 1080, 144};
}

} // namespace

static void testARequestWaitsToBeTaken() {
    StandInWindow window;
    CHECK_MSG(!window.Pending().Any(), "nothing is asked for at first");

    window.SetFullscreen(true);
    CHECK(window.Pending().Any());
    CHECK(window.Pending().setFullscreen && window.Pending().fullscreen);
    CHECK_MSG(!window.IsFullscreen(),
              "asking changes nothing about what the window is until it is applied");

    const WindowControl::Requests taken = window.TakeRequests();
    CHECK(taken.setFullscreen && taken.fullscreen);
    CHECK_MSG(!taken.setWindowedSize, "and nothing that was not asked for");
    CHECK_MSG(!window.Pending().Any(), "taking the requests forgets them");
    CHECK_MSG(!window.TakeRequests().Any(), "so a second frame applies nothing again");
}

static void testTheLastRequestBeforeTheFrameWins() {
    // A toggle pressed twice between two frames is back where it started, not
    // applied twice; a size asked for twice is the second size.
    StandInWindow window;
    window.SetFullscreen(true);
    window.SetFullscreen(false);
    CHECK(window.SetWindowedSize(1280, 720));
    CHECK(window.SetWindowedSize(1024, 768));

    const WindowControl::Requests taken = window.TakeRequests();
    CHECK(taken.setFullscreen);
    CHECK_MSG(!taken.fullscreen, "the later answer");
    CHECK(taken.setWindowedSize);
    CHECK_EQ(taken.windowedSize.x, 1024u);
    CHECK_EQ(taken.windowedSize.y, 768u);
}

static void testAnUnusableWindowedSizeIsRefusedAndLatchesNothing() {
    StandInWindow window;
    CHECK_MSG(!window.SetWindowedSize(8, 8), "too small to see");
    CHECK_MSG(!window.SetWindowedSize(1920, 99999), "too large to be meant");
    CHECK_MSG(!window.SetWindowedSize(0, 720), "half a size");
    CHECK_MSG(!window.Pending().Any(), "and a refusal asks for nothing");

    // The manifest's own bounds, inclusive, so the three places a size comes
    // from cannot disagree about which ones exist.
    CHECK(window.SetWindowedSize(GameManifest::kMinimumExtent, GameManifest::kMinimumExtent));
    CHECK(window.SetWindowedSize(GameManifest::kMaximumExtent, GameManifest::kMaximumExtent));
    CHECK(!WindowControl::IsUsableWindowSize(GameManifest::kMinimumExtent - 1, 720));
    CHECK(!WindowControl::IsUsableWindowSize(1280, GameManifest::kMaximumExtent + 1));

    // A refused request does not cancel one already accepted.
    CHECK(window.SetWindowedSize(1280, 720));
    CHECK(!window.SetWindowedSize(4, 4));
    const WindowControl::Requests taken = window.TakeRequests();
    CHECK(taken.setWindowedSize);
    CHECK_EQ(taken.windowedSize.x, 1280u);
    CHECK_EQ(taken.windowedSize.y, 720u);
}

static void testAFullscreenModeIsAFullscreenRequestThatCarriesItsSize() {
    StandInWindow window;
    PutOnADesktopMonitor(window);
    CHECK(window.SetFullscreenMode(1280, 720));
    CHECK(window.Pending().Any());
    CHECK_MSG(!window.IsFullscreen(), "asking changes nothing until it is applied");

    WindowControl::Requests taken = window.TakeRequests();
    CHECK(taken.setFullscreen && taken.fullscreen);
    CHECK_EQ(taken.fullscreenMode.x, 1280u);
    CHECK_EQ(taken.fullscreenMode.y, 720u);
    CHECK_MSG(!taken.setWindowedSize, "a mode is not a windowed size");
    CHECK_MSG(!window.Pending().Any(), "taking the requests forgets the mode too");

    // SetFullscreen(true) is the monitor's current mode, as it always was:
    // no size rides along with it.
    window.SetFullscreen(true);
    taken = window.TakeRequests();
    CHECK(taken.setFullscreen && taken.fullscreen);
    CHECK_EQ(taken.fullscreenMode.x, 0u);
    CHECK_EQ(taken.fullscreenMode.y, 0u);
}

static void testTheLastFullscreenRequestWinsWithOrWithoutAMode() {
    StandInWindow window;
    PutOnADesktopMonitor(window);

    // A mode, then plain fullscreen: the plain one, which switches nothing.
    CHECK(window.SetFullscreenMode(800, 600));
    window.SetFullscreen(true);
    WindowControl::Requests taken = window.TakeRequests();
    CHECK(taken.fullscreen);
    CHECK_MSG(taken.fullscreenMode == glm::uvec2(0u), "the later request drops the mode");

    // A mode, then windowed: windowed.
    CHECK(window.SetFullscreenMode(800, 600));
    window.SetFullscreen(false);
    taken = window.TakeRequests();
    CHECK(taken.setFullscreen);
    CHECK(!taken.fullscreen);
    CHECK(taken.fullscreenMode == glm::uvec2(0u));

    // Windowed, then a mode: fullscreen at it.
    window.SetFullscreen(false);
    CHECK(window.SetFullscreenMode(1280, 720));
    taken = window.TakeRequests();
    CHECK(taken.fullscreen);
    CHECK(taken.fullscreenMode == glm::uvec2(1280u, 720u));

    // A windowed size beside a mode is kept: it is the size to come back at.
    CHECK(window.SetWindowedSize(1024, 768));
    CHECK(window.SetFullscreenMode(1280, 720));
    taken = window.TakeRequests();
    CHECK(taken.setWindowedSize && taken.windowedSize == glm::uvec2(1024u, 768u));
    CHECK(taken.fullscreenMode == glm::uvec2(1280u, 720u));
}

static void testAModeTheMonitorDoesNotOfferIsRefusedAndLatchesNothing() {
    StandInWindow window;
    PutOnADesktopMonitor(window);
    CHECK_MSG(!window.SetFullscreenMode(1024, 768), "not in the monitor's list");
    CHECK_MSG(!window.SetFullscreenMode(0, 600), "half a size");
    CHECK_MSG(!window.SetFullscreenMode(0, 0), "no size");
    CHECK_MSG(!window.Pending().Any(), "and a refusal asks for nothing");

    // A refused mode does not cancel one already accepted.
    CHECK(window.SetFullscreenMode(800, 600));
    CHECK(!window.SetFullscreenMode(1600, 900));
    const WindowControl::Requests taken = window.TakeRequests();
    CHECK(taken.fullscreenMode == glm::uvec2(800u, 600u));

    // With no monitor to ask there is no mode to have.
    StandInWindow nowhere;
    CHECK(!nowhere.SetFullscreenMode(1280, 720));
    CHECK(!nowhere.Pending().Any());

    // The desktop's own size is always possible, listed or not: covering the
    // monitor at the mode it is already in needs no list.
    StandInWindow unlisted;
    PutOnADesktopMonitor(unlisted);
    unlisted.modes = {{800, 600, 60}};
    CHECK(unlisted.SetFullscreenMode(1920, 1080));
    CHECK(unlisted.TakeRequests().fullscreenMode == glm::uvec2(1920u, 1080u));
}

static void testAFullscreenModeRunsAtTheDesktopsRateWhenItCan() {
    StandInWindow window;
    PutOnADesktopMonitor(window);
    const std::vector<DisplayMode>& modes = window.modes;
    const DisplayMode& desktop = window.desktop;

    // Offered at the desktop's 144 Hz: that, not merely the highest.
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 1280, 720) ==
          (DisplayMode{1280, 720, 144}));
    // Not offered at 144: the highest it is offered at.
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 800, 600) ==
          (DisplayMode{800, 600, 75}));
    // The desktop's size is the desktop's mode itself, so choosing it
    // switches nothing.
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 1920, 1080) == desktop);
    CHECK(WindowControl::ChooseFullscreenMode({}, desktop, 1920, 1080) == desktop);

    // A desktop at 60 Hz picks 60 where it is offered, not the higher rate.
    const DisplayMode at60{1920, 1080, 60};
    CHECK(WindowControl::ChooseFullscreenMode(modes, at60, 1280, 720) ==
          (DisplayMode{1280, 720, 60}));

    // Not offered at all: zeroes.
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 1024, 768) == DisplayMode{});
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 0, 0) == DisplayMode{});
    CHECK(WindowControl::ChooseFullscreenMode({}, DisplayMode{}, 1280, 720) == DisplayMode{});
}

// --- A refresh rate named, and a window fitted to its monitor (opt-in) --------

// A 1920x1200 panel whose desktop runs at 60 Hz and which also offers 165 Hz
// at its own size (listed), 1280x800 at 60 and 120, and 800x600 at 60 only. The
// desktop's own mode is left out of the list, as a platform may leave it.
static void PutOnAFastPanel(StandInWindow& window) {
    window.modes = {{800, 600, 60}, {1280, 800, 60}, {1280, 800, 120}, {1920, 1200, 165}};
    window.desktop = {1920, 1200, 60};
}

static void testTheHighestRateIsChosenFromTheListAndTheDesktopAlike() {
    StandInWindow window;
    PutOnAFastPanel(window);
    const std::vector<DisplayMode>& modes = window.modes;
    const DisplayMode& desktop = window.desktop;
    constexpr uint32_t kHighest = WindowControl::kHighestRefreshRate;

    // At the desktop's own size the desktop's 60 Hz is not the answer just
    // because it is the desktop's: 165 is listed there.
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 1920, 1200, kHighest) ==
          (DisplayMode{1920, 1200, 165}));
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 1280, 800, kHighest) ==
          (DisplayMode{1280, 800, 120}));
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 800, 600, kHighest) ==
          (DisplayMode{800, 600, 60}));
    // The desktop's mode counts although unlisted, and wins when nothing
    // listed at its size is faster.
    CHECK(WindowControl::ChooseFullscreenMode({}, desktop, 1920, 1200, kHighest) == desktop);
    // A size neither listed nor the desktop's has no highest.
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 1024, 768, kHighest) == DisplayMode{});
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 0, 0, kHighest) == DisplayMode{});

    // Step 23's rule is what the call without a rate still gives: the desktop
    // itself at its size, its rate where offered, else the highest.
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 1920, 1200) == desktop);
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 1280, 800) == (DisplayMode{1280, 800, 60}));
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 1920, 1200, WindowControl::kDesktopRefreshRate) ==
          desktop);
}

static void testANamedRateIsThatRateOrNothing() {
    StandInWindow window;
    PutOnAFastPanel(window);
    const std::vector<DisplayMode>& modes = window.modes;
    const DisplayMode& desktop = window.desktop;

    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 1280, 800, 120) == (DisplayMode{1280, 800, 120}));
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 1280, 800, 60) == (DisplayMode{1280, 800, 60}));
    // The desktop's own size and rate, unlisted: offered.
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 1920, 1200, 60) == desktop);
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 1920, 1200, 165) == (DisplayMode{1920, 1200, 165}));
    // Not at that size, or not at all: zeroes, never the nearest.
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 800, 600, 120) == DisplayMode{});
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 1920, 1200, 144) == DisplayMode{});
    CHECK(WindowControl::ChooseFullscreenMode(modes, desktop, 1024, 768, 60) == DisplayMode{});
}

static void testAFullscreenRequestCarriesItsRate() {
    StandInWindow window;
    PutOnAFastPanel(window);

    CHECK(window.SetFullscreenMode(1920, 1200, WindowControl::kHighestRefreshRate));
    WindowControl::Requests taken = window.TakeRequests();
    CHECK(taken.setFullscreen && taken.fullscreen);
    CHECK(taken.fullscreenMode == glm::uvec2(1920u, 1200u));
    CHECK_EQ(taken.fullscreenRate, WindowControl::kHighestRefreshRate);

    CHECK(window.SetFullscreenMode(1280, 800, 120));
    taken = window.TakeRequests();
    CHECK_EQ(taken.fullscreenRate, 120u);

    // Without a rate, the request is Step 23's to the byte: rate zero.
    CHECK(window.SetFullscreenMode(1280, 800));
    taken = window.TakeRequests();
    CHECK_EQ(taken.fullscreenRate, WindowControl::kDesktopRefreshRate);
    CHECK_EQ(WindowControl::kDesktopRefreshRate, 0u);

    // A later plain request drops the rate with the size.
    CHECK(window.SetFullscreenMode(1280, 800, 120));
    window.SetFullscreen(true);
    taken = window.TakeRequests();
    CHECK(taken.fullscreenMode == glm::uvec2(0u));
    CHECK_EQ(taken.fullscreenRate, WindowControl::kDesktopRefreshRate);

    // A rate the monitor does not offer at the size is refused, and a refusal
    // leaves an accepted request alone.
    CHECK(window.SetFullscreenMode(1280, 800, 60));
    CHECK_MSG(!window.SetFullscreenMode(800, 600, 120), "800x600 is offered at 60 only");
    CHECK_MSG(!window.SetFullscreenMode(1920, 1200, 144), "nor 144 at the panel's size");
    taken = window.TakeRequests();
    CHECK(taken.fullscreenMode == glm::uvec2(1280u, 800u));
    CHECK_EQ(taken.fullscreenRate, 60u);
    CHECK(!window.Pending().Any());

    // A zeroed Requests is what it always was.
    const WindowControl::Requests none;
    CHECK(!none.Any());
    CHECK_EQ(none.fullscreenRate, WindowControl::kDesktopRefreshRate);
    CHECK(!none.centreWindow && !none.fitWindow && !none.setRefreshRate);
}

static void testTheRatesOfASizeAreListedOnceLowestFirst() {
    StandInWindow window;
    PutOnAFastPanel(window);
    using Rates = std::vector<uint32_t>;
    CHECK(WindowControl::RefreshRatesAt(window.modes, window.desktop, 1920, 1200) == (Rates{60, 165}));
    CHECK(WindowControl::RefreshRatesAt(window.modes, window.desktop, 1280, 800) == (Rates{60, 120}));
    CHECK(WindowControl::RefreshRatesAt(window.modes, window.desktop, 800, 600) == (Rates{60}));
    CHECK(WindowControl::RefreshRatesAt(window.modes, window.desktop, 1024, 768).empty());
    CHECK(WindowControl::RefreshRatesAt(window.modes, window.desktop, 0, 0).empty());
    // The desktop's rate listed too is still one rate; a rate of 0 (unknown,
    // as a virtual X server reports) is none.
    const std::vector<DisplayMode> twice = {{1920, 1200, 60}, {1920, 1200, 0}, {1920, 1200, 60}};
    CHECK(WindowControl::RefreshRatesAt(twice, window.desktop, 1920, 1200) == (Rates{60}));
    CHECK(WindowControl::RefreshRatesAt({{3000, 1600, 0}}, DisplayMode{3000, 1600, 0}, 3000, 1600).empty());
}

static void testAFittedWindowIsTheMonitorsShapeInsideItsWorkArea() {
    using Rect = WindowControl::ScreenRect;
    // A 1920x1200 panel above a 48-pixel taskbar: the height binds, and the
    // width follows the panel's 16:10.
    CHECK(WindowControl::FitWindowedSize(Rect{0, 0, 1920, 1152}, DisplayMode{1920, 1200, 60}, 0.85f) ==
          glm::uvec2(1566u, 979u));
    // 1080p over a taskbar.
    CHECK(WindowControl::FitWindowedSize(Rect{0, 0, 1920, 1032}, DisplayMode{1920, 1080, 60}, 0.85f) ==
          glm::uvec2(1559u, 877u));
    // A taskbar down the side: the width binds.
    CHECK(WindowControl::FitWindowedSize(Rect{62, 0, 1858, 1080}, DisplayMode{1920, 1080, 60}, 0.85f) ==
          glm::uvec2(1579u, 888u));
    // The whole of it.
    CHECK(WindowControl::FitWindowedSize(Rect{0, 0, 1920, 1080}, DisplayMode{1920, 1080, 60}, 1.0f) ==
          glm::uvec2(1920u, 1080u));
    // No work area: the desktop's size stands in. No desktop: the area's shape.
    CHECK(WindowControl::FitWindowedSize(Rect{}, DisplayMode{1920, 1200, 60}, 0.5f) == glm::uvec2(960u, 600u));
    CHECK(WindowControl::FitWindowedSize(Rect{0, 0, 1000, 800}, DisplayMode{}, 0.5f) == glm::uvec2(500u, 400u));
    // Nothing to measure, or a fraction that is not one: zeroes.
    CHECK(WindowControl::FitWindowedSize(Rect{}, DisplayMode{}, 0.85f) == glm::uvec2(0u));
    CHECK(WindowControl::FitWindowedSize(Rect{0, 0, 1920, 1080}, DisplayMode{1920, 1080, 60}, 0.0f) ==
          glm::uvec2(0u));
    CHECK(WindowControl::FitWindowedSize(Rect{0, 0, 1920, 1080}, DisplayMode{1920, 1080, 60}, 1.5f) ==
          glm::uvec2(0u));
    // Never a window too small to use.
    CHECK(WindowControl::FitWindowedSize(Rect{0, 0, 40, 30}, DisplayMode{40, 30, 60}, 0.5f) ==
          glm::uvec2(GameManifest::kMinimumExtent, GameManifest::kMinimumExtent));
}

static void testACentredWindowKeepsItsTitleBarOnScreen() {
    using Rect = WindowControl::ScreenRect;
    const WindowControl::FrameInsets frame{8, 31, 8, 8};
    // 1566x979 on the 1920x1152 work area: the whole window, frame included,
    // centred - the client area 31 pixels below the window's top.
    CHECK(WindowControl::CentredWindowPosition(Rect{0, 0, 1920, 1152}, glm::uvec2(1566u, 979u), frame) ==
          glm::ivec2(177, 98));
    // On a monitor left of the primary, and on one below a top taskbar.
    CHECK(WindowControl::CentredWindowPosition(Rect{-1920, 0, 1920, 1032}, glm::uvec2(1280u, 720u), frame) ==
          glm::ivec2(-1600, 167));
    CHECK(WindowControl::CentredWindowPosition(Rect{0, 40, 1920, 1040}, glm::uvec2(1280u, 720u), {}) ==
          glm::ivec2(320, 200));
    // Taller and wider than the work area: the title bar and the left edge
    // stay on it, the rest hangs off the bottom and the right.
    CHECK(WindowControl::CentredWindowPosition(Rect{0, 0, 1920, 1152}, glm::uvec2(1920u, 1200u), frame) ==
          glm::ivec2(8, 31));
}

static void testAFitAndASizeAreOneRequestTheLaterWins() {
    StandInWindow window;
    CHECK(window.FitWindowToMonitor(0.85f));
    WindowControl::Requests taken = window.TakeRequests();
    CHECK(taken.Any());
    CHECK(taken.fitWindow);
    CHECK(taken.fitFraction == 0.85f);
    CHECK(!taken.setWindowedSize);
    CHECK_MSG(!taken.setFullscreen, "a fitted window is a size, not a fullscreen change");

    CHECK(window.FitWindowToMonitor(0.85f));
    CHECK(window.SetWindowedSize(1280, 720, true));
    taken = window.TakeRequests();
    CHECK(!taken.fitWindow);
    CHECK(taken.setWindowedSize && taken.windowedSize == glm::uvec2(1280u, 720u));
    CHECK(taken.centreWindow);

    CHECK(window.SetWindowedSize(1280, 720));
    CHECK(window.FitWindowToMonitor(0.5f));
    taken = window.TakeRequests();
    CHECK(taken.fitWindow && !taken.setWindowedSize);
    CHECK(taken.fitFraction == 0.5f);

    // SetWindowedSize without `centre` is the request it always was.
    CHECK(window.SetWindowedSize(1024, 768));
    taken = window.TakeRequests();
    CHECK(taken.setWindowedSize && !taken.centreWindow && !taken.fitWindow);

    // A fraction that is not one is refused and latches nothing.
    CHECK(!window.FitWindowToMonitor(0.0f));
    CHECK(!window.FitWindowToMonitor(-0.5f));
    CHECK(!window.FitWindowToMonitor(1.01f));
    CHECK(!window.Pending().Any());

    // Beside a way out of fullscreen, both are kept: ApplyPending sizes first.
    CHECK(window.FitWindowToMonitor(0.85f));
    window.SetFullscreen(false);
    taken = window.TakeRequests();
    CHECK(taken.fitWindow && taken.setFullscreen && !taken.fullscreen);
}

static void testAPreferredRateIsItsOwnRequest() {
    StandInWindow window;
    window.SetPreferredRefreshRate(WindowControl::kHighestRefreshRate);
    CHECK(window.Pending().Any());
    WindowControl::Requests taken = window.TakeRequests();
    CHECK(taken.setRefreshRate);
    CHECK_EQ(taken.refreshRate, WindowControl::kHighestRefreshRate);
    CHECK_MSG(!taken.setFullscreen && !taken.setWindowedSize && !taken.fitWindow,
              "a preferred rate changes nothing about the window's size or mode");

    window.SetPreferredRefreshRate(60);
    window.SetPreferredRefreshRate(WindowControl::kDesktopRefreshRate);
    taken = window.TakeRequests();
    CHECK_MSG(taken.refreshRate == WindowControl::kDesktopRefreshRate, "the last one, withdrawn");
    CHECK(!window.Pending().Any());
}

static void testAManifestFitsItsWindowOnlyWhenItAsks() {
    // Zero, the default, and nothing the packager writes or reads mentions it.
    const GameManifest plain;
    CHECK(plain.fitWindowToMonitor == 0.0f);
    GameManifest fitted;
    fitted.isGame = true;
    fitted.fitWindowToMonitor = 0.85f;
    const GameManifest back = GameRuntime::Parse(GameRuntime::Serialize(fitted));
    CHECK_MSG(back.fitWindowToMonitor == 0.0f, "a game's main sets it; the manifest's text never carries it");
    GameManifest unfitted = fitted;
    unfitted.fitWindowToMonitor = 0.0f;
    CHECK(GameRuntime::Serialize(fitted) == GameRuntime::Serialize(unfitted));
}

static void testTheStartupPumpIsOffByDefaultAndNeverInTheManifestsText() {
    // Off by default, like every opt-in beside it: a game that never heard of it
    // starts as it always did. And, as fitWindowToMonitor, a game's main sets
    // it - the manifest's text neither carries nor reads it. (The pump itself
    // needs a window and a device: it is exercised by the game's real start.)
    const GameManifest plain;
    CHECK(!plain.pumpEventsDuringStartup);
    GameManifest pumping;
    pumping.isGame = true;
    pumping.pumpEventsDuringStartup = true;
    GameManifest quiet = pumping;
    quiet.pumpEventsDuringStartup = false;
    CHECK_MSG(GameRuntime::Serialize(pumping) == GameRuntime::Serialize(quiet),
              "the manifest's text must not carry the flag");
    CHECK_MSG(!GameRuntime::Parse(GameRuntime::Serialize(pumping)).pumpEventsDuringStartup,
              "nor read it back");
}

// DYNAMIC RESOLUTION and the sprite-only scene pipelines: two opt-ins of a game's main, off by default and never in
// the manifest's text (the controller's own arithmetic is below; the resize it asks for needs a device and is
// exercised by a game's real run).
static void testTheScenePerformanceOptInsAreOffByDefaultAndNeverInTheManifestsText() {
    const GameManifest plain;
    CHECK(!plain.dynamicResolution.enabled);
    CHECK(!plain.spritesOnlyScenePipelines);

    GameManifest asking;
    asking.isGame = true;
    asking.spritesOnlyScenePipelines = true;
    asking.dynamicResolution.enabled = true;
    asking.dynamicResolution.startScale = 0.5f;
    asking.dynamicResolution.relaxedRise = true;        // E47
    asking.dynamicResolution.riseMargin = 1.4f;
    asking.dynamicResolution.minTargetHeight = 360;
    asking.dynamicResolution.emergencyBelowFps = 30.0f;
    asking.dynamicResolution.emergencyScale = 0.3f;
    GameManifest quiet;
    quiet.isGame = true;
    CHECK_MSG(GameRuntime::Serialize(asking) == GameRuntime::Serialize(quiet), "the manifest's text must carry neither");
    const GameManifest reparsed = GameRuntime::Parse(GameRuntime::Serialize(asking));
    CHECK_MSG(!reparsed.spritesOnlyScenePipelines && !reparsed.dynamicResolution.enabled, "nor read either back");
}

// The scene target's size follows the GPU's speed: a stand-in GPU whose frame costs `baseSeconds` at full size and
// follows the pixel count, which follows the square of the scale.
static int driveAStandInGpu(DynamicResolution& controller, double baseSeconds, int frames) {
    int changes = 0;
    for (int i = 0; i < frames; ++i) {
        const float scale = controller.Scale();
        if (controller.Observe(static_cast<float>(baseSeconds * scale * scale))) ++changes;
    }
    return changes;
}

static void testDynamicResolutionFindsTheLargestSizeAGpuKeepsUpWith() {
    DynamicResolutionConfig config;
    config.enabled = true;

    // A GPU that draws full size in 117 ms (the Xiaomi Pad 5's menu before E41): the scale falls until the
    // frame meets the target, in a few steps, and stays there.
    DynamicResolution slow(config);
    const int steps = driveAStandInGpu(slow, 0.117, 2000);
    CHECK_MSG(steps >= 1 && steps <= 6, "a few steps, not a hunt");
    CHECK(slow.Scale() >= config.minScale);
    CHECK_MSG(0.117 * slow.Scale() * slow.Scale() <= 1.0 / config.targetFps + 1e-6, "the frame meets the target");
    const float settled = slow.Scale();
    CHECK_MSG(driveAStandInGpu(slow, 0.117, 600) == 0, "and then it holds");
    CHECK_NEAR(slow.Scale(), settled);

    // A GPU that is fast at full size is never touched, however long it runs.
    DynamicResolution fast(config);
    CHECK_EQ(driveAStandInGpu(fast, 0.004, 3000), 0);
    CHECK_NEAR(fast.Scale(), 1.0f);

    // One that cannot meet the target even at the floor stops at the floor and says nothing more. (A frame longer
    // than DynamicResolution::kIgnoreAboveSeconds is a pause, not a speed: this one draws full size in 0.9 s.)
    DynamicResolution hopeless(config);
    driveAStandInGpu(hopeless, 0.9, 400);
    CHECK_NEAR(hopeless.Scale(), config.minScale);
    CHECK_EQ(driveAStandInGpu(hopeless, 0.9, 400), 0);

    // Started low on a GPU with room, the scale rises, slowly, to the largest size that still keeps the target
    // with 20% to spare - here a GPU that draws full size in 30 ms, so a little under 0.7 - and no further.
    DynamicResolutionConfig low = config;
    low.startScale = 0.4f;
    DynamicResolution rising(low);
    driveAStandInGpu(rising, 0.03, 150000);
    CHECK_MSG(rising.Scale() > 0.55f && rising.Scale() < 0.76f, "it rose, and stopped where the GPU still has room");
    CHECK(0.03 * rising.Scale() * rising.Scale() <= 1.0 / config.targetFps + 1e-6);
    CHECK_EQ(driveAStandInGpu(rising, 0.03, 20000), 0);
}

static void testDynamicResolutionIgnoresPausesLoadsAndOneSlowFrame() {
    DynamicResolutionConfig config;
    config.enabled = true;
    DynamicResolution controller(config);

    // 17 ms frames with a 300 ms hitch among them: the median decides, and it is fine.
    for (int i = 0; i < 400; ++i) {
        const float frame = (i % 25 == 0) ? 0.3f : 0.017f;
        CHECK(!controller.Observe(frame));
    }
    CHECK_NEAR(controller.Scale(), 1.0f);

    // A pause (two seconds) and a nonsense value count for nothing, and the frames after a pause are given a moment.
    CHECK(!controller.Observe(2.0f));
    CHECK(!controller.Observe(0.0f));
    CHECK(!controller.Observe(-1.0f));
    for (int i = 0; i < 200; ++i) CHECK(!controller.Observe(0.017f));
    CHECK_NEAR(controller.Scale(), 1.0f);

    // Disabled, the controller does nothing at all.
    DynamicResolutionConfig off;
    DynamicResolution idle(off);
    for (int i = 0; i < 300; ++i) CHECK(!idle.Observe(0.2f));
    CHECK_NEAR(idle.Scale(), 1.0f);
}

static void testDynamicResolutionRulesAndMendedConfigs() {
    // The rules in numbers. Half the target speed: cost follows the pixel count, so the scale falls by the square
    // root of the ratio, less 3%.
    CHECK_NEAR(DynamicResolution::ScaleAfterShortfall(1.0f, 29.0f, 58.0f, 0.3f), 0.69f);
    CHECK_NEAR(DynamicResolution::ScaleAfterShortfall(1.0f, 58.0f, 58.0f, 0.3f), 1.0f);   // at the target: unchanged
    CHECK_NEAR(DynamicResolution::ScaleAfterShortfall(1.0f, 0.5f, 58.0f, 0.3f), 0.5f);    // never below half in one step
    CHECK_NEAR(DynamicResolution::ScaleAfterShortfall(0.4f, 5.0f, 58.0f, 0.3f), 0.3f);    // nor below the floor
    // And the way up: a quarter at most, never past the ceiling.
    CHECK_NEAR(DynamicResolution::ScaleAfterHeadroom(0.5f, 240.0f, 58.0f, 1.0f), 0.63f);
    CHECK_NEAR(DynamicResolution::ScaleAfterHeadroom(0.9f, 240.0f, 58.0f, 1.0f), 1.0f);
    CHECK_NEAR(DynamicResolution::ScaleAfterHeadroom(0.5f, 60.0f, 58.0f, 1.0f), 0.5f);    // no room: unchanged

    // A config that contradicts itself is mended: a floor above the ceiling, a start outside both.
    DynamicResolutionConfig odd;
    odd.enabled = true;
    odd.minScale = 0.8f;
    odd.maxScale = 0.4f;
    odd.startScale = 5.0f;
    DynamicResolution mended(odd);
    CHECK(mended.Scale() >= 0.8f && mended.Scale() <= 1.0f);
}

// A stand-in whose frame is a part that ignores the picture's size (the CPU, the driver, a display's pacing) plus a part
// that follows the pixel count. Runs for `seconds` of simulated time; reports the changes, the reverts among them, and the
// share of the time the scale spent below where it started.
struct MixedRun {
    int changes{0};
    int reverts{0};
    double secondsBelowStart{0.0};
    double seconds{0.0};
};

static MixedRun driveAMixedGpu(DynamicResolution& controller, double fixedSeconds, double pixelSeconds, double seconds) {
    MixedRun run;
    const float start = controller.Scale();
    while (run.seconds < seconds) {
        const float scale = controller.Scale();
        const double frame = fixedSeconds + pixelSeconds * scale * scale;
        if (scale < start - 0.005f) run.secondsBelowStart += frame;
        run.seconds += frame;
        if (controller.Observe(static_cast<float>(frame))) {
            ++run.changes;
            if (controller.LastChangeWasARevert()) ++run.reverts;
        }
    }
    return run;
}

static void testAStepThatDoesNotPayForItselfIsTakenBackAndNotRepeatedForAWhile() {
    DynamicResolutionConfig config;
    config.enabled = true;
    config.startScale = 0.8f;

    // A frame the CPU decides (25 ms whatever the picture's size): a smaller picture buys nothing, so the controller tries
    // once, sees that nothing arrived, takes the step back, and then leaves the picture alone for half a minute, then a
    // minute, then two: over five simulated minutes it spends almost no time below its start.
    DynamicResolution cpuBound(config);
    const MixedRun cpu = driveAMixedGpu(cpuBound, 0.025, 0.0, 300.0);
    CHECK_MSG(cpu.reverts >= 2, "each try is taken back");
    CHECK_MSG(cpu.changes <= 12, "and the tries get rarer");
    CHECK_MSG(cpu.secondsBelowStart < 0.1 * cpu.seconds, "so the picture is almost never smaller for nothing");

    // A frame that is part fixed cost and part pixels - the tablet's menu fits 10 ms + 81 ms x scale squared - gains less
    // than the pixel count predicts but plenty: no step is taken back, and the target is met.
    config.startScale = 0.73f;
    DynamicResolution tablet(config);
    const MixedRun mixed = driveAMixedGpu(tablet, 0.010, 0.081, 120.0);
    CHECK_EQ(mixed.reverts, 0);
    CHECK_MSG(mixed.changes >= 2 && mixed.changes <= 8, "a few steps");
    CHECK_MSG(0.010 + 0.081 * tablet.Scale() * tablet.Scale() <= 1.0 / (config.targetFps * DynamicResolution::kShortfallTolerance) + 1e-6,
              "it settled on a size that meets the target");

    // A much heavier scene ends the hold early: after the revert the frames get three times slower, and the controller tries
    // again within seconds instead of waiting out the half minute.
    DynamicResolutionConfig again = config;
    again.startScale = 0.8f;
    DynamicResolution held(again);
    int guard = 0;
    while (guard++ < 4000) {
        if (held.Observe(0.025f) && held.LastChangeWasARevert()) break;
    }
    CHECK_MSG(held.LastChangeWasARevert(), "the first try was taken back");
    const float before = held.Scale();
    int changesAfterHeavier = 0;
    for (int i = 0; i < 400 && changesAfterHeavier == 0; ++i) {   // 400 frames of 80 ms: 32 s, about one hold
        if (held.Observe(0.08f)) ++changesAfterHeavier;
    }
    CHECK_MSG(changesAfterHeavier == 1 && held.Scale() < before, "a scene three times slower is tried at once");
}

static void testAStepThatBoughtARealShareIsKeptAndNeverOscillates() {
    DynamicResolutionConfig config;
    config.enabled = true;

    // A frame that is half fixed cost and half pixels (100 ms + 100 ms x scale squared): halving the picture buys +60%,
    // far under the 300% the pixel count predicts and the 75% a quarter of that asks for. It used to be taken back and the
    // hold cancelled in the very next window (the speed it was released against was the smaller size's), so the picture
    // hunted between two sizes with a resize every second or two. Now the gain is kept and the run settles.
    DynamicResolution hunting(config);
    const MixedRun half = driveAMixedGpu(hunting, 0.100, 0.100, 120.0);
    // (It still probes the floor, which buys 14.6% here, just under the 15% bar: after 30 s, then after 60 s. That is 7
    // changes in two minutes; the old rules made 62.)
    CHECK_MSG(half.changes <= 8, "it settles instead of hunting");
    CHECK_MSG(half.reverts <= 3, "and takes back only the rare probe");
    CHECK_MSG(hunting.Scale() <= 0.5f, "on a size that bought the speed");

    // A frame with a fixed share of 40 ms and 100 ms of pixels: 0.5 gives 15 fps, 0.3 gives 20. Both steps buy over 15%,
    // so both are kept and it ends at the floor, where it used to be held at 0.5 for no reason.
    DynamicResolution partial(config);
    const MixedRun mixed = driveAMixedGpu(partial, 0.040, 0.100, 120.0);
    CHECK_EQ(mixed.reverts, 0);
    CHECK_NEAR(partial.Scale(), config.minScale);

    // The window's own speed is there for a log line, whether or not it changed anything, and says when the target is
    // still missed at the floor.
    CHECK_MSG(partial.AtTheFloor() && partial.WindowMissedTheTarget(), "at the floor and still short of the target");
    CHECK_MSG(partial.WindowMedianMilliseconds() > 40.0f && partial.WindowMedianMilliseconds() < 60.0f, "with its median");

    // A CPU-bound frame still gets nothing from a smaller picture and is still taken back (see the test before this one):
    // the lower bar is a share of a gain that arrived, not a licence to keep a step that bought nothing.
    DynamicResolutionConfig cpu = config;
    cpu.startScale = 0.8f;
    DynamicResolution cpuBound(cpu);
    const MixedRun flat = driveAMixedGpu(cpuBound, 0.025, 0.0, 120.0);
    CHECK_MSG(flat.reverts >= 1 && cpuBound.Scale() >= 0.79f, "a step that buys nothing is still taken back");
}

static void testDynamicResolutionTakesANewConfigWhileRunning() {
    DynamicResolutionConfig config;
    config.enabled = true;
    config.startScale = 0.6f;
    DynamicResolution controller(config);
    driveAStandInGpu(controller, 0.117, 600);   // it has stepped down and learned something
    const float before = controller.Scale();
    CHECK(before < 0.6f);

    // A tighter floor moves the scale into the new range, and the new rules apply from the next window.
    DynamicResolutionConfig tighter = config;
    tighter.minScale = 0.7f;
    tighter.maxScale = 0.9f;
    controller.Reconfigure(tighter);
    CHECK_NEAR(controller.Scale(), 0.7f);

    // A contradictory config is mended exactly as the constructor mends it.
    DynamicResolutionConfig odd = config;
    odd.minScale = 0.8f;
    odd.maxScale = 0.4f;
    controller.Reconfigure(odd);
    CHECK(controller.Scale() >= 0.8f && controller.Scale() <= 1.0f);

    // Turned off, it does nothing more.
    DynamicResolutionConfig off;
    controller.Reconfigure(off);
    int changes = 0;
    for (int i = 0; i < 300; ++i) changes += controller.Observe(0.2f) ? 1 : 0;
    CHECK_EQ(changes, 0);
}


// ---- E47: the way up that does not need 110 fps, the floor in pixels, and the player's say over the size ----------------

// Simulated seconds at a frame of `fixedSeconds` + `pixelSeconds` x scale squared; counts the rises and the falls.
struct RiseRun {
    int rises{0};
    int falls{0};
    double seconds{0.0};
};

static RiseRun driveCountingRises(DynamicResolution& controller, double fixedSeconds, double pixelSeconds, double seconds) {
    RiseRun run;
    double elapsed = 0.0;
    while (elapsed < seconds) {
        const float scale = controller.Scale();
        const double frame = fixedSeconds + pixelSeconds * scale * scale;
        elapsed += frame;
        if (controller.Observe(static_cast<float>(frame))) {
            if (controller.LastChangeWasARise()) ++run.rises;
            else ++run.falls;
        }
    }
    run.seconds = elapsed;
    return run;
}

static void testTheOptInsOfE47AreOffByDefault() {
    const DynamicResolutionConfig defaults;
    CHECK_MSG(!defaults.relaxedRise && defaults.minTargetHeight == 0, "the controller is E41's unless a game asks");
    CHECK_MSG(defaults.emergencyBelowFps == 0.0f && defaults.emergencyScale == 0.0f, "and its floor is a hard one");
    DynamicResolution controller(defaults);
    CHECK_MSG(!controller.LoopPaced(), "and a loop is unpaced until the engine says otherwise");
}

static void testARiseNeedsNo110FpsWhenTheGameAsksAndTheLoopIsNotPaced() {
    DynamicResolutionConfig config;
    config.enabled = true;
    config.startScale = 0.3f;

    // A frame of 9.5 ms that ignores the picture's size plus 20 ms x scale squared: 88 fps at 0.3. E41 needs 110 fps for 8 s to
    // raise the scale, and this frame can never show it (the fixed part alone is 105 fps), so a size once lost is lost.
    DynamicResolution legacy(config);
    const RiseRun still = driveCountingRises(legacy, 0.0095, 0.020, 300.0);
    CHECK_EQ(still.rises + still.falls, 0);
    CHECK_NEAR(legacy.Scale(), 0.3f);

    // The same frame, relaxed: the scale climbs to where the frame is at the target again, in a few steps, and holds.
    DynamicResolutionConfig relaxed = config;
    relaxed.relaxedRise = true;
    DynamicResolution rising(relaxed);
    const RiseRun climb = driveCountingRises(rising, 0.0095, 0.020, 300.0);
    CHECK_MSG(climb.rises >= 3 && climb.rises <= 10 && climb.falls == 0, "a few rises, no falls");
    CHECK_MSG(rising.Scale() > 0.42f && rising.Scale() < 0.56f, "to where the frame still has room");
    const double frame = 0.0095 + 0.020 * rising.Scale() * rising.Scale();
    CHECK_MSG(frame <= 1.0 / (config.targetFps * DynamicResolution::kShortfallTolerance), "without a shortfall");
    const RiseRun held = driveCountingRises(rising, 0.0095, 0.020, 180.0);
    CHECK_EQ(held.rises + held.falls, 0);

    // A GPU already at the target is left alone.
    DynamicResolutionConfig full = relaxed;
    full.startScale = 1.0f;
    DynamicResolution steady(full);
    const RiseRun leftAlone = driveCountingRises(steady, 0.0, 0.0175, 240.0);
    CHECK_EQ(leftAlone.rises + leftAlone.falls, 0);

    // A loop the display paces cannot show room: a window never reads above the refresh rate, so the rule stands down and
    // the controller is E41's.
    DynamicResolution paced(relaxed);
    paced.SetLoopPaced(true);
    const RiseRun pacedRun = driveCountingRises(paced, 0.0095, 0.020, 300.0);
    CHECK_EQ(pacedRun.rises + pacedRun.falls, 0);
    CHECK_NEAR(paced.Scale(), 0.3f);

    // 110 fps still raises it, with or without the option (the old way is not removed).
    DynamicResolution fast(config);
    CHECK_MSG(driveCountingRises(fast, 0.0, 0.003, 120.0).rises >= 1, "a GPU with a lot of room rises as before");
}

static void testARiseThatDoesNotHoldWaitsBeforeTheNextOne() {
    DynamicResolutionConfig config;
    config.enabled = true;
    config.startScale = 0.3f;
    config.relaxedRise = true;
    DynamicResolution controller(config);

    // Climb until the first rise.
    int guard = 0;
    while (guard++ < 20000) {
        const float scale = controller.Scale();
        const double frame = 0.0095 + 0.020 * scale * scale;
        if (controller.Observe(static_cast<float>(frame)) && controller.LastChangeWasARise()) break;
    }
    CHECK_MSG(controller.LastChangeWasARise(), "the first rise came");
    const float afterRise = controller.Scale();

    // The scene gets eight times heavier in pixels a few seconds later (a shortfall at once, and one a smaller picture cures):
    // the rise did not hold.
    int falls = 0;
    for (double t = 0.0; t < 8.0;) {
        const float scale = controller.Scale();
        const double frame = 0.0095 + 0.160 * scale * scale;
        t += frame;
        if (controller.Observe(static_cast<float>(frame)) && !controller.LastChangeWasARise()) ++falls;
    }
    CHECK_MSG(falls >= 1 && controller.Scale() < afterRise, "the heavier frames brought the scale down");

    // The scene is light again. For the hold (60 s) no rise is taken, however calm the frames are...
    const RiseRun during = driveCountingRises(controller, 0.0095, 0.020, 40.0);
    CHECK_MSG(during.rises == 0, "no new rise while the hold runs");
    // ...and once it has passed, it climbs again.
    const RiseRun after = driveCountingRises(controller, 0.0095, 0.020, 200.0);
    CHECK_MSG(after.rises >= 1, "the way up is open again");
}

static void testThePixelFloorIsTheScaleThatKeepsTheTargetTallEnough() {
    CHECK_NEAR(DynamicResolution::FloorForTargetHeight(0.3f, 1.0f, 720, 360), 0.5f);     // a phone's 1600x720: 800x360
    CHECK_NEAR(DynamicResolution::FloorForTargetHeight(0.3f, 1.0f, 1600, 360), 0.3f);    // a tablet's 1600 lines: the old floor binds
    CHECK_NEAR(DynamicResolution::FloorForTargetHeight(0.3f, 1.0f, 1080, 360), 0.34f);   // rounded UP: 0.33 would be 356 lines
    CHECK_NEAR(DynamicResolution::FloorForTargetHeight(0.3f, 1.0f, 0, 360), 0.3f);       // no window yet: the floor as given
    CHECK_NEAR(DynamicResolution::FloorForTargetHeight(0.3f, 1.0f, 720, 0), 0.3f);       // no pixel floor asked
    CHECK_NEAR(DynamicResolution::FloorForTargetHeight(0.3f, 0.4f, 480, 360), 0.4f);     // never above the ceiling
    CHECK_NEAR(DynamicResolution::FloorForTargetHeight(0.6f, 1.0f, 1600, 360), 0.6f);    // never below the floor as given

    // The target a scale makes (the window's height times the scale, truncated and made even: EditorLayer::ScaledExtent) is at
    // least that many lines high, for every window height and every floor in pixels the picture can have, whatever the float
    // arithmetic does to the product (a 150-line window at 0.84 is 125.99999 lines, not 126).
    for (std::uint32_t height = 100; height <= 3000; height += 7) {
        for (const std::uint32_t lines : {126u, 240u, 360u, 480u, 720u}) {
            if (lines > height) continue;
            const float scale = DynamicResolution::FloorForTargetHeight(0.3f, 1.0f, height, lines);
            const std::uint32_t target = scale >= 1.0f ? height : (static_cast<std::uint32_t>(static_cast<float>(height) * scale) & ~1u);
            CHECK_MSG(target >= lines, "a " + std::to_string(height) + "-line window with a floor of " + std::to_string(lines) +
                                           " lines made a target of " + std::to_string(target));
        }
    }
}

static void testTheFloorGivesWayOnlyWhenTheGameWouldBeUnplayablySlow() {
    DynamicResolutionConfig config;
    config.enabled = true;
    config.minScale = 0.5f;              // the floor of a picture worth looking at
    config.emergencyScale = 0.3f;
    config.emergencyBelowFps = 30.0f;

    // 90 ms at full size and all of it following the pixel count: 22.5 ms at the floor, 44 fps. A shortfall, but a playable
    // one: the picture stops at the floor and keeps its legibility.
    DynamicResolution playable(config);
    driveAStandInGpu(playable, 0.09, 4000);
    CHECK_NEAR(playable.Scale(), 0.5f);

    // 200 ms at full size: 50 ms at the floor, 20 fps. Not a speed anyone plays at: the scale goes on down to the emergency
    // floor, where the same GPU draws in 18 ms.
    DynamicResolution crawling(config);
    driveAStandInGpu(crawling, 0.2, 4000);
    CHECK_NEAR(crawling.Scale(), 0.3f);
    CHECK_MSG(crawling.AtTheFloor(), "and the floor it is at is the emergency one");

    // Without the speed that triggers it, the floor is a hard one (the emergency scale is ignored, not obeyed).
    DynamicResolutionConfig hard = config;
    hard.emergencyBelowFps = 0.0f;
    DynamicResolution hardFloor(hard);
    driveAStandInGpu(hardFloor, 0.2, 4000);
    CHECK_NEAR(hardFloor.Scale(), 0.5f);

    // An emergency scale that is not under the floor is no emergency scale at all.
    DynamicResolutionConfig odd = config;
    odd.emergencyScale = 0.8f;
    DynamicResolution mended(odd);
    driveAStandInGpu(mended, 0.2, 4000);
    CHECK_NEAR(mended.Scale(), 0.5f);

    // From the emergency floor the way up is the relaxed rise: when the GPU gets fast the picture climbs back over the
    // comfortable floor and stays there, without hovering between the two.
    DynamicResolutionConfig climbing = config;
    climbing.relaxedRise = true;
    DynamicResolution recovering(climbing);
    driveAStandInGpu(recovering, 0.2, 4000);
    CHECK_NEAR(recovering.Scale(), 0.3f);
    const RiseRun back = driveCountingRises(recovering, 0.0, 0.02, 300.0);
    CHECK_MSG(recovering.Scale() > 0.5f, "back over the comfortable floor");
    CHECK_MSG(back.rises >= 2 && back.rises <= 8 && back.falls == 0, "in a few rises, with no fall between");
    const RiseRun settled = driveCountingRises(recovering, 0.0, 0.02, 120.0);
    CHECK_EQ(settled.rises + settled.falls, 0);
}

// Simulated seconds at a frame of `fixedSeconds` + `pixelSeconds` x scale squared, ignoring what changes.
static void driveFor(DynamicResolution& controller, double fixedSeconds, double pixelSeconds, double seconds) {
    for (double t = 0.0; t < seconds;) {
        const float scale = controller.Scale();
        const double frame = fixedSeconds + pixelSeconds * scale * scale;
        t += frame;
        controller.Observe(static_cast<float>(frame));
    }
}

// The simulated seconds until the next rise on room, or -1 if none comes within `limit`.
static double secondsUntilARise(DynamicResolution& controller, double fixedSeconds, double pixelSeconds, double limit) {
    for (double t = 0.0; t < limit;) {
        const float scale = controller.Scale();
        const double frame = fixedSeconds + pixelSeconds * scale * scale;
        t += frame;
        if (controller.Observe(static_cast<float>(frame)) && controller.LastChangeWasARise()) return t;
    }
    return -1.0;
}

static void testARiseHoldDoublesWithEachFailureAndIsCapped() {
    DynamicResolutionConfig config;
    config.enabled = true;
    config.startScale = 0.3f;
    config.relaxedRise = true;
    DynamicResolution controller(config);

    // A light scene: the picture climbs. Then a scene eight times heavier in pixels at once: the rise did not hold, and the
    // next one waits 60 s, then 120, 240, 480 and (the cap) 480 again, each measured from the heavy scene's end.
    CHECK_MSG(secondsUntilARise(controller, 0.0095, 0.020, 100.0) > 0.0, "the first rise");
    const double holds[] = {60.0, 120.0, 240.0, 480.0, 480.0};
    for (const double hold : holds) {
        driveFor(controller, 0.0095, 0.160, 6.0);
        const double wait = secondsUntilARise(controller, 0.0095, 0.020, 900.0);
        CHECK_MSG(wait >= hold - 10.0 && wait <= hold + 45.0, "the next rise came after " + std::to_string(wait) + " s, the hold was " + std::to_string(hold));
    }
}

static void testARiseThatHeldIsNotHeldAgainstTheNextFailureAndReconfigureForgets() {
    DynamicResolutionConfig config;
    config.enabled = true;
    config.startScale = 0.3f;
    config.relaxedRise = true;

    // After the trial (20 s without a shortfall) the rise is trusted: a heavy scene much later is an ordinary fall, with no hold.
    DynamicResolution trusted(config);
    driveFor(trusted, 0.0095, 0.020, 150.0);   // climbed and settled; the last rise is long past
    driveFor(trusted, 0.0095, 0.160, 6.0);
    const double quick = secondsUntilARise(trusted, 0.0095, 0.020, 300.0);
    CHECK_MSG(quick > 0.0 && quick < 40.0, "no hold after a trusted rise: " + std::to_string(quick));

    // A hold in force is forgotten by Reconfigure, as every other judgement is.
    DynamicResolution held(config);
    CHECK(secondsUntilARise(held, 0.0095, 0.020, 100.0) > 0.0);
    driveFor(held, 0.0095, 0.160, 6.0);   // the rise did not hold: 60 s
    held.Reconfigure(config);
    const double forgotten = secondsUntilARise(held, 0.0095, 0.020, 300.0);
    CHECK_MSG(forgotten > 0.0 && forgotten < 40.0, "Reconfigure forgot the hold: " + std::to_string(forgotten));
}

static void testTheRiseMarginSetsWhereTheWayUpOpens() {
    DynamicResolutionConfig config;
    config.enabled = true;
    config.startScale = 0.3f;
    config.relaxedRise = true;
    // 88 fps at 0.3 (9.5 ms + 20 ms x 0.09). The way up opens at 58 x 1.25 = 72.5 fps, so it climbs; with a margin of 1.8 it
    // opens at 104 fps and does not.
    DynamicResolution open(config);
    CHECK(secondsUntilARise(open, 0.0095, 0.020, 100.0) > 0.0);
    config.riseMargin = 1.8f;
    DynamicResolution shut(config);
    CHECK_MSG(secondsUntilARise(shut, 0.0095, 0.020, 200.0) < 0.0, "a margin of 1.8 asks for 104 fps");
}

static void testAFallIsMeasuredAtTheComfortableFloorFirst() {
    DynamicResolutionConfig config;
    config.enabled = true;
    config.minScale = 0.5f;
    config.emergencyScale = 0.3f;
    config.emergencyBelowFps = 30.0f;
    // 5 fps at full size: the first step down stops at the comfortable floor, however slow the frame was, and is judged there.
    DynamicResolution controller(config);
    for (int guard = 0; guard < 400 && !controller.Observe(0.2f); ++guard) {}
    CHECK_NEAR(controller.Scale(), 0.5f);
    CHECK_MSG(!controller.AtTheFloor(), "the comfortable floor is not the floor the picture cannot go below");
}

static void testTheEmergencyFloorIsReachedFromJustAboveTheFloor() {
    DynamicResolutionConfig config;
    config.enabled = true;
    config.startScale = 0.51f;           // one hundredth above the floor: a step to it is under the controller's 0.01 test
    config.minScale = 0.5f;
    config.emergencyScale = 0.3f;
    config.emergencyBelowFps = 30.0f;
    DynamicResolution controller(config);
    driveAStandInGpu(controller, 0.2, 4000);   // 52 ms at 0.51: 19 fps
    CHECK_NEAR(controller.Scale(), 0.3f);

    // And the same start on a playable GPU stays where it is, a hundredth over the floor.
    DynamicResolution playable(config);
    driveAStandInGpu(playable, 0.09, 4000);    // 23.4 ms at 0.51: 43 fps
    CHECK_MSG(playable.Scale() >= 0.5f && playable.Scale() <= 0.51f, "a shortfall above 30 fps does not give up the picture");
}

static void testAFloorThatRoseLiftsAPictureThatHadFallenBelowIt() {
    DynamicResolutionConfig config;
    config.enabled = true;
    config.minScale = 0.3f;
    config.relaxedRise = true;
    DynamicResolution controller(config);
    driveAStandInGpu(controller, 0.117, 2000);   // a slow GPU: the picture settled low
    CHECK(controller.Scale() < 0.5f);

    // The window got shorter, so the floor is now 0.5 with the old floor kept for an emergency: the picture is lifted into the
    // comfortable range and judged there, instead of being left under it.
    DynamicResolutionConfig raised = DynamicResolution::ForWindow(
        [&] { DynamicResolutionConfig declared = config; declared.minTargetHeight = 360; declared.emergencyBelowFps = 30.0f; return declared; }(), 720);
    CHECK_NEAR(raised.minScale, 0.5f);
    CHECK_NEAR(raised.emergencyScale, 0.3f);
    controller.Reconfigure(raised);
    CHECK_NEAR(controller.Scale(), 0.5f);
}

static void testAPinnedSizeHoldsWhateverTheGpuDoes() {
    DynamicResolutionConfig declared;
    declared.enabled = true;
    declared.relaxedRise = true;
    declared.minTargetHeight = 360;
    declared.emergencyBelowFps = 30.0f;
    const DynamicResolutionConfig forPhone = DynamicResolution::ForWindow(declared, 720);   // floor 0.5, emergency 0.3

    // The controller has fallen to the emergency floor on a slow GPU...
    DynamicResolution controller(forPhone);
    driveAStandInGpu(controller, 0.4, 4000);
    CHECK_NEAR(controller.Scale(), 0.3f);

    // ...and the player pins the picture at 0.74: it is that at once, and stays that however slow the frames are (no emergency
    // floor to fall to, no rise, no pixel floor).
    const DynamicResolutionConfig pinned = DynamicResolution::Pinned(forPhone, 0.74f);
    CHECK(!pinned.relaxedRise && pinned.emergencyBelowFps == 0.0f && pinned.emergencyScale == 0.0f && pinned.minTargetHeight == 0);
    controller.Reconfigure(pinned);
    CHECK_NEAR(controller.Scale(), 0.74f);
    CHECK_EQ(driveAStandInGpu(controller, 0.4, 3000), 0);
    CHECK_NEAR(controller.Scale(), 0.74f);
    // And a fast GPU does not raise it.
    CHECK_EQ(driveAStandInGpu(controller, 0.003, 6000), 0);
    CHECK_NEAR(controller.Scale(), 0.74f);

    // Back to automatic: the controller decides again from where it is.
    controller.Reconfigure(forPhone);
    CHECK(controller.Scale() >= 0.5f);
}

static void testTheDeclaredConfigIsWorkedOutForEachWindowHeight() {
    DynamicResolutionConfig declared;
    declared.minScale = 0.3f;
    declared.minTargetHeight = 360;
    declared.emergencyBelowFps = 30.0f;

    // A phone's 720 lines: 0.5, the old floor kept for an emergency. A tablet's 1600: 0.3 is already more than 360 lines, so the
    // pixel floor changes nothing and there is no emergency floor under it.
    const DynamicResolutionConfig phone = DynamicResolution::ForWindow(declared, 720);
    CHECK_NEAR(phone.minScale, 0.5f);
    CHECK_NEAR(phone.emergencyScale, 0.3f);
    const DynamicResolutionConfig tablet = DynamicResolution::ForWindow(declared, 1600);
    CHECK_NEAR(tablet.minScale, 0.3f);
    CHECK_NEAR(tablet.emergencyScale, 0.0f);
    CHECK_NEAR(DynamicResolution::ForWindow(declared, 0).minScale, 0.3f);

    // No emergency asked for: the raised floor is a hard one.
    declared.emergencyBelowFps = 0.0f;
    const DynamicResolutionConfig hard = DynamicResolution::ForWindow(declared, 720);
    CHECK_NEAR(hard.minScale, 0.5f);
    CHECK_NEAR(hard.emergencyScale, 0.0f);

    // No pixel floor asked for: the declaration as it was, whatever the window.
    declared.minTargetHeight = 0;
    declared.emergencyBelowFps = 30.0f;
    for (const std::uint32_t height : {0u, 240u, 720u, 1600u}) {
        const DynamicResolutionConfig same = DynamicResolution::ForWindow(declared, height);
        CHECK_NEAR(same.minScale, 0.3f);
        CHECK_NEAR(same.emergencyScale, 0.0f);
    }
}

static void testTheRenderScaleControlLatchesTheLastRequestAndDropsOneWithNothingToAsk() {
    RenderScaleControl control;
    RenderScaleRequest request;
    CHECK_MSG(!control.Available() && control.Mode() == RenderScaleMode::Automatic, "nothing to ask before the engine says so");

    // A request before there is a controller is dropped, not kept for later.
    control.RequestFixed(0.5f);
    control.Publish(false, 1.0f);
    CHECK(!control.TakeRequest(&request));

    control.Publish(true, 0.8f);
    CHECK(control.Available());
    CHECK_NEAR(control.CurrentScale(), 0.8f);
    CHECK_MSG(!control.TakeRequest(&request), "nothing asked, nothing taken");

    // The last request before the frame wins; taking it clears it; the mode reads back what was asked.
    control.RequestFixed(0.5f);
    control.RequestFixed(2.0f);          // above the window: held at the window's size
    CHECK(control.Mode() == RenderScaleMode::Fixed);
    CHECK(control.TakeRequest(&request));
    CHECK(request.mode == RenderScaleMode::Fixed);
    CHECK_NEAR(request.fraction, 1.0f);
    CHECK(!control.TakeRequest(&request));
    control.RequestFixed(-3.0f);         // nonsense: the smallest picture the controller allows, never zero
    CHECK(control.TakeRequest(&request));
    CHECK_MSG(request.fraction > 0.0f && request.fraction <= 0.11f, "a size that is not a size is the smallest, not zero");
    control.RequestAutomatic();
    CHECK(control.TakeRequest(&request));
    CHECK(request.mode == RenderScaleMode::Automatic);
    CHECK(control.Mode() == RenderScaleMode::Automatic);
}

// ---- E50: a lower tier under a quality floor, and a memory per scene (opt-in) ----------------------------------------------
//
// The stand-in devices below are hand estimates of real ones (no tablet was measured at these costs). Every bound that is an
// estimate is a named constant beside its test, and each such test prints one "E50 rest:" line (the case, its tier, the
// scale, the frame rate and the resizes it came to rest at), so that the bounds can be set from a run with a margin of at
// least 0.03. A tier assertion is never loosened.

constexpr float kE50SteadyFps = 28.2f;   // "a steady 30": a window median at 94% of it

// A sequence that is the same on every compiler (std::uniform_real_distribution is not): uniform in [-1, 1].
struct E50Lcg {
    std::uint32_t state;
    double Next() {
        state = state * 1664525u + 1013904223u;
        return static_cast<double>(state >> 8) / 8388607.5 - 1.0;
    }
};

// A GPU and a CPU: the frame is the longer of the CPU's work and the GPU's (a fixed part plus a part that follows the pixel
// count), the CPU waits for the rest, both with +-5% jitter; a display-paced loop (FIFO) rounds the frame up to whole
// sixtieths. Milliseconds. `thermal` swings the GPU's cost by that share over `thermalPeriodSeconds`.
struct E50Device {
    double megapixels{1.0};
    double gpuFixedMs{2.0};
    double msPerMegapixel{100.0};
    double cpuMs{10.0};
    bool fifo{false};
    double thermal{0.0};
    double thermalPeriodSeconds{60.0};
    double capFps{0.0};               // a frame-rate limit: its sleep fills the frame out, and the CPU does not wait for the GPU in it
};

struct E50Frame {
    float frameSeconds;
    float waitSeconds;
};

static E50Frame e50Frame(const E50Device& device, float scale, double t, E50Lcg& rng) {
    const double heat = 1.0 + device.thermal * std::sin(6.283185307179586 * t / device.thermalPeriodSeconds);
    const double pixels = static_cast<double>(scale) * static_cast<double>(scale);
    const double gpu = (device.gpuFixedMs + device.msPerMegapixel * device.megapixels * pixels) * heat * (1.0 + 0.05 * rng.Next());
    const double cpu = device.cpuMs * (1.0 + 0.05 * rng.Next());
    double frame = std::max(cpu, gpu);
    if (device.fifo) frame = std::ceil(frame * 0.06 - 1e-9) / 0.06;
    double wait = std::max(0.0, frame - cpu);
    if (device.capFps > 0.0 && frame < 1000.0 / device.capFps) {
        frame = 1000.0 / device.capFps;
        wait = 0.0;
    }
    return {static_cast<float>(frame / 1000.0), static_cast<float>(wait / 1000.0)};
}

// One stretch of a scene: 5 simulated minutes by default, the last 4 of them the rest.
struct E50Drive {
    double seconds{300.0};
    double restFrom{60.0};
    double slowSeconds{0.0};          // first, frames at 8-15 fps whatever the size (a launch's compiles, a load's first draws)
    float loadFrameSeconds{0.0f};     // first of all, one frame this long
    double hitchEverySeconds{0.0};    // a 150 ms frame this often (it takes no draw from the sequence)
    int hitchFrames{1};               // ... or a burst of this many in a row
    float hitchWaitSeconds{0.0f};     // each with this wait for the GPU
};

// (Built field by field: a brace list that names only some fields is a warning on some compilers.)
static E50Device e50Device(double megapixels, double gpuFixedMs, double msPerMegapixel, double cpuMs) {
    E50Device device;
    device.megapixels = megapixels;
    device.gpuFixedMs = gpuFixedMs;
    device.msPerMegapixel = msPerMegapixel;
    device.cpuMs = cpuMs;
    return device;
}

static E50Drive e50Stretch(double seconds, double restFrom) {
    E50Drive drive;
    drive.seconds = seconds;
    drive.restFrom = restFrom;
    return drive;
}

struct E50Run {
    double seconds{0.0};
    int resizes{0};
    int restResizes{0};
    int tierChanges{0};
    int downs{0};
    int probes{0};
    int probeFailures{0};
    double firstSteadyWindowSeconds{-1.0};
    double secondsBelowStart{0.0};    // below 0.99 of the scale the stretch started at
    float maxScale{0.0f};             // the largest scale the controller held at any frame, the start included
    std::vector<double> resizeTimes;
    std::vector<double> probeTimes;
    std::vector<double> failTimes;
    std::vector<double> holdsAtFailure;
    std::vector<float> restFrames;

    float RestFps() const {
        if (restFrames.empty()) return 0.0f;
        std::vector<float> sorted = restFrames;
        std::sort(sorted.begin(), sorted.end());
        return 1.0f / sorted[sorted.size() / 2];
    }
    int ResizesWithin(double limit) const {
        return static_cast<int>(std::count_if(resizeTimes.begin(), resizeTimes.end(), [limit](double t) { return t <= limit; }));
    }
};

static E50Run e50Drive(DynamicResolution& controller, const E50Device& device, const E50Drive& drive, E50Lcg& rng) {
    E50Run run;
    const float start = controller.Scale();
    run.maxScale = start;
    std::uint64_t windows = controller.WindowsEnded();
    double nextHitch = drive.hitchEverySeconds > 0.0 ? drive.hitchEverySeconds : 1e300;
    int hitchesLeft = 0;
    bool first = true;
    double t = 0.0;
    while (t < drive.seconds) {
        E50Frame frame{};
        if (t >= nextHitch) {
            hitchesLeft = drive.hitchFrames;
            nextHitch += drive.hitchEverySeconds;
        }
        if (first && drive.loadFrameSeconds > 0.0f) {
            frame = {drive.loadFrameSeconds, -1.0f};
        } else if (hitchesLeft > 0) {
            frame = {0.150f, drive.hitchWaitSeconds};
            --hitchesLeft;
        } else if (t < drive.slowSeconds) {
            frame = {static_cast<float>(1.0 / (11.5 + 3.5 * rng.Next())), 0.0f};
        } else {
            frame = e50Frame(device, controller.Scale(), t, rng);
        }
        first = false;
        if (controller.Scale() < 0.99f * start) run.secondsBelowStart += frame.frameSeconds;
        t += frame.frameSeconds;
        const bool resting = t >= drive.restFrom;
        if (resting) run.restFrames.push_back(frame.frameSeconds);
        if (controller.ObserveFrame(frame.frameSeconds, frame.waitSeconds)) {
            ++run.resizes;
            run.resizeTimes.push_back(t);
            if (resting) ++run.restResizes;
        }
        run.maxScale = std::max(run.maxScale, controller.Scale());
        switch (controller.TakeTierChange()) {
        case DynamicResolution::TierChange::Down:
            ++run.tierChanges;
            ++run.downs;
            break;
        case DynamicResolution::TierChange::Probe:
            ++run.tierChanges;
            ++run.probes;
            run.probeTimes.push_back(t);
            break;
        case DynamicResolution::TierChange::ProbeFailed:
            ++run.tierChanges;
            ++run.probeFailures;
            run.failTimes.push_back(t);
            run.holdsAtFailure.push_back(controller.TierHoldSeconds());
            break;
        case DynamicResolution::TierChange::None:
            break;
        }
        if (controller.WindowsEnded() != windows) {
            windows = controller.WindowsEnded();
            if (run.firstSteadyWindowSeconds < 0.0 && controller.WindowMedianMilliseconds() > 0.0f &&
                1000.0f / controller.WindowMedianMilliseconds() >= kE50SteadyFps) {
                run.firstSteadyWindowSeconds = t;
            }
        }
    }
    run.seconds = t;
    return run;
}

static void e50PrintRest(const std::string& name, const DynamicResolution& controller, const E50Run& run) {
    std::printf("E50 rest: %s: tier %.0f, scale %.2f, %.1f fps, %d resizes (%d at rest), %d tier changes (%d probes), "
                "first window at %.1f fps or more after %.1f s\n",
                name.c_str(), static_cast<double>(controller.TierFps()), static_cast<double>(controller.Scale()),
                static_cast<double>(run.RestFps()), run.resizes, run.restResizes, run.tierChanges, run.probes,
                static_cast<double>(kE50SteadyFps), run.firstSteadyWindowSeconds);
}

// The configuration a phone game declares (E47's refinements, as Penumbra sets them), with the tiers (30 fps below 540 lines)
// or without; and the same worked out for a window `windowHeight` lines high.
static DynamicResolutionConfig e50Declared(float startScale, bool tiers = true) {
    DynamicResolutionConfig declared;
    declared.enabled = true;
    declared.startScale = startScale;
    declared.relaxedRise = true;
    declared.minTargetHeight = 360;
    declared.emergencyBelowFps = 30.0f;
    if (tiers) {
        declared.lowTierFps = 30.0f;
        declared.qualityTargetHeight = 540;
    }
    return declared;
}

static DynamicResolutionConfig e50Config(float startScale, std::uint32_t windowHeight, bool tiers = true) {
    return DynamicResolution::ForWindow(e50Declared(startScale, tiers), windowHeight);
}

static bool e50InTier(const DynamicResolution& controller, float fps) {
    return std::fabs(controller.TierFps() - fps) < 0.5f;
}

static bool e50SameBits(float a, float b) {
    return std::memcmp(&a, &b, sizeof(float)) == 0;
}

static bool e50SameState(const DynamicResolution& a, const DynamicResolution& b) {
    return e50SameBits(a.Scale(), b.Scale()) && e50SameBits(a.LastMedianMilliseconds(), b.LastMedianMilliseconds()) &&
           e50SameBits(a.WindowMedianMilliseconds(), b.WindowMedianMilliseconds()) &&
           a.LastChangeWasARise() == b.LastChangeWasARise() && a.WindowMissedTheTarget() == b.WindowMissedTheTarget() &&
           a.AtTheFloor() == b.AtTheFloor() && a.LastChangeWasARevert() == b.LastChangeWasARevert() &&
           a.LoopPaced() == b.LoopPaced();
}

// 1. Off is E47: with no tiers in force (none asked, or one Mended drops) and no scene noted, ObserveFrame is Observe, return
// for return and getter for getter, through pauses, nonsense frames, unknown waits, paced loops, the emergency floor, a live
// Reconfigure and a pin. And none of E50's fields is ever in the manifest's text.
static void testE50WithNoTiersAndNoSceneIsE47FrameForFrame() {
    E50Lcg rng{20501u};
    int tracesThatDiffered = 0;
    int tierSignals = 0;
    for (int trace = 0; trace < 1000; ++trace) {
        DynamicResolutionConfig declared;
        declared.enabled = rng.Next() > -0.9;
        declared.startScale = static_cast<float>(0.65 + 0.35 * rng.Next());
        declared.relaxedRise = rng.Next() > 0.0;
        declared.minTargetHeight = rng.Next() > 0.0 ? 360u : 0u;
        declared.emergencyBelowFps = rng.Next() > 0.0 ? 30.0f : 0.0f;
        declared.lowTierFps = rng.Next() > 0.0 ? 50.0f : 0.0f;   // over 58 / 1.5: mended to no tiers
        declared.qualityTargetHeight = rng.Next() > 0.0 ? 540u : 0u;
        declared.qualityMaxShare = static_cast<float>(0.5 + 0.5 * rng.Next());
        const DynamicResolutionConfig config = DynamicResolution::ForWindow(declared, rng.Next() > 0.0 ? 720u : 1600u);
        DynamicResolution e47(config);
        DynamicResolution e50(config);
        const bool paced = rng.Next() > 0.6;
        e47.SetLoopPaced(paced);
        e50.SetLoopPaced(paced);
        const double pixelSeconds = 0.002 + 0.1 * (rng.Next() + 1.0);
        const double fixedSeconds = 0.01 * (rng.Next() + 1.0);
        bool same = e50SameState(e47, e50);
        for (int i = 0; i < 400 && same; ++i) {
            if (i == 200 && trace % 5 == 0) {
                const DynamicResolutionConfig again = trace % 10 == 0 ? DynamicResolution::Pinned(config, 0.6f) : config;
                e47.Reconfigure(again);
                e50.Reconfigure(again);
            }
            const double kind = rng.Next();
            float frame = 0.0f;
            if (kind > 0.97) {
                frame = 2.0f;
            } else if (kind > 0.95) {
                frame = 0.0f;
            } else if (kind > 0.93) {
                frame = -0.01f;
            } else if (kind > 0.90) {
                frame = 0.3f;
            } else {
                const double scale = static_cast<double>(e47.Scale());
                frame = static_cast<float>((fixedSeconds + pixelSeconds * scale * scale) * (1.0 + 0.05 * rng.Next()));
            }
            const float wait = rng.Next() > 0.0 ? -1.0f : 0.5f * frame;
            const bool a = e47.Observe(frame);
            const bool b = e50.ObserveFrame(frame, wait);
            same = a == b && e50SameState(e47, e50);
            if (e50.TakeTierChange() != DynamicResolution::TierChange::None || e50.Tiered() || e50.TierFps() > 0.0f) ++tierSignals;
        }
        if (!same) ++tracesThatDiffered;
    }
    CHECK_EQ(tracesThatDiffered, 0);
    CHECK_EQ(tierSignals, 0);

    const DynamicResolutionConfig defaults;
    CHECK_MSG(defaults.lowTierFps <= 0.0f && defaults.qualityTargetHeight == 0u && defaults.windowHeight == 0u,
              "no tiers unless a game asks");
    CHECK(!DynamicResolution(defaults).Tiered());
    GameManifest asking;
    asking.isGame = true;
    asking.dynamicResolution.enabled = true;
    asking.dynamicResolution.lowTierFps = 30.0f;
    asking.dynamicResolution.qualityTargetHeight = 540;
    asking.dynamicResolution.qualityMaxShare = 0.6f;
    asking.dynamicResolution.windowHeight = 800;
    GameManifest quiet;
    quiet.isGame = true;
    CHECK_MSG(GameRuntime::Serialize(asking) == GameRuntime::Serialize(quiet), "the manifest's text carries none of E50's fields");
}

// 10. The quality floor for each window and scene (lines of art 0 = unknown, 439 a phone level at 175%, 614 a tablet level at
// 125%, 768 a menu), from the formula: 540 lines or the scene's own if fewer, at most 75% of the window, never under the
// 360-line floor. And the mending of the new fields.
static void testE50TheQualityFloorForEachWindowAndScene() {
    DynamicResolutionConfig declared;
    declared.enabled = true;
    declared.minTargetHeight = 360;
    declared.emergencyBelowFps = 30.0f;
    declared.lowTierFps = 30.0f;
    declared.qualityTargetHeight = 540;
    struct Row {
        std::uint32_t height;
        float q[4];
    };
    const std::uint32_t lines[4] = {0u, 439u, 614u, 768u};
    const Row rows[] = {
        {720u, {0.75f, 0.62f, 0.75f, 0.75f}},    // 1600x720: 540 lines is exactly 75%; 446 lines for 439
        {800u, {0.68f, 0.55f, 0.68f, 0.68f}},    // 1340x800 (the tablet): 544 lines
        {1080u, {0.50f, 0.41f, 0.50f, 0.50f}},
        {1344u, {0.41f, 0.33f, 0.41f, 0.41f}},   // 2992x1344
        {1600u, {0.34f, 0.30f, 0.34f, 0.34f}},   // 2560x1600 (the Pad 5): 439 lines is under the 0.30 floor
    };
    for (const Row& row : rows) {
        const DynamicResolutionConfig forWindow = DynamicResolution::ForWindow(declared, row.height);
        CHECK_EQ(forWindow.windowHeight, row.height);
        for (int i = 0; i < 4; ++i) {
            CHECK_MSG(std::fabs(DynamicResolution::QualityScaleFor(forWindow, lines[i]) - row.q[i]) < 1e-4f,
                      "Q for " + std::to_string(row.height) + " lines and a scene of " + std::to_string(lines[i]) + " was " +
                          std::to_string(DynamicResolution::QualityScaleFor(forWindow, lines[i])));
        }
    }
    // No tiers, or no height: the floor as it is.
    DynamicResolutionConfig untiered = declared;
    untiered.lowTierFps = 0.0f;
    CHECK_NEAR(DynamicResolution::QualityScaleFor(DynamicResolution::ForWindow(untiered, 800), 768), 0.45f);
    CHECK_NEAR(DynamicResolution::QualityScaleFor(declared, 768), declared.minScale);
    // A share under the lines' own asks for less.
    DynamicResolutionConfig shared = declared;
    shared.qualityMaxShare = 0.6f;
    CHECK_NEAR(DynamicResolution::QualityScaleFor(DynamicResolution::ForWindow(shared, 720), 768), 0.6f);

    // Mended: a lower tier in [10, target / 1.5], a share in [0.05, 1].
    const auto lowTier = [&](float target, float low) {
        DynamicResolutionConfig config = declared;
        config.targetFps = target;
        config.lowTierFps = low;
        return DynamicResolution::Mended(config).lowTierFps;
    };
    CHECK_NEAR(lowTier(58.0f, 30.0f), 30.0f);
    CHECK_NEAR(lowTier(58.0f, 10.0f), 10.0f);
    CHECK_NEAR(lowTier(58.0f, 38.6f), 38.6f);
    CHECK_NEAR(lowTier(58.0f, 39.0f), 0.0f);
    CHECK_NEAR(lowTier(58.0f, 9.9f), 0.0f);
    CHECK_NEAR(lowTier(30.0f, 30.0f), 0.0f);
    CHECK_NEAR(lowTier(58.0f, -5.0f), 0.0f);
    DynamicResolutionConfig share = declared;
    share.qualityMaxShare = 2.0f;
    CHECK_NEAR(DynamicResolution::Mended(share).qualityMaxShare, 1.0f);
    share.qualityMaxShare = 0.0f;
    CHECK_NEAR(DynamicResolution::Mended(share).qualityMaxShare, 0.05f);
}

// 11. The scene note is latched as a request is: the last before the frame wins, taking it clears it, and with no controller
// to take it it is dropped.
static void testE50TheSceneNoteIsLatchedLikeARequest() {
    RenderScaleControl control;
    std::string key;
    std::uint32_t lines = 7;
    CHECK(!control.TakeScene(&key, &lines));
    control.Publish(true, 1.0f);
    control.NoteScene("menu", 768);
    control.NoteScene("level1", 439);
    CHECK(control.TakeScene(&key, &lines));
    CHECK(key == "level1");
    CHECK_EQ(lines, 439u);
    CHECK_MSG(!control.TakeScene(&key, &lines), "taking it cleared it");
    control.NoteScene("level2", 0);
    control.Publish(false, 1.0f);
    CHECK_MSG(!control.TakeScene(&key, &lines), "no controller: the note is dropped, not kept for later");
    control.Publish(true, 1.0f);
    control.NoteScene("level3", 614);
    RenderScaleRequest request;
    CHECK_MSG(!control.TakeRequest(&request), "a note is not a request");
    CHECK(control.TakeScene(nullptr, nullptr));
}

// 11, the ceiling. RequestCapped is latched as RequestFixed is: the last request before the frame wins (a ceiling over a
// pin, and a pin over a ceiling), the share is clamped the same way, and with no controller to take it it is dropped.
static void testE50ARequestForACeilingIsLatchedAndClampedAsAFixedOneIs() {
    RenderScaleControl control;
    RenderScaleRequest request;
    control.RequestCapped(0.5f);
    control.Publish(false, 1.0f);
    CHECK_MSG(!control.TakeRequest(&request), "no controller: the ceiling is dropped, not kept for later");

    control.Publish(true, 1.0f);
    control.RequestFixed(1.0f);
    control.RequestCapped(0.7f);
    CHECK_MSG(control.Mode() == RenderScaleMode::Capped, "the last request wins, and reads back as asked");
    CHECK_NEAR(control.FixedFraction(), 0.7f);
    CHECK(control.TakeRequest(&request));
    CHECK(request.mode == RenderScaleMode::Capped);
    CHECK_NEAR(request.fraction, 0.7f);
    CHECK_MSG(!control.TakeRequest(&request), "taking it cleared it");

    control.RequestCapped(0.5f);
    control.RequestFixed(0.5f);
    CHECK(control.TakeRequest(&request));
    CHECK_MSG(request.mode == RenderScaleMode::Fixed, "a pin after a ceiling wins the same way");

    control.RequestCapped(2.0f);   // above the start size: the start size
    CHECK(control.TakeRequest(&request));
    CHECK(request.mode == RenderScaleMode::Capped);
    CHECK_NEAR(request.fraction, 1.0f);
    control.RequestCapped(-3.0f);  // nonsense: the smallest picture the controller allows, never zero
    CHECK(control.TakeRequest(&request));
    CHECK_NEAR(request.fraction, 0.1f);
    control.RequestCapped(std::nanf(""));
    CHECK(control.TakeRequest(&request));
    CHECK_NEAR(request.fraction, 0.1f);

    // Asked, then the controller went away before the frame took it: dropped as well. And a ceiling is no scene note.
    control.RequestCapped(0.5f);
    control.Publish(false, 1.0f);
    CHECK(!control.TakeRequest(&request));
    control.Publish(true, 1.0f);
    control.RequestCapped(0.5f);
    CHECK(!control.TakeScene(nullptr, nullptr));
}

// ---- 12. Balanced and Fast as ceilings (RenderScaleMode::Capped) ----

// The windows of the quality floor's table, each started at the scale the game's 2.2 MP budget allows (SupersonicApp's
// arithmetic): 1.0, 1.0, 0.92 and 0.73.
struct E50Window {
    const char* name;
    std::uint32_t width;
    std::uint32_t height;
};
constexpr E50Window kE50Windows[] = {
    {"1600x720", 1600u, 720u},
    {"1340x800", 1340u, 800u},
    {"2400x1080", 2400u, 1080u},
    {"2560x1600", 2560u, 1600u},
};

// A controller's scales are two decimals, so one under a ceiling that is not (0.73 x 0.5 = 0.365) starts at the ceiling
// rounded (0.37), as a pin of that size is held at it: half a hundredth, and a hair for float (0.365 + 0.005 is 0.37 only
// to the last bit).
constexpr float kE50CeilingSlack = 0.0051f;

// The game's declaration for a window, with the start its pixel budget allows.
static DynamicResolutionConfig e50DeclaredFor(const E50Window& window) {
    constexpr std::uint32_t kStartMaxPixels = 2200000;
    DynamicResolutionConfig declared = e50Declared(1.0f);
    const double windowPixels = static_cast<double>(window.width) * static_cast<double>(window.height);
    if (windowPixels > kStartMaxPixels) {
        declared.startScale = std::min(declared.startScale, static_cast<float>(std::sqrt(kStartMaxPixels / windowPixels)));
    }
    return declared;
}

// A ceiling as the tests expect it: what was asked, no higher than the window's quality floor `q` where the switch
// DynamicResolution::kCeilingAtMostTheQualityFloor is on (`underQ`), inside [the window's floor, 1].
static float e50Ceiling(float asked, float windowFloor, float q, bool underQ) {
    const float ceiling = underQ ? std::min(asked, q) : asked;
    return std::min(std::max(ceiling, windowFloor), 1.0f);
}

// Every field of a configuration, the floats bit for bit (a field added to DynamicResolutionConfig belongs here too).
static bool e50SameConfig(const DynamicResolutionConfig& a, const DynamicResolutionConfig& b) {
    return a.enabled == b.enabled && e50SameBits(a.startScale, b.startScale) && a.startMaxPixels == b.startMaxPixels &&
           e50SameBits(a.minScale, b.minScale) && e50SameBits(a.maxScale, b.maxScale) &&
           e50SameBits(a.targetFps, b.targetFps) && e50SameBits(a.headroomFps, b.headroomFps) &&
           e50SameBits(a.windowSeconds, b.windowSeconds) && e50SameBits(a.upAfterSeconds, b.upAfterSeconds) &&
           a.relaxedRise == b.relaxedRise && e50SameBits(a.riseMargin, b.riseMargin) &&
           a.minTargetHeight == b.minTargetHeight && e50SameBits(a.emergencyBelowFps, b.emergencyBelowFps) &&
           e50SameBits(a.emergencyScale, b.emergencyScale) && e50SameBits(a.lowTierFps, b.lowTierFps) &&
           a.qualityTargetHeight == b.qualityTargetHeight && e50SameBits(a.qualityMaxShare, b.qualityMaxShare) &&
           a.windowHeight == b.windowHeight;
}

// Whether a pick asks for what the controller already is (DynamicResolution::RequestIsApplied, asked before anything is
// changed: a new configuration forgets what the controller learned). Every request a picture row makes against every state
// the engine can be in, and one it is never left in. The rules for a game that never asks for a ceiling are E47's: a pin is
// applied when held at its share, Automatic whenever nothing is held (an overlay's measurement size included: Automatic then
// acts).
static void testE50WhetherAPickIsAlreadyAppliedInEveryState() {
    struct Request {
        const char* name;
        RenderScaleMode mode;
        float fraction;
    };
    const Request requests[] = {
        {"Automatic", RenderScaleMode::Automatic, 1.0f},   // RequestAutomatic's fraction
        {"Sharp (held at 1)", RenderScaleMode::Fixed, 1.0f},
        {"held at 0.5", RenderScaleMode::Fixed, 0.5f},
        {"Balanced (capped at 0.7)", RenderScaleMode::Capped, 0.7f},
        {"Fast (capped at 0.5)", RenderScaleMode::Capped, 0.5f},
    };
    struct State {
        const char* name;
        bool pinned;
        float pinnedFraction;
        float cappedFraction;
        bool applied[5];   // for each of `requests`, in order
    };
    const State states[] = {
        {"the game's own controller (or the overlay's Auto)", false, 0.0f, 0.0f, {true, false, false, false, false}},
        {"held at an overlay's measurement size", true, 0.0f, 0.0f, {false, false, false, false, false}},
        {"held at Sharp", true, 1.0f, 0.0f, {false, true, false, false, false}},
        {"held at 0.5", true, 0.5f, 0.0f, {false, false, true, false, false}},
        {"capped at Balanced", false, 0.0f, 0.7f, {false, false, false, true, false}},
        {"capped at Fast", false, 0.0f, 0.5f, {false, false, false, false, true}},
        {"capped at the whole start size (no lower tier: not Automatic)", false, 0.0f, 1.0f, {false, false, false, false, false}},
        {"held at Sharp with a ceiling left over (never so)", true, 1.0f, 0.5f, {false, true, false, false, false}},
    };
    for (const State& state : states) {
        for (std::size_t i = 0; i < std::size(requests); ++i) {
            const bool applied = DynamicResolution::RequestIsApplied(requests[i].mode, requests[i].fraction, state.pinned,
                                                                     state.pinnedFraction, state.cappedFraction);
            CHECK_MSG(applied == state.applied[i], std::string(requests[i].name) + " asked when " + state.name + ": " +
                                                       (applied ? "applied" : "not applied"));
        }
    }
}

// The configuration each pick gives the controller, for the four windows: Automatic is the window's own, field for field;
// Fixed is the pin E47 made inline, bit for bit; Capped is the window's own with its start and its ceiling at max(floor,
// start x f), every floor, the emergency floor, the relaxed rise and the target kept, and no lower tier. A ceiling under the
// floor is the floor, and still falls to the emergency floor where the frames ask; so is one under 1.25 x the floor where
// there is an emergency floor (DynamicResolution::kCeilingNearTheFloor), and only there.
static void testE50EachPickIsAConfigurationForItsWindow() {
    struct Expected {
        float start;
        float floor;
        float q;
        float balanced;
        float fast;
        float fastFloor;   // the floor Fast's configuration runs on, on a loop the display paces (unpaced: the window's)
    };
    const Expected expected[] = {
        {1.0f, 0.5f, 0.75f, 0.7f, 0.5f, 0.5f},          // 1600x720: Fast's ceiling is the 360-line floor itself
        {1.0f, 0.45f, 0.68f, 0.7f, 0.5f, 0.5f},         // 1340x800: Balanced's above Q; Fast's under 0.5625, the floor
        {0.92f, 0.34f, 0.5f, 0.644f, 0.46f, 0.34f},     // 2400x1080: Balanced's above Q; Fast's over 0.425
        {0.73f, 0.3f, 0.34f, 0.511f, 0.365f, 0.3f},     // 2560x1600: both above Q; no emergency floor, so Fast's floor stays
    };
    const bool underQ = DynamicResolution::kCeilingAtMostTheQualityFloor;
    for (std::size_t w = 0; w < std::size(kE50Windows); ++w) {
        const E50Window& window = kE50Windows[w];
        const Expected& want = expected[w];
        const std::string name = window.name;
        const DynamicResolutionConfig declared = e50DeclaredFor(window);
        const DynamicResolutionConfig forWindow = DynamicResolution::ForWindow(declared, window.height);
        const float start = DynamicResolution(forWindow).Scale();
        CHECK_MSG(std::fabs(start - want.start) < 1e-4f, name + ": started at " + std::to_string(start));
        CHECK_MSG(std::fabs(forWindow.minScale - want.floor) < 1e-4f, name + ": floor " + std::to_string(forWindow.minScale));

        CHECK_MSG(e50SameConfig(DynamicResolution::ForRequest(declared, window.height, start, RenderScaleMode::Automatic, 1.0f),
                                forWindow),
                  name + ": Automatic is the window's own configuration");
        for (const float fraction : {1.0f, 0.7f, 0.5f, 0.1f}) {
            // SupersonicApp's pin before ForRequest, operand for operand (its m_resolutionConfig is ForWindow's).
            const DynamicResolutionConfig e47 =
                DynamicResolution::Pinned(forWindow, std::min(1.0f, std::max(forWindow.minScale, start * fraction)));
            CHECK_MSG(e50SameConfig(DynamicResolution::ForRequest(declared, window.height, start, RenderScaleMode::Fixed, fraction),
                                    e47),
                      name + ": Fixed " + std::to_string(fraction) + " is E47's pin, bit for bit");
        }
        const float asked[] = {want.balanced, want.fast, 0.0f};   // 0: a tenth of the start, under every floor
        const float floors[] = {want.floor, want.fastFloor, want.floor};
        const float fractions[] = {0.7f, 0.5f, 0.1f};
        for (std::size_t i = 0; i < std::size(fractions); ++i) {
            const DynamicResolutionConfig capped =
                DynamicResolution::ForRequest(declared, window.height, start, RenderScaleMode::Capped, fractions[i], true);
            const float ceiling = e50Ceiling(asked[i], want.floor, want.q, underQ);
            const std::string what = name + ": capped at " + std::to_string(fractions[i]);
            CHECK_MSG(std::fabs(capped.maxScale - ceiling) < 1e-4f && std::fabs(capped.startScale - ceiling) < 1e-4f,
                      what + " has its ceiling at " + std::to_string(capped.maxScale) + ", expected " + std::to_string(ceiling));
            DynamicResolutionConfig kept = forWindow;
            kept.startScale = kept.maxScale = capped.maxScale;
            if (std::fabs(floors[i] - forWindow.minScale) > 1e-4f) kept.minScale = capped.maxScale;   // the ceiling is the floor
            kept.lowTierFps = 0.0f;
            CHECK_MSG(e50SameConfig(capped, kept) && std::fabs(capped.minScale - floors[i]) < 1e-4f,
                      what + ": floor " + std::to_string(capped.minScale) + "; everything else is the window's own, but the lower tier");
            const DynamicResolution controller(capped);
            CHECK_MSG(!controller.Tiered() && controller.Scale() <= ceiling + kE50CeilingSlack,
                      what + ": no tiers, and it starts at the ceiling (" + std::to_string(controller.Scale()) + ")");
        }
    }

    // Capped itself: a ceiling above the window is the window; one under the floor is the floor, and the emergency floor is
    // still under it: a slow GPU takes the picture there, where a pin of the same size would hold it.
    const DynamicResolutionConfig forPhone = DynamicResolution::ForWindow(e50Declared(1.0f), 720);   // floor 0.5, emergency 0.3
    CHECK_NEAR(DynamicResolution::Capped(forPhone, 2.0f).maxScale, 1.0f);
    const DynamicResolutionConfig atTheFloor = DynamicResolution::Capped(forPhone, 0.1f);
    CHECK_MSG(std::fabs(atTheFloor.maxScale - 0.5f) < 1e-4f && std::fabs(atTheFloor.emergencyScale - 0.3f) < 1e-4f,
              "a ceiling under the floor is the floor, with the emergency floor kept");
    DynamicResolution slow(atTheFloor);
    driveAStandInGpu(slow, 0.4, 4000);
    CHECK_NEAR(slow.Scale(), 0.3f);
    // Near the floor: under 1.25 x the 360-line floor (0.45 on 800 lines: 0.5625) the ceiling is the floor, with the
    // emergency floor and its trigger kept; at or over it the floor is the window's. With no emergency floor (1600 lines,
    // whose 360-line floor is under the declared 0.3) the floor stays, the one way down.
    const DynamicResolutionConfig forTablet = DynamicResolution::ForWindow(e50Declared(1.0f), 800);
    const DynamicResolutionConfig nearTheFloor = DynamicResolution::Capped(forTablet, 0.56f, true);
    CHECK_MSG(std::fabs(nearTheFloor.minScale - 0.56f) < 1e-4f && std::fabs(nearTheFloor.maxScale - 0.56f) < 1e-4f &&
                  std::fabs(nearTheFloor.emergencyScale - 0.3f) < 1e-4f &&
                  std::fabs(nearTheFloor.emergencyBelowFps - 30.0f) < 1e-4f,
              "a ceiling of 0.56 over a 0.45 floor is the floor, the emergency floor under it: floor " +
                  std::to_string(nearTheFloor.minScale));
    CHECK_MSG(std::fabs(DynamicResolution::Capped(forTablet, 0.57f, true).minScale - 0.45f) < 1e-4f,
              "a ceiling of 0.57 over a 0.45 floor keeps the floor");
    CHECK_MSG(std::fabs(DynamicResolution::Capped(forTablet, 0.56f, false).minScale - 0.45f) < 1e-4f,
              "unpaced, a ceiling near the floor keeps the floor: the step to it is judged on what it bought");
    const DynamicResolutionConfig forPad = DynamicResolution::ForWindow(e50Declared(0.73f), 1600);
    CHECK_MSG(forPad.emergencyScale == 0.0f &&
                  std::fabs(DynamicResolution::Capped(forPad, 0.365f, true).minScale - 0.3f) < 1e-4f,
              "with no emergency floor a ceiling near the floor keeps the floor");
}

// A ceiling at its floor (1340x800's Fast: 0.5 over the 0.45 floor, made the floor) still falls to the emergency floor, so
// it is not a size held: a scene left remembers its size and holds, a scene entered settles, a first visit starts where the
// last scene was and rises, and a scene seen before is restored. A heavy menu at 288 ms/MP falls to the emergency floor; a
// light level after it rises back to the ceiling; the menu again is where it was left, settling.
static void testE50ACeilingAtItsFloorRemembersEachScene() {
    const E50Window& tablet = kE50Windows[1];   // 1340x800
    const DynamicResolutionConfig declared = e50DeclaredFor(tablet);
    const float start = DynamicResolution(DynamicResolution::ForWindow(declared, tablet.height)).Scale();
    const DynamicResolutionConfig config =
        DynamicResolution::ForRequest(declared, tablet.height, start, RenderScaleMode::Capped, 0.5f, true);
    CHECK_MSG(std::fabs(config.minScale - 0.5f) < 1e-4f && std::fabs(config.maxScale - 0.5f) < 1e-4f &&
                  std::fabs(config.emergencyScale - 0.3f) < 1e-4f,
              "Fast on 1340x800 is a ceiling at its floor with the emergency floor under it");
    DynamicResolution controller(config);
    E50Lcg rng{1301u};
    controller.EnterScene("menu", 768);
    e50Drive(controller, e50Device(1.072, 2.0, 288.0, 10.0), e50Stretch(60.0, 0.0), rng);
    const float menuScale = controller.Scale();
    CHECK_MSG(menuScale < 0.45f - 0.001f, "the heavy menu falls under the pixel floor: " + std::to_string(menuScale));

    controller.EnterScene("level", 614);
    CHECK_MSG(controller.SceneSettling() && !controller.LastSceneRemembered(),
              "a first visit settles and is not a scene seen before");
    CHECK_MSG(std::fabs(controller.Scale() - menuScale) < 1e-4f,
              "a first visit starts where the menu was: " + std::to_string(controller.Scale()));
    e50Drive(controller, e50Device(1.072, 2.0, 10.0, 5.0), e50Stretch(60.0, 0.0), rng);
    CHECK_MSG(std::fabs(controller.Scale() - 0.5f) < 1e-4f, "the light level rose to the ceiling: " + std::to_string(controller.Scale()));

    const bool moved = controller.EnterScene("menu", 768);
    CHECK_MSG(moved && controller.LastSceneRemembered() && controller.SceneSettling(),
              "the menu again is remembered, settles, and moves the picture");
    CHECK_MSG(std::fabs(controller.Scale() - menuScale) < 1e-4f,
              "the menu's own size restored: " + std::to_string(controller.Scale()) + " against " + std::to_string(menuScale));
}

// The point of a ceiling: on the slow tablet's heaviest menu a pin at Fast's size is held there at 12-13 fps, where the
// ceiling falls through the 360-line floor to the emergency floor (as the game's own controller does) and keeps 30 or more;
// and on a fast GPU afterwards it rises back to its ceiling and no further.
static void testE50ACeilingFallsWhereAPinIsHeldAndRisesNoHigherThanItself() {
    const E50Window& tablet = kE50Windows[1];   // 1340x800
    const DynamicResolutionConfig declared = e50DeclaredFor(tablet);
    const float start = DynamicResolution(DynamicResolution::ForWindow(declared, tablet.height)).Scale();
    DynamicResolution pin(DynamicResolution::ForRequest(declared, tablet.height, start, RenderScaleMode::Fixed, 0.5f));
    DynamicResolution ceiling(DynamicResolution::ForRequest(declared, tablet.height, start, RenderScaleMode::Capped, 0.5f));
    pin.EnterScene("menu", 768);
    ceiling.EnterScene("menu", 768);
    const E50Device heavy = e50Device(1.072, 2.0, 288.0, 10.0);
    E50Lcg pinRng{1201u};
    E50Lcg ceilingRng{1201u};
    const E50Run pinRun = e50Drive(pin, heavy, E50Drive{}, pinRng);
    const E50Run ceilingRun = e50Drive(ceiling, heavy, E50Drive{}, ceilingRng);
    e50PrintRest("case 12, GE8320 menu 288 ms/MP held at Fast's size", pin, pinRun);
    e50PrintRest("case 12, GE8320 menu 288 ms/MP capped at Fast's size", ceiling, ceilingRun);
    CHECK_EQ(pinRun.resizes, 0);
    CHECK_NEAR(pin.Scale(), 0.5f);
    CHECK_MSG(ceiling.Scale() < 0.45f - 0.001f, "under the 360-line floor: the emergency floor is the ceiling's too");
    CHECK_MSG(ceilingRun.RestFps() > 1.5f * pinRun.RestFps() && ceilingRun.RestFps() >= kE50SteadyFps,
              "far faster than the pin: " + std::to_string(ceilingRun.RestFps()) + " fps against " +
                  std::to_string(pinRun.RestFps()));
    CHECK(ceilingRun.maxScale <= 0.5f + kE50CeilingSlack);

    const E50Run fastRun = e50Drive(ceiling, e50Device(1.072, 2.0, 10.0, 5.0), E50Drive{}, ceilingRng);
    CHECK_MSG(std::fabs(ceiling.Scale() - 0.5f) < 1e-4f, "back at its ceiling: " + std::to_string(ceiling.Scale()));
    CHECK(fastRun.maxScale <= 0.5f + kE50CeilingSlack);
}

// Never slower. The four picks against the same stand-in devices for 180 simulated seconds each (the last two minutes the
// rest): a GPU with a part that ignores the picture's size of {0, 9, 20} ms and a part that follows the pixel count of {10,
// 40, 120, 480} ms per megapixel (of the window's pixels), a CPU of kGridCpuMs, on the four windows, unpaced and paced
// (FIFO). The picks: the game's own two-tier policy (Automatic), Balanced and Fast (ceilings of 0.7 and 0.5 of the start
// size) and Sharp (the start size, held). No ceiling is ever exceeded (to the two decimals of kE50CeilingSlack), Balanced's
// and Fast's median frame rates at rest are each at least kNeverSlowerShare of Automatic's, and the pin never resizes.
// Nothing makes the second hold by construction where the policy's quality floor Q is under a ceiling (Balanced on
// 1340x800, 2400x1080 and 2560x1600; Fast on 2560x1600, 0.365 over 0.34): both aim at the target under Q, and a ceiling's
// small step down can be taken back where the policy's larger one is kept (DynamicResolution::kCeilingAtMostTheQualityFloor
// is the switch for that). A ceiling just above the 360-line floor is that floor (DynamicResolution::kCeilingNearTheFloor),
// so its fall to the emergency floor does not wait on a step to the pixel floor that a paced loop can take back. A failing
// cell prints one "E50 grid:" line; the summary names the tightest cell of each pick.
constexpr double kGridCpuMs = 5.0;
constexpr double kGridSeconds = 180.0;
constexpr double kGridRestFrom = 60.0;
constexpr float kNeverSlowerShare = 0.94f;

static void testE50ACeilingIsNeverSlowerThanAutomaticAndNeverExceeded() {
    const double fixedCosts[] = {0.0, 9.0, 20.0};
    const double pixelCosts[] = {10.0, 40.0, 120.0, 480.0};
    const char* const picks[] = {"Automatic", "Balanced", "Fast", "Sharp"};
    const bool underQ = DynamicResolution::kCeilingAtMostTheQualityFloor;
    int cells = 0;
    int overACeiling = 0;
    int balancedSlower = 0;
    int fastSlower = 0;
    int pinResized = 0;
    float tightestBalanced = 1e9f;
    float tightestFast = 1e9f;
    std::string tightestBalancedCell;
    std::string tightestFastCell;
    std::uint32_t seed = 12000u;
    for (const E50Window& window : kE50Windows) {
        const DynamicResolutionConfig declared = e50DeclaredFor(window);
        const DynamicResolutionConfig forWindow = DynamicResolution::ForWindow(declared, window.height);
        const float start = DynamicResolution(forWindow).Scale();
        const float q = DynamicResolution::QualityScaleFor(forWindow, 0);
        const float ceilings[4] = {1.0f, e50Ceiling(start * 0.7f, forWindow.minScale, q, underQ),
                                   e50Ceiling(start * 0.5f, forWindow.minScale, q, underQ), start};
        const double megapixels = static_cast<double>(window.width) * static_cast<double>(window.height) / 1e6;
        for (const bool paced : {false, true}) {
            // A ceiling near its floor is made the floor on a paced loop only (DynamicResolution::Capped).
            const DynamicResolutionConfig configs[4] = {
                DynamicResolution::ForRequest(declared, window.height, start, RenderScaleMode::Automatic, 1.0f),
                DynamicResolution::ForRequest(declared, window.height, start, RenderScaleMode::Capped, 0.7f, paced),
                DynamicResolution::ForRequest(declared, window.height, start, RenderScaleMode::Capped, 0.5f, paced),
                DynamicResolution::ForRequest(declared, window.height, start, RenderScaleMode::Fixed, 1.0f),
            };
            for (const double fixedMs : fixedCosts) {
                for (const double pixelMs : pixelCosts) {
                    ++cells;
                    ++seed;
                    E50Device device = e50Device(megapixels, fixedMs, pixelMs, kGridCpuMs);
                    device.fifo = paced;
                    E50Run runs[4];
                    float scales[4] = {};
                    float autoTier = 0.0f;
                    for (int i = 0; i < 4; ++i) {
                        DynamicResolution controller(configs[i]);
                        controller.SetLoopPaced(paced);
                        controller.EnterScene("grid", 768);   // a game that notes scenes notes one for every new controller
                        E50Lcg rng{seed};                     // the same jitter for the four
                        runs[i] = e50Drive(controller, device, e50Stretch(kGridSeconds, kGridRestFrom), rng);
                        scales[i] = controller.Scale();
                        if (i == 0) autoTier = controller.TierFps();
                    }
                    const bool over = runs[1].maxScale > ceilings[1] + kE50CeilingSlack ||
                                      runs[2].maxScale > ceilings[2] + kE50CeilingSlack;
                    const float autoFps = runs[0].RestFps();
                    const float balancedRatio = autoFps > 0.0f ? runs[1].RestFps() / autoFps : 0.0f;
                    const float fastRatio = autoFps > 0.0f ? runs[2].RestFps() / autoFps : 0.0f;
                    const bool balancedSlow = !(balancedRatio >= kNeverSlowerShare);
                    const bool fastSlow = !(fastRatio >= kNeverSlowerShare);
                    const bool resized = runs[3].resizes != 0;
                    char cell[96];
                    std::snprintf(cell, sizeof(cell), "%s %s, GPU %.0f ms + %.0f ms/MP", window.name,
                                  paced ? "paced" : "unpaced", fixedMs, pixelMs);
                    if (balancedRatio < tightestBalanced) {
                        tightestBalanced = balancedRatio;
                        tightestBalancedCell = cell;
                    }
                    if (fastRatio < tightestFast) {
                        tightestFast = fastRatio;
                        tightestFastCell = cell;
                    }
                    overACeiling += over ? 1 : 0;
                    balancedSlower += balancedSlow ? 1 : 0;
                    fastSlower += fastSlow ? 1 : 0;
                    pinResized += resized ? 1 : 0;
                    if (over || balancedSlow || fastSlow || resized) {
                        std::string line = std::string("E50 grid: ") + cell + ":";
                        for (int i = 0; i < 4; ++i) {
                            char part[160];
                            std::snprintf(part, sizeof(part), " %s%s at %.2f (most %.3f, ceiling %.3f), %.1f fps, %d resizes;",
                                          picks[i], i == 0 ? (autoTier > 40.0f ? " in the upper tier" : " in the lower tier") : "",
                                          static_cast<double>(scales[i]), static_cast<double>(runs[i].maxScale),
                                          static_cast<double>(ceilings[i]), static_cast<double>(runs[i].RestFps()),
                                          runs[i].resizes);
                            line += part;
                        }
                        char verdict[200];
                        std::snprintf(verdict, sizeof(verdict),
                                      " Balanced at %.3f and Fast at %.3f of Automatic's frame rate%s%s%s%s",
                                      static_cast<double>(balancedRatio), static_cast<double>(fastRatio),
                                      over ? ", a ceiling exceeded" : "", balancedSlow ? ", Balanced slower" : "",
                                      fastSlow ? ", Fast slower" : "", resized ? ", the pin resized" : "");
                        line += verdict;
                        std::printf("%s\n", line.c_str());
                    }
                }
            }
        }
    }
    std::printf("E50 grid: %d cells; %d with a ceiling exceeded, %d with Balanced and %d with Fast under %.2f of Automatic's "
                "frame rate, %d with the pin resized; the tightest: Balanced at %.3f of Automatic's (%s), Fast at %.3f (%s)\n",
                cells, overACeiling, balancedSlower, fastSlower, static_cast<double>(kNeverSlowerShare), pinResized,
                static_cast<double>(tightestBalanced), tightestBalancedCell.c_str(), static_cast<double>(tightestFast),
                tightestFastCell.c_str());
    CHECK_EQ(cells, 96);
    CHECK_EQ(overACeiling, 0);
    CHECK_EQ(balancedSlower, 0);
    CHECK_EQ(fastSlower, 0);
    CHECK_EQ(pinResized, 0);
}

// 2. The Galaxy Tab A7 Lite (PowerVR GE8320, 1340x800, 1.072 MP): its menu cannot keep 58 fps at the quality floor (0.68), so
// it goes to the lower tier and keeps 30 there, at a size above the emergency floor where it can; its levels (a third of the
// menu's cost) keep 30 at a far sharper size than the menu's.
constexpr float kGe8320MenuScaleLow = 0.30f;
constexpr float kGe8320MenuScaleHigh = 0.45f;          // exclusive: under the 360-line floor, as the menu needs
constexpr int kGe8320MenuRestResizes = 1;
constexpr double kGe8320FirstSteadyWindowSeconds = 12.0;   // E47 took about 6-7 s, by the same hand walk
constexpr float kGe8320LevelScaleLight = 0.58f;        // levels at 54 ms/MP
constexpr float kGe8320LevelScaleHeavy = 0.45f;        // levels at 96 ms/MP

static void testE50ASlowTabletKeepsThirtyAtTheLargestSizeThatHoldsIt() {
    E50Lcg rng{2u};
    for (const double cpuMs : {10.0, 26.0}) {
        for (const double menuCost : {162.0, 288.0}) {
            DynamicResolution controller(e50Config(1.0f, 800));
            controller.EnterScene("menu", 768);
            const E50Device menu = e50Device(1.072, 2.0, menuCost, cpuMs);
            const E50Run menuRun = e50Drive(controller, menu, E50Drive{}, rng);
            const std::string name = "case 2, GE8320 menu " + std::to_string(static_cast<int>(menuCost)) + " ms/MP, CPU " +
                                     std::to_string(static_cast<int>(cpuMs)) + " ms";
            e50PrintRest(name, controller, menuRun);
            CHECK_MSG(e50InTier(controller, 30.0f), name + ": the lower tier");
            CHECK_MSG(controller.Scale() >= kGe8320MenuScaleLow - 0.001f && controller.Scale() < kGe8320MenuScaleHigh, name + ": its size");
            CHECK_MSG(menuRun.RestFps() >= kE50SteadyFps, name + ": a steady 30");
            CHECK_MSG(menuRun.restResizes <= kGe8320MenuRestResizes, name + ": at rest");
            CHECK_MSG(menuRun.firstSteadyWindowSeconds > 0.0 && menuRun.firstSteadyWindowSeconds <= kGe8320FirstSteadyWindowSeconds,
                      name + ": the first steady window");

            E50Device level = menu;
            level.msPerMegapixel = menuCost / 3.0;
            controller.EnterScene("level", 614);
            const E50Run levelRun = e50Drive(controller, level, E50Drive{}, rng);
            const std::string levelName = "case 2, GE8320 level " + std::to_string(static_cast<int>(level.msPerMegapixel)) +
                                          " ms/MP, CPU " + std::to_string(static_cast<int>(cpuMs)) + " ms";
            e50PrintRest(levelName, controller, levelRun);
            CHECK_MSG(e50InTier(controller, 30.0f), levelName + ": the lower tier");
            CHECK_MSG(levelRun.RestFps() >= kE50SteadyFps, levelName + ": a steady 30");
            // With 26 ms of CPU the frame is the CPU's under about 0.65 (0.48 for the heavy level), so a rise sized as if the
            // frame were the GPU's is a step of about 0.01 from the menu's 0.31 and never taken: the lower tier's least rise
            // (kLowTierMinRiseStep) is what brings these up.
            const float sharp = menuCost < 200.0 ? kGe8320LevelScaleLight : kGe8320LevelScaleHeavy;
            CHECK_MSG(controller.Scale() >= sharp, levelName + ": sharper than the menu");
        }
    }
}

// 3. A Galaxy A05-like phone (1600x720, 1.152 MP): the menu (82 ms/MP) cannot hold 58 at its quality floor (0.75) and keeps 30
// above the 360-line floor; a level (24 ms/MP, 439 lines of art) holds 58 at its own floor (0.62) and goes back up to it.
constexpr float kA05MenuScaleLow = 0.50f;
constexpr float kA05LevelScaleLow = 0.62f;
constexpr float kA05LevelFpsLow = 54.5f;

static void testE50APhoneKeepsThirtyInItsMenuAndSixtyInItsLevels() {
    E50Lcg rng{3u};
    DynamicResolution controller(e50Config(1.0f, 720));
    controller.EnterScene("menu", 768);
    const E50Run menuRun = e50Drive(controller, e50Device(1.152, 2.0, 82.0, 10.0), E50Drive{}, rng);
    e50PrintRest("case 3, A05 menu", controller, menuRun);
    CHECK_MSG(e50InTier(controller, 30.0f), "the menu keeps 30");
    CHECK(controller.Scale() >= kA05MenuScaleLow - 0.001f);
    CHECK(menuRun.RestFps() >= kE50SteadyFps);

    controller.EnterScene("level", 439);
    const E50Run levelRun = e50Drive(controller, e50Device(1.152, 2.0, 24.0, 10.0), E50Drive{}, rng);
    e50PrintRest("case 3, A05 level", controller, levelRun);
    CHECK_MSG(e50InTier(controller, 58.0f), "the level is back in the upper tier");
    CHECK(controller.Scale() >= kA05LevelScaleLow - 0.001f);
    CHECK(levelRun.RestFps() >= kA05LevelFpsLow);
}

// 4. A Xiaomi Pad 5-like tablet (2560x1600, 4.1 MP, starting at 0.73): it holds 58 above its quality floor (0.34), so it never
// leaves the upper tier, not even for the three windows at 8-15 fps it shows at launch and at each scene.
constexpr float kPad5RestLow = 0.35f;
constexpr float kPad5RestHigh = 0.43f;

static void testE50AFastTabletStaysInTheUpperTierThroughItsSlowStarts() {
    E50Lcg rng{4u};
    DynamicResolution controller(e50Config(0.73f, 1600));
    controller.EnterScene("menu", 768);
    const E50Device menu = e50Device(4.1, 5.8, 17.0, 5.0);
    E50Drive slowStart;
    slowStart.slowSeconds = 3.6;
    const E50Run menuRun = e50Drive(controller, menu, slowStart, rng);
    e50PrintRest("case 4, Pad 5 menu", controller, menuRun);
    CHECK_EQ(menuRun.tierChanges, 0);
    CHECK(e50InTier(controller, 58.0f));
    CHECK_MSG(controller.Scale() >= kPad5RestLow && controller.Scale() <= kPad5RestHigh, "where E41 left it: 0.39 measured");

    E50Device level = menu;
    level.msPerMegapixel = 6.0;
    controller.EnterScene("level", 614);
    const E50Run levelRun = e50Drive(controller, level, slowStart, rng);
    e50PrintRest("case 4, Pad 5 level", controller, levelRun);
    CHECK_EQ(levelRun.tierChanges, 0);
    CHECK(e50InTier(controller, 58.0f));

    controller.EnterScene("menu", 768);
    CHECK(controller.LastSceneRemembered());
    const E50Run backRun = e50Drive(controller, menu, slowStart, rng);
    CHECK_EQ(backRun.tierChanges, 0);
}

// 5. A CPU-bound phone: a smaller picture buys nothing. At 22 ms it holds 30 at full size in the lower tier and never probes (the
// frame's work is the CPU's, so no prediction says 58 would hold); at 40 ms (under 30 everywhere) it keeps its picture.
constexpr double kCpuBound40ShareAtStart = 0.90;
// (By the hand walk exactly 12: two steps to Q taken back in the upper tier, the second with the tier down, then a step and
// its revert in the lower tier at its start and after holds of 30, 60 and 120 s; the 240 s hold outlasts the run.)
constexpr int kCpuBound40MaxResizes = 12;

static void testE50ACpuBoundPhoneKeepsItsPictureAndNeverProbes() {
    E50Lcg rng{5u};
    DynamicResolution c22(e50Config(1.0f, 800));
    c22.EnterScene("menu", 768);
    const E50Run run22 = e50Drive(c22, e50Device(1.072, 2.0, 10.0, 22.0), E50Drive{}, rng);
    e50PrintRest("case 5, CPU 22 ms", c22, run22);
    CHECK(e50InTier(c22, 30.0f));
    CHECK(c22.Scale() >= 0.99f);
    CHECK_EQ(run22.probes, 0);

    DynamicResolution c40(e50Config(1.0f, 800));
    c40.EnterScene("menu", 768);
    const E50Run run40 = e50Drive(c40, e50Device(1.072, 2.0, 10.0, 40.0), E50Drive{}, rng);
    e50PrintRest("case 5, CPU 40 ms", c40, run40);
    CHECK(run40.secondsBelowStart <= (1.0 - kCpuBound40ShareAtStart) * run40.seconds);
    CHECK(run40.resizes <= kCpuBound40MaxResizes);
    CHECK_EQ(run40.probes, 0);
}

// 6. A loop the display paces (FIFO): a GPU at 20 ms at the quality floor runs at 30 there, goes to the lower tier and stays (a
// paced window cannot show room, and no wait is trusted for a prediction); a fast one never changes tier; and a heavy menu's
// size under its quality floor does not become a light level's for the session.
static void testE50APacedLoopChangesTierOnlyWhenItMust() {
    E50Lcg rng{6u};
    DynamicResolution slow(e50Config(1.0f, 800));
    slow.SetLoopPaced(true);
    slow.EnterScene("menu", 768);
    E50Device slowGpu = e50Device(1.072, 2.0, 36.3, 8.0);
    slowGpu.fifo = true;
    const E50Run slowRun = e50Drive(slow, slowGpu, E50Drive{}, rng);
    e50PrintRest("case 6, FIFO 20 ms at Q", slow, slowRun);
    CHECK(e50InTier(slow, 30.0f));
    CHECK_EQ(slowRun.downs, 1);
    CHECK_EQ(slowRun.tierChanges, 1);

    DynamicResolution fast(e50Config(1.0f, 800));
    fast.SetLoopPaced(true);
    fast.EnterScene("menu", 768);
    E50Device fastGpu = e50Device(1.072, 2.0, 5.0, 5.0);
    fastGpu.fifo = true;
    const E50Run fastRun = e50Drive(fast, fastGpu, E50Drive{}, rng);
    CHECK_EQ(fastRun.tierChanges, 0);
    CHECK_EQ(fastRun.resizes, 0);
    CHECK(e50InTier(fast, 58.0f));

    // A heavy menu (the GE8320's, at rest in the lower tier at about 0.36, under its quality floor) and then a light level:
    // the level's first visit does not inherit a size it could never leave on a paced loop. It starts at its quality floor,
    // sees 60 there and probes back to the upper tier.
    DynamicResolution heavyFirst(e50Config(1.0f, 800));
    heavyFirst.SetLoopPaced(true);
    heavyFirst.EnterScene("menu", 768);
    E50Device heavyMenu = e50Device(1.072, 2.0, 162.0, 10.0);
    heavyMenu.fifo = true;
    const E50Run heavyRun = e50Drive(heavyFirst, heavyMenu, E50Drive{}, rng);
    e50PrintRest("case 6, FIFO heavy menu", heavyFirst, heavyRun);
    CHECK_MSG(e50InTier(heavyFirst, 30.0f) && heavyFirst.Scale() < heavyFirst.QualityScale() - 0.001f,
              "the menu rests in the lower tier under its quality floor");
    E50Device lightLevel = e50Device(1.072, 2.0, 10.0, 5.0);
    lightLevel.fifo = true;
    heavyFirst.EnterScene("level", 768);
    const E50Run lightRun = e50Drive(heavyFirst, lightLevel, E50Drive{}, rng);
    e50PrintRest("case 6, FIFO light level after it", heavyFirst, lightRun);
    CHECK_MSG(e50InTier(heavyFirst, 58.0f), "the light level holds 58 at its quality floor, and is there");
    CHECK(heavyFirst.Scale() >= heavyFirst.QualityScale() - 0.001f);
}

// 7. A GPU whose prediction misleads (a large fixed part: the lower tier at full size predicts 58 at the quality floor, which
// then runs at 46-53) with its cost swinging 8% over a minute: each probe fails, the next waits 60 s, and after the second
// failure that scene is not probed again. (The plan's "60, 120 and 240 s" assumed no cap on failures: two is the cap.)
constexpr double kTierHoldSlackSeconds = 10.0;

static void testE50AFailedProbeIsHeldOffAndTheSecondEndsTheProbing() {
    E50Lcg rng{7u};
    DynamicResolution controller(e50Config(1.0f, 800));
    controller.EnterScene("level", 768);
    E50Device misleading = e50Device(1.072, 15.0, 11.19, 5.0);
    misleading.thermal = 0.08;
    E50Drive quarterHour;
    quarterHour.seconds = 900.0;
    quarterHour.restFrom = 900.0;
    const E50Run run = e50Drive(controller, misleading, quarterHour, rng);
    e50PrintRest("case 7, thermal, failed probes", controller, run);
    CHECK_MSG(run.tierChanges <= 1 + 2 * DynamicResolution::kMaxProbeFailures, "a down and two probes that failed, at most");
    CHECK_EQ(run.probes, 2);
    CHECK_EQ(run.probeFailures, 2);
    CHECK_EQ(controller.ProbeFailures(), 2);
    CHECK(e50InTier(controller, 30.0f));
    if (run.failTimes.size() == 2 && run.probeTimes.size() == 2 && run.holdsAtFailure.size() == 2) {
        CHECK_NEAR(static_cast<float>(run.holdsAtFailure[0]), 60.0f);
        CHECK_NEAR(static_cast<float>(run.holdsAtFailure[1]), 120.0f);
        const double gap = run.probeTimes[1] - run.failTimes[0];
        CHECK_MSG(gap >= DynamicResolution::kFirstTierHoldSeconds - 1.0 &&
                      gap <= DynamicResolution::kFirstTierHoldSeconds + DynamicResolution::kTierUpAfterSeconds + kTierHoldSlackSeconds,
                  "the second probe came " + std::to_string(gap) + " s after the first failed");
    }
}

// 8. Each scene keeps its own tier and size: a level after a heavy menu is not held at the menu's size, the menu comes back at
// its own at once with nothing to fall through, a scene's other count of lines moves only its quality floor, a window of
// another height forgets every scene, and a pinned picture never moves.
static void testE50EachSceneKeepsItsOwnTierAndSize() {
    E50Lcg rng{8u};
    const E50Device menu = e50Device(1.152, 2.0, 82.0, 10.0);
    const E50Device level = e50Device(1.152, 2.0, 24.0, 10.0);
    DynamicResolution controller(e50Config(1.0f, 720));
    controller.EnterScene("menu", 768);
    E50Drive twoMinutes;
    twoMinutes.seconds = 120.0;
    e50Drive(controller, menu, twoMinutes, rng);
    const float menuScale = controller.Scale();
    const float menuTier = controller.TierFps();
    controller.EnterScene("level", 439);
    CHECK_MSG(!controller.LastSceneRemembered(), "a first visit");
    e50Drive(controller, level, twoMinutes, rng);
    const float levelScale = controller.Scale();
    CHECK_MSG(levelScale > menuScale + 0.03f, "the level is not held at the heavy menu's size");

    const bool moved = controller.EnterScene("menu", 768);
    CHECK(controller.LastSceneRemembered());
    CHECK_NEAR(controller.Scale(), menuScale);
    CHECK_NEAR(controller.TierFps(), menuTier);
    CHECK(moved);
    E50Drive minute;
    minute.seconds = 60.0;
    minute.restFrom = 0.0;
    const E50Run back = e50Drive(controller, menu, minute, rng);
    CHECK_MSG(back.resizes == 0 && back.tierChanges == 0, "back at the menu's own size and tier: nothing to fall through");

    // Another count of lines in the same scene: the quality floor moves, and nothing else (a level zoomed out to 768 lines asks
    // for 540 of them, 0.75 of this window; the upper tier lifts its picture to it).
    controller.EnterScene("level", 439);
    CHECK(controller.LastSceneRemembered());
    CHECK(e50InTier(controller, 58.0f));
    CHECK_NEAR(controller.QualityScale(), 0.62f);
    // (The re-entry's settle first: frames that it counts and does not measure.)
    for (int i = 0; i < 1000 && controller.SceneSettling(); ++i) controller.ObserveFrame(0.016f, 0.0f);
    const double holdBeforeLines = controller.TierHoldSeconds();
    const int failuresBeforeLines = controller.ProbeFailures();
    const std::uint64_t windowsBeforeLines = controller.WindowsEnded();
    controller.EnterScene("level", 768);
    CHECK_NEAR(controller.QualityScale(), 0.75f);
    CHECK(e50InTier(controller, 58.0f));
    CHECK_MSG(controller.TierHoldSeconds() == holdBeforeLines && controller.ProbeFailures() == failuresBeforeLines &&
                  controller.WindowsEnded() == windowsBeforeLines && !controller.SceneSettling(),
              "the same scene's other lines are no visit: no hold, failure or window touched, no settle");
    CHECK(controller.Scale() >= 0.75f - 0.001f);

    // A window of another height: every scene is forgotten, and the floor is the new window's.
    controller.Reconfigure(e50Config(1.0f, 1080));
    CHECK_NEAR(controller.QualityScale(), 0.5f);
    controller.EnterScene("menu", 768);
    CHECK_MSG(!controller.LastSceneRemembered(), "forgotten with the old window");

    // A pinned picture: no tiers, no memory, no move.
    DynamicResolution pinned(DynamicResolution::Pinned(e50Config(1.0f, 720), 0.6f));
    CHECK(!pinned.Tiered());
    pinned.EnterScene("menu", 768);
    CHECK(!pinned.EnterScene("level", 439));
    const E50Run held = e50Drive(pinned, menu, minute, rng);
    CHECK(!pinned.EnterScene("menu", 768));
    CHECK_EQ(held.resizes, 0);
    CHECK_NEAR(pinned.Scale(), 0.6f);
}

// 9. The floors: the upper tier's is the quality floor (AtTheFloor there means "at Q"); the lower tier's first fall stops at the
// 360-line floor before the emergency one (as E47's does); a pin has no tiers; and after a switch down the controller is still
// tiered and a probe can fire.
static void testE50TheUpperTiersFloorIsTheQualityFloor() {
    E50Lcg rng{9u};
    DynamicResolution controller(e50Config(1.0f, 800));
    controller.EnterScene("menu", 768);
    const E50Device heavy = e50Device(1.072, 2.0, 288.0, 10.0);
    E50Drive threeSeconds;
    threeSeconds.seconds = 3.0;
    e50Drive(controller, heavy, threeSeconds, rng);
    CHECK(e50InTier(controller, 58.0f));
    CHECK_NEAR(controller.Scale(), controller.QualityScale());
    CHECK_MSG(controller.AtTheFloor(), "at Q is at the floor of the upper tier");

    bool down = false;
    float firstFall = 0.0f;
    double t = 0.0;
    for (int i = 0; i < 20000 && firstFall <= 0.0f; ++i) {
        const E50Frame frame = e50Frame(heavy, controller.Scale(), t, rng);
        t += frame.frameSeconds;
        const bool changed = controller.ObserveFrame(frame.frameSeconds, frame.waitSeconds);
        const DynamicResolution::TierChange change = controller.TakeTierChange();
        if (changed && down && change == DynamicResolution::TierChange::None) firstFall = controller.Scale();
        if (change == DynamicResolution::TierChange::Down) down = true;
    }
    CHECK(down);
    CHECK_NEAR(firstFall, 0.45f);
    CHECK_MSG(!controller.AtTheFloor(), "the 360-line floor is not the floor the picture cannot go below");
    CHECK_NEAR(DynamicResolution::Pinned(e50Config(1.0f, 800), 0.7f).lowTierFps, 0.0f);

    CHECK_MSG(controller.Tiered(), "still tiered after a switch down");
    controller.EnterScene("light", 768);
    E50Drive minute;
    minute.seconds = 60.0;
    const E50Run light = e50Drive(controller, e50Device(1.072, 2.0, 10.0, 5.0), minute, rng);
    CHECK_MSG(light.probes >= 1 && e50InTier(controller, 58.0f), "and a light scene probes back up");
}

// 13. Prefer 60: the A05's level, entered from its menu in the lower tier, is back in the upper tier at its quality floor or
// above within seconds, in at most two resizes, and reaches its rest soon after. A CPU-bound copy of the same run never
// probes (its frame's work is the CPU's).
constexpr double kPrefer60WithinSeconds = 10.5;     // the prediction's probe at about 9.5 s (the direct one's about 12)
constexpr int kPrefer60MaxResizes = 2;
constexpr double kFirstVisitRestSeconds = 15.0;

static void testE50ALevelThatCanHoldSixtyGoesBackUpSoon() {
    for (const double cpuMs : {10.0, 22.0}) {
        E50Lcg rng{13u};
        DynamicResolution controller(e50Config(1.0f, 720));
        controller.EnterScene("menu", 768);
        E50Drive twoMinutes;
        twoMinutes.seconds = 120.0;
        e50Drive(controller, e50Device(1.152, 2.0, 82.0, cpuMs), twoMinutes, rng);
        CHECK(e50InTier(controller, 30.0f));
        controller.EnterScene("level", 439);
        const E50Run run = e50Drive(controller, e50Device(1.152, 2.0, 24.0, cpuMs), E50Drive{}, rng);
        e50PrintRest("case 13, A05 level after its menu, CPU " + std::to_string(static_cast<int>(cpuMs)) + " ms", controller, run);
        if (cpuMs < 20.0) {
            CHECK_MSG(!run.probeTimes.empty() && run.probeTimes.front() <= kPrefer60WithinSeconds, "a probe within seconds");
            // The prediction's probe, not the direct one's fallback: with the prediction holding, every window keeps the
            // lower tier from rising, so the first resize in the level is the probe; without it, a quicker first-visit rise
            // to the quality floor would come first (at about 3.5 s) and the direct probe at about 12 s.
            CHECK_MSG(!run.resizeTimes.empty() && !run.probeTimes.empty() && run.resizeTimes.front() == run.probeTimes.front(),
                      "the first resize in the level is the probe");
            CHECK_EQ(run.probes, 1);
            CHECK(e50InTier(controller, 58.0f));
            CHECK(controller.Scale() >= controller.QualityScale() - 0.001f);
            CHECK(run.ResizesWithin(kPrefer60WithinSeconds) <= kPrefer60MaxResizes);
            CHECK_MSG(!run.resizeTimes.empty() && run.resizeTimes.back() <= kFirstVisitRestSeconds, "case 8: at rest within 15 s");
        } else {
            CHECK_EQ(run.probes, 0);
            CHECK(e50InTier(controller, 30.0f));
        }
    }
}

// A burst of hitches (five 150 ms frames every 20 s in the middle of a scene) moves neither the size nor the tier: every
// decision is a window's median, not its mean. The same run without the hitches is the control.
static void testE50AHitchMovesNeitherTheSizeNorTheTier() {
    struct Case {
        const char* name;
        std::uint32_t height;
        E50Device first;
        std::uint32_t firstLines;
        E50Device second;
        std::uint32_t secondLines;
    };
    const Case cases[] = {
        {"GE8320 menu (lower tier)", 800u, e50Device(1.072, 2.0, 162.0, 10.0), 768u, e50Device(1.072, 2.0, 162.0, 10.0), 768u},
        {"A05 level (upper tier)", 720u, e50Device(1.152, 2.0, 82.0, 10.0), 768u, e50Device(1.152, 2.0, 24.0, 10.0), 439u},
    };
    for (const Case& c : cases) {
        DynamicResolution withHitches(e50Config(1.0f, c.height));
        DynamicResolution without(e50Config(1.0f, c.height));
        E50Lcg rngA{14u};
        E50Lcg rngB{14u};
        E50Drive minute;
        minute.seconds = 60.0;
        for (DynamicResolution* controller : {&withHitches, &without}) {
            E50Lcg& rng = controller == &withHitches ? rngA : rngB;
            controller->EnterScene("first", c.firstLines);
            e50Drive(*controller, c.first, minute, rng);
            controller->EnterScene("second", c.secondLines);
            e50Drive(*controller, c.second, minute, rng);
        }
        // Five frames of 150 ms in a row, each almost all of it a wait for the GPU: however a burst falls across two windows,
        // one of them holds three or more, which would put a window's mean (and a mean of its waits) across a line in both
        // cases (the GE8320's 32 fps to about 23, under 28.2; the A05's 69 to about 46, under 54.5). The median does not move.
        E50Drive hitches;
        hitches.seconds = 120.0;
        hitches.restFrom = 0.0;
        hitches.hitchEverySeconds = 20.0;
        hitches.hitchFrames = 5;
        hitches.hitchWaitSeconds = 0.14f;
        E50Drive plain = hitches;
        plain.hitchEverySeconds = 0.0;
        const E50Run hit = e50Drive(withHitches, c.second, hitches, rngA);
        const E50Run calm = e50Drive(without, c.second, plain, rngB);
        e50PrintRest(std::string("hitches, ") + c.name, withHitches, hit);
        CHECK_MSG(calm.resizes == 0 && calm.tierChanges == 0, std::string(c.name) + ": at rest without the hitches");
        CHECK_MSG(hit.resizes == 0 && hit.tierChanges == 0, std::string(c.name) + ": and with them");
    }
}

// A failed probe's hold belongs to its scene for the session: re-entering the scene five times (another between each) neither
// re-arms the probe nor runs the hold down while the other scene is current; and after the second failure the scene is never
// probed again, reloads included.
static void testE50AFailedProbesHoldSurvivesTheScenesReloads() {
    E50Lcg rng{15u};
    DynamicResolution controller(e50Config(1.0f, 800));
    controller.EnterScene("level", 768);
    const E50Device level = e50Device(1.072, 15.0, 11.19, 5.0);   // case 7's GPU without the heat: every probe fails
    const E50Device menu = e50Device(1.072, 2.0, 162.0, 10.0);    // the GE8320 menu: the lower tier, nothing to probe
    const E50Drive second = e50Stretch(1.0, 1.0);
    for (int i = 0; i < 400 && controller.ProbeFailures() == 0; ++i) e50Drive(controller, level, second, rng);
    CHECK_EQ(controller.ProbeFailures(), 1);
    CHECK(controller.TierHoldSeconds() > 55.0);

    // The menu's first visit is long enough for windows to end there (its 30-frame settle alone takes about 5 s at the
    // level's size), so its own tier rules run while the level's hold waits; later visits start at the menu's own smaller
    // size, where windows end within seconds.
    int probesDuringVisits = 0;
    int heldThroughTheMenu = 0;
    int menuStartedEmpty = 0;
    int menuVisitsWithWindows = 0;
    const E50Drive firstMenuVisit = e50Stretch(20.0, 20.0);
    const E50Drive menuVisit = e50Stretch(5.0, 5.0);
    const E50Drive levelVisit = e50Stretch(12.0, 12.0);   // without the hold, a probe would come at about 9.5 s of each
    for (int visit = 0; visit < 5; ++visit) {
        const double holdBefore = controller.TierHoldSeconds();
        controller.EnterScene("menu", 768);
        // The menu's own holds, not the level's: a hold kept for the controller, not per scene, would show 60 s and a failure.
        if (controller.TierHoldSeconds() == 0.0 && controller.ProbeFailures() == 0) ++menuStartedEmpty;
        const std::uint64_t windowsBefore = controller.WindowsEnded();
        e50Drive(controller, menu, visit == 0 ? firstMenuVisit : menuVisit, rng);
        if (controller.WindowsEnded() > windowsBefore) ++menuVisitsWithWindows;
        controller.EnterScene("level", 768);
        if (controller.LastSceneRemembered() && controller.ProbeFailures() == 1 && e50InTier(controller, 30.0f) &&
            std::fabs(controller.TierHoldSeconds() - holdBefore) < 1e-9) {
            ++heldThroughTheMenu;
        }
        probesDuringVisits += e50Drive(controller, level, levelVisit, rng).probes;
    }
    CHECK_EQ(menuStartedEmpty, 5);
    CHECK_MSG(menuVisitsWithWindows >= 1, "the menu's own windows ran while the level's hold waited");
    CHECK_EQ(heldThroughTheMenu, 5);
    CHECK_EQ(probesDuringVisits, 0);

    for (int i = 0; i < 400 && controller.ProbeFailures() < 2; ++i) e50Drive(controller, level, second, rng);
    CHECK_EQ(controller.ProbeFailures(), 2);
    E50Drive fiveMinutes;
    CHECK_EQ(e50Drive(controller, level, fiveMinutes, rng).probes, 0);
    controller.EnterScene("menu", 768);
    CHECK_MSG(controller.TierHoldSeconds() == 0.0 && controller.ProbeFailures() == 0, "the menu's own holds again");
    e50Drive(controller, menu, menuVisit, rng);
    controller.EnterScene("level", 768);
    CHECK_EQ(controller.ProbeFailures(), 2);
    E50Drive twoMinutes;
    twoMinutes.seconds = 120.0;
    CHECK_EQ(e50Drive(controller, level, twoMinutes, rng).probes, 0);
}

// The load frame (taken with the scene's note, the frame after the tick that loaded it) is not the scene's speed: it counts as
// one frame and a tenth of a second towards a settle of 30 frames AND a second, and the first window after the settle is a
// whole window of the scene's own frames.
static void testE50ALoadFrameIsNotTheScenesSpeedAndTheSettleOutlastsIt() {
    DynamicResolution controller(e50Config(1.0f, 720));
    controller.EnterScene("menu", 768);
    CHECK_MSG(!controller.SceneSettling(), "the first scene is adopted with no settle");
    controller.EnterScene("level", 439);
    CHECK(controller.SceneSettling());
    const std::uint64_t windows = controller.WindowsEnded();
    CHECK(!controller.ObserveFrame(0.6f, -1.0f));
    int quick = 0;
    while (controller.SceneSettling() && quick < 1000) {
        controller.ObserveFrame(0.016f, 0.0f);
        ++quick;
    }
    CHECK_EQ(quick, 57);   // (1.0 - 0.1) / 0.016 = 56.25
    CHECK(controller.WindowsEnded() == windows);
    int frames = 0;
    while (controller.WindowsEnded() == windows && frames < 1000) {
        controller.ObserveFrame(0.016f, 0.0f);
        ++frames;
    }
    CHECK_MSG(frames >= 75, "a whole window: " + std::to_string(frames) + " frames");
    CHECK_NEAR(controller.WindowMedianMilliseconds(), 16.0f);

    // Slow frames: 30 of them, whatever a second says.
    controller.EnterScene("menu", 768);
    CHECK(!controller.ObserveFrame(0.6f, -1.0f));
    int slow = 0;
    while (controller.SceneSettling() && slow < 1000) {
        controller.ObserveFrame(0.1f, 0.0f);
        ++slow;
    }
    CHECK_EQ(slow, 29);
}

// A resume settles the controller as a scene's entry does and grants the same grace, with no tier change and nothing forgotten.
// (That the engine feeds a tiered controller no frame while the window has no focus is SupersonicApp's, not testable here.)
static void testE50AResumeSettlesAndForgetsNothing() {
    E50Lcg rng{16u};
    DynamicResolution controller(e50Config(1.0f, 720));
    controller.EnterScene("menu", 768);
    E50Drive minute;
    minute.seconds = 60.0;
    e50Drive(controller, e50Device(1.152, 2.0, 82.0, 10.0), minute, rng);
    controller.EnterScene("level", 439);
    e50Drive(controller, e50Device(1.152, 2.0, 24.0, 10.0), minute, rng);
    const float scale = controller.Scale();
    const float tier = controller.TierFps();
    controller.NoteResume();
    CHECK(controller.SceneSettling());
    CHECK_NEAR(static_cast<float>(controller.TierGraceSeconds()), static_cast<float>(DynamicResolution::kTierGraceSeconds));
    CHECK_NEAR(controller.Scale(), scale);
    CHECK_NEAR(controller.TierFps(), tier);
    CHECK(controller.TakeTierChange() == DynamicResolution::TierChange::None);
    int quick = 0;
    while (controller.SceneSettling() && quick < 1000) {
        controller.ObserveFrame(0.016f, 0.0f);
        ++quick;
    }
    CHECK_EQ(quick, 63);   // 1.0 / 0.016 = 62.5
    controller.EnterScene("menu", 768);
    CHECK_MSG(controller.LastSceneRemembered() && e50InTier(controller, 30.0f), "nothing forgotten");

    DynamicResolution e47(e50Config(1.0f, 720, false));
    e47.NoteResume();
    CHECK_MSG(!e47.SceneSettling(), "E47's controller has no such settle");
}

// Frames at a steady `milliseconds`, each with the given wait and game parts, until `seconds` have passed.
static void feedFrames(FramePerfWindow& window, double seconds, float milliseconds, float waitMs, float gameMs) {
    FramePerfSample sample;
    sample.frameSeconds = milliseconds / 1000.0f;
    sample.partMs[static_cast<std::size_t>(PerfPart::Wait)] = waitMs;
    sample.partMs[static_cast<std::size_t>(PerfPart::Game)] = gameMs;
    sample.ticks = 1;
    for (double t = 0.0; t < seconds; t += sample.frameSeconds) window.Add(sample);
}

static void testFramePerfSummarisesAWindowOfFrames() {
    FramePerfWindow window;
    CHECK(!window.Ready(1.0));
    feedFrames(window, 1.0, 16.7f, 2.0f, 5.0f);
    CHECK_MSG(window.Ready(1.0) && !window.Ready(5.0), "a window is ready when its seconds have been gathered");
    const int steadyFrames = window.Frames();

    // One 200 ms hitch among them: the median ignores it, the maximum and the counts show it.
    FramePerfSample hitch;
    hitch.frameSeconds = 0.2f;
    window.Add(hitch);
    window.Add(FramePerfSample{});   // a frame with no time is not a measurement
    const FramePerfSummary summary = window.Take();
    CHECK_EQ(summary.frames, steadyFrames + 1);
    CHECK_MSG(std::fabs(summary.medianMs - 16.7f) < 0.05f, "the median is the steady frame");
    CHECK_MSG(std::fabs(summary.p95Ms - 16.7f) < 0.05f && std::fabs(summary.maxMs - 200.0f) < 0.05f, "the hitch is in the max only");
    CHECK_EQ(summary.over33, 1);
    CHECK_EQ(summary.over100, 1);
    CHECK_MSG(summary.fps > 50.0f && summary.fps < 60.0f, "the rate is frames over seconds");
    CHECK_MSG(window.Frames() == 0 && window.Seconds() == 0.0, "taking a window starts the next");
    CHECK_NEAR(summary.meanPartMs[static_cast<std::size_t>(PerfPart::Wait)],
               2.0f * static_cast<float>(steadyFrames) / static_cast<float>(steadyFrames + 1));

    // The text: one log line short enough for a viewer that cuts at 170 characters, a readout of three short lines.
    const std::string line = FormatPerfLine(summary, "scale 0.50 800x360 of 1600x720, 4x, Mailbox");
    CHECK_MSG(line.rfind("Perf: ", 0) == 0 && line.find(" fps, frame 16.7 ms") != std::string::npos, "the line leads with the rate");
    CHECK_MSG(line.size() <= 200, "and stays short");
    const std::vector<std::string> readout = FormatPerfReadout(summary);
    CHECK_EQ(readout.size(), 3u);
    for (const std::string& text : readout) CHECK_MSG(text.size() <= 56, "a readout line fits the corner of a phone");
}

static void testTheGpuTimeIsInThePerfLineOnlyWhenItWasRead() {
    // The perf line a tester sends (docs/android.md of a game quotes one) is byte for byte what it was when no GPU time
    // was read, and carries ", gpu <total> (scene .., shadow .., post ..)" after the ticks and before the caller's own suffix
    // when frames had one. The readout gains a line only then, and says it is not the frame time.
    FramePerfWindow plain;
    feedFrames(plain, 1.0, 20.0f, 2.0f, 5.0f);
    const FramePerfSummary without = plain.Take();
    const std::string suffix = "scale 0.50 800x360 of 1600x720, 4x, Mailbox";
    CHECK_MSG(FormatPerfLine(without, suffix) ==
                  "Perf: " + std::string("50.0") + " fps, frame 20.0 ms (p95 20, max 20, 0/" + std::to_string(without.frames) +
                  " over 33), wait 2.0 game 5.0 scene 0.0 prep 0.0 shadow 0.0 sync 0.0 drain 0.0/0, ticks 1.00, " + suffix,
              FormatPerfLine(without, suffix));
    CHECK_EQ(without.gpuFrames, 0);
    CHECK_EQ(FormatPerfReadout(without).size(), 3u);

    FramePerfWindow timed;
    FramePerfSample sample;
    sample.frameSeconds = 0.020f;
    sample.partMs[static_cast<std::size_t>(PerfPart::Wait)] = 2.0f;
    sample.partMs[static_cast<std::size_t>(PerfPart::Game)] = 5.0f;
    sample.ticks = 1;
    for (int i = 0; i < 50; ++i) {
        // Only every other frame had a read come back (two frames late, or a slot an early return skipped): the means are
        // over the frames that did, and a frame that did not counts for the CPU parts and for nothing here.
        sample.gpuValid = (i % 2 == 0);
        sample.gpuMs = sample.gpuValid ? 8.0f : 999.0f;
        sample.gpuShadowMs = 1.0f;
        sample.gpuSceneMs = 6.0f;
        sample.gpuPostMs = 0.5f;
        timed.Add(sample);
    }
    const FramePerfSummary with = timed.Take();
    CHECK_EQ(with.gpuFrames, 25);
    CHECK_NEAR(with.gpuMs, 8.0f);
    const std::string line = FormatPerfLine(with, suffix);
    CHECK_MSG(line.find(", ticks 1.00, gpu 8.0 (scene 6.0, shadow 1.0, post 0.5), " + suffix) != std::string::npos,
              "the gpu segment sits after the ticks and before the caller's suffix: " + line);
    // And with the segment taken out it is the line the same numbers gave before the segment existed.
    FramePerfSummary stripped = with;
    stripped.gpuFrames = 0;
    std::string segmentless = line;
    const size_t at = segmentless.find(", gpu ");
    segmentless.erase(at, segmentless.find(", " + suffix) - at);
    CHECK_MSG(segmentless == FormatPerfLine(stripped, suffix), segmentless);
    const std::vector<std::string> readout = FormatPerfReadout(with);
    CHECK_EQ(readout.size(), 4u);
    CHECK_MSG(readout.back().find("gpu 8.0") != std::string::npos && readout.back().find("not the frame") != std::string::npos,
              "the fourth line is the gpu time, labelled as not the frame's: " + readout.back());
    for (const std::string& text : readout) CHECK_MSG(text.size() <= 56, "and fits the corner of a phone: " + text);

    // The same at the times a real frame has: 8 ms above is a light scene, and the line is longest at two and three digits, so a
    // limit that only the light case meets is no limit (the first wording was 56 characters at 8.0 ms and 58 at 16.7). From a
    // hundred milliseconds the figures are whole, which keeps even a bad frame inside the corner.
    const auto readoutFor = [](float total, float scene, float shadow, float post) {
        FramePerfWindow window;
        FramePerfSample frame;
        frame.frameSeconds = 0.020f;
        frame.ticks = 1;
        frame.gpuValid = true;
        frame.gpuMs = total;
        frame.gpuSceneMs = scene;
        frame.gpuShadowMs = shadow;
        frame.gpuPostMs = post;
        for (int i = 0; i < 20; ++i) window.Add(frame);
        return FormatPerfReadout(window.Take()).back();
    };
    const std::string ordinary = readoutFor(24.9f, 18.7f, 4.2f, 2.0f);
    CHECK_MSG(ordinary == "gpu 24.9 (scene 18.7 shadow 4.2 post 2.0) not the frame", ordinary);
    const std::string bad = readoutFor(123.4f, 100.2f, 12.3f, 11.0f);
    CHECK_MSG(bad == "gpu 123 (scene 100 shadow 12.3 post 11.0) not the frame", bad);
    for (const std::string& text : {ordinary, bad, readoutFor(99.96f, 99.96f, 99.96f, 99.96f), readoutFor(999.0f, 999.0f, 999.0f, 999.0f)}) {
        CHECK_MSG(text.size() <= 56, "a gpu line fits the corner of a phone at ordinary and at bad frame times: " + std::to_string(text.size()) + " " + text);
    }
}

static void testPerfVerdictSaysWhereTheFrameWaited() {
    const auto verdictOf = [](float waitMs, float gameMs, float drainMs) {
        FramePerfWindow window;
        FramePerfSample sample;
        sample.frameSeconds = 0.020f;
        sample.partMs[static_cast<std::size_t>(PerfPart::Wait)] = waitMs;
        sample.partMs[static_cast<std::size_t>(PerfPart::Game)] = gameMs;
        sample.partMs[static_cast<std::size_t>(PerfPart::Drain)] = drainMs;
        for (int i = 0; i < 20; ++i) window.Add(sample);
        return PerfVerdict(window.Take());
    };
    CHECK(verdictOf(15.0f, 3.0f, 0.0f).find("GPU or display bound") == 0);
    CHECK(verdictOf(1.0f, 17.0f, 0.0f).find("CPU bound") == 0);
    CHECK(verdictOf(7.0f, 11.0f, 0.0f).find("mixed") == 0);
    CHECK_MSG(verdictOf(1.0f, 17.0f, 8.0f).find("stalls") == 0, "idle waits are their own verdict");
    // An idle wait is the CPU waiting for the GPU as well: a frame whose wait is mostly idle waits is not CPU bound.
    CHECK_MSG(verdictOf(1.0f, 17.0f, 4.0f).find("CPU bound") == std::string::npos, "and count as waiting");
    CHECK(PerfVerdict(FramePerfSummary{}) == "no frames yet");
}

static void testThePerfOverlayKeepsAReportOfEachSizeMeasured() {
    PerfOverlay::Environment environment;
    environment.device = "Test phone";
    environment.gpu = "Test GPU, Vulkan 1.1.0";
    environment.presentMode = "Fifo";
    environment.scene = "scenes/level1.esc";
    environment.windowWidth = 1600;
    environment.windowHeight = 720;
    environment.sceneWidth = 800;
    environment.sceneHeight = 360;
    environment.samples = 4;
    environment.scale = 0.5f;
    environment.hasController = true;

    // Off, nothing runs.
    PerfOverlay quiet{PerfOverlay::Settings{}};
    CHECK(!quiet.Active() && !quiet.Drawing());
    FramePerfSample sample;
    sample.frameSeconds = 0.020f;
    quiet.Observe(sample, environment);
    CHECK_MSG(quiet.BuildReport(environment).find("none yet") != std::string::npos, "an idle overlay measured nothing");

    PerfOverlay::Settings settings;
    settings.logSeconds = 3.0f;
    PerfOverlay overlay(settings);
    CHECK(overlay.Active() && !overlay.Drawing());
    sample.partMs[static_cast<std::size_t>(PerfPart::Wait)] = 14.0f;
    sample.partMs[static_cast<std::size_t>(PerfPart::Game)] = 4.0f;
    for (double t = 0.0; t < 4.0; t += sample.frameSeconds) overlay.Observe(sample, environment);
    CHECK_MSG(overlay.BuildReport(environment).find("none yet") != std::string::npos, "a size is measured after it has settled");
    for (double t = 0.0; t < 6.0; t += sample.frameSeconds) overlay.Observe(sample, environment);
    std::string report = overlay.BuildReport(environment);
    CHECK_MSG(report.find("Auto (scale 0.50): 50.0 fps") != std::string::npos, "the size in force is in the report");
    CHECK(report.find("Test phone") != std::string::npos && report.find("Test GPU, Vulkan 1.1.0") != std::string::npos);
    CHECK(report.find("scenes/level1.esc") != std::string::npos && report.find("4x MSAA") != std::string::npos);
    CHECK_MSG(report.find("GPU or display bound") != std::string::npos, "and what limited it");
    CHECK_MSG(report.find("Input:") == std::string::npos, "no input line where the platform has no touch layer to ask");
    CHECK_MSG(report.find("Perf: ") != std::string::npos, "with the lines it logged");

    // Where it has one, the touch layer's state is in the report and in the log lines, and a lost focus is shouted.
    environment.hasInput = true;
    environment.touches = 2;
    environment.secondsSinceTouch = 3.25;
    environment.focused = false;
    report = overlay.BuildReport(environment);
    CHECK_MSG(report.find("Input: touch 2 fingers, last event 3.2 s ago, focus NO, resumed yes") != std::string::npos
                  || report.find("Input: touch 2 fingers, last event 3.3 s ago, focus NO, resumed yes") != std::string::npos,
              "the report says what the touch layer knows");
    environment.hasInput = false;

    // Switching to another size keeps what the others measured, starts the new one empty and settles again.
    overlay.SetActivePreset(2);
    environment.scale = 0.6f;
    report = overlay.BuildReport(environment);
    CHECK_MSG(report.find("Auto (scale 0.50)") != std::string::npos, "the sizes already measured stay in the report");
    CHECK_MSG(report.find("0.6 (scale") == std::string::npos && report.find("Size in force: 0.6") != std::string::npos,
              "the new size starts empty");
    CHECK_EQ(overlay.TakePresetRequest(), -1);

    CHECK_MSG(PerfOverlay::PresetScale(0) < 0.0f && PerfOverlay::PresetScale(1) == 1.0f && PerfOverlay::PresetScale(4) == 0.3f,
              "Auto is no fixed scale, the others are");
    CHECK(std::string(PerfOverlay::PresetName(0)) == "Auto" && std::string(PerfOverlay::PresetName(4)) == "0.3");
}

static void testTheProfilerCountsAndTimesQueueDrains() {
    Profiler::BeginFrame();
    CHECK_EQ(Profiler::QueueDrains(), 0);
    { Profiler::DrainScope first; }
    { Profiler::DrainScope second; }
    CHECK_EQ(Profiler::QueueDrains(), 2);
    CHECK(Profiler::Milliseconds(ProfileZone::QueueDrain) >= 0.0);
    CHECK(std::string(Profiler::Name(ProfileZone::QueueDrain)) == "Queue Drain");
    Profiler::BeginFrame();
    CHECK_MSG(Profiler::QueueDrains() == 0 && Profiler::Milliseconds(ProfileZone::QueueDrain) == 0.0, "a frame starts at zero");
}

static void testTheProfilerHasAZoneForTheAssetWatcherAndANameForEveryZone() {
    // S31: the watcher's poll and its sweep are one zone, so that the cost of watching files can be read in the [Profiler] block and in the statistics panel.
    std::set<std::string> names;
    for (std::size_t i = 0; i < Profiler::kZoneCount; ++i) {
        const char* name = Profiler::Name(static_cast<ProfileZone>(i));
        CHECK_MSG(name != nullptr && name[0] != '\0', "zone " + std::to_string(i) + " has a name");
        if (name) names.insert(name);
    }
    CHECK_MSG(names.size() == Profiler::kZoneCount, "and no two zones share one");
    const char* watch = Profiler::Name(ProfileZone::AssetWatch);
    CHECK_MSG(watch != nullptr && std::string(watch) == "Asset Watch", "the watcher's zone is Asset Watch");

    // Two scopes in a frame (the poll, then the sweep) add up and a new frame starts at zero.
    Profiler::BeginFrame();
    { SUPERSONIC_PROFILE(AssetWatch); }
    { SUPERSONIC_PROFILE(AssetWatch); }
    CHECK(Profiler::Milliseconds(ProfileZone::AssetWatch) >= 0.0);
    CHECK_MSG(Profiler::Milliseconds(ProfileZone::Physics) == 0.0, "and no other zone moved");
    Profiler::BeginFrame();
    CHECK_MSG(Profiler::Milliseconds(ProfileZone::AssetWatch) == 0.0, "a frame starts at zero");
}

static void testTheSceneSampleCapIsOffByDefaultAndClampedToOneTwoOrFour() {
    GameManifest manifest;
    CHECK_EQ(manifest.sceneSamples, 0u);
    CHECK_MSG(GameRuntime::ResolveSceneSamples(manifest) == 4u, "off, the engine takes the device's best up to 4 as ever");
    const struct { uint32_t asked, got; } table[] = {{1u, 1u}, {2u, 2u}, {3u, 2u}, {4u, 4u}, {8u, 4u}, {4000000000u, 4u}};
    for (const auto& row : table) {
        manifest.sceneSamples = row.asked;
        CHECK_EQ(GameRuntime::ResolveSceneSamples(manifest), row.got);
    }
    // Never in the manifest's text.
    GameManifest asking;
    asking.isGame = true;
    asking.sceneSamples = 1;
    GameManifest quiet;
    quiet.isGame = true;
    CHECK_MSG(GameRuntime::Serialize(asking) == GameRuntime::Serialize(quiet), "the manifest's text carries no sample cap");
    CHECK_EQ(GameRuntime::Parse(GameRuntime::Serialize(asking)).sceneSamples, 0u);
}

static void testTheShadowMapResolutionIsOffByDefaultClampedAndNeverInTheManifestText() {
    GameManifest manifest;
    CHECK_EQ(manifest.shadowMapResolution, 0u);
    CHECK_MSG(GameRuntime::ResolveShadowMapResolution(manifest) == 0u, "off, the renderer keeps its default sizes");
    const struct { uint32_t asked, got; } table[] = {{1u, 16u}, {16u, 16u}, {64u, 64u}, {4096u, 4096u}, {8192u, 4096u}, {4000000000u, 4096u}};
    for (const auto& row : table) {
        manifest.shadowMapResolution = row.asked;
        CHECK_EQ(GameRuntime::ResolveShadowMapResolution(manifest), row.got);
    }
    GameManifest asking;
    asking.isGame = true;
    asking.shadowMapResolution = 16;
    GameManifest quiet;
    quiet.isGame = true;
    CHECK_MSG(GameRuntime::Serialize(asking) == GameRuntime::Serialize(quiet), "the manifest's text carries no shadow resolution");
    CHECK_EQ(GameRuntime::Parse(GameRuntime::Serialize(asking)).shadowMapResolution, 0u);
}

// HK5 step 3: the lamps' maps (each face of a point lamp's cube and each spot lamp's) can have a size of their own, so that a game with one crisp sun and soft lamps does not pay
// the sun's size on twelve cube faces. The first number keeps its old meaning (every map at N).
static void testTheLampShadowMapsCanHaveASizeOfTheirOwn() {
    GameManifest manifest;
    const auto sizes = [&](uint32_t all, uint32_t lamps) {
        manifest.shadowMapResolution = all;
        manifest.lampShadowMapResolution = lamps;
        return GameRuntime::ResolveShadowMapSizes(manifest);
    };
    const auto are = [](const ShadowMapSizes& got, uint32_t sun, uint32_t point, uint32_t spot) {
        return got == ShadowMapSizes{sun, point, spot};
    };
    CHECK_MSG(GameManifest{}.lampShadowMapResolution == 0u, "not stated by default");
    CHECK_MSG(are(sizes(0, 0), 2048, 1024, 1024), "neither: the engine's three");
    CHECK_EQ(ShadowSettings::MemoryBytes(sizes(0, 0)), uint64_t{120} * 1024 * 1024);
    CHECK_MSG(are(sizes(64, 0), 64, 64, 64), "the first number alone is every map at N, as it was");
    CHECK_MSG(are(sizes(0, 512), 2048, 512, 512), "the lamps alone leaves the sun");
    CHECK_MSG(are(sizes(4096, 512), 4096, 512, 512), "both: the sun takes the first and the lamps the second");
    CHECK_MSG(are(sizes(1, 1), 16, 16, 16), "clamped up to 16");
    CHECK_MSG(are(sizes(100000, 4000000000u), 4096, 4096, 4096), "and down to 4096");
    CHECK_MSG(are(sizes(0, 1), 2048, 16, 16), "a lamp size is clamped on its own");
    CHECK_EQ(ShadowSettings::MemoryBytes(ShadowMapSizes{3072, 3072, 3072}), uint64_t{648} * 1024 * 1024);
    CHECK_EQ(ShadowSettings::MemoryBytes(ShadowMapSizes{2048, 512, 512}), uint64_t{64 + 12 + 2} * 1024 * 1024);

    // Never in the manifest's text, like the first.
    GameManifest asking;
    asking.isGame = true;
    asking.lampShadowMapResolution = 512;
    GameManifest quiet;
    quiet.isGame = true;
    CHECK_MSG(GameRuntime::Serialize(asking) == GameRuntime::Serialize(quiet), "the manifest's text carries no lamp size");
    CHECK_EQ(GameRuntime::Parse(GameRuntime::Serialize(asking)).lampShadowMapResolution, 0u);
}

// HK5 step 4: what a graphics menu asks for is latched for the engine to take at the top of the next frame (the last request wins, taken once), and a distance cap only shortens
// a scene's reach.
static void testTheShadowMapsFlagIsTheManifestsTwoNumbersForOneRun() {
    GameManifest manifest;
    manifest.shadowMapResolution = 64;
    manifest.lampShadowMapResolution = 32;
    const auto sizes = [&](uint32_t sun, uint32_t lamps) { return GameRuntime::ResolveShadowMapSizes(manifest, sun, lamps); };
    CHECK_MSG(sizes(0, 0) == (ShadowMapSizes{64, 32, 32}), "no flag: the manifest's");
    CHECK_MSG(sizes(2048, 0) == (ShadowMapSizes{2048, 2048, 2048}), "one number: every map, as shadowMapResolution alone does");
    CHECK_MSG(sizes(1024, 512) == (ShadowMapSizes{1024, 512, 512}), "two: the sun's and the lamps'");
    CHECK(GameRuntime::ResolveShadowMapSizes(GameManifest{}, 0, 0) == GameRuntime::ResolveShadowMapSizes(GameManifest{}));
}

// HK8 step 1: how many point lamps and spot lamps may cast is a number a game states (two and two, the engine as it was, by default), clamped to the renderer's capacity, never in the
// manifest's text, overridden for one run by --shadow-casters, and changed while the game runs through the control. A frame has four cascade passes, six for each point lamp that may
// cast and one for each spot lamp.
static void testTheLampShadowBudgetIsTwoAndTwoByDefaultClampedAndNeverInTheManifestText() {
    CHECK_MSG(GameManifest{}.shadowCasterBudget == (ShadowCasterBudget{2, 2}), "two and two, as every game had");
    CHECK_EQ(ShadowSettings::kPointCasters, 4u);  // HK8 step 3
    CHECK_EQ(ShadowSettings::kSpotCasters, 4u);   // HK8 step 2
    CHECK_EQ(ShadowSettings::PassCount(ShadowCasterBudget{}), 18u);
    CHECK_EQ(ShadowSettings::PassCount(ShadowCasterBudget{1, 2}), 12u);
    CHECK_EQ(ShadowSettings::PassCount(ShadowCasterBudget{2, 1}), 17u);
    CHECK_EQ(ShadowSettings::PassCount(ShadowCasterBudget{1, 0}), 10u);
    CHECK_EQ(ShadowSettings::PassCount(ShadowCasterBudget{0, 0}), 4u);

    CHECK(ShadowSettings::ClampBudget(ShadowCasterBudget{0, 0}) == (ShadowCasterBudget{0, 0}));
    CHECK(ShadowSettings::ClampBudget(ShadowCasterBudget{1, 2}) == (ShadowCasterBudget{1, 2}));
    CHECK(ShadowSettings::ClampBudget(ShadowCasterBudget{3, 4000000000u}) == (ShadowCasterBudget{3, 4}));
    CHECK(ShadowSettings::ClampBudget(ShadowCasterBudget{4000000000u, 5}) == (ShadowCasterBudget{4, 4}));

    GameManifest manifest;
    manifest.shadowCasterBudget = ShadowCasterBudget{1, 7};
    CHECK_MSG(GameRuntime::ResolveShadowCasterBudget(manifest, nullptr) == (ShadowCasterBudget{1, 4}), "the manifest's, clamped");
    const ShadowCasterBudget flag{0, 1};
    CHECK_MSG(GameRuntime::ResolveShadowCasterBudget(manifest, &flag) == (ShadowCasterBudget{0, 1}), "the flag stands for it, both numbers");
    CHECK(GameRuntime::ResolveShadowCasterBudget(GameManifest{}, nullptr) == ShadowCasterBudget{});

    GameManifest asking;
    asking.isGame = true;
    asking.shadowCasterBudget = ShadowCasterBudget{0, 1};
    GameManifest quiet;
    quiet.isGame = true;
    CHECK_MSG(GameRuntime::Serialize(asking) == GameRuntime::Serialize(quiet), "the manifest's text carries no budget");
    CHECK(GameRuntime::Parse(GameRuntime::Serialize(asking)).shadowCasterBudget == ShadowCasterBudget{});

    // The control: latched, the last wins, taken once, clamped; what the engine publishes is what a menu reads.
    ShadowQualityControl control;
    ShadowCasterBudget taken{7, 7};
    CHECK_MSG(!control.TakeBudgetRequest(&taken) && taken == (ShadowCasterBudget{7, 7}), "nothing asked, nothing written");
    CHECK(control.CurrentBudget() == ShadowCasterBudget{});
    control.RequestCasterBudget(0, 1);
    control.RequestCasterBudget(1, 9);
    CHECK(control.TakeBudgetRequest(&taken) && taken == (ShadowCasterBudget{1, 4}));
    CHECK_MSG(!control.TakeBudgetRequest(&taken), "taken once");
    control.RequestCasterBudget(0, 0);
    CHECK_MSG(control.TakeBudgetRequest(&taken) && taken == (ShadowCasterBudget{0, 0}), "0 is a request like any other");
    control.PublishBudget(ShadowCasterBudget{1, 0});
    CHECK(control.CurrentBudget() == (ShadowCasterBudget{1, 0}));
}

// HK8 step 4: the memory function takes the lamp budget: a budget of 2 and 2 is what the renderer has always allocated (48 MiB of cube faces and 8 of spot maps at 1024), one of 0 is a placeholder
// (a minimum-size cube and a layer: an image the shader's descriptor can name), and the arithmetic says what more lamps would cost, which only a shader edit can offer (HK8 steps 2 and 3).
static void testTheShadowMemoryIsTheBudgets() {
    const ShadowMapSizes sizes{};   // 2048, 1024, 1024
    const uint64_t MiB = 1024 * 1024;
    const uint64_t sun = 64 * MiB;
    CHECK_EQ(ShadowSettings::MemoryBytes(sizes), 120 * MiB);
    CHECK_EQ(ShadowSettings::MemoryBytes(sizes, ShadowCasterBudget{2, 2}), sun + 48 * MiB + 8 * MiB);
    CHECK_EQ(ShadowSettings::MemoryBytes(sizes, ShadowCasterBudget{4, 4}), sun + 96 * MiB + 16 * MiB);
    CHECK_EQ(ShadowSettings::MemoryBytes(sizes, ShadowCasterBudget{1, 1}), sun + 24 * MiB + 4 * MiB);
    CHECK_EQ(ShadowSettings::MemoryBytes(sizes, ShadowCasterBudget{2, 1}), sun + 48 * MiB + 4 * MiB);
    CHECK_EQ(ShadowSettings::MemoryBytes(sizes, ShadowCasterBudget{1, 2}), sun + 24 * MiB + 8 * MiB);
    CHECK_EQ(ShadowSettings::MemoryBytes(sizes, ShadowCasterBudget{0, 2}), sun + 6 * 16 * 16 * 4 + 8 * MiB);
    CHECK_EQ(ShadowSettings::MemoryBytes(sizes, ShadowCasterBudget{2, 0}), sun + 48 * MiB + 16 * 16 * 4);
    CHECK_EQ(ShadowSettings::MemoryBytes(sizes, ShadowCasterBudget{0, 0}), sun + 6 * 16 * 16 * 4 + 16 * 16 * 4);
    CHECK_EQ(ShadowSettings::MapCount(0), 1u);
    CHECK_EQ(ShadowSettings::MapCount(2), 2u);
    CHECK_EQ(ShadowSettings::MapSide(1024, 0), 16u);
    CHECK_EQ(ShadowSettings::MapSide(1024, 1), 1024u);
}

static void testTheShadowQualityControlLatchesItsRequestsAndTheCapOnlyShortens() {
    ShadowQualityControl control;
    uint32_t sun = 7, lamps = 7;
    CHECK_MSG(!control.TakeRequest(&sun, &lamps), "nothing asked, nothing to take");
    CHECK_MSG(sun == 7 && lamps == 7, "and nothing written");
    CHECK_MSG(control.CurrentSizes() == ShadowMapSizes{} && control.DistanceCap() == 0.0f, "before the engine says otherwise: the defaults and no cap");

    control.RequestMapSizes(512, 256);
    control.RequestMapSizes(4096, 0);
    CHECK(control.TakeRequest(&sun, &lamps));
    CHECK_MSG(sun == 4096 && lamps == 0, "the last request before the frame wins, as asked (0 keeps the launch size, which is the renderer's to know)");
    CHECK_MSG(!control.TakeRequest(&sun, &lamps), "taken once");

    control.Publish(ShadowMapSizes{64, 32, 32});
    CHECK_MSG(control.CurrentSizes() == (ShadowMapSizes{64, 32, 32}), "what the engine published");

    control.RequestDistanceCap(30.0f);
    CHECK_NEAR(control.DistanceCap(), 30.0f);
    for (const float none : {0.0f, -5.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        control.RequestDistanceCap(30.0f);
        control.RequestDistanceCap(none);
        CHECK_MSG(control.DistanceCap() == 0.0f, "not a positive number is no cap");
    }

    const auto reach = [](float scene, float cap) { return ShadowSettings::EffectiveDistance(scene, cap); };
    CHECK_NEAR(reach(200.0f, 60.0f), 60.0f);
    CHECK_NEAR(reach(30.0f, 60.0f), 30.0f);
    CHECK_NEAR(reach(200.0f, 0.0f), 200.0f);
    CHECK_NEAR(reach(std::numeric_limits<float>::quiet_NaN(), 0.0f), 60.0f);
    CHECK_NEAR(reach(std::numeric_limits<float>::infinity(), 80.0f), 60.0f);
    CHECK_NEAR(reach(200.0f, std::numeric_limits<float>::quiet_NaN()), 200.0f);
}

static void testTheSkinPaletteBudgetIsReadClampedAndWrittenOnlyWhenNotTheDefault() {
    // HK1. The default holds a crowd; a number in the manifest replaces it, the device clamps it, and a manifest that states nothing (every one
    // written before) is the text it always was.
    GameManifest plain;
    CHECK_EQ(plain.skinPaletteMatrices, 8192u);
    plain.isGame = true;
    CHECK_MSG(GameRuntime::Serialize(plain).find("SkinPaletteMatrices") == std::string::npos, "the default is not written");

    GameManifest asking = plain;
    asking.skinPaletteMatrices = 2048;
    const std::string text = GameRuntime::Serialize(asking);
    CHECK_MSG(text.find("\"SkinPaletteMatrices\": 2048") != std::string::npos, "and another number is");
    CHECK_EQ(GameRuntime::Parse(text).skinPaletteMatrices, 2048u);
    CHECK_EQ(GameRuntime::Parse(GameRuntime::Serialize(plain)).skinPaletteMatrices, 8192u);
    CHECK_EQ(GameRuntime::Parse(R"({"Game": true, "SkinPaletteMatrices": 0})").skinPaletteMatrices, 8192u);
    CHECK_EQ(GameRuntime::Parse(R"({"Game": true, "SkinPaletteMatrices": -5})").skinPaletteMatrices, 8192u);
    CHECK_EQ(GameRuntime::Parse(R"({"Game": true, "SkinPaletteMatrices": "many"})").skinPaletteMatrices, 8192u);
    CHECK_EQ(GameRuntime::Parse(R"({"Game": true, "SkinPaletteMatrices": 1e12})").skinPaletteMatrices, 0xFFFFFFFFu);

    const uint64_t big = 128ull * 1024 * 1024;   // the smallest maxStorageBufferRange Vulkan allows: 2,097,152 matrices
    const struct { uint32_t asked; uint64_t range; uint32_t got; bool clamped; } table[] = {
        {0u, big, 8192u, false},          {1024u, big, 1024u, false},          {5000u, big, 5000u, false},
        {1u, big, 1024u, true},           {1023u, big, 1024u, true},           {0xFFFFFFFFu, big, 2097152u, true},
        {8192u, 64ull * 2000, 2000u, true}, {2000u, 64ull * 2000, 2000u, false}, {8192u, 64ull * 2000 + 63, 2000u, true},
    };
    for (const auto& row : table) {
        const SkinPalette::Capacity got = SkinPalette::Resolve(row.asked, row.range);
        CHECK_EQ(got.matrices, row.got);
        CHECK_MSG((got.clamped != nullptr) == row.clamped, "and the clamp is said exactly when it happens");
    }
}

static void testTheGpuTimerAndLabelFieldsAreOffByDefaultAndNeverInTheManifestText() {
    // GameManifest::gpuTimers and debugLabels, appended last: a game that never heard of them gets neither a query pool nor a
    // new instance extension (the second reaches a shipped phone build's instance creation, which is why it is opt-in), and the
    // manifest's text, which a packaged game carries, is the same text with them set.
    GameManifest plain;
    CHECK_MSG(!plain.gpuTimers && !plain.debugLabels, "off by default");
    GameManifest asking;
    asking.isGame = true;
    asking.gpuTimers = true;
    asking.debugLabels = true;
    GameManifest quiet;
    quiet.isGame = true;
    CHECK_MSG(GameRuntime::Serialize(asking) == GameRuntime::Serialize(quiet), "the manifest's text carries neither");
    const GameManifest parsed = GameRuntime::Parse(GameRuntime::Serialize(asking));
    CHECK_MSG(!parsed.gpuTimers && !parsed.debugLabels, "and a parsed manifest has neither");
}

static void testThePerfAndWatcherFieldsAreOffByDefaultAndNeverInTheManifestText() {
    GameManifest plain;
    CHECK_MSG(!plain.perfOverlay && plain.perfLogSeconds == 0.0f && plain.assetWatching, "a game that never heard of them is unchanged");
    CHECK_MSG(!plain.assetWatchOverlays, "the overlay's hundreds of files are watched only when a game asks (S31)");
    GameManifest asking;
    asking.isGame = true;
    asking.perfOverlay = true;
    asking.perfLogSeconds = 5.0f;
    asking.assetWatching = false;
    asking.assetWatchOverlays = true;
    GameManifest quiet;
    quiet.isGame = true;
    CHECK_MSG(GameRuntime::Serialize(asking) == GameRuntime::Serialize(quiet), "the manifest's text carries none of them");
    const GameManifest reparsed = GameRuntime::Parse(GameRuntime::Serialize(asking));
    CHECK_MSG(!reparsed.perfOverlay && reparsed.perfLogSeconds == 0.0f && reparsed.assetWatching && !reparsed.assetWatchOverlays, "nor reads them back");
}

static void testTheVulkanMinimumIsOneTwoByDefaultAndClampedIntoZeroToTwo() {
    // Off the shelf the engine takes a Vulkan 1.2 GPU and nothing less: a game
    // that never heard of the setting behaves as it always did. A game that says
    // 1 gets 1.1 GPUs too and 0 any Vulkan GPU, and a number above 2 is clamped
    // rather than trusted (nothing asks for 1.3). Never in the manifest's text.
    const GameManifest plain;
    CHECK_EQ(plain.minimumVulkanMinor, 2u);
    CHECK_EQ(GameRuntime::ResolveVulkanMinor(plain), 2u);
    GameManifest wants11;
    wants11.minimumVulkanMinor = 1;
    CHECK_EQ(GameRuntime::ResolveVulkanMinor(wants11), 1u);
    wants11.minimumVulkanMinor = 0;
    CHECK_EQ(GameRuntime::ResolveVulkanMinor(wants11), 0u);
    wants11.minimumVulkanMinor = 3;
    CHECK_EQ(GameRuntime::ResolveVulkanMinor(wants11), 2u);
    wants11.minimumVulkanMinor = 4000000000u;
    CHECK_EQ(GameRuntime::ResolveVulkanMinor(wants11), 2u);

    GameManifest one;
    one.isGame = true;
    one.minimumVulkanMinor = 0;
    GameManifest two = one;
    two.minimumVulkanMinor = 2;
    CHECK_MSG(GameRuntime::Serialize(one) == GameRuntime::Serialize(two), "the manifest's text must not carry it");
    CHECK_MSG(GameRuntime::Parse(GameRuntime::Serialize(one)).minimumVulkanMinor == 2u, "nor read it back");
}

// WHERE THE SCREEN OVERLAY IS DRAWN (ScreenOverlay::Placement): into the picture by default, as it always was, and never
// in the manifest's text. And the perf log's size line names the window path only on a frame that took it.
static void testTheOverlayPlacementIsThePictureByDefaultAndNeverInTheManifestsText() {
    const GameManifest plain;
    CHECK_MSG(plain.screenOverlayPlacement == ScreenOverlay::Placement::Picture, "a game that never heard of it is unchanged");
    GameManifest asking;
    asking.isGame = true;
    asking.screenOverlayPlacement = ScreenOverlay::Placement::WindowWhenScaled;
    GameManifest quiet;
    quiet.isGame = true;
    CHECK_MSG(GameRuntime::Serialize(asking) == GameRuntime::Serialize(quiet), "the manifest's text carries no placement");
    CHECK_MSG(GameRuntime::Parse(GameRuntime::Serialize(asking)).screenOverlayPlacement == ScreenOverlay::Placement::Picture,
              "nor reads one back");
    asking.screenOverlayPlacement = ScreenOverlay::Placement::Window;
    CHECK_MSG(GameRuntime::Serialize(asking) == GameRuntime::Serialize(quiet), "whichever it is");

    PerfOverlay::Environment environment;
    environment.presentMode = "Mailbox";
    environment.windowWidth = 1340;
    environment.windowHeight = 800;
    environment.sceneWidth = 402;
    environment.sceneHeight = 240;
    environment.scale = 0.3f;
    PerfOverlay::Settings settings;
    settings.logSeconds = 1.0f;
    PerfOverlay overlay(settings);
    FramePerfSample sample;
    sample.frameSeconds = 0.020f;
    for (double t = 0.0; t < 1.5; t += sample.frameSeconds) overlay.Observe(sample, environment);
    const std::string before = overlay.BuildReport(environment);
    CHECK_MSG(before.find("Perf: ") != std::string::npos && before.find("hud window") == std::string::npos,
              "the size line as it always was while the overlay is in the picture");
    environment.overlayAtWindow = true;
    for (double t = 0.0; t < 1.5; t += sample.frameSeconds) overlay.Observe(sample, environment);
    CHECK_MSG(overlay.BuildReport(environment).find("Mailbox, hud window") != std::string::npos,
              "and it ends with the window path once the overlay is drawn there");
}

// What the audio engine says of itself is in the report and on the log line only when there is something to say (S34).
static void testTheAudioLinesJoinTheReportAndTheLogOnlyWhenThereAreSome() {
    PerfOverlay::Environment environment;
    environment.presentMode = "Fifo";
    environment.windowWidth = 640;
    environment.windowHeight = 360;
    environment.sceneWidth = 640;
    environment.sceneHeight = 360;
    PerfOverlay::Settings settings;
    settings.logSeconds = 1.0f;
    PerfOverlay overlay(settings);
    FramePerfSample sample;
    sample.frameSeconds = 0.020f;
    for (double t = 0.0; t < 1.5; t += sample.frameSeconds) overlay.Observe(sample, environment);
    const std::string before = overlay.BuildReport(environment);
    CHECK_MSG(before.find("Sound:") == std::string::npos && before.find("audio") == std::string::npos,
              "a game that has played no sound reads nothing of it");

    environment.audio = {"backend headless, 48000 Hz, 2 channel(s)", "beep.wav (Sfx) vol 1.00, 0.1 of 1.0 s"};
    environment.audioLine = "audio headless: 1 voices (peak 1), master 0.100, mix max 0.010 ms, underruns 0";
    const std::string with = overlay.BuildReport(environment);
    CHECK_MSG(with == before + "\nSound:\n  backend headless, 48000 Hz, 2 channel(s)\n  beep.wav (Sfx) vol 1.00, 0.1 of 1.0 s\n",
              "the Sound section is added to the end of the report and nothing before it moves, got\n" + with);
    environment.audio.clear();
    CHECK_MSG(overlay.BuildReport(environment) == before, "no lines, no section");

    environment.audio = {"one line"};
    for (double t = 0.0; t < 1.5; t += sample.frameSeconds) overlay.Observe(sample, environment);
    const std::string logged = overlay.BuildReport(environment);
    const std::string suffix = "Fifo, " + environment.audioLine + "\n";
    CHECK_MSG(logged.find(suffix) != std::string::npos, "the log line ends with the audio segment, got\n" + logged);
    environment.audioLine.clear();
    for (double t = 0.0; t < 1.5; t += sample.frameSeconds) overlay.Observe(sample, environment);
    const std::string after = overlay.BuildReport(environment);
    CHECK_MSG(after.rfind("Fifo\n") != std::string::npos && after.find("Fifo, \n") == std::string::npos,
              "and without one the line ends as it always did");
}

static void testTheInstanceAsksForOneZeroOnlyOfASystemThatSpeaksNothingElse() {
    // A Vulkan 1.0 loader (Android 8's) refuses an instance asking for anything
    // above 1.0; every later one accepts any version, and is asked for 1.2 as
    // the engine always asked.
    CHECK_EQ(GameRuntime::InstanceVulkanMinor(1, 0), 0u);
    CHECK_EQ(GameRuntime::InstanceVulkanMinor(1, 1), 2u);
    CHECK_EQ(GameRuntime::InstanceVulkanMinor(1, 2), 2u);
    CHECK_EQ(GameRuntime::InstanceVulkanMinor(1, 3), 2u);
    CHECK_EQ(GameRuntime::InstanceVulkanMinor(1, 4), 2u);
    CHECK_EQ(GameRuntime::InstanceVulkanMinor(2, 0), 2u);

    // The allocator is told the lower of what the GPU reports and what the
    // instance was asked for, capped at 2: a 1.2 or newer GPU behind a 1.2
    // instance gets what it always got; behind a 1.0 instance nothing above 1.0
    // may be used, whatever the GPU says.
    CHECK_EQ(GameRuntime::AllocatorVulkanMinor(0, 2), 0u);
    CHECK_EQ(GameRuntime::AllocatorVulkanMinor(1, 2), 1u);
    CHECK_EQ(GameRuntime::AllocatorVulkanMinor(2, 2), 2u);
    CHECK_EQ(GameRuntime::AllocatorVulkanMinor(3, 2), 2u);
    CHECK_EQ(GameRuntime::AllocatorVulkanMinor(4, 2), 2u);
    CHECK_EQ(GameRuntime::AllocatorVulkanMinor(1, 0), 0u);
    CHECK_EQ(GameRuntime::AllocatorVulkanMinor(3, 0), 0u);
    CHECK_EQ(GameRuntime::AllocatorVulkanMinor(0, 0), 0u);
}

static void testTheSceneLimitsAreNamedWhenShort() {
    // The scene layout asks the fragment stage for 7 storage buffers and 8
    // combined output resources; Vulkan guarantees 4 of each. Exactly enough
    // passes, one short is said in words that name the limit.
    CHECK_EQ(Supersonic::kSceneFragmentStorageBuffers, 7u);
    CHECK_EQ(Supersonic::kSceneFragmentOutputResources, 8u);
    CHECK_MSG(Supersonic::SceneLimitShortfall(7, 8).empty(), "exactly enough");
    CHECK_MSG(Supersonic::SceneLimitShortfall(35, 64).empty(), "more than enough");
    CHECK(Supersonic::SceneLimitShortfall(6, 64) == "allows 6 storage buffers in a shader stage, the game needs 7");
    CHECK(Supersonic::SceneLimitShortfall(4, 4) == "allows 4 storage buffers in a shader stage, the game needs 7");
    CHECK(Supersonic::SceneLimitShortfall(7, 7) == "allows 7 fragment output resources, the game needs 8");
    // The compact set asks 4 and 5.
    CHECK_EQ(Supersonic::kCompactFragmentStorageBuffers, 4u);
    CHECK_EQ(Supersonic::kCompactFragmentOutputResources, 5u);
    CHECK(Supersonic::SceneLimitShortfall(4, 5, true).empty());
    CHECK(Supersonic::SceneLimitShortfall(3, 64, true) == "allows 3 storage buffers in a shader stage, the game needs 4");
    CHECK(Supersonic::SceneLimitShortfall(4, 4, true) == "allows 4 fragment output resources, the game needs 5");
}

static void testTheGpuChosenAmongSeveral() {
    using Supersonic::ChooseDevice;
    using Supersonic::DeviceCandidate;
    // {suitable, discrete, reports 1.2 or newer, software}
    CHECK_EQ(ChooseDevice({}), -1);
    CHECK_EQ(ChooseDevice({{false, true, true}}), -1);
    // As the engine always chose among 1.2 GPUs: the first discrete one, else the first.
    CHECK_EQ(ChooseDevice({{true, false, true}, {true, true, true}, {true, true, true}}), 1);
    CHECK_EQ(ChooseDevice({{true, false, true}, {true, false, true}}), 0);
    // A game that takes older GPUs keeps a laptop's 1.2 integrated GPU over an old discrete one...
    CHECK_EQ(ChooseDevice({{true, true, false}, {true, false, true}}), 1);
    // ...and uses an old one where nothing newer is suitable, discrete first.
    CHECK_EQ(ChooseDevice({{true, false, false}, {true, true, false}}), 1);
    CHECK_EQ(ChooseDevice({{false, true, true}, {true, false, false}}), 1);
    // A software rasteriser comes after any real GPU, however new; alone, it is taken.
    CHECK_EQ(ChooseDevice({{true, false, true, true}, {true, false, false, false}}), 1);
    CHECK_EQ(ChooseDevice({{true, false, true, true}}), 0);
}

static void testTheSceneSetAGpuGets() {
    using Supersonic::ChooseSceneSet;
    using Supersonic::SceneSet;
    // Arguments: storage buffers, combined outputs, compact allowed, below 1.1, compact asked.
    // A GPU that covers the full set gets it, whatever the game allows and whatever its version.
    for (const bool allowed : {false, true}) {
        for (const bool old : {false, true}) {
            CHECK(ChooseSceneSet(35, 64, allowed, old, false).set == SceneSet::Full);
            CHECK(ChooseSceneSet(7, 8, allowed, old, false).set == SceneSet::Full);
        }
    }
    // Short of it (an old Mali or Adreno: 4 and 12 or 72): the compact set where the game allows, on any version.
    for (const bool old : {false, true}) {
        CHECK(ChooseSceneSet(4, 12, true, old, false).set == SceneSet::Compact);
        CHECK(ChooseSceneSet(6, 8, true, old, false).set == SceneSet::Compact);
    }
    // Where the game does not allow it: a 1.0 GPU is refused with the full set's reason, a newer one keeps the full set, as before.
    const auto refused = ChooseSceneSet(4, 12, false, true, false);
    CHECK(refused.set == SceneSet::Refused);
    CHECK(refused.shortfall == "allows 4 storage buffers in a shader stage, the game needs 7");
    const auto kept = ChooseSceneSet(4, 12, false, false, false);
    CHECK(kept.set == SceneSet::Full);
    CHECK_MSG(!kept.shortfall.empty(), "and says why it is short");
    // Short of the compact set too: refused below 1.1 with the compact set's reason, kept as before from 1.1.
    const auto tiny = ChooseSceneSet(4, 4, true, true, false);
    CHECK(tiny.set == SceneSet::Refused);
    CHECK(tiny.shortfall == "allows 4 fragment output resources, the game needs 5");
    CHECK(ChooseSceneSet(4, 4, true, false, false).set == SceneSet::Full);
    // Asked on a GPU that needs none: the compact set where it covers it.
    CHECK(ChooseSceneSet(35, 64, false, false, true).set == SceneSet::Compact);
    CHECK(ChooseSceneSet(3, 64, true, false, true).set == SceneSet::Full);

    const GameManifest plain;
    CHECK_MSG(!plain.compactSceneForOldGpus, "off unless a game says every draw of its is unlit");
    GameManifest one;
    one.isGame = true;
    one.compactSceneForOldGpus = true;
    CHECK_MSG(!GameRuntime::Parse(GameRuntime::Serialize(one)).compactSceneForOldGpus, "never in the manifest's text");
}

static std::string ReadWhole(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// The lines of `text` that mention `needle`, without their line ends.
static std::vector<std::string> LinesWith(const std::string& text, const std::string& needle) {
    std::vector<std::string> lines;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find(needle) != std::string::npos) lines.push_back(line);
    }
    return lines;
}

static void testTheFileLogCarriesElapsedTimeOnlyWhenAsked() {
    // The form: seconds with milliseconds, a plus sign, an s. A clock that ran
    // backwards is not a negative time in a log.
    CHECK(Log::FormatElapsed(0.0) == "+0.000s");
    CHECK(Log::FormatElapsed(1.2345) == "+1.234s" || Log::FormatElapsed(1.2345) == "+1.235s");
    CHECK(Log::FormatElapsed(12.0) == "+12.000s");
    CHECK(Log::FormatElapsed(3725.5) == "+3725.500s");
    CHECK(Log::FormatElapsed(-4.0) == "+0.000s");

    namespace fs = std::filesystem;
    std::error_code ec;
    // A name of its own: two runs of this suite at once must not share a sink.
    std::random_device entropy;
    const fs::path file = fs::temp_directory_path(ec) /
                          ("supersonic_test_log_elapsed_" + std::to_string(entropy()) + ".txt");
    CHECK(Log::SetFileSink(file.string()));

    // Off, the default: the line is what it always was, byte for byte.
    Log::SetElapsedTimestamps(false);
    Log::Submit(Log::Level::Info, "Probe", "plain");
    // On: the time sits between the level and the category, so the prefix a
    // reader greps for ("INFO [Probe]") still finds a line by its category.
    Log::SetElapsedTimestamps(true);
    Log::Submit(Log::Level::Warning, "Probe", "stamped one");
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    Log::Submit(Log::Level::Warning, "Probe", "stamped two");
    Log::SetElapsedTimestamps(false);
    Log::Submit(Log::Level::Error, "Probe", "plain again");
    Log::CloseFileSink();

    const std::string text = ReadWhole(file);
    fs::remove(file, ec);
    const std::vector<std::string> lines = LinesWith(text, "[Probe]");
    CHECK_MSG(lines.size() == 4, "four lines were logged, got " + std::to_string(lines.size()));
    if (lines.size() == 4) {
        CHECK_MSG(lines[0] == "INFO [Probe] plain", "off is the old form: " + lines[0]);
        CHECK_MSG(lines[3] == "ERROR [Probe] plain again", "off again is the old form: " + lines[3]);

        // On adds the elapsed time after the level; and it is the clock's: seconds,
        // never negative, and later in the second line by about the time slept.
        const std::regex stamped(R"(WARN \+([0-9]+\.[0-9]{3})s \[Probe\] (stamped (?:one|two)))");
        std::smatch first;
        std::smatch second;
        CHECK_MSG(std::regex_match(lines[1], first, stamped), "on adds the elapsed time: " + lines[1]);
        CHECK_MSG(std::regex_match(lines[2], second, stamped), "and on every line: " + lines[2]);
        if (first.size() == 3 && second.size() == 3) {
            const double t1 = std::stod(first[1]);
            const double t2 = std::stod(second[1]);
            CHECK_MSG(t1 >= 0.0, "a time since the first line is never negative");
            CHECK_MSG(t2 - t1 >= 0.04, "80 ms apart is at least 40 ms apart in the log (lower bound only)");
            CHECK_MSG(t2 < 3600.0, "and in seconds, not milliseconds or an epoch");
        }
    }

    // The console and the in-memory buffer are not stamped: the editor's panel
    // has a column of its own, and the console is read live.
    const std::vector<Log::Entry> entries = Log::Snapshot();
    bool sawStamped = false;
    for (const Log::Entry& entry : entries) {
        if (entry.category == "Probe" && entry.message == "stamped one") sawStamped = true;
        if (entry.category == "Probe") {
            CHECK_MSG(entry.message.empty() || entry.message[0] != '+', "a buffered message is stamped: " + entry.message);
        }
    }
    CHECK_MSG(sawStamped, "the buffer holds the message as it was written, unstamped");
}

static void testHidingTheCursorIsTheSameRequestInputArbitrates() {
    // Through Input and nowhere else, so the editor's hold on the pointer and
    // a window without focus still veto it. And a locked pointer is left
    // locked either way: hiding the cursor must not end a mouse-look.
    StandInWindow window;

    Input::SetCursorMode(CursorMode::Normal);
    window.SetCursorVisible(false);
    CHECK(Input::RequestedCursorMode() == CursorMode::Hidden);
    window.SetCursorVisible(true);
    CHECK(Input::RequestedCursorMode() == CursorMode::Normal);

    Input::SetCursorMode(CursorMode::Locked);
    window.SetCursorVisible(false);
    CHECK_MSG(Input::RequestedCursorMode() == CursorMode::Locked, "hiding leaves a lock alone");
    window.SetCursorVisible(true);
    CHECK_MSG(Input::RequestedCursorMode() == CursorMode::Locked, "and so does showing");

    CHECK_MSG(!window.Pending().Any(), "the pointer is not a window request");
    Input::SetCursorMode(CursorMode::Normal);
}

static void testTheModesAMenuListsAreTheTrueColourOnesOnceEach() {
    using Mode = WindowControl::VideoMode;
    const std::vector<Mode> reported = {
        {1920, 1080, 8, 8, 8, 60},
        {800, 600, 5, 6, 5, 60},     // 16-bit: dropped
        {1280, 720, 8, 8, 8, 60},
        {1920, 1080, 8, 8, 8, 60},   // listed twice by the platform
        {1920, 1080, 8, 8, 8, 144},
        {1280, 1024, 8, 8, 8, 60},
        {1280, 720, 5, 6, 5, 60},    // 16-bit twin of a kept mode
        {0, 0, 8, 8, 8, 60},         // nothing
    };

    const std::vector<DisplayMode> modes = WindowControl::SelectDisplayModes(reported);
    const std::vector<DisplayMode> expected = {
        {1280, 720, 60}, {1280, 1024, 60}, {1920, 1080, 60}, {1920, 1080, 144}};
    CHECK_EQ(modes.size(), expected.size());
    CHECK_MSG(modes == expected, "smallest first, then by rate, each once");
    CHECK(WindowControl::SelectDisplayModes({}).empty());
}

static void testAWindowGoesFullscreenOnTheMonitorHoldingMostOfIt() {
    using Rect = WindowControl::ScreenRect;
    // A 1080p screen, a 1440p one to its right, and one to the left of the
    // primary, which is where negative desktop coordinates come from.
    const std::vector<Rect> monitors = {
        {0, 0, 1920, 1080}, {1920, 0, 2560, 1440}, {-1920, 0, 1920, 1080}};

    CHECK_EQ(WindowControl::MonitorUnder({100, 100, 800, 600}, monitors), 0);

    // Straddling: 120 columns on the first, 680 on the second.
    CHECK_EQ(WindowControl::MonitorUnder({1800, 100, 800, 600}, monitors), 1);

    CHECK_EQ(WindowControl::MonitorUnder({-1000, 200, 800, 600}, monitors), 2);

    // Split exactly in half: the first, not whichever was looked at last.
    CHECK_EQ(WindowControl::MonitorUnder({1520, 100, 800, 600}, monitors), 0);

    // Off every screen: nobody's, and the caller takes the primary.
    CHECK_EQ(WindowControl::MonitorUnder({-9000, -9000, 100, 100}, monitors), -1);
    CHECK_EQ(WindowControl::MonitorUnder({100, 100, 800, 600}, {}), -1);

    // Touching an edge is not overlapping it.
    CHECK_EQ(WindowControl::MonitorUnder({1920, 1440, 100, 100}, monitors), -1);
}

// WHERE A GAME'S ENGINE FILES COME FROM: ChooseAssetRoot, asked of made-up
// directories. The filesystem is never touched - the predicate is a set - so
// these hold on any machine and move nobody's working directory.
namespace {

namespace fs = std::filesystem;

// The candidates a game in its own repository sees: its executable deep in the
// game's build tree, launched from the game's root, and the engine checkout
// the build named.
const fs::path kExecutable = fs::path("/repos/game/build/game");
const fs::path kGameRoot = fs::path("/repos/game");
const fs::path kEngineRoot = fs::path("/repos/game/engine");

struct Layout {
    std::set<fs::path> holding;
    std::vector<fs::path> asked;

    std::function<bool(const fs::path&)> Predicate() {
        return [this](const fs::path& candidate) {
            asked.push_back(candidate);
            return holding.count(candidate) > 0;
        };
    }
};

bool Asked(const Layout& layout, const fs::path& candidate) {
    for (const fs::path& p : layout.asked) {
        if (p == candidate) return true;
    }
    return false;
}

} // namespace

static void testAPackagedFolderOutranksEverything() {
    // Rule 1. A packaged copy of a game that was built against a checkout still
    // carries that checkout's path; it must use its own folder, or it would go
    // looking for its shaders in somebody's source tree.
    Layout layout;
    layout.holding = {kExecutable, kGameRoot, kEngineRoot};
    const AssetRootChoice choice =
        ChooseAssetRoot(kExecutable, kGameRoot, kEngineRoot, layout.Predicate());
    CHECK(choice.source == AssetRootSource::PackagedFolder);
    CHECK(choice.root == kExecutable);

    Layout packagedOnly;
    packagedOnly.holding = {kExecutable, kEngineRoot};
    const AssetRootChoice packaged =
        ChooseAssetRoot(kExecutable, kGameRoot, kEngineRoot, packagedOnly.Predicate());
    CHECK_MSG(packaged.source == AssetRootSource::PackagedFolder,
              "the configured root must never outrank the executable's own folder");
}

static void testARunFromTheEnginesRootIsLeftAsItWas() {
    // Rule 2, and the one that keeps every existing run identical: a game run
    // from a directory that holds the engine's files resolves from it, and the
    // configured root is not even asked about.
    Layout layout;
    layout.holding = {kGameRoot, kEngineRoot};
    const AssetRootChoice choice =
        ChooseAssetRoot(kExecutable, kGameRoot, kEngineRoot, layout.Predicate());
    CHECK(choice.source == AssetRootSource::WorkingDirectory);
    CHECK_MSG(choice.root.native() == kGameRoot.native(),
              "the working directory must come back exactly as it was given");
    CHECK_MSG(!Asked(layout, kEngineRoot),
              "a working directory that holds the files must decide on its own");
}

static void testAGameInItsOwnRepositoryFindsTheEngine() {
    // Rule 3: launched from the game's root, which has no assets/shaders, the
    // game resolves from the engine checkout its build named - wherever it was
    // launched from.
    Layout layout;
    layout.holding = {kEngineRoot};
    const AssetRootChoice choice =
        ChooseAssetRoot(kExecutable, kGameRoot, kEngineRoot, layout.Predicate());
    CHECK(choice.source == AssetRootSource::ConfiguredRoot);
    CHECK(choice.root == kEngineRoot);

    const fs::path elsewhere = fs::path("/tmp/anywhere");
    const AssetRootChoice fromElsewhere =
        ChooseAssetRoot(kExecutable, elsewhere, kEngineRoot, layout.Predicate());
    CHECK(fromElsewhere.source == AssetRootSource::ConfiguredRoot);
    CHECK(fromElsewhere.root == kEngineRoot);
}

static void testARootWithoutTheFilesIsNoRoot() {
    // A configured root that does not hold the shaders - a checkout moved or
    // deleted since the build - is passed over, and the run fails on its first
    // .spv from the working directory, exactly as a run with no engine files
    // always has.
    Layout layout;
    const AssetRootChoice choice =
        ChooseAssetRoot(kExecutable, kGameRoot, kEngineRoot, layout.Predicate());
    CHECK(choice.source == AssetRootSource::Unresolved);
    CHECK(choice.root.native() == kGameRoot.native());
    CHECK(Asked(layout, kEngineRoot));
}

static void testMountedSourcesAreARootOnlyWhenNoFolderIs() {
    // Rule 4 (HU12): with no directory holding the files and mounts that do, the root the caller names for them; a folder that holds them still wins, and with no mounts
    // (no root named) the answer is Unresolved as it was.
    const fs::path mounted = fs::path("/data/app/files");
    Layout none;
    const AssetRootChoice choice = ChooseAssetRoot(kExecutable, kGameRoot, kEngineRoot, none.Predicate(), mounted);
    CHECK(choice.source == AssetRootSource::MountedSources);
    CHECK(choice.root == mounted);
    CHECK(ChooseAssetRoot(kExecutable, kGameRoot, kEngineRoot, none.Predicate(), fs::path{}).source == AssetRootSource::Unresolved);

    for (const fs::path& holder : {kExecutable, kGameRoot, kEngineRoot}) {
        Layout layout;
        layout.holding = {holder};
        const AssetRootChoice found = ChooseAssetRoot(kExecutable, kGameRoot, kEngineRoot, layout.Predicate(), mounted);
        CHECK_MSG(found.source != AssetRootSource::MountedSources && found.root == holder, "a folder that holds them wins: " + holder.string());
    }
}

static void testTheEnginesOwnBuildNamesNoRoot() {
    // The engine built for itself bakes no root. With none, there is no third
    // rule: nothing is asked about an empty path, which would otherwise be a
    // question about the filesystem root, and the answer is the working
    // directory, as it was before the rule existed.
    Layout layout;
    const AssetRootChoice choice =
        ChooseAssetRoot(kExecutable, kGameRoot, fs::path{}, layout.Predicate());
    CHECK(choice.source == AssetRootSource::Unresolved);
    CHECK(choice.root.native() == kGameRoot.native());
    CHECK_MSG(!Asked(layout, fs::path{}), "an empty root must never be asked about");

    Layout unknownExecutable;
    unknownExecutable.holding = {kGameRoot};
    const AssetRootChoice fromRoot =
        ChooseAssetRoot(fs::path{}, kGameRoot, fs::path{}, unknownExecutable.Predicate());
    CHECK(fromRoot.source == AssetRootSource::WorkingDirectory);
    CHECK_MSG(!Asked(unknownExecutable, fs::path{}),
              "an unknown executable directory must not become the filesystem root");

    CHECK(!HoldsEngineAssets(fs::path{}));
}

// ---- S9: the present mode a game chooses, and the frame limiter -------------------------------------------------------------
//
// Pure decisions, held without a device (core/PresentChoice.hpp, core/FramePacer.hpp). The swapchain that acts on the first
// and the sleep that acts on the second are a window's and a clock's, and are run by the scripted checks and the laptops.

static bool offers(const std::vector<PresentMode>& list, PresentMode mode) {
    return std::find(list.begin(), list.end(), mode) != list.end();
}

static void testChoosePresentModeKeepsAutoExactlyAsItWas() {
    // VulkanSwapchain.cpp's chooseSwapPresentMode as it was before S9, copied: Mailbox if the surface lists it, else FIFO,
    // which the spec guarantees. Auto is "today", for every surface a driver could report.
    const auto oldRule = [](const std::vector<PresentMode>& offered) {
        for (const PresentMode mode : offered) {
            if (mode == PresentMode::Mailbox) return PresentMode::Mailbox;
        }
        return PresentMode::Fifo;
    };

    const PresentMode optional[3] = {PresentMode::Immediate, PresentMode::Mailbox, PresentMode::FifoRelaxed};
    for (int subset = 0; subset < 8; ++subset) {
        std::vector<PresentMode> offered = {PresentMode::Fifo};
        for (int bit = 0; bit < 3; ++bit) {
            if ((subset & (1 << bit)) != 0) offered.push_back(optional[bit]);
        }
        // Both orders: a driver lists the modes in whatever order it likes.
        std::vector<PresentMode> reversed(offered.rbegin(), offered.rend());
        const std::string where = "subset " + std::to_string(subset);

        for (const std::vector<PresentMode>* list : {&offered, &reversed}) {
            const PresentChoice autoChoice = ChoosePresentMode(PresentPreference::Auto, *list);
            CHECK_MSG(autoChoice.mode == oldRule(*list), "Auto is the old rule, " + where);
            CHECK_MSG(autoChoice.asked, "Auto is never a fallback: its own rule is Mailbox else FIFO, " + where);

            const PresentChoice vsync = ChoosePresentMode(PresentPreference::Vsync, *list);
            CHECK_MSG(vsync.mode == PresentMode::Fifo && vsync.asked, "Vsync is FIFO, which every surface lists, " + where);

            const PresentChoice adaptive = ChoosePresentMode(PresentPreference::Adaptive, *list);
            const bool relaxed = offers(*list, PresentMode::FifoRelaxed);
            CHECK_MSG(adaptive.mode == (relaxed ? PresentMode::FifoRelaxed : PresentMode::Fifo),
                      "Adaptive is FIFO-relaxed else FIFO, " + where);
            CHECK_MSG(adaptive.asked == relaxed, "Adaptive fell back exactly when FIFO-relaxed is missing, " + where);

            const PresentChoice uncapped = ChoosePresentMode(PresentPreference::Uncapped, *list);
            const PresentMode wantUncapped = offers(*list, PresentMode::Immediate)   ? PresentMode::Immediate
                                             : offers(*list, PresentMode::Mailbox) ? PresentMode::Mailbox
                                                                                   : PresentMode::Fifo;
            CHECK_MSG(uncapped.mode == wantUncapped, "Uncapped is Immediate, then Mailbox, then FIFO, " + where);
            CHECK_MSG(uncapped.asked == offers(*list, PresentMode::Immediate),
                      "Uncapped fell back exactly when Immediate is missing, " + where);
        }
    }

    // An empty list is a driver that listed nothing, which the specification forbids: FIFO is what it guarantees.
    const std::vector<PresentMode> none;
    CHECK(ChoosePresentMode(PresentPreference::Auto, none).mode == PresentMode::Fifo);
    CHECK(ChoosePresentMode(PresentPreference::Vsync, none).mode == PresentMode::Fifo);
    CHECK(ChoosePresentMode(PresentPreference::Adaptive, none).mode == PresentMode::Fifo);
    CHECK(ChoosePresentMode(PresentPreference::Uncapped, none).mode == PresentMode::Fifo);
    CHECK_MSG(ChoosePresentMode(PresentPreference::Auto, none).asked && ChoosePresentMode(PresentPreference::Vsync, none).asked,
              "and the two preferences that are FIFO ask for nothing else");
    CHECK_MSG(!ChoosePresentMode(PresentPreference::Adaptive, none).asked && !ChoosePresentMode(PresentPreference::Uncapped, none).asked,
              "while the other two fell back");

    // The spelling is vk::to_string's: SupersonicApp compares the swapchain's name with "Fifo" and "FifoRelaxed" to decide whether
    // the display paces the loop, so a rename here would silently turn the controller's paced-loop rule off.
    CHECK(std::string(PresentModeName(PresentMode::Immediate)) == "Immediate");
    CHECK(std::string(PresentModeName(PresentMode::Mailbox)) == "Mailbox");
    CHECK(std::string(PresentModeName(PresentMode::Fifo)) == "Fifo");
    CHECK(std::string(PresentModeName(PresentMode::FifoRelaxed)) == "FifoRelaxed");

    // The flag's words, both ways.
    const std::pair<const char*, PresentPreference> words[] = {{"auto", PresentPreference::Auto},
                                                                {"vsync", PresentPreference::Vsync},
                                                                {"adaptive", PresentPreference::Adaptive},
                                                                {"uncapped", PresentPreference::Uncapped}};
    for (const auto& [word, preference] : words) {
        PresentPreference parsed = PresentPreference::Auto;
        CHECK_MSG(ParsePresentPreference(word, parsed) && parsed == preference, std::string("parses ") + word);
        CHECK_MSG(std::string(PresentPreferenceName(preference)) == word, std::string("names ") + word);
    }
    PresentPreference untouched = PresentPreference::Vsync;
    CHECK_MSG(!ParsePresentPreference("Vsync", untouched) && !ParsePresentPreference("", untouched) &&
                  !ParsePresentPreference("mailbox", untouched) && untouched == PresentPreference::Vsync,
              "an unknown or differently spelled word is refused and leaves the answer alone");
}

static void testAPresentRequestRebuildsOnlyWhenThePreferenceChanges() {
    // THE FAULT THIS HOLDS OUT: a setter that rebuilt the swapchain on every call. DrawFrame returns without drawing in the frame
    // it rebuilds in, and both live games call WindowControl setters every frame in places, so a game re-asking each frame would
    // see a frozen picture. PresentSwitch is the state that makes a request equal to what is in force cost nothing; the frame
    // loop below is what the renderer does with it: build when something is owed, and say so.
    const auto frames = [](auto& state, PresentPreference ask, int count) {
        int builds = 0;
        for (int frame = 0; frame < count; ++frame) {
            state.Request(ask);
            if (state.Owed()) {
                ++builds;
                state.Built();
            }
        }
        return builds;
    };

    PresentSwitch inForce(PresentPreference::Auto);
    CHECK_MSG(!inForce.Owed() && inForce.Wanted() == PresentPreference::Auto, "a swapchain built as asked owes nothing");
    CHECK_EQ(frames(inForce, PresentPreference::Auto, 600), 0);

    CHECK_EQ(frames(inForce, PresentPreference::Vsync, 600), 1);
    CHECK_MSG(inForce.Wanted() == PresentPreference::Vsync && !inForce.Owed(), "600 identical requests for another mode: one build");
    CHECK_EQ(frames(inForce, PresentPreference::Vsync, 600), 0);

    // Asked for and not yet built: owed, and then not.
    PresentSwitch pending(PresentPreference::Auto);
    pending.Request(PresentPreference::Uncapped);
    CHECK_MSG(pending.Owed() && pending.Wanted() == PresentPreference::Uncapped, "a different request is owed until a build");
    pending.Request(PresentPreference::Uncapped);
    CHECK_MSG(pending.Owed(), "and asking again does not owe it twice");
    pending.Built();
    CHECK_MSG(!pending.Owed(), "Built() pays it");

    // A then B then A before the build: back where it was, nothing to do.
    PresentSwitch flicker(PresentPreference::Vsync);
    flicker.Request(PresentPreference::Uncapped);
    flicker.Request(PresentPreference::Adaptive);
    flicker.Request(PresentPreference::Vsync);
    CHECK_MSG(!flicker.Owed(), "A, B, A between two builds owes none");

    // Two preferences are two requests even where the surface answers the same mode for both: Auto to Vsync on a surface that offers
    // only FIFO is still a rebuild, which is what keeps lavapipe (a software surface that offers little) exercising one.
    const std::vector<PresentMode> fifoOnly = {PresentMode::Fifo};
    CHECK(ChoosePresentMode(PresentPreference::Auto, fifoOnly).mode == ChoosePresentMode(PresentPreference::Vsync, fifoOnly).mode);
    PresentSwitch lavapipe(PresentPreference::Auto);
    lavapipe.Request(PresentPreference::Vsync);
    CHECK_MSG(lavapipe.Owed(), "Auto to Vsync is owed even when both are FIFO");

    // The control for the frame loop above, which has to be able to fail: the SAME loop run against the fault the case holds out,
    // a setter that owes a build on every call whether or not anything changed. It must count one build per call where
    // PresentSwitch, asked the same thing, counts none - a loop that could not tell the two apart would pass a setter that
    // rebuilt every frame.
    struct RebuildsOnEveryCall {
        PresentPreference wanted;
        bool owed{false};
        void Request(PresentPreference ask) {
            wanted = ask;
            owed = true;
        }
        bool Owed() const { return owed; }
        void Built() { owed = false; }
    };
    RebuildsOnEveryCall everyCall{PresentPreference::Vsync};
    PresentSwitch perChange(PresentPreference::Vsync);
    CHECK_EQ(frames(everyCall, PresentPreference::Vsync, 600), 600);
    CHECK_EQ(frames(perChange, PresentPreference::Vsync, 600), 0);
}

static bool nearlyD(double a, double b, double epsilon = 1e-9) { return std::fabs(a - b) <= epsilon; }

// A frame late by less than one interval keeps the schedule: the next wait is that much shorter and the rate holds. Only a frame
// later than that starts the schedule again (the hitch above).
static void testTheFramePacerRepaysAFrameThatIsLessThanAnIntervalLate() {
    constexpr double kPeriod = 1.0 / 30.0;
    FramePacer pacer;
    pacer.SetLimit(30);
    double now = 0.0;
    const auto frame = [&](double work) {
        now += work;
        const double wait = pacer.SecondsToWait(now);
        now += wait;
        return wait;
    };
    frame(0.005);
    const double start = now;
    CHECK_MSG(frame(0.040) == 0.0, "a frame 6.7 ms over its period waits for nothing");
    const double wait = frame(0.005);
    CHECK_MSG(nearlyD(wait, 2.0 * kPeriod - 0.045, 1e-9), "and the next wait is that much shorter: waited " + std::to_string(wait));
    CHECK_MSG(nearlyD(now - start, 2.0 * kPeriod, 1e-9), "back on the schedule after two frames");

    // Frames of 40 and 20 ms by turns average the period, so the loop holds its 30: it did 27.3 when each late frame respaced.
    FramePacer mixed;
    mixed.SetLimit(30);
    now = 0.0;
    mixed.SecondsToWait(now);
    for (int i = 0; i < 100; ++i) {
        now += i % 2 == 0 ? 0.040 : 0.020;
        now += mixed.SecondsToWait(now);
    }
    CHECK_MSG(nearlyD(now, 100.0 * kPeriod, 1e-9), "100 frames in " + std::to_string(now) + " s");
}

static void testTheFramePacerNeverRunsAheadOfItsLimitAndDoesNotBurst() {
    constexpr double kInterval = 1.0 / 60.0;

    // 600 frames of seeded work from 0 to 0.9 of the interval, with an ideal sleeper: the waits the pacer asks for are the waits
    // taken, to the bit. The last frame ends no earlier than 599 intervals after the first (the limit holds) and no later than
    // one interval past that (no drift, however the work varied).
    FramePacer pacer;
    pacer.SetLimit(60);
    double now = 1000.0;
    pacer.Reset(now);
    std::uint64_t seed = 0x9E3779B97F4A7C15ull;
    const auto unit = [&seed] {
        seed = seed * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<double>(seed >> 11) / 9007199254740992.0;
    };
    double first = 0.0;
    double longest = 0.0;
    bool everyWaitInRange = true;
    for (int frame = 0; frame < 600; ++frame) {
        now += unit() * 0.9 * kInterval;   // the frame's work
        const double wait = pacer.SecondsToWait(now);
        if (frame == 0) {
            CHECK_MSG(wait == 0.0, "the first call waits for nothing: there is no frame before it to space it from");
            first = now;
        }
        if (!(wait >= 0.0 && wait <= kInterval + 1e-12)) everyWaitInRange = false;
        longest = std::max(longest, wait);
        now += wait;
        pacer.NoteSlept(wait);
    }
    CHECK_MSG(everyWaitInRange, "every wait lies between 0 and one interval");
    CHECK_MSG(longest > 0.1 * kInterval, "and the waits were real (a pacer that never waited would pass the line above)");
    const double span = now - first;
    CHECK_MSG(span >= 599.0 * kInterval - 1e-9, "600 frames take at least 599 intervals: " + std::to_string(span));
    CHECK_MSG(span - 599.0 * kInterval < kInterval, "and do not drift past it by an interval: " + std::to_string(span - 599.0 * kInterval));

    // A hitch of five intervals, then ordinary frames of a fifth of an interval. The late frame is not waited for and does not
    // owe the intervals it lost: a pacer that kept its old schedule would then run the next four frames back to back (waits of
    // 0, a burst of speed that is no limit at all), where this one spaces them from the frame that ran late.
    FramePacer burst;
    burst.SetLimit(60);
    double t = 50.0;
    burst.Reset(t);
    for (int frame = 0; frame < 20; ++frame) {
        t += 0.2 * kInterval;
        const double wait = burst.SecondsToWait(t);
        t += wait;
        burst.NoteSlept(wait);
    }
    t += 5.0 * kInterval;
    CHECK_MSG(burst.SecondsToWait(t) == 0.0, "a frame five intervals long is not waited for");
    burst.NoteSlept(0.0);
    for (int frame = 0; frame < 10; ++frame) {
        t += 0.2 * kInterval;
        const double wait = burst.SecondsToWait(t);
        CHECK_MSG(nearlyD(wait, 0.8 * kInterval, 1e-9),
                  "after the hitch each frame is still spaced a full interval: waited " + std::to_string(wait));
        t += wait;
        burst.NoteSlept(wait);
    }

    // Off is off: no wait, whatever the frames do, and no schedule is kept.
    FramePacer off;
    double u = 7.0;
    off.Reset(u);
    for (int frame = 0; frame < 50; ++frame) {
        u += 0.001 * frame;
        CHECK_MSG(off.SecondsToWait(u) == 0.0, "a limit of 0 never waits");
    }
    off.SetLimit(60);
    CHECK_MSG(off.SecondsToWait(u) == 0.0, "turned on, the first call waits for nothing");
    CHECK_MSG(off.SecondsToWait(u + 0.001) > 0.0, "and the next one is spaced from it");
    off.SetLimit(30);
    CHECK_MSG(off.SecondsToWait(u + 5.0) == 0.0, "a new limit starts a new schedule: its first call waits for nothing");
    CHECK_MSG(nearlyD(off.SecondsToWait(u + 5.0 + 0.010), 1.0 / 30.0 - 0.010, 1e-9), "and spaces the next at the new interval");

    // The range a limit may take, and what the pacer does with one it was not meant to be given.
    CHECK(FramePacer::IsValidLimit(0) && FramePacer::IsValidLimit(15) && FramePacer::IsValidLimit(1000));
    CHECK(!FramePacer::IsValidLimit(1) && !FramePacer::IsValidLimit(14) && !FramePacer::IsValidLimit(1001));
    CHECK_EQ(kMinFrameLimit, 15u);
    CHECK_EQ(kMaxFrameLimit, 1000u);
    FramePacer odd;
    odd.SetLimit(14);
    CHECK_MSG(odd.Limit() == 0, "a limit outside the range is no limit (the setters refuse it with a message before it gets here)");
    odd.SetLimit(1001);
    CHECK(odd.Limit() == 0);
    odd.SetLimit(144);
    CHECK_MSG(odd.Limit() == 144 && nearlyD(odd.Interval(), 1.0 / 144.0), "a valid one is kept and its interval is 1/limit");

    // GUARD: how early to stop sleeping and start spinning, from what sleeping was measured to overshoot.
    const std::vector<double> sixTenths(8, 0.0006);
    const double guardFast = FramePacer::GuardSeconds(sixTenths);
    CHECK_MSG(nearlyD(guardFast, 0.00095, 1e-9), "1.25 x the median overshoot + 0.2 ms: " + std::to_string(guardFast));
    CHECK_MSG(!FramePacer::SpinOnly(guardFast, kInterval), "a sleep that overshoots by 0.6 ms is worth trusting at 60 Hz");

    const std::vector<double> stockWindows(8, 0.015);
    const double guardSlow = FramePacer::GuardSeconds(stockWindows);
    CHECK_MSG(guardSlow > kInterval, "a 15 ms overshoot (the stock Windows tick) is not capped at a few ms: " + std::to_string(guardSlow));
    CHECK_MSG(FramePacer::SpinOnly(guardSlow, kInterval), "so the whole wait is a spin");

    CHECK_MSG(nearlyD(FramePacer::GuardSeconds({}), 0.0003), "never below 0.3 ms, with nothing measured");
    CHECK_MSG(nearlyD(FramePacer::GuardSeconds(std::vector<double>(8, 0.0)), 0.0003), "nor with a clock that overshot nothing");
    CHECK_MSG(nearlyD(FramePacer::GuardSeconds(std::vector<double>(8, -0.001)), 0.0003), "a negative reading is noise, not a negative guard");
    std::vector<double> oneOutlier(7, 0.0005);
    oneOutlier.push_back(0.050);
    CHECK_MSG(nearlyD(FramePacer::GuardSeconds(oneOutlier), 1.25 * 0.0005 + 0.0002, 1e-9),
              "the median, not the mean: one bad sleep does not turn spinning on");
    CHECK_MSG(FramePacer::SpinOnly(FramePacer::GuardSeconds(sixTenths), 1.0 / 1000.0),
              "at 1000 Hz the same 0.6 ms overshoot is most of the interval: spin");
    CHECK_MSG(FramePacer::SpinOnly(0.9 * kInterval, kInterval) && !FramePacer::SpinOnly(0.89 * kInterval, kInterval),
              "the line is 0.9 of the interval");

    // WHAT PART OF A WAIT IS SLEPT: all of it but the guard, and none where the guard is the whole wait or sleeping is not trusted.
    CHECK(nearlyD(FramePacer::SleepSeconds(0.010, 0.001, false), 0.009));
    CHECK(FramePacer::SleepSeconds(0.0005, 0.001, false) == 0.0);
    CHECK(FramePacer::SleepSeconds(0.010, 0.001, true) == 0.0);
    CHECK(FramePacer::SleepSeconds(0.0, 0.001, false) == 0.0);
}

static void testPresentAndLimitRequestsLatchBesideTheWindowOnes() {
    // The present mode and the frame limit are asked of the window control like a fullscreen request and latched like one (the
    // last before the frame wins), but in a SECOND latch, and with no new virtual: both live games subclass WindowControl in their
    // suites and override exactly the four pure ones, so a fifth would not compile for them. StandInWindow is the class every
    // case above uses, UNCHANGED: that this file still compiles is the proof.
    StandInWindow window;
    CHECK_MSG(!window.PendingPresent().Any(), "nothing is asked for at first");
    CHECK_MSG(window.RequestedPresentPreference() == PresentPreference::Auto && window.FrameRateLimit() == 0,
              "and what a game reads back is today's: Auto, no limit");
    CHECK_MSG(window.PresentModeInForce().empty() && window.PresentModesOffered().empty(),
              "what is in force is not known until the app reports it: empty, not a guess");

    window.SetPresentPreference(PresentPreference::Uncapped);
    CHECK(window.SetFrameRateLimit(60));
    CHECK_MSG(window.PendingPresent().Any() && window.PendingPresent().setPreference && window.PendingPresent().setLimit,
              "a preference and a limit wait to be taken");
    CHECK_MSG(window.PendingPresent().preference == PresentPreference::Uncapped && window.PendingPresent().limitHz == 60, "with what was asked");
    CHECK_MSG(!window.Pending().Any(),
              "and are NOT in Requests::Any(): NativeWindowControl::ApplyPending returns early while the window is iconified and a "
              "hidden run drops everything in Pending(), and neither may hold back a swapchain choice");

    // The later request wins; asking for the limit does not touch the preference's request, nor the reverse.
    window.SetPresentPreference(PresentPreference::Vsync);
    window.SetPresentPreference(PresentPreference::Adaptive);
    CHECK(window.SetFrameRateLimit(144));
    CHECK(window.PendingPresent().preference == PresentPreference::Adaptive && window.PendingPresent().limitHz == 144);
    CHECK_MSG(window.RequestedPresentPreference() == PresentPreference::Adaptive && window.FrameRateLimit() == 144,
              "a request reads back as asked, whether or not it has been applied");
    CHECK_MSG(window.PresentModeInForce().empty(), "while what is IN FORCE keeps its old answer until applied");

    // The window's own requests are a different latch: taking one does not take the other.
    window.SetFullscreen(true);
    const WindowControl::Requests windowTaken = window.TakeRequests();
    CHECK(windowTaken.setFullscreen);
    CHECK_MSG(window.PendingPresent().Any(), "taking the window's requests leaves the present ones waiting");
    const WindowControl::PresentRequests taken = window.TakePresentRequests();
    CHECK(taken.setPreference && taken.preference == PresentPreference::Adaptive && taken.setLimit && taken.limitHz == 144);
    CHECK_MSG(!window.PendingPresent().Any() && !window.TakePresentRequests().Any(), "taking forgets them, so a second frame applies nothing again");
    CHECK_MSG(window.RequestedPresentPreference() == PresentPreference::Adaptive && window.FrameRateLimit() == 144,
              "but what was asked still reads back: a settings row shows it");

    // A limit outside 15..1000 is refused with nothing latched and nothing changed, as SetWindowedSize refuses a size.
    CHECK(!window.SetFrameRateLimit(5));
    CHECK(!window.SetFrameRateLimit(14));
    CHECK(!window.SetFrameRateLimit(1001));
    CHECK_MSG(!window.PendingPresent().Any() && window.FrameRateLimit() == 144, "a refused limit latches nothing and changes nothing");
    CHECK(window.SetFrameRateLimit(0));
    CHECK_MSG(window.PendingPresent().setLimit && window.PendingPresent().limitHz == 0 && window.FrameRateLimit() == 0, "0 is no limit, and is a request");
    window.TakePresentRequests();
    CHECK(window.SetFrameRateLimit(15));
    CHECK(window.SetFrameRateLimit(1000));
    CHECK_MSG(window.PendingPresent().limitHz == 1000, "15 and 1000 are in range");

    // The app reports what the swapchain did, and a game reads it back.
    window.ReportPresent("Mailbox", {"Immediate", "Mailbox", "Fifo"});
    CHECK_MSG(window.PresentModeInForce() == "Mailbox", "the mode in force");
    CHECK_MSG(window.PresentModesOffered().size() == 3 && window.PresentModesOffered()[0] == "Immediate" && window.PresentModesOffered()[2] == "Fifo",
              "and the modes the surface offers, for a menu that greys a row out");

    // The app seeds what it started with, without latching a request for it.
    StandInWindow seeded;
    seeded.InitPresent(PresentPreference::Vsync, 30);
    CHECK_MSG(seeded.RequestedPresentPreference() == PresentPreference::Vsync && seeded.FrameRateLimit() == 30 && !seeded.PendingPresent().Any(),
              "a start value reads back and is not a request");
}

// A world with a clock that costs time to read and a sleep that overshoots, to run FrameLimiter against without waiting: reading the
// clock advances it by 20 microseconds, a yield by 10, and a sleep lasts what it was asked for plus `overshoot`. The calibration is
// handed `calibration` as the overshoots it measured.
struct LimiterWorld {
    double now{500.0};
    double overshoot{0.0006};
    double calibration{0.0006};
    double calibrationCost{0.0};   // how long the calibration itself takes (eight 1 ms sleeps: 10 ms and more on a real machine)
    int sleeps{0};
    int calibrations{0};
    int clockReads{0};
    double sleptTotal{0.0};

    FrameLimiter::Hooks Hooks() {
        FrameLimiter::Hooks hooks;
        hooks.clock = [this] {
            ++clockReads;
            now += 0.00002;
            return now;
        };
        hooks.sleep = [this](double seconds) {
            ++sleeps;
            sleptTotal += seconds;
            now += seconds + overshoot;
        };
        hooks.calibrate = [this] {
            ++calibrations;
            now += calibrationCost;
            return std::vector<double>(8, calibration);
        };
        hooks.yield = [this] { now += 0.00001; };
        return hooks;
    }
};

static void testTheLimiterNeverUndershootsAndSpinsWhenSleepingCannotBeTrusted() {
    constexpr double kInterval = 0.010;   // 100 Hz

    // A sleep that overshoots by 0.6 ms: the wait sleeps to a little before the deadline and spins the rest, and no frame ends
    // before its deadline however the work varied.
    LimiterWorld world;
    FrameLimiter limiter(world.Hooks());
    limiter.SetLimit(100);
    double first = 0.0;
    bool never = true;
    bool earlyEnoughToHaveSlept = true;
    for (int frame = 0; frame < 100; ++frame) {
        world.now += 0.0005 + 0.006 * (frame % 7) / 6.0;   // the frame's work: 0.5 to 6.5 ms
        const double before = world.now;
        limiter.EndOfFrame();
        if (frame == 0) first = before;
        // The pacer's own schedule: the first call's time plus an interval per frame since.
        if (world.now < first + frame * kInterval - 1e-9) never = false;
        if (frame > 0 && world.now > first + frame * kInterval + 0.0006 + 0.0003) earlyEnoughToHaveSlept = false;
    }
    CHECK_MSG(never, "no frame ended before its deadline: the wait overshoots and never undershoots");
    CHECK_MSG(earlyEnoughToHaveSlept, "and the spin brought it in to within a clock read or two of it, not a whole overshoot late");
    CHECK_MSG(world.sleeps > 50 && world.calibrations == 1, "it slept (the guard is 0.95 ms against a 10 ms interval), and calibrated once");
    CHECK_MSG(!limiter.Spinning() && nearlyD(limiter.GuardSeconds(), 0.00095, 1e-9), "a guard of 0.95 ms, not spinning");
    const double span = world.now - first;
    CHECK_MSG(span >= 99.0 * kInterval - 1e-9 && span < 99.0 * kInterval + 0.001, "100 frames took 99 intervals: " + std::to_string(span));

    // The summary a --frames run prints once.
    const std::string summary = limiter.Summary();
    CHECK_MSG(summary.find("Frame limit 100 Hz: 100 frames in ") != std::string::npos && summary.find("from the first frame to the last") != std::string::npos &&
                  summary.find("calibration 0.95 ms") != std::string::npos && summary.find("spinning no") != std::string::npos,
              "the wall-time line: " + summary);

    // The stock Windows tick: sleeps overshoot by 15 ms. The guard is above the interval, so nothing is slept at all and the whole
    // wait is a yielding spin, which still never undershoots.
    LimiterWorld stock;
    stock.overshoot = 0.015;
    stock.calibration = 0.015;
    FrameLimiter spinner(stock.Hooks());
    spinner.SetLimit(100);
    double stockFirst = 0.0;
    bool stockNever = true;
    for (int frame = 0; frame < 30; ++frame) {
        stock.now += 0.001;
        const double before = stock.now;
        spinner.EndOfFrame();
        if (frame == 0) stockFirst = before;
        if (stock.now < stockFirst + frame * kInterval - 1e-9) stockNever = false;
    }
    CHECK_MSG(spinner.Spinning() && stock.sleeps == 0, "where sleeping cannot be trusted the whole wait is a spin and nothing is slept");
    CHECK_MSG(stockNever, "and it still never ends a frame early");
    CHECK_MSG(spinner.Summary().find("spinning yes") != std::string::npos, "and says so in its line");

    // A frame that ran longer than the interval is not waited for: nothing slept, nothing spun.
    LimiterWorld slow;
    FrameLimiter late(slow.Hooks());
    late.SetLimit(100);
    slow.now += 0.001;
    late.EndOfFrame();
    const int sleepsBefore = slow.sleeps;
    slow.now += 0.050;
    const double waited = late.EndOfFrame();
    CHECK_MSG(waited == 0.0 && slow.sleeps == sleepsBefore, "a late frame waits for nothing");

    // No limit costs nothing: no clock read, no calibration, no sleep, and WorkSeconds is the delta untouched.
    LimiterWorld off;
    FrameLimiter idle(off.Hooks());
    for (int frame = 0; frame < 20; ++frame) CHECK(idle.EndOfFrame() == 0.0);
    CHECK_MSG(off.clockReads == 0 && off.calibrations == 0 && off.sleeps == 0, "limit 0 reads no clock and calibrates nothing");
    CHECK_MSG(idle.WorkSeconds(0.0166) == 0.0166, "and WorkSeconds is the delta itself");
    CHECK_MSG(idle.Summary().empty(), "and there is no summary to print");

    // The limiter's own sleep comes off its work seconds, as the pacer's does.
    LimiterWorld work;
    FrameLimiter measured(work.Hooks());
    measured.SetLimit(30);
    work.now += 0.002;
    measured.EndOfFrame();
    work.now += 0.002;
    const double slept = measured.EndOfFrame();
    CHECK_MSG(slept > 0.025 && nearlyD(measured.WorkSeconds(0.002 + slept), 0.002, 1e-6), "what it slept comes off the next delta");

    // A game that changes its limit does it at the top of the NEXT iteration (the app takes the request before it feeds the
    // controller), so the sleep that ended the last iteration is still inside the delta that iteration is about to hand over. A
    // new limit starts a new schedule and a new count; it does not forget what the last iteration slept, or WorkSeconds would
    // answer the whole cap on the frame a settings row changes it. To another limit, to none, and for the
    // first limit of a run (which slept nothing, so there is nothing to take off).
    for (const uint32_t next : {60u, 15u, 0u}) {
        LimiterWorld change;
        FrameLimiter changing(change.Hooks());
        changing.SetLimit(30);
        change.now += 0.002;
        changing.EndOfFrame();
        change.now += 0.002;
        const double sleptBeforeTheChange = changing.EndOfFrame();
        CHECK_MSG(sleptBeforeTheChange > 0.025, "the 30 Hz frame slept most of its interval");
        changing.SetLimit(next);
        CHECK_MSG(nearlyD(changing.WorkSeconds(0.002 + sleptBeforeTheChange), 0.002, 1e-6),
                  "a change of limit to " + std::to_string(next) + " Hz keeps the sleep the last iteration ended with off the delta");
    }
    {
        LimiterWorld fresh;
        FrameLimiter unslept(fresh.Hooks());
        unslept.SetLimit(30);
        CHECK_MSG(nearlyD(unslept.WorkSeconds(0.020), 0.020), "a limit set before any frame has slept nothing to take off");
    }

    // The calibration is the limiter's time too, not the frame's work: eight 1 ms sleeps cost 10 ms on a machine that sleeps well
    // and 125 ms on the stock Windows tick, once, inside the first limited EndOfFrame. The iteration after it measures that time in
    // its delta, so it comes off WorkSeconds, or the first limited frame reads as 120 ms of work.
    LimiterWorld calibrating;
    calibrating.calibrationCost = 0.120;
    FrameLimiter firstFrame(calibrating.Hooks());
    firstFrame.SetLimit(30);
    calibrating.now += 0.003;
    const double beforeTheFirstWait = calibrating.now;
    firstFrame.EndOfFrame();
    calibrating.now += 0.004;   // the next iteration's work
    const double rawAtTheNextTop = calibrating.now - beforeTheFirstWait;
    CHECK_MSG(rawAtTheNextTop > 0.120, "the made-up delta contains the calibration");
    CHECK_MSG(nearlyD(firstFrame.WorkSeconds(rawAtTheNextTop), 0.004, 1e-4),
              "the first limited frame's calibration is not work: " + std::to_string(firstFrame.WorkSeconds(rawAtTheNextTop)) + " s left");
    // And only that frame's: the next wait is an ordinary one.
    const double secondWait = firstFrame.EndOfFrame();
    calibrating.now += 0.002;
    CHECK_MSG(nearlyD(firstFrame.WorkSeconds(0.002 + secondWait), 0.002, 1e-4), "the calibration is charged once");
}

static void testTheRealSleepNeverReturnsEarlyAndTheRealLimiterHoldsItsRate() {
    // The platform primitive, on this machine's clock. What it must hold is a LOWER bound, which is a property: a sleep may
    // overshoot and may not undershoot. How far it overshoots is the machine's (a shared build box, a busy laptop) and is recorded,
    // never asserted.
    using Clock = std::chrono::steady_clock;
    for (const double seconds : {0.0005, 0.002, 0.010}) {
        const auto start = Clock::now();
        PreciseSleep::SleepSeconds(seconds);
        const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
        CHECK_MSG(elapsed >= seconds - 1e-4, "a sleep of " + std::to_string(seconds) + " s lasted " + std::to_string(elapsed) + " s");
    }
    const std::vector<double> overshoots = PreciseSleep::MeasureSleepOvershoots(8);
    CHECK_MSG(overshoots.size() == 8, "the calibration takes the number of measurements it was asked for");
    for (const double overshoot : overshoots) CHECK_MSG(overshoot >= 0.0 && overshoot < 1.0, "each is a non-negative number of seconds");
    CHECK_MSG(PreciseSleep::MeasureSleepOvershoots(0).empty(), "and none for none");

    // The whole limiter on the real clock: 40 frames at 100 Hz with a little work. At least 39 intervals, because the final spin
    // compares with the clock the pacer was given.
    FrameLimiter limiter;
    limiter.SetClock([] {
        return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
    });
    limiter.SetLimit(100);
    const auto realNow = [] { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); };
    // The FIRST call runs the calibration (eight sleeps of 1 ms: at least 8 ms) and only then reads the clock the schedule starts
    // on, and waits for nothing. Timing from before it would put the calibration inside the span, and the span would pass a
    // limiter that held one interval too few. So the first call is a warm-up, and the span is timed from the moment it returns:
    // from there, 40 more calls are 40 intervals.
    limiter.EndOfFrame();
    const double firstCall = realNow();
    for (int frame = 0; frame < 40; ++frame) limiter.EndOfFrame();
    const double end = realNow();
    CHECK_MSG(end - firstCall >= 40 * 0.010 - 2e-4, "40 frames at 100 Hz after the first took at least 40 intervals: " + std::to_string(end - firstCall) + " s");
    std::printf("recorded, not asserted: 40 frames at 100 Hz after the first took %.3f s on this machine; %s\n", end - firstCall, limiter.Summary().c_str());
}

static void testHidingAConfinedPointerLeavesItAlone() {
    // Hiding the cursor is the same request Input arbitrates (SetCursorVisible). A pointer that is fenced in the window and
    // visible is Confined; GLFW cannot hide a captured pointer, and a game hiding its pointer must not end the fence, as it must
    // not end a lock. Both directions, exactly as for Locked above.
    StandInWindow window;
    Input::SetCursorMode(CursorMode::Confined);
    window.SetCursorVisible(false);
    CHECK_MSG(Input::RequestedCursorMode() == CursorMode::Confined, "hiding leaves a fence alone");
    window.SetCursorVisible(true);
    CHECK_MSG(Input::RequestedCursorMode() == CursorMode::Confined, "and so does showing");
    CHECK_MSG(!window.Pending().Any() && !window.PendingPresent().Any(), "the pointer is not a window request");
    Input::SetCursorMode(CursorMode::Normal);
}

static void testThePresentAndLimitFieldsAreTodaysByDefaultAndNeverInTheManifestText() {
    // GameManifest::presentPreference and frameRateLimit (S9), appended last: a game that never heard of them gets Auto, which is
    // the rule the swapchain always had, and no limit; and the manifest's text, which a packaged game carries, is the same text
    // with them set (a game's main sets them, as it sets fitWindowToMonitor).
    GameManifest plain;
    CHECK_MSG(plain.presentPreference == PresentPreference::Auto && plain.frameRateLimit == 0, "today's by default");
    GameManifest asking;
    asking.isGame = true;
    asking.presentPreference = PresentPreference::Uncapped;
    asking.frameRateLimit = 60;
    GameManifest quiet;
    quiet.isGame = true;
    CHECK_MSG(GameRuntime::Serialize(asking) == GameRuntime::Serialize(quiet), "the manifest's text carries neither");
    const GameManifest parsed = GameRuntime::Parse(GameRuntime::Serialize(asking));
    CHECK_MSG(parsed.presentPreference == PresentPreference::Auto && parsed.frameRateLimit == 0, "and a parsed manifest has neither");
}

static void testTheFrameLimitStartsAsTheRulesSayAndAGameCannotSlowACapture() {
    // The rules SupersonicApp starts the limiter by, decided in one pure place (GameRuntime::ResolveStartLimit, and
    // GameLimitIsHonoured for a request made while the run is live) because the app cannot be constructed here and the rule that
    // protects every capture sweep and replay had been checked by nothing: under --fixed-step a game's own limit must never slow
    // the run to real time.
    using Note = GameRuntime::StartLimit::Note;
    GameManifest plain;
    plain.isGame = true;
    GameManifest sixty = plain;
    sixty.frameRateLimit = 60;
    LaunchOptions none;
    LaunchOptions fixedStep;
    fixedStep.fixedDelta = 1.0f / 60.0f;
    const auto flag = [](uint32_t hz, bool fixed) {
        LaunchOptions options;
        options.maxFpsGiven = true;
        options.maxFps = hz;
        if (fixed) options.fixedDelta = 1.0f / 60.0f;
        return options;
    };

    // Nobody asks: no limit, which is what the loop has always been.
    CHECK_MSG(GameRuntime::ResolveStartLimit(plain, none).hz == 0 && GameRuntime::ResolveStartLimit(plain, none).note == Note::None,
              "no manifest value and no flag is no limit");
    // The manifest's value starts the run, with no note.
    CHECK_MSG(GameRuntime::ResolveStartLimit(sixty, none).hz == 60 && GameRuntime::ResolveStartLimit(sixty, none).note == Note::None,
              "a game's own limit starts the run");
    // The command line beats the manifest at the start, and an explicit 0 turns the game's limit off.
    CHECK_EQ(GameRuntime::ResolveStartLimit(sixty, flag(120, false)).hz, 120u);
    CHECK_MSG(GameRuntime::ResolveStartLimit(sixty, flag(0, false)).hz == 0 && GameRuntime::ResolveStartLimit(sixty, flag(0, false)).note == Note::None,
              "--max-fps 0 turns a game's limit off");
    CHECK_EQ(GameRuntime::ResolveStartLimit(plain, flag(30, false)).hz, 30u);

    // UNDER --fixed-step a game's own limit is ignored, and the run is told so; the command line's still holds.
    const GameRuntime::StartLimit ignored = GameRuntime::ResolveStartLimit(sixty, fixedStep);
    CHECK_MSG(ignored.hz == 0 && ignored.note == Note::IgnoredUnderFixedStep, "a game's limit does not slow a --fixed-step run");
    CHECK_MSG(GameRuntime::ResolveStartLimit(sixty, flag(30, true)).hz == 30 && GameRuntime::ResolveStartLimit(sixty, flag(30, true)).note == Note::None,
              "but --max-fps does, since whoever started the run asked for it");
    CHECK_MSG(GameRuntime::ResolveStartLimit(sixty, flag(0, true)).hz == 0, "and --max-fps 0 under --fixed-step is none");
    CHECK_MSG(GameRuntime::ResolveStartLimit(plain, fixedStep).hz == 0 && GameRuntime::ResolveStartLimit(plain, fixedStep).note == Note::None,
              "a manifest with no limit under --fixed-step has nothing to ignore, and says nothing");

    // A value outside 15..1000 is no limit and a warning (a typo must never slow a game), with or without --fixed-step; the
    // bounds themselves are limits.
    for (const uint32_t bad : {1u, 14u, 1001u, 100000u}) {
        GameManifest typo = plain;
        typo.frameRateLimit = bad;
        CHECK_MSG(GameRuntime::ResolveStartLimit(typo, none).hz == 0 && GameRuntime::ResolveStartLimit(typo, none).note == Note::ManifestOutOfRange,
                  "a manifest limit of " + std::to_string(bad) + " is no limit and a warning");
        CHECK_MSG(GameRuntime::ResolveStartLimit(typo, fixedStep).hz == 0 &&
                      GameRuntime::ResolveStartLimit(typo, fixedStep).note == Note::ManifestOutOfRange,
                  "and the same under --fixed-step");
        CHECK_MSG(GameRuntime::ResolveStartLimit(typo, flag(60, false)).hz == 60, "and --max-fps still starts the run");
    }
    for (const uint32_t edge : {15u, 1000u}) {
        GameManifest bound = plain;
        bound.frameRateLimit = edge;
        CHECK_EQ(GameRuntime::ResolveStartLimit(bound, none).hz, edge);
    }

    // A request a game makes while the run is live: honoured whatever the command line started, refused under --fixed-step.
    CHECK_MSG(GameRuntime::GameLimitIsHonoured(none), "a settings row's limit takes hold");
    CHECK_MSG(GameRuntime::GameLimitIsHonoured(flag(30, false)), "and beats the command line's start: --max-fps is a start, not a pin");
    CHECK_MSG(!GameRuntime::GameLimitIsHonoured(fixedStep), "but not under --fixed-step, where a capture must not slow to real time");
    CHECK_MSG(!GameRuntime::GameLimitIsHonoured(flag(30, true)), "whatever --max-fps said: a game asking later is a game, and ignored there");
}

static void testALimitedLoopIsNotMistakenForASlowOneByTheResolutionController() {
    // A player's 30 fps cap makes every iteration 33 ms long. The controller is told the cap (SetFrameCap) and fed the whole
    // iteration, as SupersonicApp does: it judges against a little under the cap and leaves a game with room alone.
    DynamicResolutionConfig config;
    config.enabled = true;
    config.startScale = 1.0f;
    constexpr double kWork = 0.0023;

    const auto run = [&](bool told) {
        DynamicResolution controller(config);
        if (told) controller.SetFrameCap(30.0f);
        FramePacer pacer;
        pacer.SetLimit(30);
        double now = 10.0;
        pacer.Reset(now);
        int resizes = 0;
        for (int frame = 0; frame < 1000; ++frame) {
            now += kWork;
            const double wait = pacer.SecondsToWait(now);
            now += wait;
            if (controller.ObserveFrame(static_cast<float>(kWork + wait), 0.0f)) ++resizes;
        }
        return std::make_pair(controller.Scale(), resizes);
    };

    const auto limited = run(true);
    CHECK_MSG(limited.first == 1.0f && limited.second == 0, "told of the cap, the picture does not move: scale " + std::to_string(limited.first));
    const auto fooled = run(false);
    CHECK_MSG(fooled.first < 1.0f && fooled.second > 0, "not told, a capped loop reads as a slow GPU: scale " + std::to_string(fooled.first));

    // WHY THE WHOLE ITERATION and not the part that was not waited: the GPU draws during the limiter's wait. A GPU that takes
    // 30 ms of a 33 ms period shows in the CPU's part not at all, and fed only that, the controller would raise the picture
    // on room that is not there until the GPU passed the period.
    DynamicResolutionConfig hidden = config;
    hidden.startScale = 0.7f;
    const auto gpuBound = [&](bool wholeIteration) {
        DynamicResolution controller(hidden);
        controller.SetFrameCap(30.0f);
        int resizes = 0;
        for (int frame = 0; frame < 3000; ++frame) {
            const double scale = controller.Scale();
            const double gpu = 0.030 * scale * scale / 0.49;   // 30 ms at 0.7
            const bool late = gpu > 1.0 / 30.0;
            const double iteration = late ? gpu : 1.0 / 30.0;
            const double cpu = late ? gpu : 0.003;   // waiting on the fence once the GPU is the slower
            if (controller.Observe(static_cast<float>(wholeIteration ? iteration : cpu))) ++resizes;
        }
        return resizes;
    };
    CHECK_EQ(gpuBound(true), 0);
    CHECK_MSG(gpuBound(false) > 0, "fed the CPU's part, it would move the picture");
}

static void testTheTiersUnderACapJudgeAgainstTheCapsTarget() {
    // A tiered controller on a 1080 line window under a 30 cap, its quality floor at 0.5. A heavy scene sends it to the lower
    // tier; a light one entered after it starts no lower than the quality floor (nothing could lift it there under the cap), and
    // the probe there sees the upper tier holding at the cap and goes back up.
    const DynamicResolutionConfig config = e50Config(1.0f, 1080);
    DynamicResolution controller(config);
    controller.SetFrameCap(30.0f);
    controller.EnterScene("heavy", 0);
    const float q = controller.QualityScale();
    CHECK_NEAR(q, 0.5f);

    const auto drive = [&](double atFullSize, double seconds) {
        for (double t = 0.0; t < seconds;) {
            const double scale = controller.Scale();
            const double gpu = atFullSize * scale * scale;
            const double frame = std::max(1.0 / 30.0, gpu);
            controller.ObserveFrame(static_cast<float>(frame), static_cast<float>(gpu > 1.0 / 30.0 ? gpu - 0.003 : 0.0));
            t += frame;
        }
    };
    drive(0.2, 60.0);
    CHECK_MSG(e50InTier(controller, 30.0f), "a scene the upper tier cannot hold at its floor goes down a tier");
    CHECK_MSG(controller.Scale() < q, "and below the quality floor: " + std::to_string(controller.Scale()));

    controller.EnterScene("light", 0);
    CHECK_MSG(controller.Scale() >= q - 0.001f, "a first visit starts no lower than the quality floor: " + std::to_string(controller.Scale()));
    drive(0.01, 60.0);
    CHECK_MSG(e50InTier(controller, 58.0f), "and the probe finds the upper tier holding at the cap");
    CHECK(controller.Scale() >= q - 0.001f);

    // Held by the cap, the upper tier is not a miss: it stays where it is.
    drive(0.01, 60.0);
    CHECK(e50InTier(controller, 58.0f));
    CHECK(!controller.WindowMissedTheTarget());
}

// The lower tier holds lowTierFps by every means it has, the emergency floor among them, under a limit as without one. The share
// of the emergency speed is for an untiered controller, where a limit brings the target down onto that speed.
static void testTheLowerTierKeepsItsEmergencyFloorUnderACap() {
    // A 720 line window: a pixel floor of 0.5 with the emergency floor under it, and a GPU making 25 frames a second there.
    for (const float cap : {0.0f, 30.0f}) {
        E50Device device = e50Device(0.9216, 2.0, 165.0, 10.0);
        device.capFps = cap;
        DynamicResolution controller(e50Config(1.0f, 720));
        controller.SetFrameCap(cap);
        E50Lcg rng{777u};
        const E50Run run = e50Drive(controller, device, e50Stretch(180.0, 120.0), rng);
        const std::string under = "under a cap of " + std::to_string(std::lround(cap)) + ": scale " +
                                  std::to_string(controller.Scale()) + ", " + std::to_string(run.RestFps()) + " fps";
        CHECK_MSG(e50InTier(controller, 30.0f), "the lower tier " + under);
        CHECK_MSG(controller.Scale() < 0.49f, "below the pixel floor " + under);
        CHECK_MSG(run.RestFps() >= kE50SteadyFps, "and a steady 30 there " + under);
    }
}

// With the relaxed rise and a limit above lowTierFps x riseMargin the lower tier has a way up: a first visit is not lifted to the
// quality floor, the picture rises by itself and the probe takes it back up.
static void testUnderALimitWithRoomTheLowerTierStillRises() {
    DynamicResolution controller(e50Config(1.0f, 1080));
    controller.SetFrameCap(60.0f);
    controller.EnterScene("heavy", 0);
    const float q = controller.QualityScale();

    const auto drive = [&](double atFullSize, double seconds) {
        for (double t = 0.0; t < seconds;) {
            const double scale = controller.Scale();
            const double gpu = atFullSize * scale * scale;
            const double frame = std::max(1.0 / 60.0, gpu);
            controller.ObserveFrame(static_cast<float>(frame), static_cast<float>(gpu > 1.0 / 60.0 ? gpu - 0.003 : 0.0));
            t += frame;
        }
    };
    drive(0.2, 60.0);
    CHECK_MSG(e50InTier(controller, 30.0f) && controller.Scale() < q, "a heavy scene: " + std::to_string(controller.Scale()));

    controller.EnterScene("light", 0);
    CHECK_MSG(controller.Scale() < q, "a first visit is not lifted where the tier can rise: " + std::to_string(controller.Scale()));
    drive(0.01, 120.0);
    CHECK_MSG(e50InTier(controller, 58.0f), "and it rises back to the upper tier");
    CHECK(controller.Scale() >= q - 0.001f);
}

// What a scene learned under one cap answers another question under the next, so a change of cap drops it.
static void testADifferentCapForgetsWhatTheScenesLearned() {
    DynamicResolution controller(e50Config(1.0f, 1080));
    controller.SetFrameCap(60.0f);
    controller.EnterScene("a", 0);
    controller.EnterScene("b", 0);
    controller.EnterScene("a", 0);
    CHECK(controller.LastSceneRemembered());
    controller.SetFrameCap(60.0f);
    controller.EnterScene("b", 0);
    CHECK_MSG(controller.LastSceneRemembered(), "the same cap again changes nothing");
    controller.SetFrameCap(30.0f);
    controller.EnterScene("a", 0);
    CHECK_MSG(!controller.LastSceneRemembered(), "a scene left under the old cap is a first visit under the new one");
}


// ---- The friction line's frame-rate cap (core/FrameRateControl.hpp). The three functions below are its own tests, copied as they stood at
// 97e86ac: a game written against them must find the same answers here, where the cap goes into FrameLimiter's pacer.

static void testARequestIsMendedIntoACap() {
    CHECK_EQ(FramePacer::MendedCap(0), 0);
    CHECK_EQ(FramePacer::MendedCap(-30), 0);
    // Under the lowest cap the loop would throw simulation time away.
    CHECK_EQ(FramePacer::MendedCap(1), FramePacer::kLowestCapFps);
    CHECK_EQ(FramePacer::MendedCap(FramePacer::kLowestCapFps - 1), FramePacer::kLowestCapFps);
    CHECK_EQ(FramePacer::MendedCap(FramePacer::kLowestCapFps), FramePacer::kLowestCapFps);
    CHECK_EQ(FramePacer::MendedCap(30), 30);
    CHECK_EQ(FramePacer::MendedCap(240), 240);

    FramePacer pacer;
    pacer.SetCap(3);
    CHECK_EQ(pacer.Cap(), FramePacer::kLowestCapFps);
    pacer.SetCap(-1);
    CHECK_EQ(pacer.Cap(), 0);
}

static void testTheFrameRateControlLatchesTheLastRequestAndDropsOneWithNothingToAsk() {
    FrameRateControl control;
    int fps = -1;
    CHECK_MSG(!control.Available() && control.AppliedCap() == 0 && control.RequestedCap() == 0, "no cap before anything asks");
    CHECK(control.PresentModeName().empty() && !control.PresentPaced());

    // A request the engine will not apply (a capture, a --hidden run) is dropped, not kept for later.
    control.RequestCap(30);
    CHECK(!control.TakeRequest(&fps));
    control.Publish(false, 0, "Fifo");
    CHECK(!control.TakeRequest(&fps));
    control.Publish(true, 0, "Fifo");
    CHECK(!control.TakeRequest(&fps));
    CHECK_EQ(control.RequestedCap(), 30);
    CHECK(control.Available() && control.PresentPaced());

    // The last request before the frame wins; taking it clears it; the applied cap is what the engine says, not what was asked.
    control.RequestCap(60);
    control.RequestCap(90);
    CHECK(control.TakeRequest(&fps));
    CHECK_EQ(fps, 90);
    CHECK(!control.TakeRequest(&fps));
    CHECK_EQ(control.AppliedCap(), 0);
    control.Publish(true, 90, "Mailbox");
    CHECK_EQ(control.AppliedCap(), 90);
    CHECK(control.PresentModeName() == "Mailbox" && !control.PresentPaced());

    // Less than nothing is no cap, which is a request like any other.
    control.RequestCap(-5);
    CHECK(control.TakeRequest(&fps));
    CHECK_EQ(fps, 0);
    CHECK_EQ(control.RequestedCap(), 0);

    CHECK(FrameRateControl::IsDisplayPaced("Fifo") && FrameRateControl::IsDisplayPaced("FifoRelaxed"));
    CHECK(!FrameRateControl::IsDisplayPaced("Mailbox") && !FrameRateControl::IsDisplayPaced("Immediate") &&
          !FrameRateControl::IsDisplayPaced(""));
}

// The step the loop takes each frame, with the run's own flags and the pacer it waits by.
static void testTheFrameStepCapsAPlayedRunAndNeverOneThatIsMeasuredOrHidden() {
    const LaunchOptions played;
    FrameRateControl control;
    FramePacer pacer;
    // The engine's start, before any layer attaches: nothing asked, nothing changed, and a game is told it may ask.
    CHECK(!control.Step(played, pacer, "Fifo"));
    CHECK(control.Available() && control.AppliedCap() == 0 && control.PresentPaced());
    CHECK_EQ(pacer.Cap(), 0);

    control.RequestCap(5);
    CHECK(control.Step(played, pacer, "Fifo"));
    CHECK_EQ(pacer.Cap(), FramePacer::kLowestCapFps);
    CHECK_EQ(control.AppliedCap(), FramePacer::kLowestCapFps);

    // A frame with nothing asked keeps the cap and the schedule, and follows the swapchain's present mode.
    CHECK(pacer.SecondsToWait(1.0) == 0.0);
    CHECK(!control.Step(played, pacer, "Mailbox"));
    CHECK_EQ(pacer.Cap(), FramePacer::kLowestCapFps);
    CHECK(control.PresentModeName() == "Mailbox");
    CHECK(pacer.SecondsToWait(1.001) > 0.0);

    // The cap in force asked again is no change; taking it off is one.
    control.RequestCap(FramePacer::kLowestCapFps);
    CHECK(!control.Step(played, pacer, "Mailbox"));
    control.RequestCap(0);
    CHECK(control.Step(played, pacer, "Mailbox"));
    CHECK_EQ(pacer.Cap(), 0);
    CHECK_EQ(control.AppliedCap(), 0);

    // A run that must reproduce, whichever flag makes it so, and a hidden one: never a cap and never a wait, however often
    // the game asks - before the first step too.
    std::vector<LaunchOptions> refusedRuns(7);
    refusedRuns[0].maxFrames = 10;
    refusedRuns[1].fixedDelta = 1.0f / 60.0f;
    refusedRuns[2].screenshotPath = "a.png";
    refusedRuns[3].screenshotUiPath = "a.png";
    refusedRuns[4].recordPath = "a.replay";
    refusedRuns[5].replayPath = "a.replay";
    refusedRuns[6].hidden = true;
    for (const LaunchOptions& run : refusedRuns) {
        FrameRateControl refused;
        FramePacer still;
        refused.RequestCap(30);
        for (int frame = 0; frame < 3; ++frame) {
            CHECK(!refused.Step(run, still, "Fifo"));
            CHECK(!refused.Available());
            // Refused a cap, and still told what its present mode is.
            CHECK(refused.PresentModeName() == "Fifo" && refused.PresentPaced());
            CHECK_EQ(still.Cap(), 0);
            CHECK_EQ(refused.AppliedCap(), 0);
            CHECK(still.SecondsToWait(1.0 + 0.001 * frame) == 0.0);
            refused.RequestCap(30);
        }
    }
}

// What is this line's own: one limiter behind two doors, so the other door's limit is what this one reports, and the range is the limiter's.
// Frames of `frameSeconds` each whatever the picture's size - what a loop held by a cap looks like to the controller - for
// `seconds`. Reports the smallest scale seen, and the changes if asked.
static float driveSteadyFrames(DynamicResolution& controller, double frameSeconds, double seconds, int* changes = nullptr) {
    float lowest = controller.Scale();
    for (double t = 0.0; t < seconds; t += frameSeconds) {
        if (controller.Observe(static_cast<float>(frameSeconds)) && changes != nullptr) ++*changes;
        lowest = std::min(lowest, controller.Scale());
    }
    return lowest;
}

static void testALoopHeldByACapIsNotAShortfall() {
    DynamicResolutionConfig config;
    config.enabled = true;

    // Not told of the cap, the controller reads 30 frames a second as a GPU a long way under 58 and makes the picture smaller
    // for nothing. This is what telling it prevents.
    DynamicResolution untold(config);
    int changes = 0;
    CHECK(driveSteadyFrames(untold, 1.0 / 30.0, 120.0, &changes) < 0.9f);
    CHECK(changes >= 1);

    DynamicResolution told(config);
    told.SetFrameCap(30.0f);
    CHECK_NEAR(told.FrameCap(), 30.0f);
    CHECK_NEAR(told.EffectiveTargetFps(), 28.5f);
    changes = 0;
    driveSteadyFrames(told, 1.0 / 30.0, 120.0, &changes);
    // A capped frame that ends a little late is still the cap at work.
    driveSteadyFrames(told, 1.0 / 29.0, 120.0, &changes);
    CHECK_EQ(changes, 0);
    CHECK_NEAR(told.Scale(), 1.0f);
    CHECK(!told.WindowMissedTheTarget());

    // A cap far above the game's own target leaves the target alone.
    DynamicResolution far(config);
    far.SetFrameCap(240.0f);
    CHECK_NEAR(far.EffectiveTargetFps(), config.targetFps);
}

static void testUnderACapAPictureTheGpuCannotDrawInTimeStillShrinks() {
    DynamicResolutionConfig config;
    config.enabled = true;

    // 50 ms at full size under a 30 cap: 20 frames a second, a real shortfall. The scale falls until the frame meets the
    // cap's target - and no further, where a controller still after 58 would go on.
    DynamicResolution slow(config);
    slow.SetFrameCap(30.0f);
    int changes = 0;
    for (int i = 0; i < 3000; ++i) {
        const float scale = slow.Scale();
        if (slow.Observe(static_cast<float>(std::max(1.0 / 30.0, 0.05 * scale * scale)))) ++changes;
    }
    CHECK(changes >= 1 && changes <= 4);
    CHECK_MSG(slow.Scale() > 0.7f && slow.Scale() < 0.9f, "to about 0.81, the largest size that keeps the cap");
    CHECK(!slow.WindowMissedTheTarget());
}

static void testTheEmergencySpeedFollowsTheCap() {
    DynamicResolutionConfig config;
    config.enabled = true;
    config.minScale = 0.5f;
    config.startScale = 0.5f;
    config.emergencyScale = 0.3f;
    config.emergencyBelowFps = 30.0f;

    // With no cap, 25 frames a second at the floor is under 30: the floor gives way.
    DynamicResolution uncapped(config);
    CHECK(driveSteadyFrames(uncapped, 1.0 / 25.0, 20.0) < 0.49f);

    // Under a 30 cap 25 is a shortfall (under 26.8) and not an emergency (0.75 x 28.5 = 21.4): the floor holds.
    DynamicResolution capped(config);
    capped.SetFrameCap(30.0f);
    CHECK_NEAR(driveSteadyFrames(capped, 1.0 / 25.0, 120.0), 0.5f);
    CHECK(capped.WindowMissedTheTarget());

    // 20 frames a second under the same cap is a third short of it, and an emergency: a pick of 30 must not run slower than a
    // pick of 60 would.
    DynamicResolution third(config);
    third.SetFrameCap(30.0f);
    CHECK(driveSteadyFrames(third, 1.0 / 20.0, 20.0) < 0.49f);

    // Under a 60 cap the share is above the game's own 30, so the game's word stands: either side of it.
    DynamicResolution sixtyUnder(config);
    sixtyUnder.SetFrameCap(60.0f);
    CHECK(driveSteadyFrames(sixtyUnder, 1.0 / 29.5, 20.0) < 0.49f);
    DynamicResolution sixtyOver(config);
    sixtyOver.SetFrameCap(60.0f);
    CHECK_NEAR(driveSteadyFrames(sixtyOver, 1.0 / 30.5, 120.0), 0.5f);

    // A cap that leaves the target alone leaves the emergency speed alone, even one set higher than the share of the target.
    DynamicResolutionConfig modest = config;
    modest.targetFps = 30.0f;
    modest.emergencyBelowFps = 28.0f;
    DynamicResolution farAbove(modest);
    farAbove.SetFrameCap(240.0f);
    CHECK(driveSteadyFrames(farAbove, 1.0 / 25.0, 20.0) < 0.49f);
}

static void testACapWithNoRoomAboveItStandsTheRelaxedRiseDown() {
    DynamicResolutionConfig config;
    config.enabled = true;
    config.startScale = 0.3f;
    config.relaxedRise = true;
    config.riseMargin = 1.5f;   // the way up opens at 87 frames a second

    // Frames a hair over that line: with no cap they raise the scale...
    DynamicResolution free(config);
    driveSteadyFrames(free, 1.0 / 88.0, 60.0);
    CHECK(free.Scale() > 0.31f);

    // ...and under a cap of 85, which leaves no room to show, the same frames are the cap's jitter and raise nothing.
    DynamicResolution capped(config);
    capped.SetFrameCap(85.0f);
    driveSteadyFrames(capped, 1.0 / 88.0, 60.0);
    CHECK_NEAR(capped.Scale(), 0.3f);
    CHECK_MSG(!capped.LoopPaced(), "the display's pacing is a separate word");

    // A cap with room above the line keeps the rise.
    DynamicResolution roomy(config);
    roomy.SetFrameCap(120.0f);
    driveSteadyFrames(roomy, 1.0 / 100.0, 60.0);
    CHECK(roomy.Scale() > 0.31f);
}

static void testWithNoCapTheControllerDecidesAsItAlwaysDid() {
    DynamicResolutionConfig config;
    config.enabled = true;
    config.startScale = 0.8f;
    config.minScale = 0.5f;
    config.relaxedRise = true;
    config.emergencyScale = 0.3f;
    config.emergencyBelowFps = 30.0f;

    DynamicResolution plain(config);
    DynamicResolution zero(config);
    DynamicResolution negative(config);
    DynamicResolution nonsense(config);
    zero.SetFrameCap(0.0f);
    negative.SetFrameCap(-30.0f);
    nonsense.SetFrameCap(std::nanf(""));
    // A cap far above the target is a change, so it forgets and settles as any new configuration does; after that it decides
    // as one given the same configuration at the same moment.
    DynamicResolution settled(config);
    DynamicResolution farAbove(config);
    settled.Reconfigure(config);
    farAbove.SetFrameCap(1000.0f);

    // Heavy in pixels, then light, then limited by something a smaller picture does not cure, then unplayably slow, over and
    // over, with a hitch now and then: every rule the controller has gets a turn.
    int changes = 0;
    int differences = 0;
    for (int i = 0; i < 40000; ++i) {
        const double scale = plain.Scale();
        const int phase = (i / 2500) % 4;
        double frame = phase == 0   ? 0.004 + 0.060 * scale * scale
                       : phase == 1 ? 0.002 + 0.006 * scale * scale
                       : phase == 2 ? 0.025
                                    : 0.220 * scale * scale;
        if (i % 977 == 0) frame = 2.0;
        const bool changed = plain.Observe(static_cast<float>(frame));
        if (changed) ++changes;
        for (DynamicResolution* other : {&zero, &negative, &nonsense}) {
            if (other->Observe(static_cast<float>(frame)) != changed || other->Scale() != plain.Scale()) ++differences;
        }
    }
    CHECK_MSG(changes >= 10, "the run exercised the controller: " + std::to_string(changes) + " changes");
    CHECK_EQ(differences, 0);

    // The second pair, over the same kind of run, each driven by its own frames.
    int farChanges = 0;
    int farDifferences = 0;
    for (int i = 0; i < 40000; ++i) {
        const double scale = settled.Scale();
        const int phase = (i / 2500) % 4;
        double frame = phase == 0   ? 0.004 + 0.060 * scale * scale
                       : phase == 1 ? 0.002 + 0.006 * scale * scale
                       : phase == 2 ? 0.025
                                    : 0.220 * scale * scale;
        if (i % 977 == 0) frame = 2.0;
        const bool changed = settled.Observe(static_cast<float>(frame));
        if (changed) ++farChanges;
        if (farAbove.Observe(static_cast<float>(frame)) != changed || farAbove.Scale() != settled.Scale()) ++farDifferences;
    }
    CHECK(farChanges >= 10);
    CHECK_EQ(farDifferences, 0);

    // All of the above compares this controller with itself, so a rule that changed for every run would pass it. These are
    // numbers instead, either side of each line with no cap. The shortfall: 94% of 58 is 54.5.
    DynamicResolution shortOfIt(config);
    CHECK(driveSteadyFrames(shortOfIt, 1.0 / 54.0, 20.0) < 0.79f);
    DynamicResolution onTarget(config);
    int onTargetChanges = 0;
    driveSteadyFrames(onTarget, 1.0 / 55.0, 120.0, &onTargetChanges);
    CHECK_EQ(onTargetChanges, 0);

    // The relaxed rise: it opens at 58 x 1.25 = 72.5.
    DynamicResolution room(config);
    driveSteadyFrames(room, 1.0 / 74.0, 60.0);
    CHECK(room.Scale() > 0.81f);
    DynamicResolution noRoom(config);
    driveSteadyFrames(noRoom, 1.0 / 71.0, 60.0);
    CHECK_NEAR(noRoom.Scale(), 0.8f);

    // The emergency speed: the game's own 30, from the floor.
    DynamicResolutionConfig atTheFloor = config;
    atTheFloor.startScale = 0.5f;
    DynamicResolution under(atTheFloor);
    CHECK(driveSteadyFrames(under, 1.0 / 29.5, 20.0) < 0.49f);
    DynamicResolution over(atTheFloor);
    CHECK_NEAR(driveSteadyFrames(over, 1.0 / 30.5, 120.0), 0.5f);
}

static void testADifferentCapForgetsTheStepBeingJudged() {
    DynamicResolutionConfig config;
    config.enabled = true;
    DynamicResolution controller(config);

    // A step down, not yet judged.
    for (int i = 0; i < 500 && !controller.Observe(1.0f / 20.0f); ++i) {
    }
    const float stepped = controller.Scale();
    CHECK(stepped < 1.0f);

    // A cap arrives and the frames stay slow. Judged against the speed before it, the step would be taken back as one that
    // did not pay; forgotten, the next window is a shortfall like any other and steps on down.
    controller.SetFrameCap(30.0f);
    for (int i = 0; i < 500 && !controller.Observe(1.0f / 20.0f); ++i) {
    }
    CHECK(!controller.LastChangeWasARevert());
    CHECK(controller.Scale() < stepped);

    // The cap is no part of the configuration: a new one keeps it.
    controller.Reconfigure(config);
    CHECK_NEAR(controller.FrameCap(), 30.0f);

    // The same cap said again every frame forgets nothing, or no window would ever fill.
    DynamicResolution repeated(config);
    bool changed = false;
    for (int i = 0; i < 500 && !changed; ++i) {
        repeated.SetFrameCap(30.0f);
        changed = repeated.Observe(1.0f / 20.0f);
    }
    CHECK(changed);
}

static void testTheTwoDoorsShareOneLimit() {
    const LaunchOptions played;
    FrameRateControl control;
    FrameLimiter limiter;
    limiter.SetLimit(90);   // as WindowControl, a manifest or --max-fps would
    CHECK(!control.Step(played, limiter, "Mailbox"));
    CHECK_EQ(control.AppliedCap(), 90);
    CHECK_EQ(control.RequestedCap(), 0);
    control.RequestCap(5000);
    CHECK(control.Step(played, limiter, "Mailbox"));
    CHECK_EQ(limiter.Limit(), kMaxFrameLimit);
    CHECK_EQ(control.AppliedCap(), static_cast<int>(kMaxFrameLimit));
    CHECK_EQ(control.RequestedCap(), 5000);

    // A run this door never caps keeps what the other put there.
    LaunchOptions measured;
    measured.maxFrames = 10;
    control.RequestCap(30);
    CHECK(!control.Step(measured, limiter, "Mailbox"));
    CHECK_EQ(limiter.Limit(), kMaxFrameLimit);
    CHECK(!control.Available());

    // Both doors asked before one frame: the one asked last wins, whichever it is. The app applies WindowControl's first
    // (SupersonicApp::applyPresentRequests), which drops an older request of the other door.
    for (const bool controlLast : {true, false}) {
        StandInWindow window;
        FrameRateControl other;
        FrameLimiter shared;
        other.Step(played, shared, "Mailbox");
        if (controlLast) {
            CHECK(window.SetFrameRateLimit(60));
            other.RequestCap(30);
        } else {
            other.RequestCap(30);
            CHECK(window.SetFrameRateLimit(60));
        }
        const WindowControl::PresentRequests requests = window.TakePresentRequests();
        shared.SetLimit(requests.limitHz);
        other.SupersededBy(requests.limitAsk);
        other.Step(played, shared, "Mailbox");
        CHECK_MSG(shared.Limit() == (controlLast ? 30u : 60u),
                  std::string(controlLast ? "FrameRateControl asked last: " : "WindowControl asked last: ") + std::to_string(shared.Limit()));
    }
    // A refused request of one door is no request: it drops nothing of the other's.
    StandInWindow refused;
    FrameRateControl kept;
    FrameLimiter sharedKept;
    kept.Step(played, sharedKept, "Mailbox");
    kept.RequestCap(30);
    CHECK(!refused.SetFrameRateLimit(5));
    kept.SupersededBy(refused.TakePresentRequests().limitAsk);
    kept.Step(played, sharedKept, "Mailbox");
    CHECK_EQ(sharedKept.Limit(), 30u);
}

static void runTests() {
    testARequestIsMendedIntoACap();
    testTheFrameRateControlLatchesTheLastRequestAndDropsOneWithNothingToAsk();
    testTheFrameStepCapsAPlayedRunAndNeverOneThatIsMeasuredOrHidden();
    testTheTwoDoorsShareOneLimit();
    testALoopHeldByACapIsNotAShortfall();
    testUnderACapAPictureTheGpuCannotDrawInTimeStillShrinks();
    testTheEmergencySpeedFollowsTheCap();
    testACapWithNoRoomAboveItStandsTheRelaxedRiseDown();
    testWithNoCapTheControllerDecidesAsItAlwaysDid();
    testADifferentCapForgetsTheStepBeingJudged();
    testRoundTrip();
    testTitleWithQuotesSurvives();
    testAbsentGameKeyIsNotAGame();
    testFalseGameKeyIsNotAGame();
    testGarbageIsNotAGame();
    testDefaultsFillIn();

    testAManifestCanDeclareItsWindow();
    testAManifestThatSaysNothingLeavesTheDefault();
    testHalfASizeIsNotASize();
    testAnUnusableSizeFallsBackRatherThanOpeningIt();
    testTheSizeSurvivesTheRoundTripThePackagerUses();
    testAGameThatStatedNoSizeGetsTheManifestItAlwaysDid();

    testTheFlagBeatsTheManifestWhichBeatsTheDefault();
    testHalfAnOverrideIsNotAnOverride();

    testAManifestCanAskForFullscreen();
    testAManifestThatSaysNothingIsWindowed();
    testFullscreenSurvivesTheRoundTripThePackagerUses();
    testAWindowedGameGetsTheManifestItAlwaysDid();
    testTheWindowedFlagBeatsTheFullscreenFlagWhichBeatsTheManifest();
    testAHiddenRunStartsWindowedAndUnfitted();

    testARequestWaitsToBeTaken();
    testTheLastRequestBeforeTheFrameWins();
    testAnUnusableWindowedSizeIsRefusedAndLatchesNothing();
    testAFullscreenModeIsAFullscreenRequestThatCarriesItsSize();
    testTheLastFullscreenRequestWinsWithOrWithoutAMode();
    testAModeTheMonitorDoesNotOfferIsRefusedAndLatchesNothing();
    testAFullscreenModeRunsAtTheDesktopsRateWhenItCan();
    testTheHighestRateIsChosenFromTheListAndTheDesktopAlike();
    testANamedRateIsThatRateOrNothing();
    testAFullscreenRequestCarriesItsRate();
    testTheRatesOfASizeAreListedOnceLowestFirst();
    testAFittedWindowIsTheMonitorsShapeInsideItsWorkArea();
    testACentredWindowKeepsItsTitleBarOnScreen();
    testAFitAndASizeAreOneRequestTheLaterWins();
    testAPreferredRateIsItsOwnRequest();
    testAManifestFitsItsWindowOnlyWhenItAsks();
    testTheStartupPumpIsOffByDefaultAndNeverInTheManifestsText();
    testTheScenePerformanceOptInsAreOffByDefaultAndNeverInTheManifestsText();
    testDynamicResolutionFindsTheLargestSizeAGpuKeepsUpWith();
    testDynamicResolutionIgnoresPausesLoadsAndOneSlowFrame();
    testDynamicResolutionRulesAndMendedConfigs();
    testAStepThatDoesNotPayForItselfIsTakenBackAndNotRepeatedForAWhile();
    testAStepThatBoughtARealShareIsKeptAndNeverOscillates();
    testDynamicResolutionTakesANewConfigWhileRunning();
    testTheOptInsOfE47AreOffByDefault();
    testARiseNeedsNo110FpsWhenTheGameAsksAndTheLoopIsNotPaced();
    testARiseThatDoesNotHoldWaitsBeforeTheNextOne();
    testThePixelFloorIsTheScaleThatKeepsTheTargetTallEnough();
    testTheFloorGivesWayOnlyWhenTheGameWouldBeUnplayablySlow();
    testARiseHoldDoublesWithEachFailureAndIsCapped();
    testARiseThatHeldIsNotHeldAgainstTheNextFailureAndReconfigureForgets();
    testTheRiseMarginSetsWhereTheWayUpOpens();
    testAFallIsMeasuredAtTheComfortableFloorFirst();
    testTheEmergencyFloorIsReachedFromJustAboveTheFloor();
    testAFloorThatRoseLiftsAPictureThatHadFallenBelowIt();
    testAPinnedSizeHoldsWhateverTheGpuDoes();
    testTheDeclaredConfigIsWorkedOutForEachWindowHeight();
    testTheRenderScaleControlLatchesTheLastRequestAndDropsOneWithNothingToAsk();
    testE50WithNoTiersAndNoSceneIsE47FrameForFrame();
    testE50TheQualityFloorForEachWindowAndScene();
    testE50TheSceneNoteIsLatchedLikeARequest();
    testE50ARequestForACeilingIsLatchedAndClampedAsAFixedOneIs();
    testE50WhetherAPickIsAlreadyAppliedInEveryState();
    testE50EachPickIsAConfigurationForItsWindow();
    testE50ACeilingFallsWhereAPinIsHeldAndRisesNoHigherThanItself();
    testE50ACeilingAtItsFloorRemembersEachScene();
    testE50ACeilingIsNeverSlowerThanAutomaticAndNeverExceeded();
    testE50ASlowTabletKeepsThirtyAtTheLargestSizeThatHoldsIt();
    testE50APhoneKeepsThirtyInItsMenuAndSixtyInItsLevels();
    testE50AFastTabletStaysInTheUpperTierThroughItsSlowStarts();
    testE50ACpuBoundPhoneKeepsItsPictureAndNeverProbes();
    testE50APacedLoopChangesTierOnlyWhenItMust();
    testE50AFailedProbeIsHeldOffAndTheSecondEndsTheProbing();
    testE50EachSceneKeepsItsOwnTierAndSize();
    testE50TheUpperTiersFloorIsTheQualityFloor();
    testE50ALevelThatCanHoldSixtyGoesBackUpSoon();
    testE50AHitchMovesNeitherTheSizeNorTheTier();
    testE50AFailedProbesHoldSurvivesTheScenesReloads();
    testE50ALoadFrameIsNotTheScenesSpeedAndTheSettleOutlastsIt();
    testE50AResumeSettlesAndForgetsNothing();
    testFramePerfSummarisesAWindowOfFrames();
    testTheGpuTimeIsInThePerfLineOnlyWhenItWasRead();
    testPerfVerdictSaysWhereTheFrameWaited();
    testThePerfOverlayKeepsAReportOfEachSizeMeasured();
    testTheAudioLinesJoinTheReportAndTheLogOnlyWhenThereAreSome();
    testTheProfilerCountsAndTimesQueueDrains();
    testTheProfilerHasAZoneForTheAssetWatcherAndANameForEveryZone();
    testThePerfAndWatcherFieldsAreOffByDefaultAndNeverInTheManifestText();
    testTheGpuTimerAndLabelFieldsAreOffByDefaultAndNeverInTheManifestText();
    testTheSceneSampleCapIsOffByDefaultAndClampedToOneTwoOrFour();
    testTheShadowMapResolutionIsOffByDefaultClampedAndNeverInTheManifestText();
    testTheLampShadowMapsCanHaveASizeOfTheirOwn();
    testTheShadowMapsFlagIsTheManifestsTwoNumbersForOneRun();
    testTheShadowQualityControlLatchesItsRequestsAndTheCapOnlyShortens();
    testTheLampShadowBudgetIsTwoAndTwoByDefaultClampedAndNeverInTheManifestText();
    testTheShadowMemoryIsTheBudgets();
    testTheVulkanMinimumIsOneTwoByDefaultAndClampedIntoZeroToTwo();
    testTheInstanceAsksForOneZeroOnlyOfASystemThatSpeaksNothingElse();
    testTheSceneLimitsAreNamedWhenShort();
    testTheGpuChosenAmongSeveral();
    testTheSceneSetAGpuGets();
    testTheOverlayPlacementIsThePictureByDefaultAndNeverInTheManifestsText();
    testTheFileLogCarriesElapsedTimeOnlyWhenAsked();
    testHidingTheCursorIsTheSameRequestInputArbitrates();
    testChoosePresentModeKeepsAutoExactlyAsItWas();
    testAPresentRequestRebuildsOnlyWhenThePreferenceChanges();
    testPresentAndLimitRequestsLatchBesideTheWindowOnes();
    testThePresentAndLimitFieldsAreTodaysByDefaultAndNeverInTheManifestText();
    testTheFramePacerNeverRunsAheadOfItsLimitAndDoesNotBurst();
    testTheFramePacerRepaysAFrameThatIsLessThanAnIntervalLate();
    testTheLimiterNeverUndershootsAndSpinsWhenSleepingCannotBeTrusted();
    testTheRealSleepNeverReturnsEarlyAndTheRealLimiterHoldsItsRate();
    testALimitedLoopIsNotMistakenForASlowOneByTheResolutionController();
    testTheTiersUnderACapJudgeAgainstTheCapsTarget();
    testTheLowerTierKeepsItsEmergencyFloorUnderACap();
    testUnderALimitWithRoomTheLowerTierStillRises();
    testADifferentCapForgetsWhatTheScenesLearned();
    testTheFrameLimitStartsAsTheRulesSayAndAGameCannotSlowACapture();
    testHidingAConfinedPointerLeavesItAlone();
    testAManifestNamesAFontTableOnlyWhenItHasOneAndTheRunPicksItByTheRules();
    testAManifestNamesAStringsFolderOnlyWhenItHasOneAndTheRunPicksItByTheRules();
    testAManifestNamesTheUiDirectionOnlyWhenItHasOneAndTheFlagWins();
    testTheModesAMenuListsAreTheTrueColourOnesOnceEach();
    testAWindowGoesFullscreenOnTheMonitorHoldingMostOfIt();

    testTheInputMapKeyIsReadAndWrittenOnlyWhenSet();
    testTheScriptPluginKeyIsReadForAGameAndWrittenOnlyWhenSet();
    testTheSkinPaletteBudgetIsReadClampedAndWrittenOnlyWhenNotTheDefault();

    testAPackagedFolderOutranksEverything();
    testARunFromTheEnginesRootIsLeftAsItWas();
    testAGameInItsOwnRepositoryFindsTheEngine();
    testARootWithoutTheFilesIsNoRoot();
    testMountedSourcesAreARootOnlyWhenNoFolderIs();
    testTheEnginesOwnBuildNamesNoRoot();
}

// The floor is the count (GCC 13.3 and Clang 18.1.3 agree, Linux x64): a floor far under what a suite makes lets a block of cases fall out of runTests() and stay green. Raised in step with the cases, never lowered.
// (HK5 steps 3 and 4: the lamp shadow sizes and the quality control add thirteen and eighteen, and the --shadow-maps override four, 4131 to 4166.)
// (HK8 steps 1 and 4: the lamp shadow budget and the memory it takes, thirty-five; 4201.)
// (Wave 6 integration: with the gather lane's twenty-seven cases, 4201 to 4228.)
TEST_MAIN("test_gameruntime", 4493)

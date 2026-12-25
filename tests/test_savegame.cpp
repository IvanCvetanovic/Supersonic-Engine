// The player's options as a file (S20, steps 2 and 3): PlayerSettings, and the volumes and controls it carries.
//
// What is held here, and by what instrument:
//   - THE TOLERANT READ. A table of damaged fields, one row per kind of damage (a wrong type, a number that is not finite, a size
//     past the range, half of a pair, a name that is no preset), each shown to drop THAT field with a warning that names its path
//     while every other field of the same document is read. A document that is not an object, not JSON or over a mebibyte is refused
//     whole and leaves the settings untouched.
//   - THE WRITE. A full settings round trips field for field and the second save is the first save's bytes; an empty one writes only
//     its version; unknown keys (a game's own, and a newer build's inside Video and Audio) are written back; a newer Version is
//     written back as it was.
//   - THE FILE. Load merges over what the caller set; a missing file is a first run and not an error; a truncated, empty,
//     zero-filled, over-large, array-rooted or directory-shaped primary is moved aside and the backup read; a Save keeps a backup
//     and never backs up a primary that does not read.
//   - APPLY. Against stand-ins for the window (its mode list, so the fall-back from an unlisted fullscreen mode is exercised), the
//     render scale control, the UI scale and the audio groups (a fake and a headless AudioEngine, through AudioVoiceControl's
//     GroupByName): what was asked, what was skipped and why.
//   - CONTROLS. The player's difference from a real authored map, exported, saved inside settings.json, read back and imported;
//     refused during a replay with the live bindings untouched.
//   - THE DETERMINISM CLAIM. A run of MainScene under two user-data folders with different settings hashes the same, a recording
//     made under one replays under the other, and a layer that DOES read a setting into a transform changes the hash and fails the
//     replay (the control: a harness that cannot see the difference proves nothing).
//
//   - SAVE SLOTS (S20, round 2, steps 4 and 5; core/SaveGame.hpp). A slot name that never leaves the folder, the envelope and its round trip (the same bytes
//     written twice, no clock in them), a table of 23 texts that are not whole slots and the 5-million-value refusal, a slot over the cap that is neither read nor
//     written, rotation to exactly N generations and a damaged primary that is not rotated over the good ones, a forked writer killed with SIGKILL at each of six
//     steps (every generation left whole or one place older), recovery from the newest whole generation with the damaged file kept, a missing primary that is not
//     answered from a backup, a slot from a newer build left where it is, a read-only folder and a held file as answers and not throws, migration hop by hop through an
//     injected table, List over hollow, truncated, hostile and thousands of files, Delete's order, and Restore: a Replace at the frame boundary through the S19 load path
//     (a persistent entity restored once, where a Switch restores it twice), a failed restore that destroys nothing, a recorded restore (`load 60 replace saves/slot.sav`)
//     and its replay, and a run that uses no slot being the run it was. Then the MEASUREMENT of what a slot does not bring back (a world with sleeping bodies, a script's
//     counter and timer and a random stream: the restored run differs from the original from its first hash, no one of the four hidden facts put back by hand closes it,
//     all four give the original's 61 hashes exactly), printed as `[S20 measured]` lines, beside the case that holds what it does bring back, bit for bit.
//
// Windows behaviours (rename over a held file, flush on close, %APPDATA%, a writer killed by TerminateProcess) are not here: tests/test_userdata.cpp and the S20 handoff.

#include "TestHarness.hpp"
#include "CheckpointWorlds.hpp"

#include "core/AnimationEvents.hpp"
#include "core/Application.hpp"
#include "core/AssetVersion.hpp"
#include "core/AudioEngine.hpp"
#include "core/AudioLedger.hpp"
#include "core/Components.hpp"
#include "core/ContactTracker.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityListCodec.hpp"
#include "core/CameraFollow.hpp"
#include "core/EntityLookup.hpp"
#include "core/EnvironmentSettings.hpp"
#include "core/EventQueue.hpp"
#include "core/GameRuntime.hpp"
#include "core/GlobalState.hpp"
#include "core/Input.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/InputMap.hpp"
#include "core/Json.hpp"
#include "core/JsonWriter.hpp"
#include "core/LaunchOptions.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/Localisation.hpp"
#include "core/PlayerSettings.hpp"
#include "core/InputRecording.hpp"
#include "core/RandomService.hpp"
#include "core/RenderScaleControl.hpp"
#include "core/ShadowQualityControl.hpp"
#include "core/SaveGame.hpp"
#include "core/SceneManager.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScriptPluginApi.h"
#include "core/ScriptPluginPath.hpp"
#include "core/ScriptRegistry.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateHash.hpp"
#include "core/TimeControl.hpp"
#include "core/TransformSystem.hpp"
#include "core/UICanvas.hpp"
#include "core/WindowControl.hpp"
#include "platform/ExecutablePath.hpp"
#include "platform/UserFile.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <clocale>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <csignal>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace Supersonic;

// The checks that exist only where a process can fork, drop its privileges or be killed: counted, so that the floor is what every platform reaches (see TEST_MAIN).
int g_posixOnlyChecks = 0;
namespace fs = std::filesystem;

namespace {

bool contains(const std::string& haystack, const std::string& needle) { return haystack.find(needle) != std::string::npos; }

fs::path scratch(const std::string& name) {
    const fs::path folder = fs::temp_directory_path() / ("ss_s20_savegame_" + name);
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    return folder;
}

void drop(const fs::path& folder) {
    std::error_code ec;
    fs::remove_all(folder, ec);
}

std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void spit(const fs::path& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

// The warning of `report` that begins "<path>:", if any.
bool warns(const LoadReport& report, const std::string& path) {
    return std::any_of(report.warnings.begin(), report.warnings.end(), [&](const std::string& w) { return w.rfind(path + ":", 0) == 0; });
}

// The detail of a named item, or "" when there is none: a stub or a regression must fail a CHECK here, not dereference null.
std::string detailOf(const ApplyReport& report, const std::string& what) {
    const ApplyReport::Item* item = report.Find(what);
    return item != nullptr ? item->detail : std::string{};
}

Json::Value parsed(const std::string& text) {
    Json::Value value;
    std::string error;
    CHECK_MSG(Json::Parse(text, value, error), text + ": " + error);
    return value;
}

std::string treeText(const Json::Value& value) {
    Json::Writer writer(false);
    writer.Tree(value);
    return writer.Take();
}

std::string serialized(const PlayerSettings& settings) {
    std::string text;
    std::string error;
    CHECK_MSG(settings.Serialize(text, &error), error);
    return text;
}

// A player's changes over an authored map, as a map: Jump on `key` (a name of InputNames), nothing else.
InputMap jumpOn(const std::string& key) {
    const std::string text = R"({"Version": 1, "Actions": [ { "Name": "Jump", "Sources": [ { "Type": "Key", "Key": ")" + key + R"(" } ] } ] })";
    InputMap map;
    std::string error;
    CHECK_MSG(InputMap::Parse(text, map, error), error);
    return map;
}

bool sameSettings(const PlayerSettings& a, const PlayerSettings& b) {
    const auto sameScale = [](const std::optional<RenderScaleRequest>& x, const std::optional<RenderScaleRequest>& y) {
        if (x.has_value() != y.has_value()) return false;
        return !x || (x->mode == y->mode && x->fraction == y->fraction);
    };
    if (a.fullscreen != b.fullscreen || a.windowSize != b.windowSize || a.fullscreenSize != b.fullscreenSize) return false;
    if (a.fullscreenRefresh != b.fullscreenRefresh || a.present != b.present || a.frameLimit != b.frameLimit) return false;
    if (!sameScale(a.renderScale, b.renderScale) || a.uiScale != b.uiScale || a.volumes != b.volumes || a.language != b.language) return false;
    if (a.controls.has_value() != b.controls.has_value() || (a.controls && !(*a.controls == *b.controls))) return false;
    if (a.Extras().size() != b.Extras().size()) return false;
    for (std::size_t i = 0; i < a.Extras().size(); ++i) {
        if (a.Extras()[i].first != b.Extras()[i].first || treeText(a.Extras()[i].second) != treeText(b.Extras()[i].second)) return false;
    }
    return true;
}

// Every field stated: what a player who changed everything has.
PlayerSettings fullSettings() {
    PlayerSettings s;
    s.fullscreen = true;
    s.windowSize = PlayerSettings::Size{1600, 900};
    s.fullscreenSize = PlayerSettings::Size{2560, 1440};
    s.fullscreenRefresh = 144u;
    s.present = PresentPreference::Vsync;
    s.frameLimit = 120u;
    s.renderScale = RenderScaleRequest{RenderScaleMode::Fixed, 0.75f};
    s.uiScale = 1.25f;
    s.volumes["Master"] = 0.8f;
    s.volumes["Music"] = 0.5f;
    s.volumes["Haunted"] = 0.3f;
    s.language = "sr";
    s.controls = jumpOn("W");
    CHECK(s.SetExtra("MyGame", parsed(R"({"Difficulty": 3, "Tags": ["a", "b"], "Nested": {"x": 1.5, "a": null}})")));
    CHECK(s.SetExtra("Slot", Json::Value(2.0)));
    return s;
}

// ---- Stand-ins -------------------------------------------------------------------------------------------------------------------

class StandInWindow final : public WindowControl {
public:
    bool IsFullscreen() const override { return fullscreen; }
    glm::uvec2 WindowSize() const override { return size; }
    std::vector<DisplayMode> DisplayModes() const override { return modes; }
    DisplayMode DesktopMode() const override { return desktop; }

    bool fullscreen{false};
    glm::uvec2 size{1280u, 720u};
    std::vector<DisplayMode> modes{{1920, 1080, 60}, {2560, 1440, 60}, {2560, 1440, 144}};
    DisplayMode desktop{1920, 1080, 60};
};

// An audio control that records what it was asked and names two groups of its own.
class FakeAudio final : public AudioVoiceControl {
public:
    void Stop(uint32_t) override {}
    float GetGroupGain(uint8_t group) const override {
        const auto it = gains.find(group);
        return it == gains.end() ? 1.0f : it->second;
    }
    void SetGroupGain(uint8_t group, float gain, float seconds) override {
        gains[group] = gain;
        lastSeconds = seconds;
        ++sets;
    }
    uint8_t GroupByName(const std::string& name) const override {
        if (name == "Master") return AudioGroups::Master;
        if (name == "Music") return AudioGroups::Music;
        if (name == "Haunted") return 9;
        return AudioGroups::Invalid;
    }

    std::map<uint8_t, float> gains;
    float lastSeconds{-1.0f};
    int sets{0};
};

// The same, with no GroupByName of its own: an engine-side fake that predates S20 must still compile and must answer "no such group".
class OldFakeAudio final : public AudioVoiceControl {
public:
    void Stop(uint32_t) override {}
    float GetGroupGain(uint8_t) const override { return 1.0f; }
    void SetGroupGain(uint8_t, float, float) override {}
};

// ---- The process, as a controls case begins and ends it -------------------------------------------------------------------------

const char* kAuthored = R"({
  "Version": 1,
  "Actions": [
    { "Name": "Jump", "Sources": [ { "Type": "Key", "Key": "Space" }, { "Type": "PadButton", "Button": "A", "Pad": 0 } ] },
    { "Name": "Fire", "Sources": [ { "Type": "Key", "Key": "F" } ] }
  ],
  "Axes": [
    { "Name": "MoveX", "Sources": [ { "Type": "KeyPair", "Positive": "D", "Negative": "A" } ] }
  ]
})";

void restProcess() {
    Input::IgnoreLiveDevices(false);
    Input::ClearBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
    Input::BeginTickInput();
    Input::DiscardPendingTickInput();
    Application::ClearQuitRequest();
}

} // namespace

// ============================================ the tolerant read ================================================================

static void testAnEmptyDocumentStatesNothingAndWritesOnlyItsVersion() {
    PlayerSettings empty;
    const std::string text = serialized(empty);
    Json::Value root = parsed(text);
    CHECK_MSG(root.IsObject() && root.AsObject().size() == 1 && root["Version"].AsNumber() == 1.0, "only the version: " + text);
    CHECK_MSG(!text.empty() && text.back() == '\n', "ends with a newline, as a text file should");

    PlayerSettings read;
    LoadReport report;
    CHECK(read.Parse("{\"Version\": 1}", report));
    CHECK_MSG(report.ok && report.warnings.empty() && report.error.empty(), "{\"Version\": 1} is a valid document that says nothing ({} is refused: testADocumentWithNoMemberAtAllIsNotASettingsFile)");
    CHECK_MSG(sameSettings(read, PlayerSettings{}), "and changes nothing");
    CHECK(read.FileVersion() == 1);

    // A byte order mark, as Notepad puts at the front of a file it saves.
    PlayerSettings bom;
    LoadReport bomReport;
    CHECK_MSG(bom.Parse("\xEF\xBB\xBF{\"Language\": \"de\"}", bomReport) && bom.language == "de", "a hand-edited file with a BOM reads");
}

static void testWhatIsWrittenReadsBackWithoutAWarning() {
    // A game's options screen can put anything in the struct. The file never holds what the reader would refuse.
    PlayerSettings s = fullSettings();
    s.windowSize = PlayerSettings::Size{10, 10};
    s.frameLimit = 7u;
    s.fullscreenRefresh = 5000u;
    s.uiScale = std::numeric_limits<float>::quiet_NaN();
    s.renderScale = RenderScaleRequest{RenderScaleMode::Fixed, 3.0f};
    s.volumes["Music"] = 2.0f;
    s.volumes["Loud"] = -1.0f;
    s.volumes[""] = 0.5f;
    s.language = "has space";
    std::string text, error;
    std::vector<std::string> skipped;
    CHECK_MSG(s.Serialize(text, &error, &skipped), error);
    CHECK_MSG(skipped.size() == 9, "each refused field is named once: " + std::to_string(skipped.size()));
    const auto named = [&](const std::string& path) {
        return std::any_of(skipped.begin(), skipped.end(), [&](const std::string& line) { return line.rfind(path + ":", 0) == 0 && contains(line, "not written"); });
    };
    CHECK_MSG(named("Video.WindowSize") && named("Video.FrameLimit") && named("Video.FullscreenRefresh") && named("Video.UiScale") && named("Video.RenderScale") &&
                  named("Audio.Volumes.Music") && named("Audio.Volumes.Loud") && named("Audio.Volumes.") && named("Language"),
              "and named by its path");
    PlayerSettings back;
    LoadReport report;
    CHECK_MSG(back.Parse(text, report) && report.warnings.empty(), "what was written reads back with nothing to warn about");
    CHECK_MSG(back.fullscreen == true && back.fullscreenSize && back.present == PresentPreference::Vsync && back.controls && back.Extra("MyGame") != nullptr,
              "and the valid fields beside them are written");
    CHECK_MSG(!back.windowSize && !back.frameLimit && !back.fullscreenRefresh && !back.uiScale && !back.renderScale && back.volumes.count("Music") == 0 && !back.language,
              "the refused ones are absent");
    CHECK_MSG(back.volumes.count("Master") == 1 && back.volumes.count("Haunted") == 1, "the other volumes stay");

    // Sixteen volume groups are the engine's slots: a seventeenth is left out and said.
    PlayerSettings many;
    for (int i = 0; i < 17; ++i) many.volumes["G" + std::string(i < 10 ? "0" : "") + std::to_string(i)] = 0.5f;
    skipped.clear();
    CHECK(many.Serialize(text, &error, &skipped));
    CHECK_MSG(skipped.size() == 1 && contains(skipped[0], "G16"), "the one past sixteen");
    PlayerSettings manyBack;   // a fresh one: `back` above holds two groups already, and the limit is of the merged set (testTheVolumesNeverPassTheGroupLimit)
    CHECK(manyBack.Parse(text, report) && report.warnings.empty() && manyBack.volumes.size() == 16);
    // And a file that holds more than sixteen is read for its first sixteen and says so once.
    std::string manyText = "{\"Audio\": {\"Volumes\": {";
    for (int i = 0; i < 20; ++i) manyText += std::string(i ? "," : "") + "\"V" + std::to_string(i) + "\": 0.5";
    manyText += "}}}";
    PlayerSettings fromFile;
    CHECK(fromFile.Parse(manyText, report));
    CHECK_MSG(fromFile.volumes.size() == 16 && report.warnings.size() == 1 && warns(report, "Audio.Volumes"), "sixteen groups read, one warning for the rest");

    // The limits of the sizes, at the edge: the window's own rule decides, so the reader and the writer cannot disagree with it.
    for (const auto& edge : std::vector<std::pair<std::uint32_t, bool>>{{63, false}, {64, true}, {16384, true}, {16385, false}}) {
        PlayerSettings at;
        at.windowSize = PlayerSettings::Size{edge.first, 720};
        skipped.clear();
        CHECK(at.Serialize(text, &error, &skipped));
        CHECK_MSG(skipped.empty() == edge.second && WindowControl::IsUsableWindowSize(edge.first, 720) == edge.second, "a window width of " + std::to_string(edge.first));
        PlayerSettings reread;
        CHECK_MSG(reread.Parse(text, report) && reread.windowSize.has_value() == edge.second, "and read back the same way");
    }
    for (const auto& edge : std::vector<std::pair<std::uint32_t, bool>>{{0, true}, {14, false}, {15, true}, {1000, true}, {1001, false}}) {
        PlayerSettings at;
        at.frameLimit = edge.first;
        skipped.clear();
        CHECK(at.Serialize(text, &error, &skipped));
        PlayerSettings reread;
        CHECK_MSG(skipped.empty() == edge.second && reread.Parse(text, report) && reread.frameLimit.has_value() == edge.second, "a frame limit of " + std::to_string(edge.first));
    }
    for (const auto& edge : std::vector<std::pair<float, bool>>{{0.24f, false}, {0.25f, true}, {4.0f, true}, {4.01f, false}}) {
        PlayerSettings at;
        at.uiScale = edge.first;
        skipped.clear();
        CHECK(at.Serialize(text, &error, &skipped));
        PlayerSettings reread;
        CHECK_MSG(skipped.empty() == edge.second && reread.Parse(text, report) && reread.uiScale.has_value() == edge.second, "a UI scale of " + std::to_string(edge.first));
    }
}

static void testEveryFieldRoundTripsAndTheSecondSaveIsTheFirstsBytes() {
    const PlayerSettings full = fullSettings();
    const std::string first = serialized(full);

    // Strict: no key twice, which a hand-written writer is where duplicate keys come from.
    Json::Value strict;
    std::string error;
    CHECK_MSG(Json::ParseStrict(first, strict, error), error);
    CHECK(strict["Version"].AsNumber() == 1.0);
    CHECK_MSG(strict["Video"]["WindowWidth"].AsNumber() == 1600.0 && strict["Video"]["WindowHeight"].AsNumber() == 900.0, "a size is two numbers");
    CHECK_MSG(strict["Video"]["Present"].AsString() == "vsync", "present is the engine's own word");
    CHECK_MSG(strict["Video"]["RenderScale"]["Mode"].AsString() == "fixed" && strict["Video"]["RenderScale"]["Fraction"].AsNumber() == 0.75, "the render scale");
    CHECK_MSG(strict["Audio"]["Volumes"]["Music"].AsNumber() == 0.5, "volumes are keyed by group name");
    CHECK_MSG(strict["Language"].AsString() == "sr", "language");
    CHECK_MSG(strict["Controls"]["Actions"].IsArray(), "the controls are controls.inputmap's own text, inside");
    CHECK_MSG(strict["MyGame"]["Difficulty"].AsNumber() == 3.0, "a game's own key is at the top level");
    CHECK_MSG(contains(first, "\"Version\": 1"), "pretty-printed for a person who opens the file");

    PlayerSettings back;
    LoadReport report;
    CHECK_MSG(back.Parse(first, report), report.error);
    CHECK_MSG(report.ok && report.warnings.empty(), "a file this build wrote has nothing to warn about");
    CHECK_MSG(sameSettings(back, full), "every field comes back");
    CHECK_MSG(serialized(back) == first, "and the second save is the first's bytes");

    // The order is the file's, not the settings'.
    const std::size_t video = first.find("\"Video\""), audio = first.find("\"Audio\""), language = first.find("\"Language\""), controls = first.find("\"Controls\""),
                      mine = first.find("\"MyGame\""), slot = first.find("\"Slot\"");
    CHECK_MSG(first.find("\"Version\"") < video && video < audio && audio < language && language < controls && controls < mine && mine < slot, "Version, Video, Audio, Language, Controls, then the extras in the order they were added");

    // Floats are the shortest text that reads back, so a volume the player typed is what is in the file.
    PlayerSettings volume;
    volume.volumes["Music"] = 0.8f;
    volume.uiScale = 1.1f;
    const std::string text = serialized(volume);
    CHECK_MSG(contains(text, "\"Music\": 0.8") && !contains(text, "0.800000"), text);
    CHECK_MSG(contains(text, "\"UiScale\": 1.1") && !contains(text, "1.100000"), text);
    PlayerSettings again;
    CHECK(again.Parse(text, report));
    CHECK_MSG(again.volumes["Music"] == 0.8f && again.uiScale == 1.1f, "bit for bit");

    // What is not stated is not written: no empty sections.
    PlayerSettings sparse;
    sparse.language = "en";
    const std::string sparseText = serialized(sparse);
    CHECK_MSG(!contains(sparseText, "Video") && !contains(sparseText, "Audio") && !contains(sparseText, "Controls"), sparseText);
}

namespace {

// The document a damaged-field row is cut from: every field stated, with the values of `fromFile()`, each in a slot a row can replace.
struct SlotText {
    std::map<std::string, std::string> slot{
        {"Version", "1"},
        {"Fullscreen", R"("Fullscreen": false)"},
        {"WindowSize", R"("WindowWidth": 1280, "WindowHeight": 720)"},
        {"FullscreenSize", R"("FullscreenWidth": 1920, "FullscreenHeight": 1080)"},
        {"FullscreenRefresh", R"("FullscreenRefresh": 60)"},
        {"Present", R"("Present": "uncapped")"},
        {"FrameLimit", R"("FrameLimit": 60)"},
        {"RenderScale", R"("RenderScale": { "Mode": "capped", "Fraction": 0.5 })"},
        {"UiScale", R"("UiScale": 2)"},
        {"Volume.Music", R"("Music": 0.1)"},
        {"Volume.Sfx", R"("Sfx": 0.2)"},
        {"Language", R"("Language": "de")"},
    };
    std::string controls = R"({"Version": 1, "Actions": [ { "Name": "Jump", "Sources": [ { "Type": "Key", "Key": "Q" } ] } ] })";
    std::string video;      // non-empty: replaces the whole Video value
    std::string audio;      // non-empty: replaces the whole Audio value
    std::string volumes;    // non-empty: replaces the Volumes value
    std::string controlsValue;   // non-empty: replaces the Controls value

    std::string document() const {
        std::string videoText = video;
        if (videoText.empty()) {
            videoText = "{ ";
            bool first = true;
            for (const char* name : {"Fullscreen", "WindowSize", "FullscreenSize", "FullscreenRefresh", "Present", "FrameLimit", "RenderScale", "UiScale"}) {
                const std::string& text = slot.at(name);
                if (text.empty()) continue;
                videoText += (first ? "" : ", ") + text;
                first = false;
            }
            videoText += " }";
        }
        std::string volumesText = volumes;
        if (volumesText.empty()) {
            volumesText = "{ ";
            bool first = true;
            for (const char* name : {"Volume.Music", "Volume.Sfx"}) {
                const std::string& text = slot.at(name);
                if (text.empty()) continue;
                volumesText += (first ? "" : ", ") + text;
                first = false;
            }
            volumesText += " }";
        }
        const std::string audioText = audio.empty() ? "{ \"Volumes\": " + volumesText + " }" : audio;
        const std::string controlsText = controlsValue.empty() ? controls : controlsValue;
        return "{ \"Version\": " + slot.at("Version") + ", \"Video\": " + videoText + ", \"Audio\": " + audioText +
               ", " + slot.at("Language") + ", \"Controls\": " + controlsText + " }";
    }
};

// The settings the caller held before the load: different from the file's in every field.
PlayerSettings callersSettings() {
    PlayerSettings s;
    s.fullscreen = true;
    s.windowSize = PlayerSettings::Size{1600, 900};
    s.fullscreenSize = PlayerSettings::Size{2560, 1440};
    s.fullscreenRefresh = 144u;
    s.present = PresentPreference::Vsync;
    s.frameLimit = 120u;
    s.renderScale = RenderScaleRequest{RenderScaleMode::Fixed, 0.75f};
    s.uiScale = 1.25f;
    s.volumes["Master"] = 0.8f;
    s.volumes["Music"] = 0.5f;
    s.volumes["Sfx"] = 0.6f;
    s.language = "sr";
    s.controls = jumpOn("W");
    CHECK(s.SetExtra("Keep", Json::Value(std::string("me"))));
    return s;
}

// What the file says, merged over callersSettings() EXCEPT for the slots in `lost`, which stay as the caller had them.
PlayerSettings expectedAfter(const std::vector<std::string>& lost) {
    PlayerSettings expected = callersSettings();
    const PlayerSettings file = [] {
        PlayerSettings s;
        s.fullscreen = false;
        s.windowSize = PlayerSettings::Size{1280, 720};
        s.fullscreenSize = PlayerSettings::Size{1920, 1080};
        s.fullscreenRefresh = 60u;
        s.present = PresentPreference::Uncapped;
        s.frameLimit = 60u;
        s.renderScale = RenderScaleRequest{RenderScaleMode::Capped, 0.5f};
        s.uiScale = 2.0f;
        s.language = "de";
        s.controls = jumpOn("Q");
        return s;
    }();
    const auto kept = [&](const char* name) { return std::find(lost.begin(), lost.end(), std::string(name)) == lost.end(); };
    if (kept("Fullscreen")) expected.fullscreen = file.fullscreen;
    if (kept("WindowSize")) expected.windowSize = file.windowSize;
    if (kept("FullscreenSize")) expected.fullscreenSize = file.fullscreenSize;
    if (kept("FullscreenRefresh")) expected.fullscreenRefresh = file.fullscreenRefresh;
    if (kept("Present")) expected.present = file.present;
    if (kept("FrameLimit")) expected.frameLimit = file.frameLimit;
    if (kept("RenderScale")) expected.renderScale = file.renderScale;
    if (kept("UiScale")) expected.uiScale = file.uiScale;
    if (kept("Volume.Music")) expected.volumes["Music"] = 0.1f;
    if (kept("Volume.Sfx")) expected.volumes["Sfx"] = 0.2f;
    if (kept("Language")) expected.language = file.language;
    if (kept("Controls")) expected.controls = file.controls;
    return expected;
}

struct Damage {
    const char* slot;                  // the slot whose text the row replaces ("Video", "Audio", "Volumes" and "Controls" replace a whole value)
    std::string bad;
    std::vector<std::string> lost;     // the slots that must keep the caller's value
    const char* path;                  // the warning that must say which field it was
    const char* why;
};

} // namespace

static void testADamagedFieldDropsOnlyItselfAndNamesItsPath() {
    const std::vector<Damage> rows = {
        {"Fullscreen", R"("Fullscreen": "yes")", {"Fullscreen"}, "Video.Fullscreen", "a string for a bool"},
        {"Fullscreen", R"("Fullscreen": 1)", {"Fullscreen"}, "Video.Fullscreen", "a number for a bool"},
        {"WindowSize", R"("WindowWidth": 1600)", {"WindowSize"}, "Video.WindowSize", "a width with no height"},
        {"WindowSize", R"("WindowHeight": 900)", {"WindowSize"}, "Video.WindowSize", "a height with no width"},
        {"WindowSize", R"("WindowWidth": 10, "WindowHeight": 600)", {"WindowSize"}, "Video.WindowSize", "a width under the smallest window"},
        {"WindowSize", R"("WindowWidth": 20000, "WindowHeight": 600)", {"WindowSize"}, "Video.WindowSize", "a width over the largest"},
        {"WindowSize", R"("WindowWidth": 1600.5, "WindowHeight": 900)", {"WindowSize"}, "Video.WindowSize", "a width that is not a whole number"},
        {"WindowSize", R"("WindowWidth": "1600", "WindowHeight": 900)", {"WindowSize"}, "Video.WindowSize", "a width that is text"},
        {"WindowSize", R"("WindowWidth": 1e999, "WindowHeight": 900)", {"WindowSize"}, "Video.WindowSize", "a width that is infinity"},
        {"WindowSize", R"("WindowWidth": -5, "WindowHeight": 900)", {"WindowSize"}, "Video.WindowSize", "a negative width"},
        {"FullscreenSize", R"("FullscreenWidth": 2560)", {"FullscreenSize"}, "Video.FullscreenSize", "half of a mode"},
        {"FullscreenSize", R"("FullscreenWidth": 0, "FullscreenHeight": 0)", {"FullscreenSize"}, "Video.FullscreenSize", "a mode of nothing"},
        {"FullscreenRefresh", R"("FullscreenRefresh": 5000)", {"FullscreenRefresh"}, "Video.FullscreenRefresh", "a refresh rate past 1000"},
        {"FullscreenRefresh", R"("FullscreenRefresh": -1)", {"FullscreenRefresh"}, "Video.FullscreenRefresh", "a negative refresh rate"},
        {"FullscreenRefresh", R"("FullscreenRefresh": 59.94)", {"FullscreenRefresh"}, "Video.FullscreenRefresh", "a refresh rate that is not whole (DisplayModes lists Hz)"},
        {"Present", R"("Present": "turbo")", {"Present"}, "Video.Present", "a present word that is none"},
        {"Present", R"("Present": 3)", {"Present"}, "Video.Present", "a number for a present word"},
        {"Present", R"("Present": "Vsync")", {"Present"}, "Video.Present", "a differently cased word (ParsePresentPreference is exact)"},
        {"FrameLimit", R"("FrameLimit": 10)", {"FrameLimit"}, "Video.FrameLimit", "a limit under 15"},
        {"FrameLimit", R"("FrameLimit": 1001)", {"FrameLimit"}, "Video.FrameLimit", "a limit over 1000"},
        {"FrameLimit", R"("FrameLimit": 60.5)", {"FrameLimit"}, "Video.FrameLimit", "a fractional limit"},
        {"FrameLimit", R"("FrameLimit": -1)", {"FrameLimit"}, "Video.FrameLimit", "a negative limit"},
        {"FrameLimit", R"("FrameLimit": "60")", {"FrameLimit"}, "Video.FrameLimit", "a limit that is text"},
        {"RenderScale", R"("RenderScale": "fixed")", {"RenderScale"}, "Video.RenderScale", "text where an object goes"},
        {"RenderScale", R"("RenderScale": { "Mode": "fixed" })", {"RenderScale"}, "Video.RenderScale", "a fixed scale with no fraction"},
        {"RenderScale", R"("RenderScale": { "Mode": "fixed", "Fraction": 0 })", {"RenderScale"}, "Video.RenderScale", "a fraction of nothing"},
        {"RenderScale", R"("RenderScale": { "Mode": "fixed", "Fraction": 1.5 })", {"RenderScale"}, "Video.RenderScale", "a fraction over the whole"},
        {"RenderScale", R"("RenderScale": { "Mode": "loud", "Fraction": 0.5 })", {"RenderScale"}, "Video.RenderScale", "a mode that is none"},
        {"RenderScale", R"("RenderScale": { "Fraction": 0.5 })", {"RenderScale"}, "Video.RenderScale", "no mode"},
        {"RenderScale", R"("RenderScale": { "Mode": "capped", "Fraction": 1e999 })", {"RenderScale"}, "Video.RenderScale", "an infinite fraction"},
        {"RenderScale", R"("RenderScale": { "Mode": "capped", "Fraction": "half" })", {"RenderScale"}, "Video.RenderScale", "a fraction that is text"},
        {"UiScale", R"("UiScale": 0.1)", {"UiScale"}, "Video.UiScale", "a UI scale under a quarter"},
        {"UiScale", R"("UiScale": 5)", {"UiScale"}, "Video.UiScale", "a UI scale over four"},
        {"UiScale", R"("UiScale": 1e999)", {"UiScale"}, "Video.UiScale", "an infinite UI scale"},
        {"UiScale", R"("UiScale": "big")", {"UiScale"}, "Video.UiScale", "a UI scale that is text"},
        {"UiScale", R"("UiScale": -1)", {"UiScale"}, "Video.UiScale", "a negative UI scale"},
        {"Volumes", R"("loud")", {"Volume.Music", "Volume.Sfx"}, "Audio.Volumes", "text where an object goes"},
        {"Volume.Music", R"("Music": 2)", {"Volume.Music"}, "Audio.Volumes.Music", "a gain over 1"},
        {"Volume.Music", R"("Music": -0.1)", {"Volume.Music"}, "Audio.Volumes.Music", "a negative gain"},
        {"Volume.Music", R"("Music": "x")", {"Volume.Music"}, "Audio.Volumes.Music", "a gain that is text"},
        {"Volume.Music", R"("Music": 1e999)", {"Volume.Music"}, "Audio.Volumes.Music", "an infinite gain"},
        {"Volume.Music", R"("Music": null)", {"Volume.Music"}, "Audio.Volumes.Music", "a gain that is null"},
        {"Volume.Music", R"("Music": true)", {"Volume.Music"}, "Audio.Volumes.Music", "a gain that is a bool"},
        {"Language", R"("Language": "sr/rs")", {"Language"}, "Language", "a language with a slash"},
        {"Language", R"("Language": "")", {"Language"}, "Language", "an empty language"},
        {"Language", R"("Language": 5)", {"Language"}, "Language", "a number for a language"},
        {"Language", R"("Language": "has space")", {"Language"}, "Language", "a language with a space"},
        {"Language", std::string(R"("Language": ")") + std::string(33, 'a') + "\"", {"Language"}, "Language", "a language of 33 bytes"},
        {"Controls", R"("loud")", {"Controls"}, "Controls", "controls that are text"},
        {"Controls", R"({"Version": 99})", {"Controls"}, "Controls", "controls of a version this build does not know"},
        {"Controls", R"({"Version": 1, "Actions": [ { "Name": "Jump", "Sources": [ { "Type": "Key", "Key": "Spcae" } ] } ] })", {"Controls"}, "Controls", "a key name that is none"},
        {"Controls", "[]", {"Controls"}, "Controls", "controls that are a list"},
        {"Video", R"("full")", {"Fullscreen", "WindowSize", "FullscreenSize", "FullscreenRefresh", "Present", "FrameLimit", "RenderScale", "UiScale"}, "Video", "a Video that is text"},
        {"Video", "[1]", {"Fullscreen", "WindowSize", "FullscreenSize", "FullscreenRefresh", "Present", "FrameLimit", "RenderScale", "UiScale"}, "Video", "a Video that is a list"},
        {"Audio", "[]", {"Volume.Music", "Volume.Sfx"}, "Audio", "an Audio that is a list"},
        {"Audio", "7", {"Volume.Music", "Volume.Sfx"}, "Audio", "an Audio that is a number"},
        {"Version", R"("one")", {}, "Version", "a version that is text"},
        {"Version", "0", {}, "Version", "version zero"},
        {"Version", "1.5", {}, "Version", "a fractional version"},
        {"Version", "-3", {}, "Version", "a negative version"},
    };

    for (const Damage& row : rows) {
        SlotText text;
        const std::string slot = row.slot;
        if (slot == "Video") text.video = row.bad;
        else if (slot == "Audio") text.audio = row.bad;
        else if (slot == "Volumes") text.volumes = row.bad;
        else if (slot == "Controls") text.controlsValue = row.bad;
        else text.slot[slot] = row.bad;
        const std::string document = text.document();

        PlayerSettings got = callersSettings();
        LoadReport report;
        const bool ok = got.Parse(document, report);
        const std::string label = std::string(row.why) + ": " + document;
        CHECK_MSG(ok && report.ok, label + " (" + report.error + ")");
        CHECK_MSG(sameSettings(got, expectedAfter(row.lost)), "only the damaged field keeps the caller's value, every other field is the file's: " + label);
        CHECK_MSG(report.warnings.size() == 1 && warns(report, row.path), std::string("one warning, naming ") + row.path + ": " + label +
                                                                              (report.warnings.empty() ? "" : " (got " + report.warnings[0] + ")"));
        CHECK_MSG(report.error.empty(), label);
        if (slot == "Version") CHECK_MSG(got.FileVersion() == 1, "a version that is none is read as 1: " + label);
    }
}

static void testWhatIsNotAnObjectIsRefusedWholeAndLeavesTheSettingsAlone() {
    std::vector<std::pair<std::string, std::string>> refused = {
        {"", "an empty text"},
        {"   \n", "only whitespace"},
        {"[]", "a list"},
        {"null", "null"},
        {"7", "a number"},
        {"\"settings\"", "a string"},
        {"{\"Version\": 1", "an object cut short"},
        {"{\"Version\": 1} x", "text after the object"},
        {std::string(64, '\0'), "zeros, as a file the file system lengthened"},
        {"\x01\x02 not json", "garbage"},
        {std::string(70, '[') + std::string(70, ']'), "nesting past what the parser reads"},
        {"{\"Pad\": \"" + std::string(PlayerSettings::kMaxBytes, 'x') + "\"}", "a document over a mebibyte"},
    };
    {
        std::string deepExtra = "{\"Deep\": ";
        for (int i = 0; i < 64; ++i) deepExtra += "[";
        for (int i = 0; i < 64; ++i) deepExtra += "]";
        deepExtra += "}";
        refused.emplace_back(deepExtra, "an extra nested past the parser's depth");
    }
    for (const auto& [text, what] : refused) {
        PlayerSettings settings = fullSettings();
        const std::string before = serialized(settings);
        LoadReport report;
        CHECK_MSG(!settings.Parse(text, report), what);
        CHECK_MSG(!report.ok && !report.error.empty(), std::string(what) + ": the report says why");
        CHECK_MSG(serialized(settings) == before, std::string(what) + ": the settings are untouched");
    }
}

// ============================================ unknown keys and versions ========================================================

static void testUnknownKeysAreKeptAndWrittenBack() {
    const std::string document = R"({
      "Version": 1,
      "Video": { "UiScale": 1.5, "Gamma": 1.2, "FutureList": [1, 2, {"a": true}], "RenderScale": { "Mode": "automatic", "Future": "yes" } },
      "Audio": { "Reverb": "hall", "Volumes": { "Music": 0.2 } },
      "MyGame": { "Difficulty": 3, "Tags": ["a", "b"] },
      "Zeta": null,
      "Alpha": [1, 2, 3]
    })";
    PlayerSettings settings;
    LoadReport report;
    CHECK_MSG(settings.Parse(document, report) && report.warnings.empty(), report.error);
    CHECK_MSG(settings.Extras().size() == 3 && settings.Extras()[0].first == "MyGame" && settings.Extras()[1].first == "Zeta" && settings.Extras()[2].first == "Alpha",
              "a game's own keys, in the order the file wrote them (not alphabetical)");
    const Json::Value* mine = settings.Extra("MyGame");
    CHECK_MSG(mine != nullptr && (*mine)["Difficulty"].AsNumber() == 3.0 && (*mine)["Tags"].AsArray().size() == 2, "any JSON type");
    CHECK_MSG(settings.Extra("Zeta") != nullptr && settings.Extra("Zeta")->GetType() == Json::Type::Null, "null is a value");
    CHECK(settings.Extra("Missing") == nullptr);
    CHECK_MSG(settings.uiScale == 1.5f && settings.volumes["Music"] == 0.2f && settings.renderScale && settings.renderScale->mode == RenderScaleMode::Automatic, "the known keys beside them are read");

    const std::string text = serialized(settings);
    Json::Value root = parsed(text);
    CHECK_MSG(root["Video"]["Gamma"].AsNumber() == 1.2, "an unknown key of Video survives a save: " + text);
    CHECK_MSG(root["Video"]["FutureList"].AsArray().size() == 3 && root["Video"]["FutureList"].AsArray()[2]["a"].AsBool(), "with its structure");
    CHECK_MSG(root["Video"]["RenderScale"]["Future"].AsString() == "yes", "and one inside RenderScale");
    CHECK_MSG(root["Audio"]["Reverb"].AsString() == "hall", "and one of Audio");
    CHECK_MSG(root["MyGame"]["Difficulty"].AsNumber() == 3.0 && root["Alpha"].AsArray().size() == 3, "and the game's own");
    CHECK_MSG(text.find("\"MyGame\"") < text.find("\"Zeta\"") && text.find("\"Zeta\"") < text.find("\"Alpha\""), "in the order read");

    PlayerSettings again;
    CHECK(again.Parse(text, report));
    CHECK_MSG(serialized(again) == text, "a second round trip changes nothing");

    // A later parse replaces a kept key's value and keeps the keys it does not mention (merge).
    LoadReport more;
    CHECK(settings.Parse(R"({"MyGame": {"Difficulty": 9}, "Added": 1, "Video": {"Gamma": 2}})", more));
    CHECK_MSG(settings.Extras().size() == 4 && settings.Extras()[3].first == "Added" && (settings.Extra("MyGame") != nullptr && (*settings.Extra("MyGame"))["Difficulty"].AsNumber() == 9.0) &&
                  settings.Extra("Zeta") != nullptr,
              "extras merge by key");
    CHECK_MSG(contains(serialized(settings), "\"Gamma\": 2") && contains(serialized(settings), "FutureList"), "a kept Video key is replaced by name and the others stay");

    // SetExtra's rules.
    PlayerSettings extras;
    std::string why;
    for (const char* reserved : {"Version", "Video", "Audio", "Language", "Controls"}) {
        CHECK_MSG(PlayerSettings::IsReservedName(reserved) && !extras.SetExtra(reserved, Json::Value(1.0), &why) && !why.empty(), std::string(reserved) + " is the engine's");
    }
    CHECK_MSG(!PlayerSettings::IsReservedName("MyGame"), "a game's name is not reserved");
    CHECK_MSG(!extras.SetExtra("", Json::Value(1.0), &why) && !why.empty(), "an empty name");
    CHECK_MSG(!extras.SetExtra(std::string(PlayerSettings::kMaxNameBytes + 1, 'k'), Json::Value(1.0), &why), "a name past the limit");
    CHECK_MSG(extras.SetExtra(std::string(PlayerSettings::kMaxNameBytes, 'k'), Json::Value(1.0)), "a name at it");
    CHECK(extras.Extras().size() == 1);
    CHECK(extras.SetExtra("a", Json::Value(1.0)) && extras.SetExtra("b", Json::Value(2.0)) && extras.SetExtra("a", Json::Value(3.0)));
    CHECK_MSG(extras.Extras().size() == 3 && extras.Extras()[1].first == "a" && extras.Extra("a") != nullptr && extras.Extra("a")->AsNumber() == 3.0, "a name set again is replaced in place");
    CHECK(extras.RemoveExtra("a") && !extras.RemoveExtra("a") && extras.Extra("a") == nullptr && extras.Extras().size() == 2);

    // A value nested past the parser's depth cannot be written so that it reads, and is refused at the save.
    Json::Value deep;
    for (int i = 0; i < 70; ++i) deep = Json::Value(Json::Array{deep});
    PlayerSettings unwritable;
    CHECK(unwritable.SetExtra("Deep", deep));
    std::string text2, error;
    CHECK_MSG(!unwritable.Serialize(text2, &error) && !error.empty(), "an extra nested past the depth is an error at the write, not a file nobody can read");
}

static void testANewerVersionReadsWhatItKnowsAndIsWrittenBackAsItWas() {
    PlayerSettings settings;
    LoadReport report;
    CHECK(settings.Parse(R"({"Version": 3, "Language": "fr", "Video": {"UiScale": 1.5, "Teleport": true}})", report));
    CHECK_MSG(report.ok && report.fileVersion == 3 && settings.FileVersion() == 3, "the version is remembered");
    CHECK_MSG(settings.language == "fr" && settings.uiScale == 1.5f, "what this build knows is read");
    CHECK_MSG(report.warnings.size() == 1 && warns(report, "Version") && contains(report.warnings[0], "newer"), "and a warning says the file is from a newer build");
    const std::string text = serialized(settings);
    CHECK_MSG(parsed(text)["Version"].AsNumber() == 3.0, "written back as it was: " + text);
    CHECK_MSG(parsed(text)["Video"]["Teleport"].AsBool(), "with what this build does not know");

    // Settings made in memory are this build's; one older document read into a newer one does not lower it.
    CHECK(PlayerSettings{}.FileVersion() == PlayerSettings::kVersion);
    LoadReport older;
    CHECK(settings.Parse(R"({"Version": 1, "Language": "de"})", older));
    CHECK_MSG(older.fileVersion == 1 && settings.FileVersion() == 3 && older.warnings.empty(), "a version once seen is not lowered by an older file");
    PlayerSettings one;
    CHECK(one.Parse(R"({"Version": 1})", older));
    CHECK(one.FileVersion() == 1 && parsed(serialized(one))["Version"].AsNumber() == 1.0);
}

// ============================================ the file =========================================================================

static void testLoadMergesAndAMissingFileIsAFirstRun() {
    const fs::path folder = scratch("load");
    const fs::path path = folder / "game" / "settings.json";

    PlayerSettings defaults = callersSettings();
    const std::string before = serialized(defaults);
    LoadReport none;
    CHECK_MSG(!defaults.Load(path, none), "no file");
    CHECK_MSG(!none.ok && none.source == LoadReport::Source::None && none.warnings.empty() && none.error.empty() && none.note.empty(), "a first run is not an error and says nothing");
    CHECK_MSG(serialized(defaults) == before, "and changes nothing");

    spit(path, R"({"Version": 1, "Language": "de", "Video": {"UiScale": 2}, "Audio": {"Volumes": {"Sfx": 0.2}}, "Mine": 7})");
    LoadReport report;
    CHECK_MSG(defaults.Load(path, report), report.error);
    CHECK_MSG(report.ok && report.source == LoadReport::Source::Primary && report.warnings.empty() && report.note.empty(), "read from the primary");
    CHECK_MSG(defaults.language == "de" && defaults.uiScale == 2.0f && defaults.volumes["Sfx"] == 0.2f, "what the file states replaces the caller's");
    CHECK_MSG(defaults.fullscreen == true && defaults.windowSize && defaults.windowSize->width == 1600 && defaults.volumes["Music"] == 0.5f && defaults.volumes["Master"] == 0.8f,
              "what it leaves out keeps the caller's, volumes by name");
    CHECK_MSG(defaults.Extra("Keep") != nullptr && defaults.Extra("Mine") != nullptr, "extras merge by key");

    // A file whose every field is damaged is still a document: nothing changes, and the primary is not replaced by the backup.
    spit(fs::path(path.string() + ".bak"), R"({"Language": "xx"})");
    spit(path, R"({"Version": 1, "Language": 5, "Video": {"UiScale": "big"}})");
    PlayerSettings before2 = callersSettings();
    LoadReport damaged;
    CHECK(before2.Load(path, damaged));
    CHECK_MSG(damaged.source == LoadReport::Source::Primary && damaged.warnings.size() == 2 && before2.language == "sr", "damaged fields are warned about and the primary stands");
    drop(folder);
}

static void testARefusedPrimaryIsMovedAsideAndTheBackupRead() {
    const fs::path folder = scratch("recover");
    const std::string good = serialized(fullSettings());
    const std::string backup = [] {
        PlayerSettings s;
        s.language = "from-backup";
        return serialized(s);
    }();

    struct Case {
        const char* what;
        std::function<void(const fs::path&)> make;
        const char* wordInNote;
    };
    const std::vector<Case> cases = {
        {"truncated", [&](const fs::path& p) { spit(p, good.substr(0, good.size() / 2)); }, "not used"},
        {"empty", [&](const fs::path& p) { spit(p, ""); }, "not used"},
        {"zero-filled", [&](const fs::path& p) { spit(p, std::string(200, '\0')); }, "not used"},
        {"an array", [&](const fs::path& p) { spit(p, "[1, 2]"); }, "not used"},
        {"a directory", [&](const fs::path& p) { std::error_code ec; fs::create_directories(p / "inside", ec); }, "not used"},
    };
    for (const Case& c : cases) {
        const fs::path path = folder / c.what / "settings.json";
        spit(fs::path(path.string() + ".bak"), backup);
        std::error_code ec;
        fs::remove_all(path, ec);
        c.make(path);
        PlayerSettings settings = callersSettings();
        LoadReport report;
        CHECK_MSG(settings.Load(path, report), std::string(c.what) + ": " + report.error + " " + report.note);
        CHECK_MSG(report.ok && report.source == LoadReport::Source::Backup, std::string(c.what) + ": the backup was read");
        CHECK_MSG(settings.language == "from-backup", std::string(c.what) + ": and merged");
        CHECK_MSG(contains(report.note, c.wordInNote) && contains(report.note, "settings.json.bad-1") && contains(report.note, "settings.json.bak"), std::string(c.what) + ": the note says what happened: " + report.note);
        CHECK_MSG(report.movedTo == "settings.json.bad-1", std::string(c.what) + ": " + report.movedTo);
        CHECK_MSG(fs::exists(path.string() + ".bad-1") && !fs::exists(path), std::string(c.what) + ": the primary is moved aside, not deleted, so the next save has its name");
    }

    // Neither usable: untouched, and the note says so.
    {
        const fs::path path = folder / "neither" / "settings.json";
        spit(path, "garbage");
        spit(fs::path(path.string() + ".bak"), "also garbage");
        PlayerSettings settings = callersSettings();
        const std::string before = serialized(settings);
        LoadReport report;
        CHECK_MSG(!settings.Load(path, report) && !report.ok && report.source == LoadReport::Source::None, "nothing usable");
        CHECK_MSG(contains(report.note, "not usable either"), report.note);
        CHECK_MSG(serialized(settings) == before, "the settings are untouched");
    }
    // Primary gone, backup there: the player deleted the file to reset it, and is not handed the old one back.
    {
        const fs::path path = folder / "reset" / "settings.json";
        spit(fs::path(path.string() + ".bak"), backup);
        PlayerSettings settings = callersSettings();
        LoadReport report;
        CHECK_MSG(!settings.Load(path, report) && report.source == LoadReport::Source::None && settings.language == "sr", "a missing primary is a first run, the backup is not read");
    }
    drop(folder);
}

static void testAnOversizeSettingsFileIsNeverCutAndIsKeptBeforeASaveReplacesIt() {
    // A file over the reader's limit is not damaged, it is over a limit, and the slot store's rule for that (S20 finding 14) holds here: never moved, cut or replaced without a copy of it whole.
    // Load leaves it where it is and reads the .bak; the next Save, which is the player choosing new settings, keeps a whole copy of it first.
    const fs::path folder = scratch("oversize");
    const fs::path path = folder / "settings.json";
    const std::string huge = "{\"Pad\": \"" + std::string(PlayerSettings::kMaxBytes + 10, 'x') + "\"}";
    PlayerSettings saved;
    saved.language = "from-backup";
    spit(fs::path(path.string() + ".bak"), serialized(saved));
    spit(path, huge);

    for (int start = 1; start <= 3; ++start) {
        PlayerSettings settings = callersSettings();
        LoadReport report;
        CHECK_MSG(settings.Load(path, report) && report.source == LoadReport::Source::Backup && settings.language == "from-backup", report.error + " " + report.note);
        CHECK_MSG(report.movedTo.empty() && slurp(path) == huge && !fs::exists(path.string() + ".bad-1"), "start " + std::to_string(start) + ": nothing is moved and nothing is made: " + report.note);
        CHECK_MSG(contains(report.note, "left where it is") && contains(report.note, "settings.json.bak"), "the note says so: " + report.note);
    }

    PlayerSettings next = callersSettings();
    LoadReport report;
    CHECK(next.Load(path, report));
    next.language = "after";
    std::string error;
    std::string warning;
    CHECK_MSG(next.Save(path, error, &warning), error);
    CHECK_MSG(slurp(path) == serialized(next), "the new settings are saved");
    CHECK_MSG(slurp(path.string() + ".bad-1") == huge, "a whole copy of the file that was over the limit is kept first");
    CHECK_MSG(slurp(path.string() + ".bak") == serialized(saved), "and it is not made the backup, which is still the file that reads");
    CHECK_MSG(contains(warning, "settings.json.bad-1"), "the save says where it went: " + warning);

    // Kept once: a save on top of a normal file copies nothing.
    next.language = "again";
    warning.clear();
    CHECK_MSG(next.Save(path, error, &warning) && warning.empty(), error + " " + warning);
    CHECK_MSG(!fs::exists(path.string() + ".bad-2"), "nothing more is copied");

    // A file AT the limit is read, so it is not one to keep a copy of.
    {
        const fs::path atLimit = folder / "limit" / "settings.json";
        std::string at = "{\"Version\": 1, \"Pad\": \"";
        at += std::string(PlayerSettings::kMaxBytes - at.size() - 2, 'x') + "\"}";
        CHECK(at.size() == PlayerSettings::kMaxBytes);
        spit(atLimit, at);
        warning.clear();
        CHECK_MSG(next.Save(atLimit, error, &warning) && warning.empty() && !fs::exists(atLimit.string() + ".bad-1"), error + " " + warning);
    }

#if !defined(_WIN32)
    const int checksBefore = ::test::g_checks;
    // A symlinked settings file is written through (UserFile's rule); the copy is of what the link points at, and the link stays a link.
    {
        const fs::path linked = folder / "linked";
        const fs::path target = linked / "real" / "settings.json";
        const fs::path link = linked / "settings.json";
        spit(target, huge);
        std::error_code ec;
        fs::create_symlink(target, link, ec);
        CHECK_MSG(!ec, ec.message());
        CHECK_MSG(next.Save(link, error, &warning), error);
        CHECK_MSG(fs::is_symlink(fs::symlink_status(link)) && slurp(target) == serialized(next) && slurp(link.string() + ".bad-1") == huge, "written through, and the big file kept: " + warning);
    }
    // Where the copy cannot be made the save is refused: a name too long for a `.bad-N` is one that can be written but not kept aside.
    {
        const fs::path longName = folder / (std::string(250, 'n'));
        spit(longName, huge);
        CHECK(fs::exists(longName));
        CHECK_MSG(!next.Save(longName, error) && contains(error, "not written"), "refused: " + error);
        CHECK_MSG(slurp(longName) == huge, "and the file is what it was");
    }
    g_posixOnlyChecks += ::test::g_checks - checksBefore;
#endif
    drop(folder);
}

static void testSaveKeepsABackupAndNeverBacksUpAFileThatDoesNotRead() {
    const fs::path folder = scratch("save");
    const fs::path path = folder / "a" / "b" / "settings.json";   // the folders are made

    PlayerSettings one = fullSettings();
    std::string error;
    CHECK_MSG(one.Save(path, error), error);
    CHECK_MSG(slurp(path) == serialized(one), "the file is the serialised text");
    CHECK_MSG(!fs::exists(path.string() + ".bak"), "nothing to back up the first time");

    PlayerSettings two = one;
    two.language = "de";
    CHECK_MSG(two.Save(path, error), error);
    CHECK_MSG(slurp(path) == serialized(two) && slurp(path.string() + ".bak") == serialized(one), "the second save keeps the first as .bak");

    // A primary that does not read is not a backup: the good .bak survives a save made on top of damage.
    spit(path, "{ \"Language\": ");   // a half-written file, say
    PlayerSettings three = two;
    three.language = "fr";
    CHECK_MSG(three.Save(path, error), error);
    CHECK_MSG(slurp(path) == serialized(three), "the save still lands");
    CHECK_MSG(slurp(path.string() + ".bak") == serialized(one), "and the backup is still the last good file, not the damaged one");

    // The same through Load: save, load, save is byte stable.
    PlayerSettings loaded;
    LoadReport report;
    CHECK_MSG(loaded.Load(path, report) && sameSettings(loaded, three), report.error);
    CHECK(loaded.Save(path, error) && slurp(path) == serialized(three));

    CHECK_MSG(test::tempFilesBeside(path.string()).empty(), "no temporary is left beside it");

    // A directory where the file goes is an error with words, and the settings are not harmed.
    const fs::path blocked = folder / "blocked.json";
    std::error_code ec;
    fs::create_directories(blocked / "inside", ec);
    CHECK_MSG(!one.Save(blocked, error) && !error.empty(), "a save that cannot be made is false with a reason: " + error);
    CHECK(fs::is_directory(blocked));

    // What cannot be written so that it reads is not written.
    Json::Value deep;
    for (int i = 0; i < 70; ++i) deep = Json::Value(Json::Array{deep});
    PlayerSettings unwritable;
    CHECK(unwritable.SetExtra("Deep", deep));
    const fs::path never = folder / "never.json";
    CHECK_MSG(!unwritable.Save(never, error) && !error.empty() && !fs::exists(never), "no file at all: " + error);
    drop(folder);
}

// ============================================ Apply ============================================================================

// HU4: the saved language is applied to the string tables, when there are tables to apply it to, and not against --language.
static void testApplyAsksTheStringsForTheSavedLanguage() {
    PlayerSettings s;
    s.language = "de-AT";
    CHECK_MSG(s.Apply(PlayerSettings::Targets{}).items.empty(), "a game with no tables: nothing is said about the language, as before");

    Localisation localisation;
    std::string error;
    CHECK_MSG(localisation.Table().Add(R"({"language": "en", "strings": {"a": "A"}})", error), error);
    CHECK_MSG(localisation.Table().Add(R"({"language": "de", "strings": {"a": "Ä"}})", error), error);
    PlayerSettings::Targets targets;
    targets.localisation = &localisation;
    ApplyReport report = s.Apply(targets);
    CHECK_MSG(localisation.Language() == "de" && report.Requested("Language") && contains(detailOf(report, "Language"), "de"), detailOf(report, "Language"));

    s.language = "ja";
    report = s.Apply(targets);
    CHECK_MSG(localisation.Language() == "de" && !report.Requested("Language") && contains(detailOf(report, "Language"), "ja"), detailOf(report, "Language"));

    localisation.Pin();
    s.language = "en";
    report = s.Apply(targets);
    CHECK_MSG(localisation.Language() == "de" && !report.Requested("Language") && contains(detailOf(report, "Language"), "--language"), detailOf(report, "Language"));

    s.language.reset();
    CHECK_MSG(s.Apply(targets).items.empty(), "nothing stated, nothing asked");

    // Through the registry's context, as a game calls it.
    entt::registry registry;
    Localisation& inContext = registry.ctx().emplace<Localisation>();
    CHECK_MSG(inContext.Table().Add(R"({"language": "de", "strings": {"a": "Ä"}})", error), error);
    s.language = "de";
    CHECK(s.Apply(registry).Requested("Language"));
    CHECK(inContext.Language() == "de");
}

static void testApplyAsksTheWindowForWhatIsStated() {
    PlayerSettings s;
    StandInWindow window;
    PlayerSettings::Targets targets;
    targets.window = &window;

    CHECK_MSG(s.Apply(targets).items.empty() && !window.Pending().Any() && !window.PendingPresent().Any(), "nothing stated, nothing asked");

    // Fullscreen at a listed mode and rate.
    s.fullscreen = true;
    s.windowSize = PlayerSettings::Size{1600, 900};
    s.fullscreenSize = PlayerSettings::Size{2560, 1440};
    s.fullscreenRefresh = 144u;
    s.present = PresentPreference::Adaptive;
    s.frameLimit = 90u;
    ApplyReport report = s.Apply(targets);
    const WindowControl::Requests& asked = window.Pending();
    CHECK_MSG(asked.setFullscreen && asked.fullscreen && asked.fullscreenMode == glm::uvec2(2560u, 1440u) && asked.fullscreenRate == 144u, "the mode as it was saved");
    CHECK_MSG(asked.setWindowedSize && asked.windowedSize == glm::uvec2(1600u, 900u), "and the size the window comes back at");
    CHECK_MSG(window.PendingPresent().setPreference && window.PendingPresent().preference == PresentPreference::Adaptive, "the present choice");
    CHECK_MSG(window.PendingPresent().setLimit && window.PendingPresent().limitHz == 90u, "and the limit");
    CHECK_MSG(report.Requested("Video.FullscreenMode") && report.Requested("Video.WindowSize") && report.Requested("Video.Present") && report.Requested("Video.FrameLimit") &&
                  report.SkippedCount() == 0 && report.RequestedCount() == 4,
              "the report names each");
    (void)window.TakeRequests();
    (void)window.TakePresentRequests();

    // A rate this monitor lacks: the highest it has at that size.
    s.fullscreenRefresh = 120u;
    report = s.Apply(targets);
    CHECK_MSG(window.Pending().setFullscreen && window.Pending().fullscreenMode == glm::uvec2(2560u, 1440u) && window.Pending().fullscreenRate == WindowControl::kHighestRefreshRate,
              "an unlisted rate falls back to the highest the size has");
    CHECK_MSG(report.Requested("Video.FullscreenMode") && contains(detailOf(report, "Video.FullscreenMode"), "highest"), detailOf(report, "Video.FullscreenMode"));
    (void)window.TakeRequests();

    // A size this monitor lacks (a file saved on another one): the monitor at its own mode, as the header says.
    s.fullscreenSize = PlayerSettings::Size{3840, 2160};
    report = s.Apply(targets);
    CHECK_MSG(window.Pending().setFullscreen && window.Pending().fullscreen && window.Pending().fullscreenMode == glm::uvec2(0u, 0u), "an unlisted size is SetFullscreen(true)");
    CHECK_MSG(report.Requested("Video.FullscreenMode") && contains(detailOf(report, "Video.FullscreenMode"), "3840x2160"), "and says which size was not there");
    (void)window.TakeRequests();

    // No mode at all: the monitor's current one.
    s.fullscreenSize.reset();
    s.fullscreenRefresh.reset();
    report = s.Apply(targets);
    CHECK_MSG(window.Pending().setFullscreen && window.Pending().fullscreen && report.Requested("Video.Fullscreen"), "fullscreen with no mode");
    (void)window.TakeRequests();

    // Windowed.
    s.fullscreen = false;
    report = s.Apply(targets);
    CHECK_MSG(window.Pending().setFullscreen && !window.Pending().fullscreen && report.Requested("Video.Fullscreen"), "windowed is SetFullscreen(false)");
    (void)window.TakeRequests();
    (void)window.TakePresentRequests();

    // Values the file could not hold but a game's own code can: refused by the window, reported, nothing latched.
    PlayerSettings bad;
    bad.windowSize = PlayerSettings::Size{10, 10};
    bad.frameLimit = 7u;
    report = bad.Apply(targets);
    CHECK_MSG(report.Skipped("Video.WindowSize") && report.Skipped("Video.FrameLimit") && report.RequestedCount() == 0, "a size and a limit the window refuses are skipped");
    CHECK_MSG(!window.Pending().Any() && !window.PendingPresent().Any(), "and nothing is latched");
    CHECK_MSG(!detailOf(report, "Video.WindowSize").empty() && !detailOf(report, "Video.FrameLimit").empty(), "with a reason");

    // No window to ask.
    PlayerSettings::Targets none;
    report = s.Apply(none);
    CHECK_MSG(report.Skipped("Video.WindowSize") && contains(detailOf(report, "Video.WindowSize"), "WindowControl") && report.RequestedCount() == 0, "no WindowControl: skipped, and says so");
}

static void testApplyAsksTheRenderScaleTheUiScaleAndTheVolumes() {
    // Render scale: three modes, through the real latch.
    {
        RenderScaleControl control;
        PlayerSettings::Targets targets;
        targets.renderScale = &control;
        PlayerSettings s;
        s.renderScale = RenderScaleRequest{RenderScaleMode::Fixed, 0.75f};
        ApplyReport report = s.Apply(targets);
        RenderScaleRequest taken;
        CHECK_MSG(control.TakeRequest(&taken) && taken.mode == RenderScaleMode::Fixed && taken.fraction == 0.75f, "Fixed 0.75");
        CHECK_MSG(report.Requested("Video.RenderScale") && contains(detailOf(report, "Video.RenderScale"), "first frame"),
                  "requested before there is a controller (Available is false then), and the detail says it takes hold only where one runs");
        s.renderScale = RenderScaleRequest{RenderScaleMode::Capped, 0.5f};
        s.Apply(targets);
        CHECK(control.TakeRequest(&taken) && taken.mode == RenderScaleMode::Capped && taken.fraction == 0.5f);
        s.renderScale = RenderScaleRequest{RenderScaleMode::Automatic, 1.0f};
        s.Apply(targets);
        CHECK(control.TakeRequest(&taken) && taken.mode == RenderScaleMode::Automatic);
        PlayerSettings empty;
        CHECK_MSG(empty.Apply(targets).items.empty() && !control.TakeRequest(&taken), "not stated, not asked");
        PlayerSettings::Targets none;
        CHECK_MSG(s.Apply(none).Skipped("Video.RenderScale"), "no control, skipped");
    }
    // UI scale: only the player's factor, on the value the game holds.
    {
        UICanvas::UIScaleSettings scale;
        scale.mode = UICanvas::UIScaleSettings::Mode::Shrink;
        scale.referenceHeight = 720.0f;
        PlayerSettings::Targets targets;
        targets.uiScale = &scale;
        PlayerSettings s;
        s.uiScale = 1.25f;
        CHECK(s.Apply(targets).Requested("Video.UiScale"));
        CHECK_MSG(scale.userScale == 1.25f && scale.mode == UICanvas::UIScaleSettings::Mode::Shrink && scale.referenceHeight == 720.0f, "userScale only; the game's own rule is left alone");
        PlayerSettings::Targets none;
        CHECK(s.Apply(none).Skipped("Video.UiScale"));
    }
    // Volumes through a fake: named groups, the ramp, and a name that is no group.
    {
        FakeAudio audio;
        PlayerSettings::Targets targets;
        targets.audio = &audio;
        targets.volumeRampSeconds = 0.25f;
        PlayerSettings s;
        s.volumes["Music"] = 0.5f;
        s.volumes["Haunted"] = 0.3f;
        s.volumes["Nobody"] = 0.9f;
        const ApplyReport report = s.Apply(targets);
        CHECK_MSG(audio.gains.size() == 2 && audio.gains[AudioGroups::Music] == 0.5f && audio.gains[9] == 0.3f, "the two groups that exist were set");
        CHECK_MSG(audio.lastSeconds == 0.25f, "with the ramp asked for");
        CHECK_MSG(report.Requested("Audio.Volumes.Music") && report.Requested("Audio.Volumes.Haunted") && report.Skipped("Audio.Volumes.Nobody"), "the report");
        CHECK_MSG(contains(detailOf(report, "Audio.Volumes.Nobody"), "DefineGroup"), "a name that is no group says to define it first: " + detailOf(report, "Audio.Volumes.Nobody"));
        CHECK_MSG(PlayerSettings::Targets{}.applyControls && PlayerSettings::Targets{}.volumeRampSeconds > 0.0f, "the defaults: controls applied, a small ramp");
        PlayerSettings::Targets none;
        CHECK(s.Apply(none).Skipped("Audio.Volumes.Music"));
    }
    // An audio control that predates GroupByName answers "no such group" and every volume is skipped, not misapplied to slot 0.
    {
        OldFakeAudio old;
        AudioVoiceControl& through = old;
        CHECK_MSG(through.GroupByName("Master") == AudioGroups::Invalid, "the default answer");
        PlayerSettings::Targets targets;
        targets.audio = &old;
        PlayerSettings s;
        s.volumes["Master"] = 0.5f;
        CHECK(s.Apply(targets).Skipped("Audio.Volumes.Master"));
    }
    // The real engine, headless, through the interface: GroupByName is virtual and the engine's own groups and a game's persist by name.
    {
        AudioEngineOptions options;
        options.headless = true;
        AudioEngine engine(options);
        AudioVoiceControl& through = engine;
        CHECK_MSG(through.GroupByName("Music") == AudioGroups::Music && through.GroupByName("Master") == AudioGroups::Master && through.GroupByName("Nope") == AudioGroups::Invalid,
                  "GroupByName through the interface is the engine's");
        const uint8_t haunted = engine.DefineGroup("Haunted");
        CHECK(haunted != AudioGroups::Invalid && through.GroupByName("Haunted") == haunted);
        PlayerSettings::Targets targets;
        targets.audio = &engine;
        PlayerSettings s;
        s.volumes["Master"] = 0.8f;
        s.volumes["Music"] = 0.4f;
        s.volumes["Haunted"] = 0.3f;
        const ApplyReport report = s.Apply(targets);
        CHECK_MSG(report.RequestedCount() == 3 && engine.GetGroupGain(AudioGroups::Master) == 0.8f && engine.GetGroupGain(AudioGroups::Music) == 0.4f && engine.GetGroupGain(haunted) == 0.3f,
                  "a headless engine takes the gains (what a hidden capture runs)");
        CHECK_MSG(engine.GetGroupGain(AudioGroups::Sfx) == 1.0f, "and the groups not named are left alone");
    }
    // Through the registry: the context pointers a layer finds, the UI scale made only when stated.
    {
        entt::registry registry;
        StandInWindow window;
        RenderScaleControl control;
        WindowControl* windowPointer = &window;
        RenderScaleControl* controlPointer = &control;
        registry.ctx().emplace<WindowControl*>(windowPointer);
        registry.ctx().emplace<RenderScaleControl*>(controlPointer);
        PlayerSettings none;
        none.fullscreen = true;
        const ApplyReport first = none.Apply(registry);
        CHECK_MSG(window.Pending().setFullscreen && first.Requested("Video.Fullscreen") && registry.ctx().find<UICanvas::UIScaleSettings>() == nullptr,
                  "the window is found in the context, and no UI scale is made when none is stated");
        PlayerSettings s;
        s.uiScale = 2.0f;
        s.volumes["Music"] = 0.5f;
        const ApplyReport second = s.Apply(registry);
        const auto* scale = registry.ctx().find<UICanvas::UIScaleSettings>();
        CHECK_MSG(scale != nullptr && scale->userScale == 2.0f && second.Requested("Video.UiScale"), "a stated UI scale makes the value");
        CHECK_MSG(second.Skipped("Audio.Volumes.Music") && contains(detailOf(second, "Audio.Volumes.Music"), "AudioEngine"), "no engine in the context: skipped");
    }
}

static void testApplyToTheManifestSetsWhatExistsBeforeTheWindowDoes() {
    GameManifest manifest;
    manifest.width = 1280;
    manifest.height = 720;
    manifest.fullscreen = false;
    manifest.presentPreference = PresentPreference::Auto;
    manifest.frameRateLimit = 0;
    manifest.fitWindowToMonitor = 0.9f;

    PlayerSettings none;
    ApplyReport report = none.ApplyToManifest(manifest);
    CHECK_MSG(report.items.empty() && manifest.width == 1280 && manifest.fitWindowToMonitor == 0.9f, "nothing stated, nothing moved");

    PlayerSettings s;
    s.fullscreen = true;
    s.windowSize = PlayerSettings::Size{1600, 900};
    s.present = PresentPreference::Uncapped;
    s.frameLimit = 90u;
    s.uiScale = 2.0f;
    s.volumes["Music"] = 0.1f;
    report = s.ApplyToManifest(manifest);
    CHECK_MSG(manifest.width == 1600 && manifest.height == 900 && manifest.fullscreen && manifest.presentPreference == PresentPreference::Uncapped && manifest.frameRateLimit == 90u, "size, fullscreen, present and limit");
    CHECK_MSG(manifest.fitWindowToMonitor == 0.0f, "a size the player chose replaces 'fit the window to the monitor', which would override it");
    CHECK_MSG(report.Requested("Video.WindowSize") && report.Requested("Video.Fullscreen") && report.Requested("Video.Present") && report.Requested("Video.FrameLimit") && report.items.size() == 4,
              "the report names those and only those (the UI scale and the volumes are not the manifest's)");

    // Without a size the fit stays: the player did not choose one.
    GameManifest fitted;
    fitted.fitWindowToMonitor = 0.8f;
    PlayerSettings onlyFullscreen;
    onlyFullscreen.fullscreen = false;
    onlyFullscreen.ApplyToManifest(fitted);
    CHECK_MSG(fitted.fitWindowToMonitor == 0.8f && !fitted.fullscreen, "a fullscreen choice alone leaves the fit");
}

// ============================================ shadows (HK5) ====================================================================

// Three more Video keys: the sun's map size, the lamps' map size and how far the sun casts. Stated or not written; a wrong one costs itself; applied through ShadowQualityControl,
// and the sizes (which exist before the window does) through the manifest too.
static void testTheShadowChoicesAreThreeMoreVideoKeys() {
    CHECK_MSG(!contains(serialized(PlayerSettings{}), "Shadow"), "nothing chosen, nothing written");

    PlayerSettings chosen;
    chosen.shadowMapSize = 4096u;
    chosen.lampShadowMapSize = 512u;
    chosen.shadowDistance = 120.0f;
    const std::string first = serialized(chosen);
    Json::Value strict;
    std::string error;
    CHECK_MSG(Json::ParseStrict(first, strict, error), "no key twice: " + error);
    CHECK(strict["Video"]["ShadowMapSize"].AsNumber() == 4096.0 && strict["Video"]["LampShadowMapSize"].AsNumber() == 512.0 && strict["Video"]["ShadowDistance"].AsNumber() == 120.0);
    PlayerSettings back;
    LoadReport report;
    CHECK_MSG(back.Parse(first, report) && report.warnings.empty(), report.error);
    CHECK(back.shadowMapSize == std::optional<std::uint32_t>(4096u) && back.lampShadowMapSize == std::optional<std::uint32_t>(512u) && back.shadowDistance == std::optional<float>(120.0f));
    CHECK_MSG(serialized(back) == first, "and the second save is the first's bytes");

    // The edges, written and read back the same way.
    std::string text;
    std::vector<std::string> skipped;
    for (const auto& edge : std::vector<std::pair<std::uint32_t, bool>>{{0, false}, {15, false}, {16, true}, {4096, true}, {4097, false}}) {
        PlayerSettings at;
        at.shadowMapSize = edge.first;
        at.lampShadowMapSize = edge.first;
        skipped.clear();
        CHECK(at.Serialize(text, &error, &skipped));
        PlayerSettings reread;
        CHECK_MSG(skipped.size() == (edge.second ? 0u : 2u) && reread.Parse(text, report) && reread.shadowMapSize.has_value() == edge.second && reread.lampShadowMapSize.has_value() == edge.second,
                  "a map size of " + std::to_string(edge.first));
    }
    for (const auto& edge : std::vector<std::pair<float, bool>>{{0.0f, false}, {-1.0f, false}, {0.5f, true}, {1.0e9f, true}, {std::numeric_limits<float>::infinity(), false},
                                                                {std::numeric_limits<float>::quiet_NaN(), false}}) {
        PlayerSettings at;
        at.shadowDistance = edge.first;
        skipped.clear();
        CHECK(at.Serialize(text, &error, &skipped));
        PlayerSettings reread;
        CHECK_MSG(skipped.empty() == edge.second && reread.Parse(text, report) && reread.shadowDistance.has_value() == edge.second, "a shadow distance of " + std::to_string(edge.first));
    }

    // A wrong value costs itself and nothing beside it.
    for (const auto& damaged : std::vector<std::pair<std::string, std::string>>{
             {"ShadowMapSize", "8"}, {"ShadowMapSize", "5000"}, {"ShadowMapSize", "512.5"}, {"ShadowMapSize", "\"big\""}, {"ShadowMapSize", "-1"}, {"ShadowMapSize", "true"},
             {"LampShadowMapSize", "8"}, {"LampShadowMapSize", "null"}, {"ShadowDistance", "0"}, {"ShadowDistance", "-3"}, {"ShadowDistance", "\"far\""},
             {"ShadowDistance", "1e999"}, {"ShadowDistance", "1e39"}}) {
        PlayerSettings held = chosen;
        const std::string document = "{ \"Version\": 1, \"Video\": { \"" + damaged.first + "\": " + damaged.second + ", \"FrameLimit\": 60 } }";
        CHECK(held.Parse(document, report));
        CHECK_MSG(held.shadowMapSize == chosen.shadowMapSize && held.lampShadowMapSize == chosen.lampShadowMapSize && held.shadowDistance == chosen.shadowDistance && held.frameLimit == std::optional<std::uint32_t>(60u),
                  "only the damaged field keeps the caller's value: " + document);
        CHECK_MSG(report.warnings.size() == 1 && contains(report.warnings.front(), "Video." + damaged.first), "and the warning names it: " + document);
    }

    // Applied: the request is latched on the control the context holds.
    {
        ShadowQualityControl control;
        PlayerSettings::Targets targets;
        targets.shadowQuality = &control;
        const ApplyReport all = chosen.Apply(targets);
        uint32_t sun = 0, lamps = 0;
        CHECK(control.TakeRequest(&sun, &lamps) && sun == 4096 && lamps == 512 && control.DistanceCap() == 120.0f);
        CHECK(all.Requested("Video.ShadowMapSize") && all.Requested("Video.LampShadowMapSize") && all.Requested("Video.ShadowDistance") && all.items.size() == 3);

        PlayerSettings onlySun;
        onlySun.shadowMapSize = 256u;
        onlySun.Apply(targets);
        CHECK_MSG(control.TakeRequest(&sun, &lamps) && sun == 256 && lamps == 0, "a lamp size nobody chose is the launch's");
        CHECK_MSG(control.DistanceCap() == 120.0f, "and a distance nobody stated is left as it was");
        PlayerSettings onlyLamps;
        onlyLamps.lampShadowMapSize = 128u;
        onlyLamps.Apply(targets);
        CHECK(control.TakeRequest(&sun, &lamps) && sun == 0 && lamps == 128);
        PlayerSettings onlyDistance;
        onlyDistance.shadowDistance = 45.0f;
        onlyDistance.Apply(targets);
        CHECK_MSG(!control.TakeRequest(&sun, &lamps) && control.DistanceCap() == 45.0f, "a distance alone replaces no map");
        CHECK(PlayerSettings{}.Apply(targets).items.empty() && !control.TakeRequest(&sun, &lamps) && control.DistanceCap() == 45.0f);

        const ApplyReport none = chosen.Apply(PlayerSettings::Targets{});
        CHECK(none.Skipped("Video.ShadowMapSize") && none.Skipped("Video.LampShadowMapSize") && none.Skipped("Video.ShadowDistance") && none.RequestedCount() == 0);
        CHECK(contains(detailOf(none, "Video.ShadowDistance"), "ShadowQualityControl"));

        entt::registry registry;
        ShadowQualityControl published;
        ShadowQualityControl* pointer = &published;
        registry.ctx().emplace<ShadowQualityControl*>(pointer);
        CHECK(chosen.Apply(registry).Requested("Video.ShadowMapSize") && published.TakeRequest(&sun, &lamps) && sun == 4096 && lamps == 512 && published.DistanceCap() == 120.0f);
    }

    // Before the window: the sizes are the manifest's, and a size nobody chose stays what it was (the lamps follow the sun in a manifest that names only one).
    {
        GameManifest manifest;
        const ApplyReport report2 = chosen.ApplyToManifest(manifest);
        CHECK(GameRuntime::ResolveShadowMapSizes(manifest) == (ShadowMapSizes{4096, 512, 512}));
        CHECK(report2.Requested("Video.ShadowMapSize") && report2.Requested("Video.LampShadowMapSize") && report2.items.size() == 2);

        PlayerSettings onlySun;
        onlySun.shadowMapSize = 256u;
        GameManifest small;
        small.shadowMapResolution = 64;
        onlySun.ApplyToManifest(small);
        CHECK_MSG(GameRuntime::ResolveShadowMapSizes(small) == (ShadowMapSizes{256, 64, 64}), "the lamps keep the size the game started with");
        GameManifest defaults;
        onlySun.ApplyToManifest(defaults);
        CHECK(GameRuntime::ResolveShadowMapSizes(defaults) == (ShadowMapSizes{256, 1024, 1024}));
        PlayerSettings onlyLamps;
        onlyLamps.lampShadowMapSize = 128u;
        GameManifest both;
        both.shadowMapResolution = 64;
        both.lampShadowMapResolution = 32;
        onlyLamps.ApplyToManifest(both);
        CHECK(GameRuntime::ResolveShadowMapSizes(both) == (ShadowMapSizes{64, 128, 128}));
        PlayerSettings onlyDistance;
        onlyDistance.shadowDistance = 45.0f;
        GameManifest untouched;
        CHECK_MSG(onlyDistance.ApplyToManifest(untouched).items.empty() && untouched.shadowMapResolution == GameManifest{}.shadowMapResolution && untouched.lampShadowMapResolution == 0,
                  "a distance is not the manifest's");
    }
}

// ============================================ controls =========================================================================

static void testTheControlsAreThePlayersDifferenceFromTheAuthoredMap() {
    const fs::path folder = scratch("controls");
    const std::string authoredPath = (folder / "game.inputmap").string();
    const std::string overridesPath = (folder / "controls.inputmap").string();
    spit(authoredPath, kAuthored);
    InputMap authored;
    std::string error;
    CHECK(InputMap::Parse(kAuthored, authored, error));

    // No authored map: nothing to differ from, and both say so.
    restProcess();
    Input::LoadDefaultBindings();
    CHECK(!ApplyStartupInputMap("", true, "S20 Test", overridesPath));
    InputMap changes;
    CHECK_MSG(!ExportPlayerControls(changes, error) && contains(error, "no authored map"), error);
    CHECK_MSG(!ImportPlayerControls(jumpOn("Q"), error) && contains(error, "no authored map"), error);
    {
        PlayerSettings s;
        s.controls = jumpOn("Q");
        const InputMap live = Input::CurrentMap();
        PlayerSettings::Targets targets;
        const ApplyReport report = s.Apply(targets);
        CHECK_MSG(report.Skipped("Controls") && contains(detailOf(report, "Controls"), "no authored map") && Input::CurrentMap() == live, "Apply says so and touches nothing");
    }

    Input::LoadDefaultBindings();
    CHECK(ApplyStartupInputMap(authoredPath, true, "S20 Test", overridesPath));
    CHECK_MSG(ExportPlayerControls(changes, error) && changes.IsEmpty(), "the player has changed nothing: " + error);

    // The player rebinds Jump to Q and tightens the left stick.
    InputMap player = Input::CurrentMap();
    player.actions[0].sources = jumpOn("Q").actions[0].sources;
    player.sticks[0].deadzone = 0.35f;
    CHECK(Input::ApplyMap(player));
    CHECK_MSG(ExportPlayerControls(changes, error), error);
    CHECK_MSG(changes == player.DiffAgainst(authored) && changes.actions.size() == 1 && changes.axes.empty(), "the export is the difference, as SaveControlOverrides computes it");
    CHECK_MSG(SaveControlOverrides(overridesPath, error), error);
    InputMap onDisk;
    CHECK(InputMap::Load(overridesPath, onDisk, error));
    CHECK_MSG(onDisk == changes, "and the file SaveControlOverrides writes is that export: one path, not two");

    // Inside settings.json and back.
    PlayerSettings s;
    s.controls = changes;
    const std::string text = serialized(s);
    PlayerSettings back;
    LoadReport report;
    CHECK_MSG(back.Parse(text, report) && report.warnings.empty() && back.controls && *back.controls == changes, "the controls round trip through the settings file");

    // A fresh start: authored map only; importing the settings' controls gives the player's map; an empty import restores the authored one.
    Input::LoadDefaultBindings();
    CHECK(ApplyStartupInputMap(authoredPath, true, "S20 Test", (folder / "none.inputmap").string()));
    CHECK(Input::CurrentMap() == authored);
    PlayerSettings::Targets targets;
    ApplyReport applied = back.Apply(targets);
    CHECK_MSG(applied.Requested("Controls") && Input::CurrentMap() == player, "Apply puts the player's controls over the authored map");
    InputMap empty;
    CHECK_MSG(ImportPlayerControls(empty, error) && Input::CurrentMap() == authored, "an empty import is 'restore defaults'");
    targets.applyControls = false;
    applied = back.Apply(targets);
    CHECK_MSG(applied.items.empty() && Input::CurrentMap() == authored, "applyControls false leaves the bindings");
    targets.applyControls = true;

    // What the game's own code bound stays bound across an import (ApplyMapKeepingBinds), and is not exported as the player's.
    Input::BindActionKey("Cheat", 'K');
    CHECK(ImportPlayerControls(changes, error));
    bool cheatKept = false;
    for (const InputBinding& binding : Input::CurrentMap().actions) cheatKept = cheatKept || (binding.name == "Cheat" && !binding.sources.empty());
    CHECK_MSG(cheatKept, "a binding the game's code made survives");
    InputMap exported;
    CHECK(ExportPlayerControls(exported, error));
    bool cheatExported = false;
    for (const InputBinding& binding : exported.actions) cheatExported = cheatExported || binding.name == "Cheat";
    CHECK_MSG(!cheatExported && exported == changes, "and is not the player's to write down");

    // A replay feeds the ticks: nothing is imported, the live map is untouched, and the report says why.
    CHECK(ImportPlayerControls(empty, error));
    const InputMap live = Input::CurrentMap();
    Input::BeginReplayedTick(Input::TickInput{});
    error.clear();
    CHECK_MSG(!ImportPlayerControls(changes, error) && contains(error, "replay"), "refused while a replay runs: " + error);
    applied = back.Apply(targets);
    CHECK_MSG(applied.Skipped("Controls") && contains(detailOf(applied, "Controls"), "replay") && Input::CurrentMap() == live, "Apply reports it, and the bindings are as they were");
    Input::EndReplayedTick();

    restProcess();
    drop(folder);
}

// ============================================ the determinism claim ============================================================

namespace {

constexpr const char* kMainScene = "assets/scenes/MainScene.scene";

// What a run is of, beside the folder and the files: the scene, the frame step, and the size of the window the game was told it has (0 x 0: the host's default).
struct Shape {
    std::string scene{kMainScene};
    float step{1.0f / 60.0f};
    std::uint32_t width{0};
    std::uint32_t height{0};
};

LaunchOptions headlessOptions(int frames, const Shape& shape = Shape{}) {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = shape.scene;
    options.maxFrames = frames;
    options.fixedDelta = shape.step;
    options.windowWidth = shape.width;
    options.windowHeight = shape.height;
    return options;
}

// What a game's options layer does in OnAttach: read the player's settings from its folder and apply them. Everything it touches is
// outside the simulation: it makes no entity and writes no component.
struct OptionsLayer : EngineLayer {
    StandInWindow window;
    RenderScaleControl scale;
    std::unique_ptr<AudioEngine> audio;
    LoadReport loaded;
    ApplyReport applied;
    PlayerSettings settings;

    const char* Name() const override { return "OptionsProbe"; }

    void OnAttach(entt::registry& registry) override {
        AudioEngineOptions options;
        options.headless = true;
        audio = std::make_unique<AudioEngine>(options);
        std::string why;
        const fs::path path = UserDataFile("S20 Probe", "settings.json", &why);
        CHECK_MSG(!path.empty(), why);
        settings.Load(path, loaded);
        PlayerSettings::Targets targets;
        targets.window = &window;
        targets.renderScale = &scale;
        targets.audio = audio.get();
        auto* existing = registry.ctx().find<UICanvas::UIScaleSettings>();
        targets.uiScale = existing != nullptr ? existing : &registry.ctx().emplace<UICanvas::UIScaleSettings>();
        applied = settings.Apply(targets);
    }
};

// The same layer, plus the one thing the engine tells a game not to do: a setting read into the simulation.
struct DifficultyLayer final : OptionsLayer {
    entt::entity mover{entt::null};
    float perTick{0.0f};
    const char* Name() const override { return "DifficultyProbe"; }
    void OnAttach(entt::registry& registry) override {
        OptionsLayer::OnAttach(registry);
        const Json::Value* difficulty = settings.Extra("Difficulty");
        perTick = difficulty != nullptr ? difficulty->AsFloat() : 0.0f;
        mover = registry.create();
        registry.emplace<TransformComponent>(mover);
        EntityIds::Assign(registry, mover);
    }
    void OnFixedUpdate(entt::registry& registry, float) override {
        registry.get<TransformComponent>(mover).position.x += perTick;
    }
};

struct Run {
    uint64_t hash{0};
    uint64_t tick{0};
    bool finished{true};
    bool diverged{false};
    std::string recording;
    float uiScale{0.0f};
    bool controlsApplied{false};
    std::size_t loadedWarnings{0};
    bool loadedOk{false};
};

// One run of MainScene for `frames` frames under the user-data folder `folder`, with the layer made by `make`, recording to or replaying from a file.
template <typename Layer>
Run runUnder(const fs::path& folder, int frames, const std::string& record, const std::string& replay, const Shape& shape = Shape{}) {
    restProcess();
    SetUserDataRoot(folder);
    LaunchOptions options = headlessOptions(frames, shape);
    options.recordPath = record;
    options.replayPath = replay;
    Run run;
    {
        SimulationHost host(options);
        auto layer = std::make_unique<Layer>();
        Layer* probe = layer.get();
        host.PushLayer(std::move(layer));
        host.RunFrames(frames);
        run.hash = host.Hash();
        run.tick = host.Tick();
        const auto* scale = host.Registry().ctx().find<UICanvas::UIScaleSettings>();
        run.uiScale = scale != nullptr ? scale->userScale : 0.0f;
        std::ostringstream said;
        run.finished = host.Finish(said);
        run.diverged = host.Session().Diverged();
        run.controlsApplied = probe->applied.Requested("Controls");
        run.loadedWarnings = probe->loaded.warnings.size();
        run.loadedOk = probe->loaded.ok;
    }
    SetUserDataRoot(fs::path{});
    restProcess();
    return run;
}

void writeSettings(const fs::path& folder, const PlayerSettings& settings) {
    SetUserDataRoot(folder);
    std::string why;
    const fs::path path = UserDataFile("S20 Probe", "settings.json", &why);
    CHECK_MSG(!path.empty(), why);
    std::string error;
    CHECK_MSG(settings.Save(path, error), error);
    SetUserDataRoot(fs::path{});
}

} // namespace

static void testASettingsFileDoesNotChangeWhatARunComputes() {
    const fs::path a = scratch("det_a");
    const fs::path b = scratch("det_b");
    const fs::path none = scratch("det_none");

    PlayerSettings sa;
    sa.volumes["Music"] = 0.1f;
    sa.uiScale = 2.0f;
    sa.windowSize = PlayerSettings::Size{1920, 1080};
    sa.fullscreen = true;
    sa.language = "de";
    sa.controls = jumpOn("Q");
    CHECK(sa.SetExtra("Difficulty", Json::Value(1.0)));
    PlayerSettings sb;
    sb.volumes["Music"] = 0.9f;
    sb.volumes["Master"] = 0.2f;
    sb.uiScale = 0.5f;
    sb.windowSize = PlayerSettings::Size{800, 600};
    sb.fullscreen = false;
    sb.language = "sr";
    sb.frameLimit = 30u;
    sb.controls = jumpOn("W");
    CHECK(sb.SetExtra("Difficulty", Json::Value(2.0)));
    CHECK(sb.SetExtra("Other", Json::Value(std::string("x"))));
    writeSettings(a, sa);
    writeSettings(b, sb);

    const Run ra = runUnder<OptionsLayer>(a, 60, "", "");
    const Run rb = runUnder<OptionsLayer>(b, 60, "", "");
    const Run rn = runUnder<OptionsLayer>(none, 60, "", "");
    CHECK_MSG(ra.loadedOk && rb.loadedOk && !rn.loadedOk && ra.loadedWarnings == 0, "the layers read their files (and the third folder has none)");
    CHECK_MSG(ra.uiScale == 2.0f && rb.uiScale == 0.5f && rn.uiScale == 1.0f, "and applied them (the third folder has no file, so the scale is the default 1): the settings were live, not vacuous");
    CHECK_MSG(ra.controlsApplied && rb.controlsApplied && !rn.controlsApplied, "the controls were applied too (MainScene reads no input, so that they do not matter here is shown by testARecordedPressIsReplayedWhateverTheControlsAre)");
    CHECK_MSG(ra.tick == 60 && rb.tick == 60 && rn.tick == 60, "sixty ticks each");
    CHECK_MSG(ra.hash == rb.hash && ra.hash == rn.hash, "two settings files and none: the same hash after the same run");

    // A recording made under one folder replays under the other.
    const fs::path file = a / "run.replay";
    const Run recorded = runUnder<OptionsLayer>(a, 60, file.string(), "");
    CHECK_MSG(recorded.finished && fs::exists(file) && recorded.hash == ra.hash, "the recording is of the same run");
    const Run replayed = runUnder<OptionsLayer>(b, 60, "", file.string());
    CHECK_MSG(replayed.finished && !replayed.diverged, "replayed under another player's settings, it reproduces");
    CHECK_MSG(replayed.hash == recorded.hash && replayed.tick == recorded.tick, "to the same hash");

    drop(a);
    drop(b);
    drop(none);
}

static void testAGameThatReadsASettingIntoTheSimulationIsSeenByTheHarness() {
    const fs::path a = scratch("ctl_a");
    const fs::path b = scratch("ctl_b");
    PlayerSettings sa;
    CHECK(sa.SetExtra("Difficulty", Json::Value(1.0)));
    PlayerSettings sb;
    CHECK(sb.SetExtra("Difficulty", Json::Value(2.0)));
    writeSettings(a, sa);
    writeSettings(b, sb);

    const fs::path file = a / "run.replay";
    const Run ra = runUnder<DifficultyLayer>(a, 60, file.string(), "");
    const Run rb = runUnder<DifficultyLayer>(b, 60, "", "");
    CHECK_MSG(ra.hash != rb.hash, "a layer that moves an entity by a setting makes the hash depend on it: the instrument can see");
    const Run replayed = runUnder<DifficultyLayer>(b, 60, "", file.string());
    CHECK_MSG(replayed.diverged, "and a recording made under one setting does not replay under the other");
    const Run same = runUnder<DifficultyLayer>(a, 60, "", file.string());
    CHECK_MSG(same.finished && !same.diverged && same.hash == ra.hash, "while under the same setting it does");

    drop(a);
    drop(b);
}


// ============================================ what the review of S20 found: the limits ==========================================

namespace {

// An object of `count` members, "k00000": 1 and on, as the text of a document: the smallest thing that is large without being deep.
std::string manyMembers(int count) {
    std::string text = "{";
    char key[16];
    for (int i = 0; i < count; ++i) {
        std::snprintf(key, sizeof key, "k%05d", i);
        if (i > 0) text += ',';
        text += std::string("\"") + key + "\":1";
    }
    return text + "}";
}

} // namespace

static void testADocumentWithNoMemberAtAllIsNotASettingsFile() {
    // {} says nothing, and a file that says nothing is not the player's settings: it was read as them, merged nothing and then stood as the last file that read, so the next Save made it
    // the .bak and the good backup it replaced was gone. A document this engine wrote always has a Version, so {"Version": 1} is the empty file that IS one.
    PlayerSettings settings = fullSettings();
    const std::string before = serialized(settings);
    LoadReport report;
    CHECK_MSG(!settings.Parse("{}", report) && !report.ok && !report.error.empty(), "{} is refused: " + report.error);
    CHECK_MSG(!settings.Parse("\xEF\xBB\xBF{ }", report) && !report.ok, "with a byte order mark and a space in it too");
    CHECK_MSG(!settings.Parse("{\"\": 1}", report) && !report.ok, "an object whose only member has no usable name has no member");
    CHECK_MSG(!settings.Parse("{\"a\\u0001b\": 1}", report) && !report.ok, "nor does one whose only name holds a control byte");
    CHECK_MSG(serialized(settings) == before, "and a refused document leaves the settings as they were");
    PlayerSettings blank;
    CHECK_MSG(blank.Parse("{\"Version\": 1}", report) && report.ok, "the empty file the engine writes is read");
    CHECK_MSG(blank.Parse("{\"Video\": 5}", report) && report.ok && warns(report, "Video"), "a member that is wrong is a field dropped, not a file refused");

    // Through the file: a primary of {} is moved aside, the backup is read, and a save over it keeps that backup.
    const fs::path folder = scratch("emptydoc");
    const fs::path path = folder / "settings.json";
    PlayerSettings good = fullSettings();
    std::string error;
    CHECK_MSG(good.Save(path, error), error);
    PlayerSettings later = good;
    later.language = "de";
    CHECK_MSG(later.Save(path, error), error);   // the file is `later`, the .bak is `good`
    spit(path, "{}");
    PlayerSettings loaded;
    LoadReport loadReport;
    CHECK_MSG(loaded.Load(path, loadReport) && loadReport.source == LoadReport::Source::Backup && sameSettings(loaded, good), "the backup is read: " + loadReport.note);
    CHECK_MSG(slurp(folder / "settings.json.bad-1") == "{}", "and the {} is kept beside it, moved aside");
    spit(path, "{}");
    CHECK_MSG(later.Save(path, error), error);
    CHECK_MSG(slurp(path.string() + ".bak") == serialized(good), "a save over a {} does not replace the good backup with it");
    drop(folder);
}

static void testTheSettingsWrittenAreNeverMoreThanTheReaderTakes() {
    // The reader refuses a document over kMaxBytes whole. A writer that can make one saved a file that Load then moved aside, every time, with the player's choices in it.
    // Pretty is the default layout; one that does not fit is tried without whitespace, and one that does not fit then either is not written.
    PlayerSettings fits;
    CHECK(fits.SetExtra("Big", parsed(manyMembers(80000))));
    std::string text;
    std::string error;
    CHECK_MSG(fits.Serialize(text, &error), error);
    CHECK_MSG(text.size() <= PlayerSettings::kMaxBytes, "written under the limit: " + std::to_string(text.size()) + " bytes");
    PlayerSettings back;
    LoadReport report;
    CHECK_MSG(back.Parse(text, report) && report.warnings.empty(), "and it reads back: " + report.error);
    CHECK_MSG(back.Extra("Big") != nullptr && back.Extra("Big")->AsObject().size() == 80000, "with every member");

    PlayerSettings tooBig;
    CHECK(tooBig.SetExtra("Big", parsed(manyMembers(200000))));
    std::string refusedText = "untouched";
    CHECK_MSG(!tooBig.Serialize(refusedText, &error) && contains(error, "bytes"), "a document that cannot fit is not made: " + error);
    CHECK_MSG(refusedText == "untouched", "the caller's text is left as it was");

    const fs::path folder = scratch("toobig");
    const fs::path path = folder / "settings.json";
    PlayerSettings good = fullSettings();
    CHECK_MSG(good.Save(path, error), error);
    const std::string kept = slurp(path);
    CHECK_MSG(!tooBig.Save(path, error) && !error.empty(), "Save says so: " + error);
    CHECK_MSG(slurp(path) == kept && !fs::exists(path.string() + ".bak"), "and the file that was there is the file that is there");
    drop(folder);
}

static void testTheKeysAGameKeepsAreCapped() {
    // Every unknown key is kept and written back, and the list was searched from its start for each one: 40,000 keys took three seconds and 80,000 fifteen, in a file the size limit allows.
    // The list is held to kMaxKeptKeys, which bounds the search; what was left out is said once.
    const std::size_t cap = PlayerSettings::kMaxKeptKeys;
    CHECK(cap >= 256);
    PlayerSettings settings;
    LoadReport report;
    CHECK_MSG(settings.Parse(manyMembers(5000), report) && report.ok, report.error);
    CHECK_MSG(settings.Extras().size() == cap, "a game's own keys stop at the limit: " + std::to_string(settings.Extras().size()));
    char lastKept[16];
    std::snprintf(lastKept, sizeof lastKept, "k%05d", static_cast<int>(cap) - 1);
    CHECK_MSG(!settings.Extras().empty() && settings.Extras().front().first == "k00000" && settings.Extras().back().first == lastKept, "the first ones are the ones kept, in file order");
    CHECK_MSG(warns(report, "(top level)") && report.warnings.size() == 1, "one warning says so, not one for each");
    // A key already there is replaced in place at the limit; a new one is refused with its reason.
    std::string why;
    CHECK_MSG(settings.SetExtra("k00001", Json::Value(7.0), &why) && settings.Extras().size() == cap, "an existing key is replaced");
    CHECK_MSG(!settings.SetExtra("brand-new", Json::Value(1.0), &why) && contains(why, std::to_string(cap)), "a new one is refused: " + why);
    CHECK_MSG(settings.RemoveExtra("k00000") && settings.SetExtra("brand-new", Json::Value(1.0)), "a removal makes room");

    // The same for the keys of a section this build does not know.
    std::string video = "{\"Video\": {\"Fullscreen\": true";
    for (int i = 0; i < 3000; ++i) video += ", \"x" + std::to_string(i) + "\": " + std::to_string(i);
    video += "}}";
    PlayerSettings sectioned;
    LoadReport sectionReport;
    CHECK_MSG(sectioned.Parse(video, sectionReport) && sectioned.fullscreen == true, sectionReport.error);
    CHECK_MSG(warns(sectionReport, "Video"), "a section's unknown keys are capped and say so");
    std::string written = serialized(sectioned);
    Json::Value root = parsed(written);
    CHECK_MSG(root["Video"].AsObject().size() == cap + 1, "and what is written is the kept ones and Fullscreen: " + std::to_string(root["Video"].AsObject().size()));
}

static void testTheVolumesNeverPassTheGroupLimit() {
    // 16 is AudioGroups::kSlots. The reader took 16 from the document and merged them into what was there, so a file could leave 22 and Serialize then dropped the last six by name, without
    // a word from the read. A new name beyond the limit is left out and said; a name that is already there is updated at any count.
    PlayerSettings settings;
    for (int i = 0; i < 16; ++i) {
        char name[8];
        std::snprintf(name, sizeof name, "g%02d", i);
        settings.volumes[name] = 0.5f;
    }
    LoadReport report;
    CHECK_MSG(settings.Parse(R"({"Audio": {"Volumes": {"extra1": 0.1, "g03": 0.9, "extra2": 0.2, "g15": 0.25, "extra3": 0.3}}})", report) && report.ok, report.error);
    CHECK_MSG(settings.volumes.size() == PlayerSettings::kMaxVolumes, "still " + std::to_string(settings.volumes.size()) + " groups");
    CHECK_MSG(settings.volumes.count("extra1") == 0 && settings.volumes.count("extra2") == 0 && settings.volumes.count("extra3") == 0, "none of the new names");
    CHECK_MSG(settings.volumes["g03"] == 0.9f && settings.volumes["g15"] == 0.25f, "the names that were there are updated, whatever their place in the file");
    CHECK_MSG(warns(report, "Audio.Volumes"), "and the read says it left some out");
    std::string text;
    std::vector<std::string> skipped;
    CHECK_MSG(settings.Serialize(text, nullptr, &skipped) && skipped.empty(), "what is held is all written");
    PlayerSettings back;
    LoadReport backReport;
    CHECK_MSG(back.Parse(text, backReport) && backReport.warnings.empty() && back.volumes == settings.volumes, "and reads back with no warning");

    // From nothing, a document of 20 keeps the first 16 of the file, as it always did.
    std::string twenty = "{\"Audio\": {\"Volumes\": {";
    for (int i = 0; i < 20; ++i) twenty += std::string(i > 0 ? "," : "") + "\"v" + std::string(i < 10 ? "0" : "") + std::to_string(i) + "\": 0.5";
    twenty += "}}}";
    PlayerSettings fresh;
    LoadReport freshReport;
    CHECK(fresh.Parse(twenty, freshReport));
    CHECK_MSG(fresh.volumes.size() == 16 && fresh.volumes.count("v15") == 1 && fresh.volumes.count("v16") == 0 && warns(freshReport, "Audio.Volumes"), "the first sixteen of the file");
}

static void testANameIsUtf8AndAWarningNamesItWithoutRawBytes() {
    // A name is a key in the player's file and a group name for the engine: bytes that are not UTF-8 are not a name. A warning is a line in a log: it carries no control byte, whatever the name did.
    const std::string document = std::string("{\"Audio\": {\"Volumes\": {\"Bad\xFF") + "Name\": 0.5, \"Ctl\\u0001\\u007fName\": 0.5, \"Muzika\xD0\xBC\": 0.4, \"Fine\": 0.3}},"
                                 " \"Top\xC3\": 1, \"Ok\xC3\xA9\": 2, \"Tab\\tKey\": 3}";
    PlayerSettings settings;
    LoadReport report;
    CHECK_MSG(settings.Parse(document, report) && report.ok, report.error);
    CHECK_MSG(settings.volumes.size() == 2 && settings.volumes.count("Fine") == 1 && settings.volumes.count("Muzika\xD0\xBC") == 1, "the valid names are kept, UTF-8 ones too");
    CHECK_MSG(settings.Extra("Ok\xC3\xA9") != nullptr && settings.Extra("Top\xC3") == nullptr && settings.Extra("Tab\tKey") == nullptr, "a game's key is held to the same rule");
    CHECK_MSG(warns(report, "Audio.Volumes.Bad\\xFFName") && warns(report, "Audio.Volumes.Ctl\\x01\\x7FName"), "each says which name, in printable bytes");
    CHECK_MSG(warns(report, "Top\\xC3") && warns(report, "Tab\\x09Key"), "and so does a key of the game's");
    for (const std::string& line : report.warnings) {
        const bool printable = std::all_of(line.begin(), line.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x20 && static_cast<unsigned char>(c) != 0x7F; });
        CHECK_MSG(printable, "no control byte in a warning: " + line);
    }

    // Written: a name that is not UTF-8 is left out and named, and the same for SetExtra.
    PlayerSettings written;
    written.volumes["Bad\xFF"] = 0.5f;
    written.volumes["Fine"] = 0.5f;
    std::string text;
    std::vector<std::string> skipped;
    CHECK(written.Serialize(text, nullptr, &skipped));
    CHECK_MSG(skipped.size() == 1 && contains(skipped[0], "Bad\\xFF") && !contains(text, "Bad"), "left out and named: " + (skipped.empty() ? std::string("none") : skipped[0]));
    std::string why;
    CHECK_MSG(!written.SetExtra("Bad\xFF", Json::Value(1.0), &why) && !why.empty(), "an extra under such a name is refused: " + why);
}

// ============================================ what the review of S20 found: what a replay holds against a setting ================

namespace {

// A layer that reads an action inside a tick, as a game's does: it moves an entity one unit for every tick that was handed a press of "Jump".
struct JumpLayer final : OptionsLayer {
    entt::entity mover{entt::null};
    const char* Name() const override { return "JumpProbe"; }
    void OnAttach(entt::registry& registry) override {
        OptionsLayer::OnAttach(registry);
        mover = registry.create();
        registry.emplace<TransformComponent>(mover);
        EntityIds::Assign(registry, mover);
    }
    void OnFixedUpdate(entt::registry& registry, float) override {
        if (Input::TickWasPressed("Jump")) registry.get<TransformComponent>(mover).position.x += 1.0f;
    }
};

// A layer that reads the UI scale inside a tick, which is what the script ABI's widgets.uiScale lets a script do: a setting that reaches the simulation through the engine's own door.
struct UiScaleReaderLayer final : OptionsLayer {
    entt::entity mover{entt::null};
    const char* Name() const override { return "UiScaleProbe"; }
    void OnAttach(entt::registry& registry) override {
        OptionsLayer::OnAttach(registry);
        mover = registry.create();
        registry.emplace<TransformComponent>(mover);
        EntityIds::Assign(registry, mover);
    }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const auto* scale = registry.ctx().find<UICanvas::UIScaleSettings>();
        registry.get<TransformComponent>(mover).position.x += scale != nullptr ? scale->userScale : 0.0f;
    }
};

// A recording of `ticks` ticks of MainScene in which "Jump" was pressed on the ticks named, written to `path`; with `finalHash` it carries the checkpoint a run ends on.
void writeJumpRecording(const fs::path& path, int ticks, const std::vector<int>& pressedOn, bool withFinalHash = false, std::uint64_t finalHash = 0) {
    InputRecording recording;
    recording.scenePath = kMainScene;
    recording.fixedDelta = 1.0f / 60.0f;
    recording.ticks.resize(static_cast<std::size_t>(ticks));
    for (const int tick : pressedOn) recording.ticks[static_cast<std::size_t>(tick)].pressed.push_back("Jump");
    if (withFinalHash) recording.checkpoints.push_back(ReplayCheckpoint{static_cast<std::uint64_t>(ticks), finalHash});
    std::string error;
    CHECK_MSG(InputRecording::Save(recording, path.string(), error), error);
}

} // namespace

static void testARecordedPressIsReplayedWhateverTheControlsAre() {
    // "Controls included" used to rest on a run in which nothing read an input: MainScene reads none, so the player's bindings were applied and could not have mattered. Here something does:
    // a recording names the action each tick was handed, by name and already resolved, so a replay does not consult the bindings, and the same recording gives the same hash under
    // two players' controls and under none. The controls are shown live (applied), and the input is shown to drive the world (another recording gives another hash).
    const fs::path a = scratch("jump_a");
    const fs::path b = scratch("jump_b");
    const fs::path none = scratch("jump_none");
    PlayerSettings sa;
    sa.controls = jumpOn("Q");
    PlayerSettings sb;
    sb.controls = jumpOn("W");
    writeSettings(a, sa);
    writeSettings(b, sb);

    const fs::path many = a / "many.replay";
    const fs::path few = a / "few.replay";
    const fs::path nothing = a / "nothing.replay";
    writeJumpRecording(many, 60, {9, 19, 29, 39});
    writeJumpRecording(few, 60, {5});
    writeJumpRecording(nothing, 60, {});

    const Run ra = runUnder<JumpLayer>(a, 60, "", many.string());
    const Run rb = runUnder<JumpLayer>(b, 60, "", many.string());
    const Run rn = runUnder<JumpLayer>(none, 60, "", many.string());
    CHECK_MSG(ra.finished && rb.finished && rn.finished && ra.tick == 60 && rb.tick == 60 && rn.tick == 60, "the same sixty recorded ticks under three folders");
    CHECK_MSG(ra.controlsApplied && rb.controlsApplied && !rn.controlsApplied, "the controls of two players were live while the recording ran, and the third folder has none");
    CHECK_MSG(ra.hash == rb.hash && ra.hash == rn.hash, "one recording, two players' bindings and none: one hash");

    const Run rFew = runUnder<JumpLayer>(a, 60, "", few.string());
    const Run rNothing = runUnder<JumpLayer>(a, 60, "", nothing.string());
    CHECK_MSG(ra.hash != rFew.hash && ra.hash != rNothing.hash && rFew.hash != rNothing.hash, "and the input is what moved the world: the instrument sees a press");

    // A checkpoint in the recording is held under another player's controls, and a wrong one is not.
    const fs::path checked = a / "checked.replay";
    writeJumpRecording(checked, 60, {9, 19, 29, 39}, true, ra.hash);
    const Run held = runUnder<JumpLayer>(b, 60, "", checked.string());
    CHECK_MSG(held.finished && !held.diverged && held.hash == ra.hash, "its final checkpoint reproduces under the other controls");
    const fs::path wrong = a / "wrong.replay";
    writeJumpRecording(wrong, 60, {9, 19, 29, 39}, true, ra.hash ^ 1ull);
    const Run broken = runUnder<JumpLayer>(b, 60, "", wrong.string());
    CHECK_MSG(broken.diverged, "and one that is wrong fails: the checkpoint is live");

    drop(a);
    drop(b);
    drop(none);
}

static void testASettingThatReachesTheSimulationByTheEnginesOwnDoorIsSeen() {
    // widgets.uiScale (ScriptEngine's scriptWidgetsUiScale) hands a script UIScaleSettings::userScale, which is the player's UI scale. A script that moves something by it makes the
    // settings file part of the run, so "a replay gives the same result whatever the file says" holds for a game that does not do that and not for one that does.
    const fs::path a = scratch("ui_a");
    const fs::path b = scratch("ui_b");
    PlayerSettings sa;
    sa.uiScale = 2.0f;
    PlayerSettings sb;
    sb.uiScale = 0.5f;
    writeSettings(a, sa);
    writeSettings(b, sb);
    const fs::path file = a / "run.replay";
    const Run ra = runUnder<UiScaleReaderLayer>(a, 60, file.string(), "");
    const Run rb = runUnder<UiScaleReaderLayer>(b, 60, "", "");
    CHECK_MSG(ra.uiScale == 2.0f && rb.uiScale == 0.5f, "the scales were applied");
    CHECK_MSG(ra.hash != rb.hash, "a run that reads the scale in a tick hashes differently under two scales");
    const Run replayed = runUnder<UiScaleReaderLayer>(b, 60, "", file.string());
    CHECK_MSG(replayed.diverged, "and a recording made under one does not replay under the other");
    drop(a);
    drop(b);
}

static void testTheWindowAGameIsToldItHasReachesAWorldThatReadsTheViewAndTheRecordingCarriesIt() {
    // Video.WindowWidth and WindowHeight become the window, and the window is the view a camera rig is fitted to: CameraFollowDemo's hash is a function of its shape (16:9 and 10:3 give
    // different cameras). A LIVE run is therefore not the same under two window settings. A replay is, because the recording stores the view of every tick it was made under and the
    // replay is handed that one, not the window's.
    if (!fs::exists(ScriptPluginPath())) {
        ::test::notChecked("the script plugin is not beside this test binary, so CameraFollowDemo (whose camera is a plugin script's) was not run");
        return;
    }
    const fs::path folder = scratch("view");
    Shape wide;
    wide.scene = "assets/scenes/CameraFollowDemo.scene";
    wide.width = 1000;
    wide.height = 300;
    Shape small = wide;
    small.width = 320;
    small.height = 180;
    const fs::path file = folder / "run.replay";
    const Run recorded = runUnder<OptionsLayer>(folder, 60, file.string(), "", small);
    const Run live = runUnder<OptionsLayer>(folder, 60, "", "", wide);
    CHECK_MSG(recorded.finished && recorded.tick == 60 && live.tick == 60, "sixty ticks of the camera demo at each shape");
    CHECK_MSG(recorded.hash != live.hash, "a live run at another window shape is another run: the settings reach this world");
    const Run replayed = runUnder<OptionsLayer>(folder, 60, "", file.string(), wide);
    CHECK_MSG(replayed.finished && !replayed.diverged && replayed.hash == recorded.hash, "while the recording replays under the other window and reproduces the run it was made in");
    drop(folder);
}

static void testAReplayAtAnotherFrameCadenceIsOnlyAsGoodAsTheWorldIsAtThat() {
    // The settings a player can change that reach HOW MANY TICKS A FRAME RUNS are the frame limit and the present mode (a windowed run that is not fixed-step). That is the cadence of
    // H1 (ARCHITECTURE.md 8f): a parented collider reads the world matrix the previous frame left, so the same tick hashes differently at one tick a frame and at two. The headless host
    // cannot change a player's frame rate, and the frame step is the nearest thing it can change: a recording of the parented world made at 1/60 does not replay at 0.04, and
    // MainScene, whose only parented thing is not read by a tick, does. That is the qualification the claim "a replay gives the same result under any settings file" carries.
    const fs::path folder = scratch("cadence");
    Shape parented;
    parented.scene = "tests/smoke/driver_parented.scene";
    Shape parentedSlow = parented;
    parentedSlow.step = 0.04f;
    const fs::path file = folder / "parented.replay";
    const Run recorded = runUnder<OptionsLayer>(folder, 60, file.string(), "", parented);
    const Run sameCadence = runUnder<OptionsLayer>(folder, 60, "", file.string(), parented);
    CHECK_MSG(recorded.finished && sameCadence.finished && !sameCadence.diverged && sameCadence.hash == recorded.hash, "the parented world replays at the cadence it was recorded at");
    const Run otherCadence = runUnder<OptionsLayer>(folder, 60, "", file.string(), parentedSlow);
    CHECK_MSG(otherCadence.diverged, "and at another frame cadence it does not (H1): the claim has to say so");

    Shape main;
    Shape mainSlow;
    mainSlow.step = 0.04f;
    const fs::path mainFile = folder / "main.replay";
    const Run mainRecorded = runUnder<OptionsLayer>(folder, 60, mainFile.string(), "", main);
    const Run mainOther = runUnder<OptionsLayer>(folder, 60, "", mainFile.string(), mainSlow);
    CHECK_MSG(mainRecorded.finished && mainOther.finished && !mainOther.diverged && mainOther.hash == mainRecorded.hash, "while MainScene reproduces at either: the control that the case can say reproduces");
    drop(folder);
}

static void testTheFileIsWrittenAndReadWithAPointUnderALocaleWithAComma() {
    // A game that sets LC_NUMERIC to the player's own locale for a number it prints must not turn the player's file into one whose 0.75 is 0,75 or reads back as 0. The writer and the reader
    // each hold this in tests/test_json.cpp; this is the same through the settings, which is what a player's volume slider is.
    const char* candidates[] = {"de_DE.UTF-8", "de_DE", "German_Germany.1252", "German", "fr_FR.UTF-8"};
    const char* current = std::setlocale(LC_NUMERIC, nullptr);
    const std::string saved = current != nullptr ? current : "C";
    bool changed = false;
    for (const char* name : candidates) {
        if (std::setlocale(LC_NUMERIC, name) != nullptr && std::string(std::localeconv()->decimal_point) != ".") {
            changed = true;
            break;
        }
    }
    if (!changed) {
        std::setlocale(LC_NUMERIC, saved.c_str());
        ::test::notChecked("the settings file under a locale whose decimal point is a comma (none installed: localedef -i de_DE -f UTF-8 <dir>/de_DE.UTF-8 and LOCPATH=<dir> make one)");
        return;
    }
    const PlayerSettings full = fullSettings();
    const std::string text = serialized(full);
    const bool noCommaInANumber = !std::regex_search(text, std::regex("[0-9],[0-9]"));
    CHECK_MSG(contains(text, "\"Fraction\": 0.75") && contains(text, "\"UiScale\": 1.25") && contains(text, "\"Music\": 0.5") && noCommaInANumber, "every number is written with a point: " + text);
    PlayerSettings back;
    LoadReport report;
    CHECK_MSG(back.Parse(text, report) && report.warnings.empty() && sameSettings(back, full), "and reads back as the settings it was made from, under the same locale");
    const fs::path folder = scratch("comma");
    const fs::path path = folder / "settings.json";
    std::string error;
    CHECK_MSG(full.Save(path, error), error);
    PlayerSettings loaded;
    LoadReport loadReport;
    CHECK_MSG(loaded.Load(path, loadReport) && sameSettings(loaded, full), "through the file too: " + loadReport.note);
    std::setlocale(LC_NUMERIC, saved.c_str());
    PlayerSettings inC;
    LoadReport cReport;
    CHECK_MSG(inC.Load(path, cReport) && sameSettings(inC, full), "and a file written under the comma locale reads back under the C one");
    drop(folder);
}


// ============================================ save slots (S20, round 2, step 4) ================================================

namespace {

namespace sg = SaveGame;

struct World {
    entt::entity floor{entt::null};
    std::vector<entt::entity> crates;
    entt::entity child{entt::null};
};

// A floor, `crates` boxes with bodies, one child parented to the first crate, an id on each, and two globals: what a slot is made of. Nothing in it has run, so it has no hidden state.
World buildWorld(entt::registry& registry, int crates = 3) {
    EntityIds::Attach(registry);
    World world;
    world.floor = registry.create();
    registry.emplace<TagComponent>(world.floor, TagComponent{"Floor"});
    registry.emplace<TransformComponent>(world.floor).position = glm::vec3(0.0f, -0.5f, 0.0f);
    registry.emplace<BoxColliderComponent>(world.floor).size = glm::vec3(20.0f, 1.0f, 20.0f);
    EntityIds::Assign(registry, world.floor);
    for (int i = 0; i < crates; ++i) {
        const entt::entity crate = registry.create();
        registry.emplace<TagComponent>(crate, TagComponent{"Crate " + std::to_string(i)});
        registry.emplace<TransformComponent>(crate).position = glm::vec3(static_cast<float>(i) * 1.5f - 1.5f, 0.5f + static_cast<float>(i) * 0.25f, 0.0f);
        registry.emplace<BoxColliderComponent>(crate);
        RigidBodyComponent body;
        body.velocity = glm::vec3(0.0f, -0.25f * static_cast<float>(i), 0.0f);
        registry.emplace<RigidBodyComponent>(crate, body);
        EntityIds::Assign(registry, crate);
        world.crates.push_back(crate);
    }
    world.child = registry.create();
    registry.emplace<TagComponent>(world.child, TagComponent{"Child"});
    registry.emplace<TransformComponent>(world.child).position = glm::vec3(0.0f, 1.0f, 0.0f);
    EntityIds::Assign(registry, world.child);
    if (!world.crates.empty()) TransformSystem::SetParent(registry, world.child, world.crates.front());
    // The world's own settings, as the app's registry has them (a restore installs the saved ones, and a registry with none in its context hashes without gravity: StateHash.cpp folds PhysicsSettings only where one is present).
    registry.ctx().insert_or_assign(PhysicsSettings{});
    registry.ctx().insert_or_assign(EnvironmentSettings{});
    GlobalState& globals = GlobalState::Of(registry);
    globals.SetFloat("score", 12.0f);
    globals.SetString("mood", "grim");
    return world;
}

sg::WriteOptions optionsFor(const std::string& displayName, double playTime = 12.5, double savedAt = 1798000000.0) {
    sg::WriteOptions options;
    options.slot.name = displayName;
    options.slot.playTime = playTime;
    options.slot.scene = "assets/scenes/Cave.scene";
    options.slot.savedAt = savedAt;
    return options;
}

// The names in `folder`, sorted, leaving out what a killed write leaves (`<name>.tmp-<token>`).
std::vector<std::string> filesIn(const fs::path& folder, bool withTemps = false) {
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(folder, ec)) {
        const std::string name = entry.path().filename().string();
        if (!withTemps && UserFile::IsTempName(name)) continue;
        names.push_back(name);
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::string joined(const std::vector<std::string>& names) {
    std::string out;
    for (const std::string& name : names) out += (out.empty() ? "" : ", ") + name;
    return "[" + out + "]";
}

// The PlayTime of a slot file, or -1 when it does not read: how a test says WHICH write a generation is.
double playTimeOf(const fs::path& file) {
    const sg::ReadResult read = sg::ReadFile(file);
    return read.ok() ? read.envelope.slot.playTime : -1.0;
}

// A hand-made envelope, every part a string so a test can put anything in any of them.
std::string envelopeText(const std::string& version = "1", const std::string& slot = R"({"Name": "N", "PlayTime": 1})",
                         const std::string& snapshot = R"({"Version": 3, "Entities": []})", const std::string& globals = "") {
    std::string text = "{\n  \"Version\": " + version + ",\n  \"Slot\": " + slot + ",\n";
    if (!globals.empty()) text += "  \"Globals\": " + globals + ",\n";
    text += "  \"Snapshot\": " + snapshot + "\n}\n";
    return text;
}

#if !defined(_WIN32)
// `call` with `entry`'s mode set to `modeWhile`, as a process with no right to it: root drops to nobody for the call, any other user chmods. False when neither could be arranged.
bool asSomeoneWithoutAccess(const fs::path& entry, mode_t modeWhile, const std::function<void()>& call) {
    struct stat before {};
    if (::stat(entry.c_str(), &before) != 0) return false;
    if (::geteuid() == 0) {
        if (::chmod(entry.c_str(), modeWhile) != 0) return false;
        if (::seteuid(65534) != 0) {
            ::chmod(entry.c_str(), before.st_mode & 07777);
            return false;
        }
        call();
        const int back = ::seteuid(0);
        ::chmod(entry.c_str(), before.st_mode & 07777);
        return back == 0;
    }
    if (::chmod(entry.c_str(), modeWhile) != 0) return false;
    call();
    ::chmod(entry.c_str(), before.st_mode & 07777);
    return true;
}

// `child` in a forked process; true when that process was killed by SIGKILL (which is what the child asks for, at the step it chooses) and false when it ended any other way.
bool runUntilKilled(const std::function<void()>& child) {
    std::fflush(nullptr);
    const pid_t pid = ::fork();
    if (pid < 0) return false;
    if (pid == 0) {
        child();
        ::_exit(0);
    }
    int status = 0;
    ::waitpid(pid, &status, 0);
    return WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL;
}
#endif

} // namespace

// ---- names ----------------------------------------------------------------------------------------------------------------------

static void testASlotNameNeverLeavesTheFolder() {
    struct Row {
        std::string requested;
        std::string expected;   // "" : refused
    };
    const std::vector<Row> table = {
        {"autosave", "autosave"},
        {"Slot 1", "Slot 1"},
        {"a-b_c.d", "a-b_c.d"},
        {"../x", "_._x"},
        {"..", ""},
        {".", ""},
        {"a/b", "a_b"},
        {"a\\b", "a_b"},
        {"C:x", "C_x"},
        {"/etc/passwd", "_etc_passwd"},
        {"\\\\server\\share", "__server_share"},
        {" x ", "x"},
        {"x. ", "x"},
        {"x...", "x"},
        {".hidden", "_hidden"},
        {"con", "_con"},
        {"CON.txt", "_CON.txt"},
        {"nul", "_nul"},
        {"COM1", "_COM1"},
        {"lpt9", "_lpt9"},
        {"Spie\xC4\xBE", "Spie__"},
        {std::string("a\0b", 3), "a_b"},
        {"a\tb\nc", "a_b_c"},
        {"x.bak", "x.bak"},
        {"x.tmp-1", "x.tmp-1"},
        {"", ""},
        {"   ", ""},
        {"...", ""},
        {std::string(300, 'a'), std::string(48, 'a')},
    };
    for (const Row& row : table) {
        std::string why;
        const std::string clean = sg::CleanSlotName(row.requested, &why);
        CHECK_MSG(clean == row.expected, "'" + row.requested + "' cleans to '" + clean + "', expected '" + row.expected + "' (" + why + ")");
        if (row.expected.empty()) CHECK_MSG(!why.empty(), "a refusal says why: '" + row.requested + "'");
    }

    // Case is kept, so "Save" and "save" are two slots here and ONE on a file system that ignores case (Windows, the default macOS volume): the engine does not fold the name, because
    // folding would rename a slot a game already shipped. A game's menu names its slots with names that are clean in either reading (the handoff has the step that shows the collision).
    CHECK_MSG(sg::CleanSlotName("Save") == "Save" && sg::CleanSlotName("save") == "save" && sg::CleanSlotName("Save") != sg::CleanSlotName("save"), "case is kept, so two names may be one slot on a file system that ignores it");

    // The property, over a spread of generated names: whatever comes out is a name the user-data guard accepts, in the folder and nowhere else, and cleaning it again changes nothing.
    const fs::path folder = scratch("names") / "saves";
    std::uint64_t state = 0x9E3779B97F4A7C15ull;
    const auto next = [&] {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<std::uint32_t>(state >> 33);
    };
    const std::string nasty = std::string("./\\:*?\"<>| \t\n%$~^'`;=,[]{}()&!#+@") + std::string(1, '\0') + "abcXYZ019_-";
    int accepted = 0;
    int refused = 0;
    for (int i = 0; i < 2000; ++i) {
        std::string name;
        const std::uint32_t length = next() % 90;
        for (std::uint32_t k = 0; k < length; ++k) name += (next() % 5 == 0) ? static_cast<char>(next() & 0xFF) : nasty[next() % nasty.size()];
        std::string why;
        const std::string clean = sg::CleanSlotName(name, &why);
        if (clean.empty()) {
            ++refused;
            CHECK_MSG(!why.empty(), "a refusal says why");
            continue;
        }
        ++accepted;
        std::string guard;
        const bool safe = IsSafeUserRelativePath("saves/" + clean + ".sav", &guard);
        const fs::path path = sg::SlotPath(folder, name, &why);
        if (!safe || path.empty() || path.parent_path() != folder || path.filename().string() != clean + ".sav" || clean.size() > sg::kMaxSlotNameBytes || sg::CleanSlotName(clean) != clean) {
            CHECK_MSG(false, "generated name " + std::to_string(i) + " cleaned to '" + clean + "' which is not a plain file name in the folder (" + guard + ")");
            break;
        }
    }
    CHECK_MSG(accepted > 1000 && refused > 0, "the spread reached both answers: " + std::to_string(accepted) + " accepted, " + std::to_string(refused) + " refused");
    std::string why;
    CHECK_MSG(sg::SlotPath(folder, "../x", &why) == folder / "_._x.sav", "the traversal name lands inside the folder");
    CHECK_MSG(sg::SlotPath(folder, "..", &why).empty() && !why.empty(), "and the name that is nothing is refused");
    CHECK_MSG(sg::LabelFor(folder, "Slot 1") == "saves/Slot 1.sav", "the label a recording writes is the folder's own name and the slot, never a machine's path: " + sg::LabelFor(folder, "Slot 1"));
    CHECK_MSG(sg::GenerationPath(folder / "a.sav", 0) == folder / "a.sav" && sg::GenerationPath(folder / "a.sav", 1) == folder / "a.sav.bak" &&
                  sg::GenerationPath(folder / "a.sav", 2) == folder / "a.sav.bak2" && sg::GenerationPath(folder / "a.sav", 7) == folder / "a.sav.bak7",
              "the generations are .bak, .bak2, .bak3 ...");
    drop(folder.parent_path());
}

static void testTheSlotFolderIsInsideTheUserDataFolder() {
    const fs::path root = scratch("slotfolder");
    SetUserDataRoot(root);
    std::string why;
    const fs::path folder = sg::SlotFolder("S20 Slots", &why);
    std::string conWhy;
    const fs::path con = sg::SlotFolder("CON", &conWhy);
    SetUserDataRoot(fs::path{});
    CHECK_MSG(!folder.empty() && folder.filename() == "saves", "the slot folder is <user data>/saves: '" + folder.string() + "' " + why);
    CHECK_MSG(folder.string().rfind(root.string(), 0) == 0, "and it is under the override root, which is what keeps a hermetic run off a player's real saves");
    CHECK_MSG(con.empty() && !conWhy.empty(), "a reserved application name has no folder, as the user-data layer says: " + conWhy);
    drop(root);
}

// ---- write and read ---------------------------------------------------------------------------------------------------------------

static void testAWrittenSlotReadsBackWithEverythingItSaid() {
    const fs::path folder = scratch("roundtrip") / "saves";
    entt::registry registry;
    buildWorld(registry, 3);
    const sg::WriteResult written = sg::Write(folder, "Slot 1", registry, optionsFor("Cave, before the boss"));
    CHECK_MSG(written.ok, written.error);
    CHECK_MSG(written.path == folder / "Slot 1.sav" && written.name == "Slot 1" && written.bytes > 100 && written.generations == 1 && !written.rotated,
              "one file, named for the slot: " + written.path.string());
    CHECK_MSG(filesIn(folder) == std::vector<std::string>{"Slot 1.sav"}, "and nothing else in the folder: " + joined(filesIn(folder, true)));

    const std::string text = slurp(folder / "Slot 1.sav");
    CHECK_MSG(text.rfind("{\n  \"Version\": 1,\n  \"Slot\": {", 0) == 0, "the file opens with Version and Slot, which is what List reads: " + text.substr(0, 60));
    CHECK_MSG(text.find("\"Slot\"") < text.find("\"Globals\"") && text.find("\"Globals\"") < text.find("\"Snapshot\""), "in the order Slot, Globals, Snapshot");
    CHECK_MSG(text.find("\"Globals\"", text.find("\"Snapshot\"")) == std::string::npos, "and the globals are written once: the snapshot's own block was lifted out");

    const sg::ReadResult read = sg::Read(folder, "Slot 1");
    CHECK_MSG(read.ok(), read.error);
    CHECK_MSG(read.generation == 0 && !read.recovered && read.warnings.empty(), "the slot itself, whole, with nothing to warn about");
    CHECK_MSG(read.envelope.fileVersion == 1 && read.envelope.snapshotVersion == AssetVersion::kScene, "the envelope's version and the snapshot's");
    const sg::SlotInfo& info = read.envelope.slot;
    CHECK_MSG(info.name == "Cave, before the boss" && info.playTime == 12.5 && info.scene == "assets/scenes/Cave.scene" && info.savedAt == 1798000000.0, "what the game said, as it said it");
    const std::string abi = std::to_string(SUPERSONIC_SCRIPT_API_VERSION) + "." + std::to_string(SUPERSONIC_SCRIPT_API_MINOR);
    CHECK_MSG(info.engineVersion == abi, "the engine version is the script ABI's major.minor, '" + abi + "': " + info.engineVersion);
    CHECK_MSG(read.envelope.snapshot["Entities"].AsArray().size() == 5, "five entities: the floor, three crates, the child");
    CHECK_MSG(read.envelope.hasGlobals && read.envelope.globals["Floats"]["score"].AsNumber() == 12.0 && read.envelope.globals["Strings"]["mood"].AsString() == "grim", "and the globals");
    CHECK_MSG(!read.envelope.snapshot.Has("Globals"), "the snapshot a caller gets carries no Globals of its own");

    // The same world and the same words are the same file, bit for bit: nothing in it comes from a clock.
    const std::string first = slurp(folder / "Slot 1.sav");
    CHECK(sg::Write(folder, "Slot 1", registry, optionsFor("Cave, before the boss")).ok);
    CHECK_MSG(slurp(folder / "Slot 1.sav") == first, "written again, the same bytes");
    drop(folder.parent_path());
}

// Review pass (finding 1): a slot is the SIMULATION's state, and between two ticks the transform of an interpolated entity and the pose of an interpolated camera hold the
// picture Apply drew at the frame's alpha, which a number the simulation continues from must never depend on. The same simulation state, saved at three places of the frame, is one
// file; the registry is left as the frame drew it.
static void testASlotWrittenBetweenTicksHoldsTheSimulationsPoseAndNotThePicture() {
    entt::registry registry;
    EntityIds::Attach(registry);
    PhysicsSettings physics;
    physics.interpolateDynamicBodies = true;
    registry.ctx().insert_or_assign(physics);
    registry.ctx().insert_or_assign(EnvironmentSettings{});
    const auto make = [&](const char* name) {
        const entt::entity entity = registry.create();
        registry.emplace<TagComponent>(entity, TagComponent{name});
        registry.emplace<TransformComponent>(entity);
        EntityIds::Assign(registry, entity);
        return entity;
    };
    const entt::entity byHand = make("ByHand");
    registry.emplace<InterpolatedTransformComponent>(byHand);
    // The engine's own kind: a dynamic body the switch gives a component at the first tick. It remembers what it drew, and a write made since is the world's.
    const entt::entity automatic = make("Automatic");
    registry.emplace<RigidBodyComponent>(automatic);
    const entt::entity camera = make("Camera");
    registry.emplace<CameraComponent>(camera);
    registry.emplace<InterpolatedCameraComponent>(camera);
    const entt::entity scenery = make("Scenery");
    registry.get<TransformComponent>(scenery).position = glm::vec3(5.0f, 0.0f, 0.0f);

    // A tick as the driver brackets it: the events' bracket around the interpolation's, the move in between.
    const auto tick = [&](float x, float turn) {
        EventQueue::BeginTick(registry);
        InterpolationSystem::BeginTick(registry);
        registry.get<TransformComponent>(byHand).position = glm::vec3(x, 1.0f, 0.0f);
        registry.get<TransformComponent>(byHand).rotation.y = turn;
        registry.get<TransformComponent>(automatic).position = glm::vec3(0.0f, x, 2.0f * x);
        CameraComponent& view = registry.get<CameraComponent>(camera);
        view.position = glm::vec3(x * 0.5f, 3.0f, 4.0f);
        view.yaw = x * 3.0f;
        view.fov = 40.0f + x;
        view.updateCameraVectors();
        InterpolationSystem::EndTick(registry);
        EventQueue::EndTick(registry);
    };
    tick(0.0f, 0.0f);
    tick(10.0f, 1.0f);

    const fs::path folder = scratch("pose") / "saves";
    const auto save = [&](const char* name) {
        const sg::WriteResult written = sg::Write(folder, name, registry, optionsFor("same"));
        CHECK_MSG(written.ok, written.error);
        return slurp(folder / (std::string(name) + ".sav"));
    };

    InterpolationSystem::Apply(registry, 0.25f);
    const glm::vec3 drawnQuarter = registry.get<TransformComponent>(byHand).position;
    const float drawnCameraQuarter = registry.get<CameraComponent>(camera).position.x;
    const std::string quarter = save("quarter");
    CHECK_MSG(registry.get<TransformComponent>(byHand).position == drawnQuarter && registry.get<CameraComponent>(camera).position.x == drawnCameraQuarter,
              "writing a slot leaves the picture as the frame drew it: the transform and the camera are where Apply put them");
    CHECK_MSG(registry.all_of<InterpolatedTransformComponent>(automatic) && registry.get<InterpolatedTransformComponent>(automatic).automatic &&
                  registry.get<InterpolatedTransformComponent>(automatic).drawn,
              "and the engine's own component still remembers what it drew");
    CHECK_MSG(registry.get<TransformComponent>(automatic).position == glm::vec3(0.0f, 2.5f, 5.0f), "at the quarter, y = 2.5 and z = 5 (the picture, not the world's 10 and 20)");

    InterpolationSystem::Apply(registry, 0.75f);
    const std::string threeQuarters = save("threequarters");
    CHECK_MSG(registry.get<TransformComponent>(byHand).position.x == 7.5f, "the picture at 0.75 is x = 7.5 and the Write did not move it");

    // Inside a tick (a layer's OnFixedUpdate, a script): the transforms already ARE the world's, the first moment of the next tick.
    EventQueue::BeginTick(registry);
    InterpolationSystem::BeginTick(registry);
    CHECK_MSG(registry.get<TransformComponent>(byHand).position.x == 10.0f, "the tick put the world's pose back: x = 10");
    const std::string inATick = save("inatick");
    EventQueue::EndTick(registry);

    CHECK_MSG(contains(inATick, "ByHand"), "the file holds the entities");
    CHECK_MSG(quarter == inATick, "a slot written at alpha 0.25 is the slot written inside the tick: the simulation's pose and not the drawn one");
    CHECK_MSG(threeQuarters == inATick, "and the one written at alpha 0.75 too");

    // And what it holds is the world's pose, not a number near it: restored, the entities are where the tick left them.
    const sg::ReadResult read = sg::Read(folder, "quarter");
    CHECK_MSG(read.ok(), read.error);
    entt::registry restored;
    Json::Value snapshot = read.envelope.snapshot;
    snapshot.Set("Globals", Json::Value{});
    CHECK(SceneSerializer::DeserializeSnapshot(restored, snapshot, true, "slot").ok);
    bool sawBody = false;
    bool sawCamera = false;
    for (const entt::entity entity : restored.view<TagComponent>()) {
        const std::string& name = restored.get<TagComponent>(entity).tag;
        if (name == "ByHand") {
            sawBody = true;
            const TransformComponent& transform = restored.get<TransformComponent>(entity);
            CHECK_MSG(transform.position == glm::vec3(10.0f, 1.0f, 0.0f) && transform.rotation.y == 1.0f, "the body is at the end of the last tick: x = " + std::to_string(transform.position.x));
        } else if (name == "Camera") {
            sawCamera = true;
            const CameraComponent& view = restored.get<CameraComponent>(entity);
            CHECK_MSG(view.position == glm::vec3(5.0f, 3.0f, 4.0f) && view.yaw == 30.0f && view.fov == 50.0f, "and so is the camera: x = " + std::to_string(view.position.x) + ", yaw " + std::to_string(view.yaw));
        } else if (name == "Scenery") {
            CHECK_MSG(restored.get<TransformComponent>(entity).position == glm::vec3(5.0f, 0.0f, 0.0f), "an entity that is not interpolated is saved as it is");
        }
    }
    CHECK_MSG(sawBody && sawCamera, "both were restored");

    // Inside a tick AFTER the tick moved things (a layer's OnFixedUpdate, a script): the live transform IS the simulation's and the slot holds it. The bracket does nothing there; one
    // that did would swap in the previous tick's end pose (`current`), which is what this tick has already left behind, and the file would hold a world the tick never had.
    EventQueue::BeginTick(registry);
    InterpolationSystem::BeginTick(registry);
    registry.get<TransformComponent>(byHand).position = glm::vec3(50.0f, 1.0f, 0.0f);
    registry.get<CameraComponent>(camera).position = glm::vec3(60.0f, 3.0f, 4.0f);
    const std::string movedInATick = save("movedinatick");
    CHECK_MSG(registry.get<TransformComponent>(byHand).position.x == 50.0f && registry.get<CameraComponent>(camera).position.x == 60.0f,
              "a write inside a tick leaves what the tick did where it was");
    EventQueue::EndTick(registry);
    CHECK_MSG(movedInATick != inATick, "and the file differs from the one written before the tick moved anything");
    const sg::ReadResult movedRead = sg::Read(folder, "movedinatick");
    CHECK_MSG(movedRead.ok(), movedRead.error);
    entt::registry movedRestored;
    Json::Value movedSnapshot = movedRead.envelope.snapshot;
    movedSnapshot.Set("Globals", Json::Value{});
    CHECK(SceneSerializer::DeserializeSnapshot(movedRestored, movedSnapshot, true, "slot").ok);
    bool sawMovedBody = false;
    bool sawMovedCamera = false;
    for (const entt::entity entity : movedRestored.view<TagComponent>()) {
        const std::string& name = movedRestored.get<TagComponent>(entity).tag;
        if (name == "ByHand") {
            sawMovedBody = true;
            CHECK_MSG(movedRestored.get<TransformComponent>(entity).position.x == 50.0f, "a slot written inside a tick holds the pose the tick made: x = " + std::to_string(movedRestored.get<TransformComponent>(entity).position.x));
        } else if (name == "Camera") {
            sawMovedCamera = true;
            CHECK_MSG(movedRestored.get<CameraComponent>(entity).position.x == 60.0f, "and so does the camera: x = " + std::to_string(movedRestored.get<CameraComponent>(entity).position.x));
        }
    }
    CHECK_MSG(sawMovedBody && sawMovedCamera, "both were there");
    drop(folder.parent_path());
}

static void testAnEmptyNameAndAHostileNameAreRefusedBeforeAnythingIsWritten() {
    const fs::path folder = scratch("badname") / "saves";
    entt::registry registry;
    buildWorld(registry, 1);
    const sg::WriteResult empty = sg::Write(folder, "", registry, optionsFor("x"));
    CHECK_MSG(!empty.ok && !empty.error.empty(), "an empty slot name is refused with a sentence: " + empty.error);
    CHECK_MSG(!fs::exists(folder), "and the folder was not even made");
    const sg::WriteResult dots = sg::Write(folder, "../../escape", registry, optionsFor("x"));
    CHECK_MSG(dots.ok && dots.path.parent_path() == folder, "a traversal name is written INSIDE the folder: " + dots.path.string());
    CHECK_MSG(!fs::exists(folder.parent_path().parent_path() / "escape.sav") && !fs::exists(folder.parent_path() / "escape.sav"), "and nothing exists where it pointed");
    drop(folder.parent_path());
}

static void testTheSnapshotComesBackByteForByteIntoAnotherRegistry() {
    const fs::path folder = scratch("bytes") / "saves";
    entt::registry original;
    const World world = buildWorld(original, 3);
    // A component that refers to another entity (the 2D camera rig's target: an EntityRef, which is a stable id and never a handle), so that what "an entity is found by the id it had" is
    // held for a reference somebody stored and not only for a lookup the test makes.
    const entt::entity rig = original.create();
    original.emplace<TagComponent>(rig, TagComponent{"Rig"});
    original.emplace<TransformComponent>(rig);
    original.emplace<CameraFollowComponent>(rig).target.id = EntityIds::Of(original, world.crates[1]);
    EntityIds::Assign(original, rig);
    CHECK(sg::Write(folder, "s", original, optionsFor("s")).ok);
    const sg::ReadResult read = sg::Read(folder, "s");
    CHECK_MSG(read.ok(), read.error);

    // What Restore does to a snapshot, on a registry that has a history of its own (it held other things, so its entity slots and its id counter differ).
    entt::registry other;
    EntityIds::Attach(other);
    for (int i = 0; i < 7; ++i) other.destroy(other.create());
    const entt::entity junk = other.create();
    other.emplace<TagComponent>(junk, TagComponent{"Junk"});
    EntityIds::Assign(other, junk);
    GlobalState::Of(other).SetFloat("leftover", 1.0f);
    Json::Value snapshot = read.envelope.snapshot;
    snapshot.Set("Globals", read.envelope.globals);
    const SerializationResult applied = SceneSerializer::DeserializeSnapshot(other, snapshot, true, "slot");
    CHECK_MSG(applied.ok && contains(applied.message, "slot"), applied.message);
    CHECK_MSG(SceneSerializer::SerializeSnapshot(other) == SceneSerializer::SerializeSnapshot(original), "the restored world writes the snapshot that was saved, byte for byte");
    CHECK_MSG(StateHash::Compute(other) == StateHash::Compute(original), "and hashes as it did: this world has run nothing, so it has no hidden state to lose");
    const GlobalState* globals = GlobalState::Find(other);
    CHECK_MSG(globals != nullptr && globals->GetFloat("score") == 12.0f && globals->GetString("mood") == "grim" && !globals->HasFloat("leftover"), "the globals are the slot's and nothing is left of the registry's own");
    CHECK_MSG(EntityIds::Of(other, EntityIds::Find(other, EntityIds::Of(original, world.crates[1]))) == EntityIds::Of(original, world.crates[1]), "an entity is found by the id it had");
    const entt::entity restoredRig = EntityLookup::FindByName(other, "Rig");
    const CameraFollowComponent* follow = restoredRig == entt::null ? nullptr : other.try_get<CameraFollowComponent>(restoredRig);
    const entt::entity followed = follow == nullptr ? entt::null : follow->target.Resolve(other);
    CHECK_MSG(restoredRig != entt::null && follow != nullptr, "the camera rig came back with its component");
    CHECK_MSG(followed != entt::null, "and its target resolves to an entity of the restored world");
    if (followed != entt::null) {
        CHECK_MSG(other.get<TagComponent>(followed).tag == original.get<TagComponent>(world.crates[1]).tag && EntityIds::Of(other, followed) == EntityIds::Of(original, world.crates[1]),
                  "a reference stored in a component (a camera's target) still names the same entity (by name and by id) after a restore into a registry with a history of its own");
    }
    drop(folder.parent_path());
}

static void testWhatANullGlobalsBlockDoesAndANoGlobalsSlotEmptiesTheStore() {
    const fs::path folder = scratch("noglobals") / "saves";
    entt::registry quiet;
    buildWorld(quiet, 1);
    GlobalState::Of(quiet).Clear();
    CHECK(sg::Write(folder, "quiet", quiet, optionsFor("q")).ok);
    CHECK_MSG(!contains(slurp(folder / "quiet.sav"), "\"Globals\""), "a world with no globals writes no Globals member");
    const sg::ReadResult read = sg::Read(folder, "quiet");
    CHECK_MSG(read.ok() && !read.envelope.hasGlobals, "and reads as having none");

    // S19's rule, through the envelope: a snapshot with no block EMPTIES the store, so a slot with none must too (Queue sets the member to null, which the loader treats as absent).
    entt::registry target;
    buildWorld(target, 1);
    CHECK(GlobalState::Of(target).FloatCount() == 1);
    SceneManager manager;
    target.ctx().emplace<SceneManager*>(&manager);
    std::string why;
    CHECK_MSG(sg::Queue(manager, read.envelope, "saves/quiet.sav", &why), why);
    SerializationResult result;
    CHECK(manager.ApplyPending(target, result) && result.ok);
    CHECK_MSG(GlobalState::Find(target) != nullptr && GlobalState::Find(target)->Empty(), "the store the registry had is empty after a restore of a slot that had none");

    // A hand-edited slot that tucks a Globals block INSIDE its Snapshot is not believed over the envelope's own: Queue replaces it.
    const std::string sneaky = envelopeText("1", R"({"Name": "N"})", R"({"Version": 3, "Entities": [], "Globals": {"Floats": {"planted": 9}}})");
    const sg::ReadResult sneakyRead = sg::ParseEnvelope(sneaky, "sneaky.sav");
    CHECK_MSG(sneakyRead.ok(), sneakyRead.error);
    entt::registry target2;
    SceneManager manager2;
    target2.ctx().emplace<SceneManager*>(&manager2);
    CHECK(sg::Queue(manager2, sneakyRead.envelope, "saves/sneaky.sav", &why));
    CHECK(manager2.ApplyPending(target2, result) && result.ok);
    CHECK_MSG(GlobalState::Find(target2) == nullptr || !GlobalState::Find(target2)->HasFloat("planted"), "the envelope's word about the globals is the only one");
    drop(folder.parent_path());
}

static void testTheGlobalsOfAHostileSlotAreSkippedOrTheSlotIsDamaged() {
    // 1e999 is a number the parser reads as infinity: the entry is skipped by the store's own rule (S19) and the rest of the slot loads.
    const std::string infinite = envelopeText("1", R"({"Name": "N"})", R"({"Version": 3, "Entities": []})", R"({"Floats": {"bad": 1e999, "good": 2}, "Strings": {"s": "x"}})");
    const sg::ReadResult read = sg::ParseEnvelope(infinite, "inf.sav");
    CHECK_MSG(read.ok() && read.envelope.hasGlobals, read.error);
    entt::registry target;
    SceneManager manager;
    target.ctx().emplace<SceneManager*>(&manager);
    std::string why;
    CHECK(sg::Queue(manager, read.envelope, "saves/inf.sav", &why));
    SerializationResult result;
    CHECK(manager.ApplyPending(target, result) && result.ok);
    const GlobalState* store = GlobalState::Find(target);
    CHECK_MSG(store != nullptr && store->HasFloat("good") && !store->HasFloat("bad") && store->GetString("s") == "x", "the infinite value is skipped and the other entries are kept");

    // NaN is no JSON at all: the slot does not parse, and Read says Damaged.
    const sg::ReadResult nan = sg::ParseEnvelope(envelopeText("1", R"({"Name": "N"})", R"({"Version": 3, "Entities": []})", R"({"Floats": {"bad": NaN}})"), "nan.sav");
    CHECK_MSG(nan.status == sg::ReadStatus::Damaged && !nan.error.empty(), "a NaN token is a damaged slot: " + nan.error);
    // A Globals that is not an object is read as none, with a warning.
    const sg::ReadResult odd = sg::ParseEnvelope(envelopeText("1", R"({"Name": "N"})", R"({"Version": 3, "Entities": []})", "\"x\""), "odd.sav");
    CHECK_MSG(odd.ok() && !odd.envelope.hasGlobals && !odd.warnings.empty() && contains(odd.warnings.front(), "Globals"), "a Globals that is a string is none, and says so");
    // A Globals block INSIDE the snapshot of a hand-edited slot is not the slot's word about the globals: Read leaves it out of what it hands on, and the store is none.
    const sg::ReadResult inner = sg::ParseEnvelope(envelopeText("1", R"({"Name": "N"})", R"({"Version": 3, "Entities": [], "Globals": {"Floats": {"sneaky": 5}}})"), "inner.sav");
    CHECK_MSG(inner.ok() && !inner.envelope.hasGlobals && !inner.envelope.snapshot.Has("Globals") && inner.envelope.snapshot.Has("Entities"), "a Globals inside the Snapshot is not read as the slot's: " + inner.error);
}

static void testEverySlotThatIsNotWholeIsRefusedWithAReason() {
    struct Row {
        std::string name;
        std::string text;
        sg::ReadStatus status;
        std::string said;   // a word the sentence has
    };
    const std::string good = envelopeText();
    const std::vector<Row> table = {
        {"empty", "", sg::ReadStatus::Damaged, ""},
        {"one brace", "{", sg::ReadStatus::Damaged, ""},
        {"cut in half", good.substr(0, good.size() / 2), sg::ReadStatus::Damaged, ""},
        {"zeros", std::string(4096, '\0'), sg::ReadStatus::Damaged, ""},
        {"text", "this is not a save", sg::ReadStatus::Damaged, ""},
        {"an array", "[1, 2, 3]", sg::ReadStatus::Damaged, "object"},
        {"no version", R"({"Slot": {}, "Snapshot": {"Entities": []}})", sg::ReadStatus::Damaged, "Version"},
        {"version a string", envelopeText("\"one\""), sg::ReadStatus::Damaged, "Version"},
        {"version zero", envelopeText("0"), sg::ReadStatus::Damaged, "Version"},
        {"version negative", envelopeText("-3"), sg::ReadStatus::Damaged, "Version"},
        {"version a fraction", envelopeText("1.5"), sg::ReadStatus::Damaged, "Version"},
        {"version infinite", envelopeText("1e999"), sg::ReadStatus::Damaged, "Version"},
        {"version from the future", envelopeText("2"), sg::ReadStatus::TooNew, "newer build"},
        {"version far future", envelopeText("1e20"), sg::ReadStatus::TooNew, "newer build"},
        {"no slot", R"({"Version": 1, "Snapshot": {"Entities": []}})", sg::ReadStatus::Damaged, "Slot"},
        {"slot a string", envelopeText("1", "\"Name\""), sg::ReadStatus::Damaged, "Slot"},
        {"no snapshot", R"({"Version": 1, "Slot": {}})", sg::ReadStatus::Damaged, "Snapshot"},
        {"snapshot a number", envelopeText("1", "{}", "5"), sg::ReadStatus::Damaged, "Snapshot"},
        {"snapshot an array", envelopeText("1", "{}", "[]"), sg::ReadStatus::Damaged, "Snapshot"},
        {"entities not an array", envelopeText("1", "{}", R"({"Version": 3, "Entities": {}})"), sg::ReadStatus::Damaged, "Entities"},
        {"snapshot from the future", envelopeText("1", "{}", R"({"Version": 4, "Entities": []})"), sg::ReadStatus::TooNew, "newer build"},
        {"a key said twice", R"({"Version": 1, "Version": 2, "Slot": {}, "Snapshot": {"Entities": []}})", sg::ReadStatus::Damaged, "twice"},
        {"nested past the parser", std::string(70, '[') + std::string(70, ']'), sg::ReadStatus::Damaged, "nested deeper than"},
        {"a bracket of the wrong kind", R"({"Version": 1, "Slot": {}, "Snapshot": {"Entities": [}})", sg::ReadStatus::Damaged, "brackets do not match"},
        {"a string that never ends", R"({"Version": 1, "Slot": {"Name": "unclosed)", sg::ReadStatus::Damaged, "string is never closed"},
        {"brackets left open", R"({"Version": 1, "Slot": {}, "Snapshot": {"Entities": [1, 2)", sg::ReadStatus::Damaged, "bracket(s) are never closed"},
    };
    for (const Row& row : table) {
        const sg::ReadResult read = sg::ParseEnvelope(row.text, row.name + ".sav");
        CHECK_MSG(read.status == row.status, row.name + ": status " + std::to_string(static_cast<int>(read.status)) + ", expected " + std::to_string(static_cast<int>(row.status)) + " (" + read.error + ")");
        CHECK_MSG(!read.error.empty(), row.name + ": a refusal says why");
        if (!row.said.empty()) CHECK_MSG(contains(read.error, row.said), row.name + ": the sentence has '" + row.said + "': " + read.error);
        if (row.status == sg::ReadStatus::TooNew) CHECK_MSG(contains(read.error, row.name), row.name + ": a slot from the future is named in its sentence");
    }
    // A hostile NUMBER OF VALUES is refused before it is parsed: a ten-megabyte array of ones would be a gigabyte of tree.
    std::string many = R"({"Version": 1, "Slot": {}, "Snapshot": {"Entities": [)";
    many.reserve(11 * 1024 * 1024);
    for (int i = 0; i < 5000000; ++i) many += "1,";
    many += "1]}}";
    const sg::ReadResult huge = sg::ParseEnvelope(many, "many.sav");
    CHECK_MSG(huge.status == sg::ReadStatus::TooLarge && contains(huge.error, "values"), "five million values are refused before the parse: " + huge.error);

    // The count is by structure and exact at the limit, whichever kind of value fills it: a container, a member (a colon) and an element after the first (a comma) each count. A document at
    // the limit passes the scan (and is refused by the parser for the key it says twice, which is how the check shows it got that far, without a tree of four million values being built);
    // one value over is refused for its size.
    const auto expectScan = [&](const std::string& what, const std::string& text, bool over) {
        const sg::ReadResult read = sg::ParseEnvelope(text, what + ".sav");
        if (over) {
            CHECK_MSG(read.status == sg::ReadStatus::TooLarge && contains(read.error, "values"), what + ": one value over the limit is refused before the parse: " + read.error.substr(0, 200));
        } else {
            CHECK_MSG(read.status == sg::ReadStatus::Damaged && contains(read.error, "twice"), what + ": a document at the limit passes the scan and is the parser's to refuse: " + read.error.substr(0, 200));
        }
    };
    const std::uint64_t limit = sg::kMaxValues;
    const auto arrayDocument = [&](std::uint64_t elements) {
        // 9 values before the elements (the outer object, its four members and the two containers they hold, and the array), then one comma for every element after the first.
        std::string text = R"({"Version": 1, "Version": 2, "Slot": {}, "Snapshot": {"Entities": [)";
        text.reserve(text.size() + 2 * elements + 8);
        for (std::uint64_t i = 1; i < elements; ++i) text += "1,";
        text += "1]}}";
        return text;
    };
    expectScan("array at the limit", arrayDocument(limit - 8), false);
    expectScan("array over the limit", arrayDocument(limit - 7), true);
    const auto objectDocument = [&](std::uint64_t members) {
        // 10 values before the members (the outer object, its three members, the containers they hold, the empty array and the member "p" that holds the last), then one colon for every member.
        std::string text = R"({"Version": 1, "Slot": {}, "Snapshot": {"Entities": [], "p": {)";
        text.reserve(text.size() + 5 * members + 8);
        for (std::uint64_t i = 1; i < members; ++i) text += "\"\":0,";
        text += "\"\":0}}}";
        return text;
    };
    expectScan("object at the limit", objectDocument(limit - 10), false);
    expectScan("object over the limit", objectDocument(limit - 9), true);
}

// Review pass (findings 8 and 9): a slot is a file the player can edit, the first loader whose input is not the game's own. The scene codec skips an Entities element that is not an
// object (an old scene may hold a stray one), which for a slot meant `[1, 2, 3]` read as a whole world of NOTHING and a restore that wiped the live one; and it created whatever
// number of entities it was asked for, so a small file of empty objects ran the registry's 20-bit entity number past its end (a Release build corrupted the heap or crashed, probed at
// 1.1 million). Both are refused before the registry is touched, by the reader and by the loader beneath it.
static void testASlotThatIsNotAWorldIsRefusedBeforeItWipesOne() {
    const auto snapshotOf = [](const std::string& entities) { return std::string(R"({"Version": 3, "Entities": )") + entities + "}"; };
    struct Row {
        std::string name;
        std::string entities;
        std::string said;
    };
    const std::vector<Row> table = {
        {"numbers", "[1, 2, 3]", "element 0"},
        {"a null", "[null]", "element 0"},
        {"an object and a number", "[{}, 5]", "element 1"},
        {"a string", R"(["x"])", "element 0"},
        {"an array", "[[]]", "element 0"},
        {"objects then a boolean", R"([{"Id": 1}, {"Id": 2}, true])", "element 2"},
    };
    for (const Row& row : table) {
        const sg::ReadResult read = sg::ParseEnvelope(envelopeText("1", "{}", snapshotOf(row.entities)), row.name + ".sav");
        CHECK_MSG(read.status == sg::ReadStatus::Damaged && contains(read.error, "not an object") && contains(read.error, row.said), row.name + ": Damaged, naming the element: " + read.error);
    }
    CHECK_MSG(sg::ParseEnvelope(envelopeText("1", "{}", snapshotOf("[]")), "empty.sav").ok(), "a world of no entities is still a world (a New scene saves one)");

    // Through Restore, onto a world that must survive: nothing is queued, nothing is destroyed.
    const fs::path folder = scratch("notaworld") / "saves";
    entt::registry target;
    buildWorld(target, 2);
    SceneManager manager;
    target.ctx().emplace<SceneManager*>(&manager);
    const std::string before = SceneSerializer::SerializeSnapshot(target);
    CHECK(sg::WriteEnvelope(folder, "hollow", envelopeText("1", R"({"Name": "hollow"})", snapshotOf("[1, 2, 3]"))).ok);
    const sg::RestoreResult hollow = sg::Restore(target, folder, "hollow");
    CHECK_MSG(!hollow.queued && hollow.read.status == sg::ReadStatus::Damaged && !manager.HasPending(), "a slot of numbers queues no restore: " + hollow.error);
    SerializationResult applied;
    CHECK_MSG(!manager.ApplyPending(target, applied) && SceneSerializer::SerializeSnapshot(target) == before, "and the world is as it was");

    // A reference that points at nothing (an element index past the array) is the loader's refusal, before it clears anything.
    for (const char* member : {"Parent", "JointConnectedBody"}) {
        const std::string entities = std::string(R"([{"Id": 1}, {")") + member + R"(": 99}])";
        const sg::ReadResult dangling = sg::ParseEnvelope(envelopeText("1", "{}", snapshotOf(entities)), "dangling.sav");
        CHECK_MSG(dangling.ok(), "a dangling " + std::string(member) + " is a document the loader judges, not the reader: " + dangling.error);
        std::string why;
        CHECK(sg::Queue(manager, dangling.envelope, "saves/dangling.sav", &why));
        CHECK_MSG(manager.ApplyPending(target, applied) && !applied.ok && contains(applied.message, "out-of-range") && contains(applied.message, member), std::string(member) + ": refused by the loader: " + applied.message);
        CHECK_MSG(manager.LastLoadFailed() && SceneSerializer::SerializeSnapshot(target) == before, "and the world was not touched");
    }
    drop(folder.parent_path());
}

// A slot is the other file a joint is written to. JointComponent::collideConnected was left out of it, so a restored world let the two ends of the joint
// fall through each other where the saved one held them apart.
static void testASlotGivesBackAJointThatLetsItsEndsCollide() {
    const fs::path folder = scratch("joint") / "saves";
    entt::registry original;
    const World world = buildWorld(original, 2);
    auto& joint = original.emplace<JointComponent>(world.crates[1]);
    joint.type = JointComponent::Type::Distance;
    joint.connectedBody = world.crates[0];
    joint.collideConnected = true;
    CHECK(sg::Write(folder, "Rope", original, optionsFor("Rope")).ok);

    entt::registry target;
    SceneManager manager;
    target.ctx().emplace<SceneManager*>(&manager);
    const sg::RestoreResult restored = sg::Restore(target, folder, "Rope");
    CHECK_MSG(restored.queued, restored.error);
    SerializationResult applied;
    CHECK_MSG(manager.ApplyPending(target, applied) && applied.ok, applied.message);

    int joints = 0;
    for (auto entity : target.view<JointComponent>()) {
        CHECK_MSG(target.get<JointComponent>(entity).collideConnected, "the restored joint still lets its two ends collide");
        CHECK_MSG(target.valid(target.get<JointComponent>(entity).connectedBody), "and still has its other end");
        ++joints;
    }
    CHECK_EQ(joints, 1);
    drop(folder.parent_path());
}

// The tree of a big slot is the largest thing a restore makes (about 150 bytes a value, so about 600 MB at the cap): it is parsed once, moved out of the document it was parsed
// in, and moved into the request. It was copied twice, which made the peak twice the figure the header stated. The suite cannot read a process's peak, so what it holds is the
// move: the snapshot a queued Restore hands on is no longer in the result, and the envelope a caller still reads is intact in everything else.
static void testARestoreMovesTheSnapshotOnAndDoesNotCopyItTwice() {
    const fs::path folder = scratch("moves") / "saves";
    entt::registry original;
    buildWorld(original, 1);
    CHECK(sg::Write(folder, "Slot 1", original, optionsFor("Cave")).ok);
    const std::string saved = SceneSerializer::SerializeSnapshot(original);

    entt::registry target;
    SceneManager manager;
    target.ctx().emplace<SceneManager*>(&manager);
    const sg::RestoreResult restored = sg::Restore(target, folder, "Slot 1");
    CHECK_MSG(restored.queued, restored.error);
    CHECK_MSG(!restored.read.envelope.snapshot.IsObject(), "a queued Restore moved the snapshot into the request: the result no longer holds a second copy of the world");
    CHECK_MSG(restored.read.ok() && restored.read.envelope.slot.name == "Cave" && restored.read.envelope.slot.scene == "assets/scenes/Cave.scene", "and everything else of what was read is still there");
    SerializationResult applied;
    CHECK_MSG(manager.ApplyPending(target, applied) && applied.ok && SceneSerializer::SerializeSnapshot(target) == saved, "the world is the slot's, byte for byte: " + applied.message);

    // Queue by reference copies and leaves the envelope whole (a caller that keeps the envelope, as a menu that restores one slot twice would); Queue of an envelope it is given to
    // keep moves it.
    sg::ReadResult read = sg::Read(folder, "Slot 1");
    CHECK_MSG(read.ok(), read.error);
    entt::registry second;
    SceneManager secondManager;
    second.ctx().emplace<SceneManager*>(&secondManager);
    std::string why;
    CHECK_MSG(sg::Queue(secondManager, read.envelope, "saves/Slot 1.sav", &why) && read.envelope.snapshot.IsObject(), "Queue of an envelope by reference leaves its snapshot where it was: " + why);
    CHECK_MSG(sg::Queue(secondManager, std::move(read.envelope), "saves/Slot 1.sav", &why) && !read.envelope.snapshot.IsObject(), "Queue of an envelope given up moves its snapshot: " + why);
    CHECK_MSG(secondManager.ApplyPending(second, applied) && applied.ok && SceneSerializer::SerializeSnapshot(second) == saved, "both queued the same world: " + applied.message);

    // The member's move out of a parsed document, which is what removes the first copy: the member is gone from the document, and nothing else is.
    Json::Value doc;
    std::string parseError;
    CHECK(Json::Parse(R"({"A": {"x": [1, 2, 3]}, "B": 2})", doc, parseError));
    const Json::Value taken = doc.Take("A");
    CHECK_MSG(taken["x"].AsArray().size() == 3 && !doc.Has("A") && doc["B"].AsNumber() == 2.0, "Take moves a member out and leaves the others");
    CHECK_MSG(doc.Take("nothing").GetType() == Json::Type::Null && doc.Take("A").GetType() == Json::Type::Null, "a member that is not there, or already taken, is null");
    CHECK_MSG(doc.OrderedKeys() == std::vector<std::string>{"B"}, "and the document's key order does not list the one that left");
    Json::Value notAnObject(1.0);
    CHECK_MSG(notAnObject.Take("A").GetType() == Json::Type::Null && notAnObject.IsNumber(), "a value that is not an object has nothing to take and is left alone");
    drop(folder.parent_path());
}

static void testNoSlotAsksTheRegistryForMoreEntitiesThanItHas() {
    const std::size_t limit = EntityListCodec::kMaxSceneEntities;
    CHECK_MSG(limit == 1'000'000 && limit < (1u << 20) - 1, "the limit is a million and below the registry's 20-bit entity number");
    const auto emptyObjects = [](std::size_t count) {
        Json::Array array;
        array.reserve(count);
        for (std::size_t i = 0; i < count; ++i) array.push_back(Json::Value(Json::Object{}));
        return array;
    };
    std::string error;
    CHECK_MSG(EntityListCodec::Validate(emptyObjects(limit), error), "a scene of exactly the limit passes the structural check: " + error);
    error.clear();
    CHECK_MSG(!EntityListCodec::Validate(emptyObjects(limit + 1), error) && contains(error, "1000001") && contains(error, "1000000"), "one past it is refused, with both numbers: " + error);
    // Elements that are not objects are skipped by the codec and do not count against the registry.
    Json::Array mixed = emptyObjects(limit);
    mixed.push_back(Json::Value(5.0));
    error.clear();
    CHECK_MSG(EntityListCodec::Validate(mixed, error), "a stray number beside a full world is not an entity: " + error);

    // The loader: refused before the registry is touched, by the shared check.
    entt::registry target;
    buildWorld(target, 2);
    const std::string before = SceneSerializer::SerializeSnapshot(target);
    Json::Value snapshot = Json::Value(Json::Object{{"Version", Json::Value(3.0)}, {"Entities", Json::Value(emptyObjects(limit + 1))}});
    const SerializationResult refused = SceneSerializer::DeserializeSnapshot(target, snapshot, true, "huge");
    CHECK_MSG(!refused.ok && contains(refused.message, "1000001") && SceneSerializer::SerializeSnapshot(target) == before, "the snapshot loader refuses it and the world is untouched: " + refused.message);

    // The reader: a slot of 1,100,000 empty objects is 3.3 MB of text and well under the value limit, and is TooLarge for its entities. (Without the check a Release build wrote
    // past the registry's entity numbers and died with SIGSEGV on this file, probed.)
    std::string text = std::string("{\"Version\": 1, \"Slot\": {}, \"Snapshot\": {\"Version\": 3, \"Entities\": [");
    text.reserve(text.size() + 3 * (limit + 100000) + 8);
    for (std::size_t i = 0; i < limit + 100000; ++i) text += i == 0 ? "{}" : ",{}";
    text += "]}}";
    CHECK_MSG(text.size() < 4'000'000, "the file is small: " + std::to_string(text.size()) + " bytes");
    const sg::ReadResult huge = sg::ParseEnvelope(text, "huge.sav");
    CHECK_MSG(huge.status == sg::ReadStatus::TooLarge && contains(huge.error, "1100000") && contains(huge.error, "entities"), "the reader says TooLarge and why: " + huge.error);
    // The reader's own boundary (the loader's and the codec's are held above): a slot of exactly the limit reads, one more does not.
    const auto slotOf = [&](std::size_t count) {
        std::string body = std::string("{\"Version\": 1, \"Slot\": {}, \"Snapshot\": {\"Version\": 3, \"Entities\": [");
        body.reserve(body.size() + 3 * count + 8);
        for (std::size_t i = 0; i < count; ++i) body += i == 0 ? "{}" : ",{}";
        body += "]}}";
        return body;
    };
    const sg::ReadResult atTheLimit = sg::ParseEnvelope(slotOf(limit), "limit.sav");
    CHECK_MSG(atTheLimit.ok(), "a slot of exactly the limit reads: " + atTheLimit.error);
    const sg::ReadResult pastTheLimit = sg::ParseEnvelope(slotOf(limit + 1), "past.sav");
    CHECK_MSG(pastTheLimit.status == sg::ReadStatus::TooLarge && contains(pastTheLimit.error, "1000001"), "one more is TooLarge, with its number: " + pastTheLimit.error);

    // A Switch keeps entities, and what it keeps counts: the same number of file entities is too many beside one that stays.
    const fs::path folder = scratch("switchcap");
    {
        std::ofstream file(folder / "full.scene");
        file << "{\"Entities\": [";
        for (std::size_t i = 0; i < limit; ++i) file << (i == 0 ? "{}" : ",{}");
        file << "]}";
    }
    entt::registry keeper;
    EntityIds::Attach(keeper);
    const entt::entity kept = keeper.create();
    keeper.emplace<TagComponent>(kept, TagComponent{"Kept"});
    keeper.emplace<PersistOnLoadComponent>(kept);
    EntityIds::Assign(keeper, kept);
    const SerializationResult switched = SceneSerializer::Deserialize(keeper, (folder / "full.scene").string(), LoadMode::Switch);
    CHECK_MSG(!switched.ok && contains(switched.message, "keeps") && keeper.valid(kept) && keeper.all_of<PersistOnLoadComponent>(kept), "a Switch whose total would pass the limit is refused and keeps what it had: " + switched.message);
    drop(folder);
}

static void testTheMetadataOfASlotIsReadTolerantlyAndCapped() {
    const std::string longName(10000, 'n');
    const sg::ReadResult read = sg::ParseEnvelope(envelopeText("1", R"({"Name": ")" + longName + R"(", "PlayTime": "soon", "Scene": 5, "SavedAt": -4, "EngineVersion": ["x"]})"), "meta.sav");
    CHECK_MSG(read.ok(), read.error);
    CHECK_MSG(read.envelope.slot.name.size() == sg::kMaxDisplayNameBytes, "a name over 128 bytes is cut to 128");
    CHECK_MSG(read.envelope.slot.playTime == 0.0 && read.envelope.slot.scene.empty() && read.envelope.slot.savedAt == 0.0 && read.envelope.slot.engineVersion.empty(), "a wrong type or a negative number is the default");
    CHECK_MSG(read.warnings.size() >= 4, "and each says so: " + std::to_string(read.warnings.size()) + " warning(s)");
    const sg::ReadResult infinite = sg::ParseEnvelope(envelopeText("1", R"({"PlayTime": 1e999})"), "inf.sav");
    CHECK_MSG(infinite.ok() && infinite.envelope.slot.playTime == 0.0 && !infinite.warnings.empty(), "an infinite PlayTime is 0 with a warning");
    // A name that is a path is text: it names no file, and reading it touches none.
    const sg::ReadResult path = sg::ParseEnvelope(envelopeText("1", R"({"Name": "../../etc/passwd"})"), "path.sav");
    CHECK_MSG(path.ok() && path.envelope.slot.name == "../../etc/passwd", "a Slot.Name with path separators is harmless text");
    // Invalid UTF-8 in a name is not carried on into a menu.
    const sg::ReadResult bytes = sg::ParseEnvelope(envelopeText("1", std::string("{\"Name\": \"ok\xFF\xFE\"}")), "bytes.sav");
    CHECK_MSG(!bytes.ok() || Json::IsValidUtf8(bytes.envelope.slot.name), "a name that is not UTF-8 is refused with the slot or repaired, never carried into a menu: " + bytes.envelope.slot.name);
}

static void testWhatTheGameSaysIsSanitisedAndNoClockIsRead() {
    entt::registry registry;
    buildWorld(registry, 1);
    const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);
    sg::SlotInfo info;
    info.name = std::string(127, 'a') + "\xC3\xA9" + "tail";   // the two-byte letter straddles byte 128
    info.playTime = -5.0;
    info.savedAt = std::nan("");
    info.scene = std::string(700, 's');
    info.engineVersion = std::string(100, 'v');
    const sg::Composed composed = sg::Compose(snapshot, info, "slot");
    CHECK_MSG(composed.ok, composed.error);
    CHECK_MSG(!composed.warning.empty(), "what was repaired is said: " + composed.warning);
    CHECK_MSG(contains(composed.warning, "name was cut") && contains(composed.warning, "scene's path was cut") && contains(composed.warning, "engine version was cut") && contains(composed.warning, "PlayTime") &&
                  contains(composed.warning, "SavedAt"),
              "and each repair is named, not only the first: " + composed.warning);
    const sg::ReadResult read = sg::ParseEnvelope(composed.text, "composed.sav");
    CHECK_MSG(read.ok(), read.error);
    CHECK_MSG(read.envelope.slot.name == std::string(127, 'a') && Json::IsValidUtf8(read.envelope.slot.name), "a name is cut at a character and not in the middle of one");
    CHECK_MSG(read.envelope.slot.playTime == 0.0 && read.envelope.slot.savedAt == 0.0, "a negative or NaN number is 0");
    CHECK_MSG(read.envelope.slot.scene.size() == sg::kMaxSceneBytes && read.envelope.slot.engineVersion.size() == sg::kMaxEngineVersionBytes, "the scene and the engine version are capped");
    CHECK_MSG(!sg::Compose("not json", sg::SlotInfo{}, "s").ok && !sg::Compose("{\"Entities\": 3}", sg::SlotInfo{}, "s").ok, "a snapshot that is no snapshot is refused");

    // No clock: a default SavedAt is 0, and two compositions a second apart are the same bytes.
    const sg::Composed a = sg::Compose(snapshot, sg::SlotInfo{}, "slot");
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    const sg::Composed b = sg::Compose(snapshot, sg::SlotInfo{}, "slot");
    CHECK_MSG(a.ok && b.ok && a.text == b.text, "the same world and the same words, a second apart, are the same bytes");
    const sg::ReadResult defaults = sg::ParseEnvelope(a.text, "defaults.sav");
    CHECK_MSG(defaults.envelope.slot.savedAt == 0.0 && defaults.envelope.slot.name == "slot", "SavedAt is the game's number and 0 when it gave none; the name defaults to the slot's");

    // The same through Write, which is where a clock could be read: a game that gave no SavedAt has 0 in its file and not the time it was written.
    const fs::path folder = scratch("noclock") / "saves";
    CHECK(sg::Write(folder, "noclock", registry, sg::WriteOptions{}).ok);
    CHECK_MSG(sg::Read(folder, "noclock").envelope.slot.savedAt == 0.0 && contains(slurp(folder / "noclock.sav"), "\"SavedAt\": 0"), "Write stamps no time of its own: " + slurp(folder / "noclock.sav").substr(0, 160));
    drop(folder.parent_path());

    // A store with nothing in it is no block: the bytes of a slot of a game that never used the globals are the bytes of one with the member left out, and it reads as having none.
    const sg::Composed emptyStore = sg::Compose(R"({"Version": 3, "Entities": [], "Globals": {"Floats": {}, "Strings": {}}})", sg::SlotInfo{}, "s");
    const sg::Composed noStore = sg::Compose(R"({"Version": 3, "Entities": []})", sg::SlotInfo{}, "s");
    CHECK_MSG(emptyStore.ok && noStore.ok && emptyStore.text == noStore.text && !contains(emptyStore.text, "Globals"), "an empty store is written as no Globals at all");
    const sg::Composed oneEntry = sg::Compose(R"({"Version": 3, "Entities": [], "Globals": {"Floats": {"k": 1}, "Strings": {}}})", sg::SlotInfo{}, "s");
    CHECK_MSG(oneEntry.ok && contains(oneEntry.text, "\"Globals\"") && sg::ParseEnvelope(oneEntry.text, "one.sav").envelope.hasGlobals && !sg::ParseEnvelope(noStore.text, "none.sav").envelope.hasGlobals,
              "and a store with one entry is a block, which reads back");
}

static void testRunSecondsIsTheRunsTicksTimesTheStep() {
    entt::registry registry;
    CHECK_MSG(sg::RunSeconds(registry) == 0.0, "no clock, no time");
    SimulationClock clock;
    clock.runTick = 120;
    clock.tick = 5;
    clock.fixedDelta = 1.0f / 60.0f;
    registry.ctx().emplace<SimulationClock>(clock);
    CHECK_MSG(std::fabs(sg::RunSeconds(registry) - 120.0 * static_cast<double>(1.0f / 60.0f)) < 1e-12, "the run's ticks and not the scene's: " + std::to_string(sg::RunSeconds(registry)));
}

// ---- rotation ---------------------------------------------------------------------------------------------------------------------

static void testRotationKeepsExactlyTheGenerationsAskedFor() {
    const fs::path folder = scratch("rotate") / "saves";
    entt::registry registry;
    buildWorld(registry, 1);
    const fs::path primary = folder / "a.sav";
    for (int v = 1; v <= 5; ++v) {
        const sg::WriteResult result = sg::Write(folder, "a", registry, optionsFor("a", static_cast<double>(v)));
        CHECK_MSG(result.ok, result.error);
        CHECK_MSG(result.rotated == (v >= 2), "the first write rotates nothing and every later one does (write " + std::to_string(v) + ")");
        CHECK_MSG(result.generations == std::min(v, 3), "generations on disk after write " + std::to_string(v) + ": " + std::to_string(result.generations));
    }
    CHECK_MSG(filesIn(folder) == (std::vector<std::string>{"a.sav", "a.sav.bak", "a.sav.bak2"}), "three files after five writes: " + joined(filesIn(folder)));
    CHECK_MSG(playTimeOf(primary) == 5.0 && playTimeOf(sg::GenerationPath(primary, 1)) == 4.0 && playTimeOf(sg::GenerationPath(primary, 2)) == 3.0, "newest, the one before, the one before that");

    // Fewer generations than before removes the older ones; one keeps no backup at all.
    sg::WriteOptions two = optionsFor("a", 6.0);
    two.generations = 2;
    CHECK(sg::Write(folder, "a", registry, two).ok);
    CHECK_MSG(filesIn(folder) == (std::vector<std::string>{"a.sav", "a.sav.bak"}), "asking for two prunes the third: " + joined(filesIn(folder)));
    CHECK_MSG(playTimeOf(primary) == 6.0 && playTimeOf(sg::GenerationPath(primary, 1)) == 5.0, "and keeps the two newest");
    sg::WriteOptions one = optionsFor("a", 7.0);
    one.generations = 1;
    CHECK(sg::Write(folder, "a", registry, one).ok);
    CHECK_MSG(filesIn(folder) == std::vector<std::string>{"a.sav"} && playTimeOf(primary) == 7.0, "one keeps the slot alone: " + joined(filesIn(folder)));

    // More than the engine keeps is clamped, with a word; fewer than one is one.
    sg::WriteOptions many = optionsFor("b", 1.0);
    many.generations = 50;
    for (int v = 1; v <= 12; ++v) {
        many.slot.playTime = static_cast<double>(v);
        const sg::WriteResult result = sg::Write(folder, "b", registry, many);
        CHECK_MSG(result.ok, result.error);
        if (v == 12) CHECK_MSG(!result.warning.empty() && result.generations == sg::kMaxGenerations, "50 is clamped to " + std::to_string(sg::kMaxGenerations) + " and says so: " + result.warning);
    }
    CHECK_MSG(filesIn(folder).size() == 1 + static_cast<size_t>(sg::kMaxGenerations), "eight generations of b and the one of a: " + joined(filesIn(folder)));
    CHECK_MSG(playTimeOf(folder / "b.sav") == 12.0 && playTimeOf(sg::GenerationPath(folder / "b.sav", 7)) == 5.0, "the eighth generation is the 5th write of twelve");
    sg::WriteOptions zero = optionsFor("c", 1.0);
    zero.generations = 0;
    CHECK(sg::Write(folder, "c", registry, zero).ok && sg::Write(folder, "c", registry, zero).generations == 1);
    drop(folder.parent_path());
}

static void testADamagedPrimaryIsNotRotatedOverTheGoodGenerations() {
    const fs::path folder = scratch("norotate") / "saves";
    entt::registry registry;
    buildWorld(registry, 1);
    const fs::path primary = folder / "a.sav";
    for (int v = 1; v <= 3; ++v) CHECK(sg::Write(folder, "a", registry, optionsFor("a", static_cast<double>(v))).ok);
    const std::string second = slurp(sg::GenerationPath(primary, 1));
    const std::string first = slurp(sg::GenerationPath(primary, 2));
    const std::string whole = slurp(primary);
    spit(primary, whole.substr(0, whole.size() / 2));   // a primary cut in half: the damage a full disk or a bad sector does
    const sg::WriteResult result = sg::Write(folder, "a", registry, optionsFor("a", 4.0));
    CHECK_MSG(result.ok && !result.rotated, "the save succeeds and rotates nothing: " + result.error);
    CHECK_MSG(playTimeOf(primary) == 4.0, "the new slot is in place");
    CHECK_MSG(slurp(sg::GenerationPath(primary, 1)) == second && slurp(sg::GenerationPath(primary, 2)) == first, "and both good older generations are as they were: a cut file did not push the oldest out");
    drop(folder.parent_path());

    // What a primary must look like to be kept as a generation: whole in structure, Version and Slot at its head, and ending where a slot ends. A file that is none of those is not
    // rotated and the older generations stay; one that an editor saved with other line endings is still a slot, and is.
    const auto rotatesOver = [&](const std::string& text) {
        const fs::path base = scratch("worth");
        const fs::path dir = base / "saves";
        for (int v = 1; v <= 3; ++v) CHECK(sg::Write(dir, "w", registry, optionsFor("w", static_cast<double>(v))).ok);
        const fs::path file = dir / "w.sav";
        spit(file, text);
        const std::string older = slurp(sg::GenerationPath(file, 1));
        const sg::WriteResult written = sg::Write(dir, "w", registry, optionsFor("w", 4.0));
        const bool kept = written.ok && written.rotated && slurp(sg::GenerationPath(file, 1)) == text;
        const bool left = written.ok && !written.rotated && slurp(sg::GenerationPath(file, 1)) == older;
        CHECK_MSG(kept || left, "a save over this primary either keeps it as the first generation or leaves the older ones as they were: " + written.error);
        drop(base);
        return kept;
    };
    std::string crlf;
    for (const char c : whole) {
        if (c == '\n') crlf += '\r';
        crlf += c;
    }
    CHECK_MSG(rotatesOver(whole), "a whole slot is rotated");
    CHECK_MSG(rotatesOver(crlf), "a whole slot that was saved with CR LF line endings is still a slot and is rotated");
    CHECK_MSG(!rotatesOver(whole + "\nand then some words"), "a slot with something after its closing brace is not worth keeping");
    CHECK_MSG(!rotatesOver(R"({"Version": 1, "Snapshot": {"Entities": []}})"), "a document with no Slot at its head is not worth keeping");
    CHECK_MSG(!rotatesOver(R"({"Slot": {}, "Snapshot": {"Entities": []}})"), "nor one with no Version");
    CHECK_MSG(!rotatesOver(""), "nor an empty file");
    CHECK_MSG(!rotatesOver(R"({"Version": 1, "Slot": {}, "Snapshot": {"Entities": [})"), "nor one that is not closed, though its head and its last byte look like a slot's");
    CHECK_MSG(!rotatesOver(R"({"Version": 1, "Slot": {}, "Snapshot": {"Entities": [}})"), "nor one whose brackets do not match");
    CHECK_MSG(!rotatesOver(R"({"Padding": ")" + std::string(sg::kHeadBytes + 1000, 'x') + R"(", "Version": 1, "Slot": {}, "Snapshot": {"Entities": []}})"),
              "nor one that says Version and Slot only past the first " + std::to_string(sg::kHeadBytes) + " bytes, where List and Write look");
}

static void testAKilledWriterLeavesEveryGenerationWholeOrOnePlaceOlder() {
#if defined(_WIN32)
    ::test::notChecked("a writer killed at each step of a rotation: fork and SIGKILL are POSIX (the S20 handoff has the Windows form)");
#else
    const int checksBefore = ::test::g_checks;
    entt::registry registry;
    buildWorld(registry, 1);
    constexpr int kGenerations = 3;

    const auto prepare = [&](const fs::path& folder) {
        for (int v = 1; v <= 4; ++v) {
            sg::WriteOptions options = optionsFor("k", static_cast<double>(v));
            options.generations = kGenerations;
            if (!sg::Write(folder, "k", registry, options).ok) return false;
        }
        return true;
    };

    // How many steps one save has: counted in a dry run on a folder of its own.
    std::vector<std::string> steps;
    {
        const fs::path dry = scratch("kill_dry") / "saves";
        CHECK(prepare(dry));
        sg::WriteOptions options = optionsFor("k", 5.0);
        options.atStep = [&](const std::string& step) { steps.push_back(step); };
        CHECK(sg::Write(dry, "k", registry, options).ok);
        drop(dry.parent_path());
    }
    // Three generations are kept and the oldest is moved up too, to a name of its own (`.bak3`): it is overwritten by nothing, and the prune at the end is what drops it.
    CHECK_MSG(steps.size() == 7 && steps.front() == "temp-half" && steps[1] == "rotate-2-3" && steps[2] == "rotate-1-2" && steps[3] == "rotated" && steps[4] == "commit" && steps[5] == "committed" &&
                  steps.back() == "pruned",
              "a save of three generations has seven steps: " + joined(steps));

    for (std::size_t kill = 0; kill < steps.size(); ++kill) {
        const std::string where = "killed at '" + steps[kill] + "'";
        const fs::path folder = scratch("kill_" + std::to_string(kill)) / "saves";
        CHECK(prepare(folder));
        const fs::path primary = folder / "k.sav";
        const bool killed = runUntilKilled([&] {
            sg::WriteOptions options = optionsFor("k", 5.0);
            options.generations = kGenerations;
            std::size_t seen = 0;
            options.atStep = [&](const std::string&) {
                if (seen++ == kill) ::raise(SIGKILL);
            };
            sg::Write(folder, "k", registry, options);
        });
        CHECK_MSG(killed, where + ": the child was killed where it was told to be");

        // Over the generations AND the spare name the oldest is moved to: no save of the three from before is gone until the prune that drops the oldest (the last step) has run.
        int whole = 0;
        std::vector<double> seenTimes;
        for (int g = 0; g <= kGenerations; ++g) {
            const double time = playTimeOf(sg::GenerationPath(primary, g));
            if (time >= 0.0) {
                ++whole;
                seenTimes.push_back(time);
            }
        }
        const bool pruned = kill + 1 == steps.size();
        for (const double before : {4.0, 3.0, 2.0}) {
            const bool there = std::count(seenTimes.begin(), seenTimes.end(), before) >= 1;
            CHECK_MSG(there || (pruned && before == 2.0), where + ": the save of time " + std::to_string(static_cast<int>(before)) + " from before the kill is still on disk");
        }
        CHECK_MSG(whole >= kGenerations, where + ": at least " + std::to_string(kGenerations) + " whole generations remain, found " + std::to_string(whole));
        CHECK_MSG(playTimeOf(primary) >= 0.0, where + ": the slot itself reads");
        const bool committed = playTimeOf(primary) == 5.0;
        CHECK_MSG(committed == (kill >= 5), where + ": the new save is in place exactly when the rename had happened (" + std::string(committed ? "yes" : "no") + ")");
        const sg::ListResult listed = sg::List(folder);
        CHECK_MSG(listed.entries.size() == 1 && listed.entries[0].slot == "k" && listed.entries[0].readable, where + ": List shows the slot");

        const sg::ReadResult read = sg::Read(folder, "k", [] {
            sg::ReadOptions options;
            options.recover = true;
            return options;
        }());
        CHECK_MSG(read.ok() && !read.recovered, where + ": a Read with recovery finds nothing to recover: " + read.error);

        sg::WriteOptions next = optionsFor("k", 6.0);
        next.generations = kGenerations;
        const sg::WriteResult after = sg::Write(folder, "k", registry, next);
        CHECK_MSG(after.ok && after.generations == kGenerations, where + ": the next save succeeds with exactly three generations: " + after.error);
        CHECK_MSG(filesIn(folder) == (std::vector<std::string>{"k.sav", "k.sav.bak", "k.sav.bak2"}), where + ": " + joined(filesIn(folder)));
        CHECK_MSG(playTimeOf(primary) == 6.0 && playTimeOf(sg::GenerationPath(primary, 1)) == (committed ? 5.0 : 4.0), where + ": and the order is the order of the writes");
        drop(folder.parent_path());
    }
    g_posixOnlyChecks += ::test::g_checks - checksBefore;
#endif
}

// A save whose last step, the rename of the new file over the slot, fails must leave every generation where it was. It used to shift the older ones up and write the copy of the
// primary as the first, so the failed save left the primary twice and the oldest generation gone, and three failures in a row left nothing but the same file three times.
static void testASaveThatFailsToCommitLosesNoGeneration() {
    const fs::path folder = scratch("failcommit") / "saves";
    entt::registry registry;
    buildWorld(registry, 1);
    const fs::path primary = folder / "k.sav";
    constexpr int kGenerations = 3;
    for (int v = 1; v <= 4; ++v) {
        sg::WriteOptions options = optionsFor("k", static_cast<double>(v));
        options.generations = kGenerations;
        CHECK(sg::Write(folder, "k", registry, options).ok);
    }
    CHECK_MSG(playTimeOf(primary) == 4.0 && playTimeOf(sg::GenerationPath(primary, 1)) == 3.0 && playTimeOf(sg::GenerationPath(primary, 2)) == 2.0, "four saves of three generations: 4, 3 and 2");

    const auto saveWithCommitRefused = [&](double playTime) {
        sg::WriteOptions options = optionsFor("k", playTime);
        options.generations = kGenerations;
        options.atStep = [&](const std::string& step) {
            if (step != "commit") return;
            // What a full disk, a scanner holding the file or a permission change does to the last rename: the new file is not there to rename.
            for (const std::string& name : filesIn(folder, true)) {
                if (UserFile::IsTempName(name)) fs::remove(folder / name);
            }
        };
        return sg::Write(folder, "k", registry, options);
    };
    for (int attempt = 1; attempt <= 4; ++attempt) {
        const sg::WriteResult failed = saveWithCommitRefused(10.0 + attempt);
        CHECK_MSG(!failed.ok && !failed.error.empty(), "failed save " + std::to_string(attempt) + " says so: " + failed.error);
        CHECK_MSG(playTimeOf(primary) == 4.0 && playTimeOf(sg::GenerationPath(primary, 1)) == 3.0 && playTimeOf(sg::GenerationPath(primary, 2)) == 2.0,
                  "after failed save " + std::to_string(attempt) + " the slot and both older generations are as they were: " + std::to_string(playTimeOf(primary)) + ", " +
                      std::to_string(playTimeOf(sg::GenerationPath(primary, 1))) + ", " + std::to_string(playTimeOf(sg::GenerationPath(primary, 2))));
        CHECK_MSG(filesIn(folder) == (std::vector<std::string>{"k.sav", "k.sav.bak", "k.sav.bak2"}), "and nothing else is left in the folder: " + joined(filesIn(folder, true)));
    }
    sg::WriteOptions next = optionsFor("k", 5.0);
    next.generations = kGenerations;
    CHECK(sg::Write(folder, "k", registry, next).ok);
    CHECK_MSG(playTimeOf(primary) == 5.0 && playTimeOf(sg::GenerationPath(primary, 1)) == 4.0 && playTimeOf(sg::GenerationPath(primary, 2)) == 3.0, "and the next save that works rotates as if nothing had failed");
    drop(folder.parent_path());

    // A slot with no older generation: the copy of the primary that the save makes first is not left behind by a save that did not land.
    const fs::path lone = scratch("failcommit1") / "saves";
    CHECK(sg::Write(lone, "f", registry, optionsFor("f", 1.0)).ok);
    sg::WriteOptions refusedOnce = optionsFor("f", 2.0);
    refusedOnce.atStep = [&](const std::string& step) {
        if (step != "commit") return;
        for (const std::string& name : filesIn(lone, true)) {
            if (UserFile::IsTempName(name)) fs::remove(lone / name);
        }
    };
    CHECK(!sg::Write(lone, "f", registry, refusedOnce).ok);
    CHECK_MSG(filesIn(lone) == std::vector<std::string>{"f.sav"} && playTimeOf(lone / "f.sav") == 1.0, "a slot of one file is still one file after a failed save: " + joined(filesIn(lone)));
    drop(lone.parent_path());

    // Two generations, which used to overwrite the one older file with the copy of the primary before the rename: the same.
    const fs::path two = scratch("failcommit2") / "saves";
    for (int v = 1; v <= 3; ++v) {
        sg::WriteOptions options = optionsFor("t", static_cast<double>(v));
        options.generations = 2;
        CHECK(sg::Write(two, "t", registry, options).ok);
    }
    sg::WriteOptions refused = optionsFor("t", 9.0);
    refused.generations = 2;
    refused.atStep = [&](const std::string& step) {
        if (step != "commit") return;
        for (const std::string& name : filesIn(two, true)) {
            if (UserFile::IsTempName(name)) fs::remove(two / name);
        }
    };
    CHECK(!sg::Write(two, "t", registry, refused).ok);
    CHECK_MSG(playTimeOf(two / "t.sav") == 3.0 && playTimeOf(sg::GenerationPath(two / "t.sav", 1)) == 2.0 && filesIn(two) == (std::vector<std::string>{"t.sav", "t.sav.bak"}),
              "two generations: the slot (3) and the one before (2) after a failed save: " + joined(filesIn(two)));
    drop(two.parent_path());

    // A rotation that cannot finish (the file it is about to move up is gone) puts back what it had moved, and the save goes on without a backup and says so.
    const fs::path broken = scratch("failrotate") / "saves";
    for (int v = 1; v <= 4; ++v) {
        sg::WriteOptions options = optionsFor("r", static_cast<double>(v));
        options.generations = kGenerations;
        CHECK(sg::Write(broken, "r", registry, options).ok);
    }
    sg::WriteOptions vanish = optionsFor("r", 5.0);
    vanish.generations = kGenerations;
    // What is on disk when the commit is about to happen: the moves already made were put back AT ONCE, when the rename that could not be made failed, and not only after the commit, so
    // that a writer killed at the commit step leaves the generations where they were (no spare name, the oldest still at its own).
    bool spareAtCommit = true;
    double secondAtCommit = -1.0;
    vanish.atStep = [&](const std::string& step) {
        if (step == "rotate-1-2") fs::remove(sg::GenerationPath(broken / "r.sav", 1));
        if (step == "commit") {
            spareAtCommit = fs::exists(sg::GenerationPath(broken / "r.sav", kGenerations));
            if (fs::exists(sg::GenerationPath(broken / "r.sav", 2))) secondAtCommit = playTimeOf(sg::GenerationPath(broken / "r.sav", 2));
        }
    };
    const sg::WriteResult went = sg::Write(broken, "r", registry, vanish);
    CHECK_MSG(!spareAtCommit && secondAtCommit == 2.0, "at the commit step the move that was made is already undone: no spare name, and the oldest is at its own (" + std::to_string(secondAtCommit) + ")");
    CHECK_MSG(went.ok && !went.rotated && !went.warning.empty(), "the save is written, rotates nothing and says why: " + went.error + " / " + went.warning);
    CHECK_MSG(playTimeOf(broken / "r.sav") == 5.0 && playTimeOf(sg::GenerationPath(broken / "r.sav", 2)) == 2.0, "the slot is the new one and the generation that had been moved up is back at its own name");
    CHECK_MSG(filesIn(broken) == (std::vector<std::string>{"r.sav", "r.sav.bak2"}), "nothing is left at the spare name: " + joined(filesIn(broken)));
    drop(broken.parent_path());

    // A save that lands with no copy of the old slot (the rotation was done, and the copy then could not be made: here a FOLDER stands at the first generation's name, which a file
    // cannot replace) puts the generations back that the rotation moved, and does not let the prune drop the oldest for it. The first name stays blocked, so the generation that
    // was there is the one this fault costs; the oldest, which the prune would have taken, is at its own name.
    const fs::path blocked = scratch("failbackup") / "saves";
    for (int v = 1; v <= 4; ++v) {
        sg::WriteOptions options = optionsFor("b", static_cast<double>(v));
        options.generations = kGenerations;
        CHECK(sg::Write(blocked, "b", registry, options).ok);
    }
    sg::WriteOptions noCopy = optionsFor("b", 5.0);
    noCopy.generations = kGenerations;
    noCopy.atStep = [&](const std::string& step) {
        if (step == "rotated") fs::create_directory(sg::GenerationPath(blocked / "b.sav", 1));
    };
    const sg::WriteResult landed = sg::Write(blocked, "b", registry, noCopy);
    CHECK_MSG(landed.ok && !landed.rotated && !landed.warning.empty(), "the save lands, rotates nothing and says so: " + landed.error + " / " + landed.warning);
    CHECK_MSG(playTimeOf(blocked / "b.sav") == 5.0, "the slot is the new one");
    CHECK_MSG(fs::exists(sg::GenerationPath(blocked / "b.sav", 2)) && playTimeOf(sg::GenerationPath(blocked / "b.sav", 2)) == 2.0,
              "the oldest generation (2) is still at its own name, not dropped as the spare: " + joined(filesIn(blocked, true)));
    CHECK_MSG(!fs::exists(sg::GenerationPath(blocked / "b.sav", kGenerations)), "and nothing is left at the spare name: " + joined(filesIn(blocked, true)));
    drop(blocked.parent_path());
}

// ---- a write holds itself to what a read will accept ----------------------------------------------------------------------------

// `count` ones in a slot's Snapshot: its structure holds 12 values and one more for each element after the first, which is how scanStructure counts (every container, every member,
// every element after the first of an array).
static std::string slotOfValues(std::uint64_t count) {
    std::string text = R"({"Version":1,"Slot":{"Name":"N","PlayTime":9},"Snapshot":{"Version":3,"Entities":[],"X":[)";
    text.reserve(text.size() + static_cast<std::size_t>(count) * 2);
    for (std::uint64_t i = 0; i + 12 < count; ++i) {
        if (i > 0) text += ',';
        text += '1';
    }
    text += "]}}\n";
    return text;
}

// Read refuses a slot of more than kMaxValues values before it parses it, so a write of one was a save the player could never load: it was written, rotated in over the good
// generations, and the next recovery moved it aside. A write now refuses it first, with the numbers, and leaves the old slot as it was.
static void testASlotTheReaderWouldRefuseIsNotWritten() {
    const fs::path folder = scratch("writecaps") / "saves";
    entt::registry registry;
    buildWorld(registry, 1);
    for (int v = 1; v <= 3; ++v) CHECK(sg::Write(folder, "a", registry, optionsFor("a", static_cast<double>(v))).ok);
    const std::string before = slurp(folder / "a.sav");
    const std::string older = slurp(sg::GenerationPath(folder / "a.sav", 1));

    const std::string over = slotOfValues(sg::kMaxValues + 1);
    CHECK_MSG(over.size() < sg::kMaxSlotBytes, "the text is under the byte limit (" + std::to_string(over.size()) + " bytes): only its value count is the problem");
    const sg::WriteResult refused = sg::WriteEnvelope(folder, "a", over);
    CHECK_MSG(!refused.ok && contains(refused.error, "values") && contains(refused.error, std::to_string(sg::kMaxValues)), "refused, naming the values and the limit: " + refused.error);
    CHECK_MSG(slurp(folder / "a.sav") == before && slurp(sg::GenerationPath(folder / "a.sav", 1)) == older && filesIn(folder, true) == (std::vector<std::string>{"a.sav", "a.sav.bak", "a.sav.bak2"}),
              "the old slot and its generations are as they were, and no temp is left: " + joined(filesIn(folder, true)));
    CHECK_MSG(sg::ParseEnvelope(over, "over.sav").status == sg::ReadStatus::TooLarge, "and the reader does refuse the same text, which is why it was not written");

    const std::string exact = slotOfValues(sg::kMaxValues);
    const sg::WriteResult accepted = sg::WriteEnvelope(folder, "exact", exact);
    CHECK_MSG(accepted.ok, "a slot of exactly the limit is written: " + accepted.error);

    // A primary that is over the limit on disk (an older build's, or a hand-made one) is not worth rotating in as a generation: Read would refuse it, and it would push a good one out.
    spit(folder / "a.sav", over);
    const sg::WriteResult next = sg::Write(folder, "a", registry, optionsFor("a", 4.0));
    CHECK_MSG(next.ok && !next.rotated && slurp(sg::GenerationPath(folder / "a.sav", 1)) == older, "a primary the reader would refuse is not kept as a generation: " + next.error);
    drop(folder.parent_path());

    // A limit raised for one write (WriteOptions::maxBytes) lets a slot through that the default read refuses by its size: the write says so.
    const fs::path big = scratch("writebig") / "saves";
    std::string pad = R"({"Version":1,"Slot":{"Name":"N"},"Snapshot":{"Version":3,"Entities":[],"Pad":")";
    pad += std::string(static_cast<std::size_t>(sg::kMaxSlotBytes) + 1024, 'x');
    pad += "\"}}\n";
    sg::WriteOptions raised;
    raised.maxBytes = sg::kMaxSlotBytes * 2;
    raised.sync = false;
    const sg::WriteResult wrote = sg::WriteEnvelope(big, "big", pad, raised);
    CHECK_MSG(wrote.ok && contains(wrote.warning, "maxBytes") && contains(wrote.warning, std::to_string(sg::kMaxSlotBytes)), "written, with a warning that a read needs the same maxBytes: " + wrote.error + " / " + wrote.warning);
    CHECK_MSG(sg::Read(big, "big").status == sg::ReadStatus::TooLarge, "and the default read refuses it, as the warning said");
    sg::ReadOptions wide;
    wide.maxBytes = sg::kMaxSlotBytes * 2;
    CHECK_MSG(sg::Read(big, "big", wide).ok(), "while a read given the same limit reads it");
    drop(big.parent_path());
}

// A newer build's slot is not damaged, and Read never moves it. A save from this build over it rotated it into `.bak`, then `.bak2`, then off the end: three saves destroyed it, with
// ok=true and no warning. A save over a slot whose envelope says a newer Version is refused, with a sentence, and the slot is left as it was.
static void testASaveDoesNotDestroyASlotFromANewerBuild() {
    const fs::path folder = scratch("writefuture") / "saves";
    entt::registry registry;
    buildWorld(registry, 1);
    const fs::path primary = folder / "k.sav";
    const std::string future = envelopeText("9", R"({"Name": "from the future", "PlayTime": 77})", R"({"Version": 3, "Entities": []})");
    spit(primary, future);
    for (int attempt = 1; attempt <= 4; ++attempt) {
        const sg::WriteResult refused = sg::Write(folder, "k", registry, optionsFor("k", static_cast<double>(attempt)));
        CHECK_MSG(!refused.ok && contains(refused.error, "newer build") && contains(refused.error, "k.sav"), "save " + std::to_string(attempt) + " is refused, naming the file and the newer build: " + refused.error);
    }
    CHECK_MSG(slurp(primary) == future && filesIn(folder, true) == std::vector<std::string>{"k.sav"}, "and the slot is byte for byte as it was, with nothing made beside it: " + joined(filesIn(folder, true)));

    // The version is known from the head of the file even when the Slot is not in it (a Snapshot first, longer than a head).
    const std::string lateSlot = "{\"Version\": 9, \"Snapshot\": {\"Version\": 3, \"Entities\": [], \"Pad\": \"" + std::string(sg::kHeadBytes + 100, 'p') + "\"}, \"Slot\": {\"Name\": \"late\"}}";
    spit(primary, lateSlot);
    CHECK_MSG(!sg::Write(folder, "k", registry, optionsFor("k", 5.0)).ok && slurp(primary) == lateSlot, "a Version in the head is enough, wherever the Slot is");

    // A deliberate overwrite is a Delete first (which asks nothing) and then a save: the player chose it, with the sentence in front of them.
    CHECK(sg::Delete(folder, "k").ok);
    CHECK_MSG(sg::Write(folder, "k", registry, optionsFor("k", 6.0)).ok && playTimeOf(primary) == 6.0, "after a Delete the slot can be written");
    // The version this build writes, and an older one, are overwritten as ever.
    spit(primary, envelopeText("1"));
    CHECK_MSG(sg::Write(folder, "k", registry, optionsFor("k", 7.0)).ok, "a slot of this build's version is overwritten");
    drop(folder.parent_path());
}

static void testASaveDoesNotWriteThroughALinkedSlotAndStillWorksInALinkedFolder() {
#if defined(_WIN32)
    ::test::notChecked("a symbolic link as the slot file: creating one needs a privilege or developer mode on Windows (the S20 handoff has the form)");
#else
    const int checksBefore = ::test::g_checks;
    const fs::path base = scratch("writelink");
    const fs::path folder = base / "saves";
    const fs::path elsewhere = base / "elsewhere";
    entt::registry registry;
    buildWorld(registry, 1);
    CHECK(sg::Write(elsewhere, "real", registry, optionsFor("real", 1.0)).ok);
    std::error_code ec;
    fs::create_directories(folder, ec);
    fs::create_symlink(elsewhere / "real.sav", folder / "s.sav", ec);
    if (ec) {
        ::test::notChecked("a symbolic link as the slot file: " + ec.message());
    } else {
        const std::string target = slurp(elsewhere / "real.sav");
        const sg::WriteResult refused = sg::Write(folder, "s", registry, optionsFor("s", 2.0));
        CHECK_MSG(!refused.ok && contains(refused.error, "link"), "a save onto a symbolic link is refused with a sentence: " + refused.error);
        CHECK_MSG(slurp(elsewhere / "real.sav") == target && filesIn(elsewhere, true) == std::vector<std::string>{"real.sav"} && fs::is_symlink(folder / "s.sav") && filesIn(folder, true) == std::vector<std::string>{"s.sav"},
                  "and nothing was written, rotated or made: " + joined(filesIn(elsewhere, true)) + " | " + joined(filesIn(folder, true)));
        CHECK_MSG(sg::Read(folder, "s").ok(), "a read through the link still works");
        // A link to nothing is the same.
        fs::create_symlink(base / "nowhere.sav", folder / "dangling.sav", ec);
        CHECK_MSG(!sg::Write(folder, "dangling", registry, optionsFor("d")).ok && !fs::exists(base / "nowhere.sav"), "a dangling link is refused and its target is not made");
    }
    drop(base);

    // A FOLDER that is a link is fine: the slot and every generation are in the one real folder.
    const fs::path realFolder = scratch("writelinkdir") / "real";
    const fs::path linked = scratch("writelinkdir2") / "linked";
    fs::create_directories(realFolder, ec);
    fs::create_directories(linked.parent_path(), ec);
    fs::create_directory_symlink(realFolder, linked, ec);
    if (!ec) {
        for (int v = 1; v <= 3; ++v) CHECK(sg::Write(linked, "m", registry, optionsFor("m", static_cast<double>(v))).ok);
        CHECK_MSG(filesIn(realFolder) == (std::vector<std::string>{"m.sav", "m.sav.bak", "m.sav.bak2"}) && playTimeOf(realFolder / "m.sav.bak2") == 1.0, "a linked folder holds the slot and its generations: " + joined(filesIn(realFolder)));
    }
    drop(realFolder.parent_path());
    drop(linked.parent_path());
    g_posixOnlyChecks += ::test::g_checks - checksBefore;
#endif
}

// ---- reading a slot that is damaged, from the future, too large or held ----------------------------------------------------------

static void testADamagedPrimaryIsRecoveredFromAnOlderGenerationAndPutBack() {
    const fs::path folder = scratch("recover") / "saves";
    entt::registry registry;
    buildWorld(registry, 1);
    const fs::path primary = folder / "a.sav";
    for (int v = 1; v <= 3; ++v) CHECK(sg::Write(folder, "a", registry, optionsFor("a", static_cast<double>(v))).ok);
    const std::string second = slurp(sg::GenerationPath(primary, 1));
    const std::string whole = slurp(primary);
    spit(primary, whole.substr(0, whole.size() * 2 / 3));

    const sg::ReadResult plain = sg::Read(folder, "a");
    CHECK_MSG(plain.status == sg::ReadStatus::Damaged && !plain.error.empty(), "without recovery a cut slot is Damaged and says so: " + plain.error);
    CHECK_MSG(filesIn(folder) == (std::vector<std::string>{"a.sav", "a.sav.bak", "a.sav.bak2"}), "and nothing is moved: " + joined(filesIn(folder)));

    sg::ReadOptions recover;
    recover.recover = true;
    const sg::ReadResult read = sg::Read(folder, "a", recover);
    CHECK_MSG(read.ok() && read.recovered && read.generation == 1, "with recovery the generation before it is read: " + read.error);
    CHECK_MSG(read.envelope.slot.playTime == 2.0, "and it is the save before the cut one");
    CHECK_MSG(!read.movedTo.empty() && fs::exists(read.movedTo) && read.movedTo.filename() == "a.sav.bad-1", "the damaged file is kept as evidence at " + read.movedTo.string());
    CHECK_MSG(slurp(read.movedTo) == whole.substr(0, whole.size() * 2 / 3), "byte for byte as it was found");
    CHECK_MSG(slurp(primary) == second, "the older generation is put back as the slot, so the player's next load and List see a slot again");
    CHECK_MSG(sg::Read(folder, "a").ok() && !sg::Read(folder, "a").recovered, "and the next plain Read is of a whole slot");
    CHECK_MSG(sg::List(folder).entries.size() == 1 && sg::List(folder).entries[0].readable, "List shows it");

    // Every generation damaged: the answer is Damaged, the primary is kept as evidence, and nothing is invented.
    spit(primary, "{ not json");
    spit(sg::GenerationPath(primary, 1), "");
    spit(sg::GenerationPath(primary, 2), std::string(100, '\0'));
    const sg::ReadResult none = sg::Read(folder, "a", recover);
    CHECK_MSG(none.status == sg::ReadStatus::Damaged && !none.movedTo.empty(), "with nothing whole to read, Damaged, and the bad primary is kept beside: " + none.error);
    drop(folder.parent_path());
}

// A recovery is two renames' worth of work (keep the damaged file, put the older generation in its place), and the slot's NAME holds a file at every instant of it: it used to MOVE the
// damaged primary aside first and write the older generation after, so a kill between them left a slot with no file, which a later Read answers Missing ("the player deleted it")
// and List does not show, with the good generation sitting beside it as `.bak`.
static void testARecoveryNeverLeavesTheSlotWithoutAFile() {
    const fs::path folder = scratch("recoverwindow") / "saves";
    entt::registry registry;
    buildWorld(registry, 1);
    const fs::path primary = folder / "a.sav";
    for (int v = 1; v <= 3; ++v) CHECK(sg::Write(folder, "a", registry, optionsFor("a", static_cast<double>(v))).ok);
    const std::string whole = slurp(primary);
    const std::string damaged = whole.substr(0, whole.size() * 2 / 3);
    spit(primary, damaged);

    sg::ReadOptions recover;
    recover.recover = true;
    std::vector<std::string> steps;
    std::vector<bool> primaryThere;
    recover.atStep = [&](const std::string& step) {
        steps.push_back(step);
        primaryThere.push_back(fs::exists(primary));
    };
    const sg::ReadResult read = sg::Read(folder, "a", recover);
    CHECK_MSG(read.ok() && read.recovered && read.generation == 1 && read.envelope.slot.playTime == 2.0, read.error);
    CHECK_MSG(steps == (std::vector<std::string>{"evidence", "promoted"}), "a recovery of a damaged primary has two steps: " + joined(steps));
    CHECK_MSG(primaryThere == (std::vector<bool>{true, true}), "the slot's own name holds a file at both of them");
    CHECK_MSG(slurp(read.movedTo) == damaged && read.movedTo.filename() == "a.sav.bad-1", "the evidence is a copy of the damaged file, byte for byte");
    drop(folder.parent_path());

#if defined(_WIN32)
    ::test::notChecked("a recovery killed at each of its steps: fork and SIGKILL are POSIX (the S20 handoff has the Windows form)");
#else
    const int checksBefore = ::test::g_checks;
    for (const char* where : {"evidence", "promoted"}) {
        const fs::path killedIn = scratch(std::string("recoverkill_") + where) / "saves";
        for (int v = 1; v <= 3; ++v) CHECK(sg::Write(killedIn, "a", registry, optionsFor("a", static_cast<double>(v))).ok);
        const fs::path slot = killedIn / "a.sav";
        spit(slot, damaged);
        const bool killed = runUntilKilled([&] {
            sg::ReadOptions options;
            options.recover = true;
            options.atStep = [&](const std::string& step) {
                if (step == where) ::raise(SIGKILL);
            };
            sg::Read(killedIn, "a", options);
        });
        CHECK_MSG(killed, std::string("killed at '") + where + "'");
        CHECK_MSG(fs::exists(slot), std::string("killed at '") + where + "': the slot's name still holds a file");
        const sg::ListResult listed = sg::List(killedIn);
        const bool listedAtAll = listed.entries.size() == 1 && listed.entries[0].slot == "a";
        CHECK_MSG(listedAtAll, std::string("killed at '") + where + "': List shows the slot");
        const sg::ReadResult after = sg::Read(killedIn, "a", recover);
        CHECK_MSG(after.ok() && after.envelope.slot.playTime == 2.0, std::string("killed at '") + where + "': the next Read of the slot gives the newest whole save: " + after.error);
        CHECK_MSG(fs::exists(killedIn / "a.sav.bad-1") && slurp(killedIn / "a.sav.bad-1") == damaged, std::string("killed at '") + where + "': the evidence is there");
        drop(killedIn.parent_path());
    }
    g_posixOnlyChecks += ::test::g_checks - checksBefore;
#endif
}

static void testAMissingSlotIsNotAnsweredFromABackup() {
    const fs::path folder = scratch("missing") / "saves";
    entt::registry registry;
    buildWorld(registry, 1);
    const fs::path primary = folder / "a.sav";
    CHECK(sg::Write(folder, "a", registry, optionsFor("a", 1.0)).ok);
    CHECK(sg::Write(folder, "a", registry, optionsFor("a", 2.0)).ok);
    std::error_code ec;
    fs::remove(primary, ec);
    sg::ReadOptions recover;
    recover.recover = true;
    const sg::ReadResult read = sg::Read(folder, "a", recover);
    CHECK_MSG(read.status == sg::ReadStatus::Missing, "a slot the player deleted is Missing: the backup is not handed back");
    CHECK_MSG(fs::exists(sg::GenerationPath(primary, 1)) && !fs::exists(primary), "and nothing was moved or restored");
    CHECK_MSG(sg::List(folder).entries.empty(), "and List does not list a backup without its slot");
    CHECK_MSG(sg::Read(folder, "never-written").status == sg::ReadStatus::Missing && sg::Read(folder / "no" / "such" / "folder", "a").status == sg::ReadStatus::Missing, "nor does a folder that is not there throw");
    drop(folder.parent_path());
}

static void testASlotFromAnotherBuildIsRefusedAndLeftWhereItIs() {
    const fs::path folder = scratch("future") / "saves";
    const fs::path primary = folder / "f.sav";
    spit(primary, envelopeText("2"));
    spit(sg::GenerationPath(primary, 1), envelopeText("1"));
    sg::ReadOptions recover;
    recover.recover = true;
    const sg::ReadResult read = sg::Read(folder, "f", recover);
    CHECK_MSG(read.status == sg::ReadStatus::TooNew && contains(read.error, "newer build") && contains(read.error, "f.sav"), "refused with a sentence naming the file: " + read.error);
    CHECK_MSG(read.movedTo.empty() && filesIn(folder) == (std::vector<std::string>{"f.sav", "f.sav.bak"}), "not moved aside, even with recovery: a newer build's file is not damaged: " + joined(filesIn(folder)));
    CHECK_MSG(!read.recovered && read.envelope.snapshot.GetType() == Json::Type::Null, "the older generation was NOT read in its place, and nothing of the future file is handed out");
    const sg::ListResult listed = sg::List(folder);
    CHECK_MSG(listed.entries.size() == 1 && !listed.entries[0].readable && listed.entries[0].tooNew && !listed.entries[0].reason.empty(), "List shows it as a slot from the future, not as damaged");

    // A DECISION, held: a flipped digit in Version (1 to 9) is the same file as a newer build's, and the engine does not put a player back in time on a guess. A game that wants the
    // older save (after a downgrade, say) asks for it by name: ReadFile of the generation, then Queue, which restores the older world and leaves the newest file where it is.
    const sg::ReadResult older = sg::ReadFile(sg::GenerationPath(primary, 1));
    CHECK_MSG(older.ok(), "the older generation reads by its path: " + older.error);
    entt::registry world;
    buildWorld(world, 1);
    SceneManager manager;
    world.ctx().emplace<SceneManager*>(&manager);
    std::string why;
    CHECK_MSG(sg::Queue(manager, older.envelope, "saves/f.sav.bak", &why), "and queues: " + why);
    CHECK_MSG(filesIn(folder) == (std::vector<std::string>{"f.sav", "f.sav.bak"}) && sg::ReadFile(primary).status == sg::ReadStatus::TooNew, "while the newest file is still where it was, still refused");
    drop(folder.parent_path());
}

static void testASlotOverTheCapIsNeverReadAndNeverWritten() {
    const fs::path folder = scratch("cap") / "saves";
    entt::registry registry;
    buildWorld(registry, 3);

    // The write: a slot that would be over the limit is refused with the numbers, and the old file is as it was.
    CHECK(sg::Write(folder, "a", registry, optionsFor("a", 1.0)).ok);
    const std::string before = slurp(folder / "a.sav");
    sg::WriteOptions tight = optionsFor("a", 2.0);
    tight.maxBytes = before.size() / 2;
    const sg::WriteResult refused = sg::Write(folder, "a", registry, tight);
    CHECK_MSG(!refused.ok && contains(refused.error, "limit") && contains(refused.error, std::to_string(tight.maxBytes)), "refused, naming the limit: " + refused.error);
    CHECK_MSG(slurp(folder / "a.sav") == before && filesIn(folder, true) == std::vector<std::string>{"a.sav"}, "the old slot is untouched and no temp or backup was made: " + joined(filesIn(folder, true)));
    sg::WriteOptions exact = optionsFor("a", 1.0);
    exact.maxBytes = before.size();
    CHECK_MSG(sg::Write(folder, "a", registry, exact).ok, "a slot exactly at the limit is written");
    exact.maxBytes = before.size() - 1;
    CHECK_MSG(!sg::Write(folder, "a", registry, exact).ok, "and one byte over is not");

    // The read: a hundred megabytes (a sparse file: the disk holds almost none of it) is refused by its size and never read.
    const fs::path huge = folder / "huge.sav";
    {
        std::ofstream out(huge, std::ios::binary);
        out << "{";
    }
    std::error_code ec;
    fs::resize_file(huge, 100ull * 1024 * 1024, ec);
    if (ec) {
        ::test::notChecked("a 100 MB slot: this file system cannot make a sparse file of that size (" + ec.message() + ")");
    } else {
        const auto began = std::chrono::steady_clock::now();
        const sg::ReadResult read = sg::Read(folder, "huge");
        const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        CHECK_MSG(read.status == sg::ReadStatus::TooLarge && contains(read.error, std::to_string(sg::kMaxSlotBytes)), "a 100 MB file is TooLarge, naming the limit: " + read.error);
        CHECK_MSG(seconds < 2.0, "and refused without being read (" + std::to_string(seconds) + " s)");
        sg::ReadOptions recover;
        recover.recover = true;
        const sg::ReadResult kept = sg::Read(folder, "huge", recover);
        // A size is a limit the CALLER names and not a verdict on the file: it is never moved aside and never cut to the limit (it used to be, so a read with a small `maxBytes` turned a
        // whole slot into a truncated `.bad-1`, and a limit raised later found nothing).
        std::error_code keptError;
        CHECK_MSG(kept.status == sg::ReadStatus::TooLarge && kept.movedTo.empty() && fs::exists(huge) && fs::file_size(huge, keptError) == 100ull * 1024 * 1024,
                  "with recovery it is still TooLarge, and still where it was at its full size: " + kept.error);
        CHECK_MSG(filesIn(folder, true) == (std::vector<std::string>{"a.sav", "a.sav.bak", "huge.sav"}), "and nothing was made beside it: " + joined(filesIn(folder, true)));
        const sg::ListResult listed = sg::List(folder);
        bool seen = false;
        for (const sg::ListEntry& entry : listed.entries) {
            if (entry.slot != "huge") continue;
            seen = true;
            CHECK_MSG(!entry.readable && contains(entry.reason, "large"), "List says it is too large: " + entry.reason);
        }
        CHECK_MSG(seen, "List knew it");
    }
    sg::ReadOptions small;
    small.maxBytes = 100;
    CHECK_MSG(sg::Read(folder, "a", small).status == sg::ReadStatus::TooLarge, "the limit is a parameter of the read too");
    drop(folder.parent_path());

    // A read with a limit under the primary's size but over an older generation's: the primary is not damaged and is NOT moved (nor cut); the older generation is read in its place, not
    // put back, and the answer says so. With a limit under all of them nothing is read and nothing moves.
    const fs::path sized = scratch("capread") / "saves";
    entt::registry little;
    buildWorld(little, 1);
    entt::registry big;
    buildWorld(big, 40);
    CHECK(sg::Write(sized, "s", little, optionsFor("s", 1.0)).ok && sg::Write(sized, "s", big, optionsFor("s", 2.0)).ok);
    const std::string bigText = slurp(sized / "s.sav");
    const std::string littleText = slurp(sg::GenerationPath(sized / "s.sav", 1));
    CHECK_MSG(littleText.size() < bigText.size(), "the newer slot is the larger: " + std::to_string(littleText.size()) + " < " + std::to_string(bigText.size()));
    sg::ReadOptions between;
    between.recover = true;
    between.maxBytes = (littleText.size() + bigText.size()) / 2;
    const sg::ReadResult older = sg::Read(sized, "s", between);
    CHECK_MSG(older.ok() && older.generation == 1 && !older.recovered && older.movedTo.empty() && older.envelope.slot.playTime == 1.0, "the older generation is read in place of a primary over this read's limit: " + older.error);
    CHECK_MSG(!older.warnings.empty() && contains(older.warnings[0], "s.sav"), "and the answer says the primary was not used");
    CHECK_MSG(slurp(sized / "s.sav") == bigText && slurp(sg::GenerationPath(sized / "s.sav", 1)) == littleText && filesIn(sized, true) == (std::vector<std::string>{"s.sav", "s.sav.bak"}),
              "the primary is byte for byte as it was, nothing was put back and nothing was moved: " + joined(filesIn(sized, true)));
    between.maxBytes = littleText.size() - 1;
    const sg::ReadResult none = sg::Read(sized, "s", between);
    CHECK_MSG(none.status == sg::ReadStatus::TooLarge && none.movedTo.empty() && slurp(sized / "s.sav") == bigText && filesIn(sized, true) == (std::vector<std::string>{"s.sav", "s.sav.bak"}),
              "with a limit under every file it is TooLarge and nothing moves: " + none.error);
    sg::ReadOptions roomy;
    roomy.recover = true;
    CHECK_MSG(sg::Read(sized, "s", roomy).ok() && sg::Read(sized, "s", roomy).generation == 0, "and the same slot read with the default limit is whole and is the newest");
    drop(sized.parent_path());
}

static void testAFolderOrAHeldFileWhereTheSlotShouldBeIsAnAnswerAndNotAThrow() {
    const fs::path folder = scratch("holder") / "saves";
    entt::registry registry;
    buildWorld(registry, 1);
    std::error_code ec;
    fs::create_directories(folder / "d.sav", ec);
    spit(folder / "d.sav" / "inside.txt", "x");

    const sg::WriteResult write = sg::Write(folder, "d", registry, optionsFor("d"));
    CHECK_MSG(!write.ok && contains(write.error, "d.sav"), "a save onto a folder is refused, naming it: " + write.error);
    CHECK_MSG(fs::is_directory(folder / "d.sav") && fs::exists(folder / "d.sav" / "inside.txt"), "and the folder and what is in it are as they were");
    const sg::ReadResult read = sg::Read(folder, "d");
    CHECK_MSG(read.status == sg::ReadStatus::Damaged && !read.error.empty(), "a read of it says Damaged (it is not a file): " + read.error);
    const sg::ListResult listed = sg::List(folder);
    CHECK_MSG(listed.entries.size() == 1 && !listed.entries[0].readable && contains(listed.entries[0].reason, "folder"), "and List says it is a folder");
    sg::ReadOptions recover;
    recover.recover = true;
    const sg::ReadResult moved = sg::Read(folder, "d", recover);
    CHECK_MSG(moved.status == sg::ReadStatus::Damaged && !moved.movedTo.empty() && fs::is_directory(moved.movedTo), "with recovery the folder is moved aside, so the next save has its name: " + moved.error);
    CHECK_MSG(sg::Write(folder, "d", registry, optionsFor("d")).ok, "and the next save succeeds");
    drop(folder.parent_path());
}

static void testAReadOnlyFolderIsAnErrorAndTheSlotIsLeftAlone() {
#if defined(_WIN32)
    ::test::notChecked("a read-only folder: POSIX permission bits (the S20 handoff has the Windows form)");
#else
    const int checksBefore = ::test::g_checks;
    const fs::path folder = scratch("readonly") / "saves";
    entt::registry registry;
    buildWorld(registry, 1);
    CHECK(sg::Write(folder, "a", registry, optionsFor("a", 1.0)).ok);
    const std::string before = slurp(folder / "a.sav");
    sg::WriteResult result;
    const bool ran = asSomeoneWithoutAccess(folder, 0555, [&] { result = sg::Write(folder, "a", registry, optionsFor("a", 2.0)); });
    if (!ran) {
        ::test::notChecked("a read-only folder: this process can neither drop to nobody nor chmod");
    } else {
        CHECK_MSG(!result.ok && contains(result.error, "a.sav"), "refused, naming the slot: " + result.error);
        CHECK_MSG(slurp(folder / "a.sav") == before && filesIn(folder, true) == std::vector<std::string>{"a.sav"}, "the slot is as it was and no temp is left: " + joined(filesIn(folder, true)));
        // A slot a reader cannot open (a file with no read permission) is Unreadable, and with recovery an older generation is read in its place WITHOUT moving anything.
        CHECK(sg::Write(folder, "a", registry, optionsFor("a", 3.0)).ok);
        sg::ReadResult unreadable;
        sg::ReadResult around;
        const bool second = asSomeoneWithoutAccess(folder / "a.sav", 0000, [&] {
            unreadable = sg::Read(folder, "a");
            sg::ReadOptions recover;
            recover.recover = true;
            around = sg::Read(folder, "a", recover);
        });
        if (!second) {
            ::test::notChecked("an unreadable slot: this process can neither drop to nobody nor chmod");
        } else {
            CHECK_MSG(unreadable.status == sg::ReadStatus::Unreadable && !unreadable.error.empty(), "a slot that cannot be opened is Unreadable: " + unreadable.error);
            CHECK_MSG(around.ok() && around.generation == 1 && !around.recovered && around.movedTo.empty(), "with recovery the generation before is read, and nothing is moved or put back: " + around.error);
            CHECK_MSG(fs::exists(folder / "a.sav") && playTimeOf(folder / "a.sav.bak") == 1.0, "the unreadable file is where it was");
        }
        // A DAMAGED slot in a folder nothing can be made in: its evidence cannot be kept, so it is not replaced, the older generation is read in its place, and no put-back is tried.
        {
            const std::string whole = slurp(folder / "a.sav");
            {
                std::ofstream cut(folder / "a.sav", std::ios::binary | std::ios::trunc);
                cut << whole.substr(0, whole.size() / 2);
            }
            const std::string cutText = slurp(folder / "a.sav");
            sg::ReadResult noEvidence;
            sg::ReadOptions recover;
            recover.recover = true;
            const bool third = asSomeoneWithoutAccess(folder, 0555, [&] { noEvidence = sg::Read(folder, "a", recover); });
            if (!third) {
                ::test::notChecked("a damaged slot in a read-only folder: this process can neither drop to nobody nor chmod");
            } else {
                const auto warned = [&](const std::string& what) {
                    for (const std::string& warning : noEvidence.warnings) {
                        if (contains(warning, what)) return true;
                    }
                    return false;
                };
                CHECK_MSG(noEvidence.ok() && noEvidence.generation == 1 && !noEvidence.recovered && noEvidence.movedTo.empty(), "the generation before is read and nothing is put back: " + noEvidence.error);
                CHECK_MSG(warned("could not be kept as evidence") && warned("so it was not replaced"), "and it says the evidence could not be kept, so the slot was not replaced");
                CHECK_MSG(!warned("could not be put back"), "no put-back was even tried: a replacement without the evidence is the one thing this must not do");
                CHECK_MSG(slurp(folder / "a.sav") == cutText, "the damaged file is where it was, byte for byte");
            }
        }
    }
    drop(folder.parent_path());
    g_posixOnlyChecks += ::test::g_checks - checksBefore;
#endif
}

// ---- migration --------------------------------------------------------------------------------------------------------------------

static void testMigrationIsOnePureFunctionPerHopAndAGapIsRefused() {
    const sg::Schema& shipped = sg::ShippedSchema();
    CHECK_MSG(shipped.version == sg::kVersion && shipped.hops.size() == static_cast<std::size_t>(shipped.version - 1), "the shipped table has one hop per version below the current: " + std::to_string(shipped.hops.size()));
    for (std::size_t i = 0; i < shipped.hops.size(); ++i) CHECK_MSG(shipped.hops[i].from == static_cast<int>(i) + 1 && static_cast<bool>(shipped.hops[i].apply), "hop " + std::to_string(i) + " leaves version " + std::to_string(i + 1));

    // A schema of three versions, built here: 1 to 2 gives the slot a scene, 2 to 3 renames the display name and fails for a slot whose name is "refuse".
    sg::Schema schema;
    schema.version = 3;
    schema.hops.push_back({1, [](Json::Value& root, std::string*) {
                               Json::Value slot = root["Slot"];
                               if (!slot.Has("Scene")) slot.Set("Scene", Json::Value(std::string("migrated.scene")));
                               root.Set("Slot", slot);
                               return true;
                           }});
    schema.hops.push_back({2, [](Json::Value& root, std::string* why) {
                               Json::Value slot = root["Slot"];
                               if (slot["Name"].AsString() == "refuse") {
                                   if (why != nullptr) *why = "this slot's name is not one hop 2 can carry";
                                   return false;
                               }
                               slot.Set("Name", Json::Value(slot["Name"].AsString() + " (v3)"));
                               root.Set("Slot", slot);
                               return true;
                           }});
    sg::ReadOptions options;
    options.schema = &schema;

    // Each hop alone, on a tree.
    Json::Value tree = parsed(envelopeText("1", R"({"Name": "N"})"));
    std::string why;
    CHECK_MSG(sg::Migrate(tree, 1, schema, &why) && tree["Version"].AsNumber() == 3.0, "from 1 to 3: " + why);
    CHECK_MSG(tree["Slot"]["Scene"].AsString() == "migrated.scene" && tree["Slot"]["Name"].AsString() == "N (v3)", "both hops ran, in order");
    Json::Value second = parsed(envelopeText("2", R"({"Name": "N"})"));
    CHECK_MSG(sg::Migrate(second, 2, schema, &why) && !second["Slot"].Has("Scene") && second["Slot"]["Name"].AsString() == "N (v3)" && second["Version"].AsNumber() == 3.0, "from 2 only hop 2 runs");
    Json::Value current = parsed(envelopeText("3", R"({"Name": "N"})"));
    CHECK_MSG(sg::Migrate(current, 3, schema, &why) && current["Slot"]["Name"].AsString() == "N", "from the current version nothing runs");
    Json::Value zero = parsed(envelopeText("0"));
    CHECK_MSG(!sg::Migrate(zero, 0, schema, &why) && !why.empty(), "there is no version 0 to migrate from: " + why);
    Json::Value future = parsed(envelopeText("4"));
    CHECK_MSG(!sg::Migrate(future, 4, schema, &why) && !why.empty(), "nor from the future: " + why);
    Json::Value refused = parsed(envelopeText("2", R"({"Name": "refuse"})"));
    CHECK_MSG(!sg::Migrate(refused, 2, schema, &why) && contains(why, "hop 2 can carry"), "a hop that refuses says why: " + why);

    // Through a read.
    const sg::ReadResult read = sg::ParseEnvelope(envelopeText("1", R"({"Name": "N"})"), "old.sav", options);
    CHECK_MSG(read.ok() && read.envelope.fileVersion == 1 && read.envelope.slot.scene == "migrated.scene" && read.envelope.slot.name == "N (v3)", "a version 1 slot reads as a version 3 one and remembers it was a 1: " + read.error);
    const sg::ReadResult current3 = sg::ParseEnvelope(envelopeText("3", R"({"Name": "N"})"), "now.sav", options);
    CHECK_MSG(current3.ok() && current3.envelope.fileVersion == 3 && current3.envelope.slot.name == "N" && current3.envelope.slot.scene.empty(), "a current slot is read as it is");
    const sg::ReadResult tooNew = sg::ParseEnvelope(envelopeText("4"), "next.sav", options);
    CHECK_MSG(tooNew.status == sg::ReadStatus::TooNew && contains(tooNew.error, "version 4") && contains(tooNew.error, "up to 3"), "a version above the schema's is refused with both numbers: " + tooNew.error);
    const sg::ReadResult refusedRead = sg::ParseEnvelope(envelopeText("2", R"({"Name": "refuse"})"), "bad.sav", options);
    CHECK_MSG(refusedRead.status == sg::ReadStatus::Damaged && contains(refusedRead.error, "hop 2 can carry"), "a hop that fails makes the slot Damaged, with its reason: " + refusedRead.error);

    // A table with a gap (a hop for 1 and none for 2) refuses a slot that needs the missing one, and one that does not need it is read.
    sg::Schema gappy;
    gappy.version = 3;
    gappy.hops.push_back(schema.hops[0]);
    sg::ReadOptions gap;
    gap.schema = &gappy;
    const sg::ReadResult gapped = sg::ParseEnvelope(envelopeText("2"), "gap.sav", gap);
    CHECK_MSG(gapped.status == sg::ReadStatus::Damaged && contains(gapped.error, "no migration"), "a version no hop leaves is refused: " + gapped.error);
    CHECK_MSG(sg::ParseEnvelope(envelopeText("3"), "ok.sav", gap).ok(), "while a current slot is read");

    // The snapshot INSIDE is migrated by AssetVersion, which a restore from a string does not do: a scene of Version 1 gets the ground plane it was authored against.
    const sg::ReadResult oldSnapshot = sg::ParseEnvelope(envelopeText("1", "{}", R"({"Version": 1, "Entities": []})"), "oldscene.sav");
    CHECK_MSG(oldSnapshot.ok() && oldSnapshot.envelope.snapshotVersion == 1 && oldSnapshot.envelope.snapshot.Has("Physics") && oldSnapshot.envelope.snapshot["Physics"]["GroundPlane"].AsBool(false),
              "a version 1 snapshot is migrated as a version 1 scene file is: " + oldSnapshot.error);
    const sg::ReadResult unversioned = sg::ParseEnvelope(envelopeText("1", "{}", R"({"Entities": []})"), "unversioned.sav");
    CHECK_MSG(unversioned.ok() && unversioned.envelope.snapshotVersion == 0 && unversioned.envelope.snapshot.Has("Physics"), "and a snapshot with no version is the oldest shape");
    // Version 2 is past the only hop AssetVersion has (1 to 2, the ground plane): it reads as it is, and a key it does not have is not made up for it.
    const sg::ReadResult twoSnapshot = sg::ParseEnvelope(envelopeText("1", "{}", R"({"Version": 2, "Entities": []})"), "twoscene.sav");
    CHECK_MSG(twoSnapshot.ok() && twoSnapshot.envelope.snapshotVersion == 2 && !twoSnapshot.envelope.snapshot.Has("Physics"),
              "a version 2 snapshot reads as it is, with no ground plane made up for it: " + twoSnapshot.error);
    // And a Version 1 snapshot that already says what it wants is taken at its word (AssetVersion's rule: only when the key is absent).
    const sg::ReadResult saysItself = sg::ParseEnvelope(envelopeText("1", "{}", R"({"Version": 1, "Entities": [], "Physics": {"GroundPlane": false}})"), "says.sav");
    CHECK_MSG(saysItself.ok() && !saysItself.envelope.snapshot["Physics"]["GroundPlane"].AsBool(true), "a version 1 snapshot that states its ground plane keeps it: " + saysItself.error);
    const sg::ReadResult newerScene = sg::ParseEnvelope(envelopeText("1", "{}", R"({"Version": 4, "Entities": []})"), "newerscene.sav");
    CHECK_MSG(newerScene.status == sg::ReadStatus::TooNew, "and a snapshot of a version this build does not know is TooNew, not a world with parts dropped: " + newerScene.error);
}

// ---- list -------------------------------------------------------------------------------------------------------------------------

static void testListGlancesAtTheHeadAndTheTailAndNeverParsesASnapshot() {
    const fs::path folder = scratch("list") / "saves";
    entt::registry registry;
    buildWorld(registry, 2);
    CHECK(sg::Write(folder, "alpha", registry, optionsFor("Alpha", 100.0)).ok);
    sg::WriteOptions beta = optionsFor("Beta, after the bridge", 200.0);
    CHECK(sg::Write(folder, "beta", registry, beta).ok);
    CHECK(sg::Write(folder, "beta", registry, beta).ok);
    CHECK(sg::Write(folder, "beta", registry, beta).ok);
    const std::string whole = slurp(folder / "alpha.sav");

    spit(folder / "cut.sav", whole.substr(0, whole.size() / 2));
    spit(folder / "empty.sav", "");
    spit(folder / "zeros.sav", std::string(4096, '\0'));
    spit(folder / "garbage.sav", "this is not a slot at all");
    spit(folder / "future.sav", envelopeText("9"));
    fs::create_directories(folder / "dir.sav");
    spit(folder / "we ird%.sav", whole);
    // A slot whose head and tail are right and whose middle is rubbish: listed as a slot, and Read says what it is. 3 MB of rubbish, to show the middle is never read.
    spit(folder / "hollow.sav", "{\n  \"Version\": 1,\n  \"Slot\": {\"Name\": \"Hollow\", \"PlayTime\": 5},\n  \"Snapshot\": {\"Entities\": [" + std::string(3 * 1024 * 1024, '@') + "]}\n}\n");
    // The files a listing must not mistake for slots.
    spit(folder / "alpha.sav.tmp-abc123", "half");
    spit(folder / "alpha.sav.bad-1", whole);
    spit(folder / "notes.txt", "hello");
    spit(folder / "backup.sav.bak", whole);
    const std::vector<std::string> before = filesIn(folder, true);

    const sg::ListResult listed = sg::List(folder);
    CHECK_MSG(listed.error.empty() && !listed.truncated, "the folder lists: " + listed.error);
    std::vector<std::string> names;
    for (const sg::ListEntry& entry : listed.entries) names.push_back(entry.slot);
    CHECK_MSG(names == (std::vector<std::string>{"alpha", "beta", "cut", "dir", "empty", "future", "garbage", "hollow", "we ird%", "zeros"}), "the slots, in the order of their names, and nothing else: " + joined(names));
    const auto entry = [&](const std::string& slot) {
        for (const sg::ListEntry& e : listed.entries) {
            if (e.slot == slot) return e;
        }
        return sg::ListEntry{};
    };
    const sg::ListEntry alpha = entry("alpha");
    CHECK_MSG(alpha.readable && alpha.info.name == "Alpha" && alpha.info.playTime == 100.0 && alpha.info.scene == "assets/scenes/Cave.scene" && alpha.fileVersion == 1 && alpha.bytes == whole.size() && alpha.olderGenerations == 0,
              "a good slot lists with what it said about itself: " + alpha.reason);
    CHECK_MSG(entry("beta").readable && entry("beta").info.name == "Beta, after the bridge" && entry("beta").olderGenerations == 2, "and with how many older generations it has");
    for (const char* bad : {"cut", "empty", "zeros", "garbage", "dir", "we ird%"}) {
        const sg::ListEntry e = entry(bad);
        CHECK_MSG(!e.readable && !e.reason.empty() && !e.tooNew, std::string(bad) + " is listed as unreadable, with a reason: '" + e.reason + "'");
    }
    CHECK_MSG(contains(entry("dir").reason, "folder"), "a folder says it is one");
    CHECK_MSG(contains(entry("we ird%").reason, "name"), "a file whose name no Read could be given says so: " + entry("we ird%").reason);
    CHECK_MSG(entry("future").tooNew && !entry("future").readable && contains(entry("future").reason, "newer"), "a slot from the future says so");
    CHECK_MSG(entry("hollow").readable && entry("hollow").info.name == "Hollow", "a slot with a good head and a good tail is listed whatever the middle holds (List cannot know, and does not read it)");
    CHECK_MSG(sg::Read(folder, "hollow").status == sg::ReadStatus::Damaged, "and Read is the one that says it is damaged");
    CHECK_MSG(filesIn(folder, true) == before, "a listing moves, makes and removes nothing");

    // A head that is not in the first 16 KiB: small enough to be read whole, or too big to be looked at.
    const std::string longName(20000, 'n');
    spit(folder / "latehead.sav", "{\n  \"Version\": 1,\n  \"Padding\": \"" + longName + "\",\n  \"Slot\": {\"Name\": \"Late\"},\n  \"Snapshot\": {\"Version\": 3, \"Entities\": []}\n}\n");
    spit(folder / "toolate.sav", "{\n  \"Version\": 1,\n  \"Padding\": \"" + std::string(2 * 1024 * 1024, 'p') + "\",\n  \"Slot\": {\"Name\": \"Late\"},\n  \"Snapshot\": {\"Version\": 3, \"Entities\": []}\n}\n");
    const sg::ListResult again = sg::List(folder);
    bool lateSeen = false;
    bool tooLateSeen = false;
    for (const sg::ListEntry& e : again.entries) {
        if (e.slot == "latehead") {
            lateSeen = true;
            CHECK_MSG(e.readable && e.info.name == "Late", "a Slot after the first 16 KiB of a small file is found by reading it whole: " + e.reason);
        }
        if (e.slot == "toolate") {
            tooLateSeen = true;
            CHECK_MSG(!e.readable && contains(e.reason, "16 KiB"), "and in a large one it is not looked for: " + e.reason);
        }
    }
    CHECK_MSG(lateSeen && tooLateSeen, "both are listed");

    // What the scanner skips it skips by its brackets and its quotes, and a quote inside a string can be escaped: a member in front of the Slot whose text holds an escaped quote and
    // the brackets of a document, and a name that holds them too. A scanner that ended a string at an escaped quote, or counted a bracket inside one, would read the wrong span.
    spit(folder / "quoted.sav", "{\n  \"Note\": \"she said \\\"hi\\\" and then } ] {\",\n  \"Version\": 1,\n  \"Slot\": {\"Name\": \"Half } of \\\"it\\\" [\", \"PlayTime\": 7},\n  \"Snapshot\": {\"Version\": 3, \"Entities\": []}\n}\n");
    bool quotedSeen = false;
    for (const sg::ListEntry& e : sg::List(folder).entries) {
        if (e.slot != "quoted") continue;
        quotedSeen = true;
        CHECK_MSG(e.readable && e.info.name == "Half } of \"it\" [" && e.info.playTime == 7.0, "a slot whose head holds quotes, escaped quotes and brackets in its strings is listed with its own name: '" + e.info.name + "' " + e.reason);
    }
    CHECK_MSG(quotedSeen, "the slot with the quoted text is listed");

    // A folder that is not there is an empty list, and a file where the folder should be is an error and not a throw.
    CHECK_MSG(sg::List(folder / "nowhere").entries.empty() && sg::List(folder / "nowhere").error.empty(), "no folder, no slots, no error: a first run");
    CHECK_MSG(sg::List(folder / "alpha.sav").entries.empty() && !sg::List(folder / "alpha.sav").error.empty(), "a file is no folder, and the sentence says so");
    drop(folder.parent_path());
}

static void testAListOfThousandsOfSlotsIsCapped() {
    const fs::path folder = scratch("manylist") / "saves";
    entt::registry registry;
    buildWorld(registry, 1);
    const sg::Composed composed = sg::Compose(SceneSerializer::SerializeSnapshot(registry), optionsFor("n").slot, "n");
    CHECK(composed.ok);
    for (int i = 0; i < static_cast<int>(sg::kMaxListEntries) + 50; ++i) {
        char name[32];
        std::snprintf(name, sizeof name, "s%05d.sav", i);
        spit(folder / name, composed.text);
    }
    const sg::ListResult listed = sg::List(folder);
    CHECK_MSG(listed.entries.size() == sg::kMaxListEntries && listed.truncated, "a folder of thousands lists a capped number and says it did: " + std::to_string(listed.entries.size()));
    bool sorted = true;
    for (std::size_t i = 1; i < listed.entries.size(); ++i) sorted = sorted && listed.entries[i - 1].slot < listed.entries[i].slot;
    CHECK_MSG(sorted, "in order all the same");
    drop(folder.parent_path());
}

// More slot files in a folder than List collects: the first 4096 NAMES in order, however the file system hands them out. It used to stop collecting at 65,536 entries in directory order
// and sort what it had, so a folder past that listed a different 4096 on a different machine (and `truncated` said so, which was true and no help).
static void testAListOfAFolderPastTheCandidateLimitIsTheFirstNamesInOrder() {
#if defined(_WIN32)
    ::test::notChecked("a folder of 66,000 slot files: slow on NTFS, the S20 handoff has the form");
#else
    const int checksBefore = ::test::g_checks;
    const fs::path folder = scratch("hugelist") / "saves";
    std::error_code ec;
    fs::create_directories(folder, ec);
    constexpr int kFiles = 66000;
    for (int i = kFiles - 1; i >= 0; --i) {
        char name[32];
        std::snprintf(name, sizeof name, "n%05d.sav", i);
        std::ofstream(folder / name, std::ios::binary).put('x');
    }
    const sg::ListResult listed = sg::List(folder);
    CHECK_MSG(listed.truncated && listed.entries.size() == sg::kMaxListEntries, "the list is capped and says so: " + std::to_string(listed.entries.size()));
    bool firstNames = true;
    for (std::size_t i = 0; i < listed.entries.size(); ++i) {
        char name[32];
        std::snprintf(name, sizeof name, "n%05d", static_cast<int>(i));
        firstNames = firstNames && listed.entries[i].slot == name;
    }
    CHECK_MSG(firstNames, "and they are the first 4096 names in order, not whichever 4096 the folder handed out first: first " + (listed.entries.empty() ? std::string("none") : listed.entries.front().slot) +
                              ", last " + (listed.entries.empty() ? std::string("none") : listed.entries.back().slot));
    drop(folder.parent_path());
    g_posixOnlyChecks += ::test::g_checks - checksBefore;
#endif
}

// List looks at no more than `maxVisited` directory entries of a folder (kMaxVisitedEntries, a million, by default: a folder of millions of files must not hold a menu for minutes), says
// truncated when it stopped, and lists the slots among the entries it did look at. A suite cannot make a million files; the second argument is what lets it make twelve.
static void testAListStopsLookingAfterAsManyEntriesAsItMayVisit() {
    CHECK_MSG(sg::kMaxVisitedEntries == 1'048'576, "a million and a few entries is what a list looks at by default");
    const fs::path folder = scratch("visitcap") / "saves";
    entt::registry registry;
    buildWorld(registry, 1);
    for (int i = 0; i < 12; ++i) {
        char name[16];
        std::snprintf(name, sizeof name, "s%02d", i);
        CHECK(sg::Write(folder, name, registry, optionsFor(name)).ok);
    }
    CHECK_MSG(filesIn(folder).size() == 12, "twelve files in the folder: " + joined(filesIn(folder)));
    const sg::ListResult all = sg::List(folder);
    CHECK_MSG(!all.truncated && all.entries.size() == 12, "by default all twelve are listed: " + std::to_string(all.entries.size()));
    const sg::ListResult exact = sg::List(folder, 12);
    CHECK_MSG(!exact.truncated && exact.entries.size() == 12, "allowed to look at exactly twelve, it lists twelve and does not say it stopped");
    const sg::ListResult one = sg::List(folder, 11);
    CHECK_MSG(one.truncated && one.entries.size() == 11, "allowed eleven, it stops at the twelfth entry and says so: " + std::to_string(one.entries.size()) + " entries");
    const sg::ListResult few = sg::List(folder, 5);
    CHECK_MSG(few.truncated && few.entries.size() == 5, "allowed five, it lists the slots among five entries and says it stopped: " + std::to_string(few.entries.size()));
    // Files that are not slots are entries too: they are looked at, and use up the allowance.
    spit(folder / "notes.txt", "x");
    spit(folder / "readme", "x");
    const sg::ListResult mixed = sg::List(folder, 12);
    CHECK_MSG(mixed.truncated && mixed.entries.size() <= 12, "two files that are no slots take two of the entries it may look at, so twelve entries no longer reach every slot");
    drop(folder.parent_path());
}

// A slot an editor on Windows saved with a UTF-8 byte order mark: Read parses it (the strict parser reads past one) and List said "does not begin with '{'". And List is a glance: a
// file cut at a closing brace inside the snapshot is listed (its head and its last bytes look like a slot) and Read, which sees all of it, says Damaged. The header says List is a hint.
static void testAListAndAReadAgreeAboutABOMAndTheListIsAHint() {
    const fs::path folder = scratch("bomlist") / "saves";
    entt::registry registry;
    buildWorld(registry, 3);
    CHECK(sg::Write(folder, "plain", registry, optionsFor("Plain", 3.0)).ok);
    const std::string text = slurp(folder / "plain.sav");
    spit(folder / "marked.sav", "\xEF\xBB\xBF" + text);
    const sg::ReadResult read = sg::Read(folder, "marked");
    CHECK_MSG(read.ok() && read.envelope.slot.name == "Plain", "a slot that begins with a byte order mark reads: " + read.error);
    const sg::ListResult listed = sg::List(folder);
    bool seen = false;
    for (const sg::ListEntry& entry : listed.entries) {
        if (entry.slot != "marked") continue;
        seen = true;
        CHECK_MSG(entry.readable && entry.info.name == "Plain" && entry.info.playTime == 3.0, "and List shows it with its name: " + entry.reason);
    }
    CHECK_MSG(seen, "it is listed");
    // The mark alone, or a mark and then something that is not a slot, is not one.
    spit(folder / "onlymark.sav", "\xEF\xBB\xBF");
    spit(folder / "marknotjson.sav", "\xEF\xBB\xBFhello");
    for (const sg::ListEntry& entry : sg::List(folder).entries) {
        if (entry.slot == "onlymark" || entry.slot == "marknotjson") CHECK_MSG(!entry.readable, entry.slot + " is not a slot: " + entry.reason);
    }

    // The glance and the verdict: cut the file after a '}' that is inside the snapshot.
    const std::size_t cut = text.rfind('}', text.size() * 3 / 4);
    CHECK_MSG(cut != std::string::npos && cut > text.size() / 2, "a closing brace in the second half of the file to cut after");
    spit(folder / "cut.sav", text.substr(0, cut + 1));
    bool cutSeen = false;
    for (const sg::ListEntry& entry : sg::List(folder).entries) {
        if (entry.slot == "cut") cutSeen = entry.readable;
    }
    CHECK_MSG(cutSeen && sg::Read(folder, "cut").status == sg::ReadStatus::Damaged, "a file cut after an inner brace is listed (List reads 16 KiB and the last 64 bytes) and Read, which reads all of it, says Damaged: the list is a hint");
    drop(folder.parent_path());
}

// ---- delete -----------------------------------------------------------------------------------------------------------------------

static void testDeleteRemovesTheOldestGenerationFirstAndTheSlotLast() {
    const fs::path folder = scratch("delete") / "saves";
    entt::registry registry;
    buildWorld(registry, 1);
    for (int v = 1; v <= 3; ++v) CHECK(sg::Write(folder, "a", registry, optionsFor("a", static_cast<double>(v))).ok);
    CHECK(sg::Write(folder, "keep", registry, optionsFor("keep")).ok);
    spit(folder / "a.sav.bad-1", "evidence");

    const sg::DeleteResult gone = sg::Delete(folder, "a");
    CHECK_MSG(gone.ok && gone.existed && gone.removed == 3, "the slot and its two generations: " + gone.error);
    CHECK_MSG(filesIn(folder) == (std::vector<std::string>{"a.sav.bad-1", "keep.sav"}), "another slot and the evidence stay: " + joined(filesIn(folder)));
    const sg::DeleteResult again = sg::Delete(folder, "a");
    CHECK_MSG(again.ok && !again.existed && again.removed == 0, "deleting what is not there is not an error");
    CHECK_MSG(sg::Delete(folder / "nowhere", "a").ok, "nor is a folder that is not there");
    // Every name a generation can have goes with the slot, the highest one (the spare name of a slot that keeps the most, which a save killed in a rotation leaves) included.
    for (int v = 1; v <= 2; ++v) CHECK(sg::Write(folder, "c", registry, optionsFor("c", static_cast<double>(v))).ok);
    spit(sg::GenerationPath(folder / "c.sav", 5), "a generation of a slot that once kept more");
    spit(sg::GenerationPath(folder / "c.sav", sg::kMaxGenerations), "left by a save that was killed");
    const sg::DeleteResult strays = sg::Delete(folder, "c");
    CHECK_MSG(strays.ok && strays.removed == 4, "the slot, its one generation and the two strays: " + std::to_string(strays.removed) + " " + strays.error);
    CHECK_MSG(filesIn(folder) == (std::vector<std::string>{"a.sav.bad-1", "keep.sav"}), "and nothing of the slot is left: " + joined(filesIn(folder)));

    // The order. A generation that cannot be removed (a folder with something in it stands where `.bak` should be) stops the delete: the OLDEST was removed before it, and the slot itself
    // is still here, whole and listed, which is the state an interrupted delete must leave.
    for (int v = 1; v <= 3; ++v) CHECK(sg::Write(folder, "b", registry, optionsFor("b", static_cast<double>(v))).ok);
    fs::remove(folder / "b.sav.bak");
    fs::create_directories(folder / "b.sav.bak");
    spit(folder / "b.sav.bak" / "x", "x");
    const sg::DeleteResult stuck = sg::Delete(folder, "b");
    CHECK_MSG(!stuck.ok && contains(stuck.error, "b.sav.bak"), "a delete that cannot finish says where it stopped: " + stuck.error);
    CHECK_MSG(!fs::exists(folder / "b.sav.bak2"), "the oldest generation went first");
    CHECK_MSG(fs::exists(folder / "b.sav") && playTimeOf(folder / "b.sav") == 3.0, "and the slot itself is still there and whole");
    CHECK_MSG(sg::List(folder).entries.size() == 2, "and listed");

    // A name that tries to leave the folder deletes inside it and nowhere else.
    const fs::path outside = folder.parent_path() / "victim.sav";
    spit(outside, "not a slot of this folder");
    spit(folder / "_._victim.sav", "inside");
    CHECK_MSG(sg::Delete(folder, "../victim").ok && !fs::exists(folder / "_._victim.sav") && fs::exists(outside), "a traversal name deletes the cleaned name inside the folder and touches nothing outside");
    drop(folder.parent_path());
}

// ---- restore: through the scene manager, at the frame boundary, as a Replace -------------------------------------------------------

namespace {

std::uint64_t generationNow(const entt::registry& registry) {
    const SceneGeneration* generation = registry.ctx().find<const SceneGeneration>();
    return generation != nullptr ? generation->value : 0;
}

std::size_t persistentCount(entt::registry& registry) { return registry.view<PersistOnLoadComponent>().size(); }

} // namespace

static void testARestoreIsQueuedAtOnceAndAppliedAtTheFrameBoundaryAsAReplace() {
    const fs::path folder = scratch("restore") / "saves";
    entt::registry original;
    buildWorld(original, 3);
    CHECK(sg::Write(folder, "Slot 1", original, optionsFor("Cave")).ok);
    const std::string saved = SceneSerializer::SerializeSnapshot(original);

    entt::registry target;
    buildWorld(target, 1);
    GlobalState::Of(target).SetFloat("leftover", 3.0f);
    SceneManager manager;
    target.ctx().emplace<SceneManager*>(&manager);
    const std::string before = SceneSerializer::SerializeSnapshot(target);
    const std::uint64_t generationBefore = generationNow(target);

    const sg::RestoreResult queued = sg::Restore(target, folder, "Slot 1");
    CHECK_MSG(queued.queued && queued.label == "saves/Slot 1.sav" && queued.read.ok(), queued.error);
    CHECK_MSG(sg::LabelFor(folder / "", "Slot 1") == "saves/Slot 1.sav" && sg::LabelFor(fs::path("saves"), "Slot 1") == "saves/Slot 1.sav", "a folder written with a trailing separator is labelled by its own name, and no machine's path is in a label: " + sg::LabelFor(folder / "", "Slot 1"));
    CHECK_MSG(manager.HasPending() && SceneSerializer::SerializeSnapshot(target) == before, "queued, and the world is exactly as it was: a restore is never made inside whatever asked for it");

    SerializationResult result;
    CHECK_MSG(manager.ApplyPending(target, result) && result.ok && contains(result.message, "saves/Slot 1.sav"), "applied at the apply point, and the message names the slot: " + result.message);
    CHECK_MSG(!manager.HasPending() && !manager.LastLoadFailed(), "nothing is left pending and the load did not fail");
    CHECK_MSG(SceneSerializer::SerializeSnapshot(target) == saved, "the world is the slot's, byte for byte");
    const GlobalState* globals = GlobalState::Find(target);
    CHECK_MSG(globals != nullptr && globals->GetFloat("score") == 12.0f && globals->GetString("mood") == "grim" && !globals->HasFloat("leftover"), "the globals are the slot's");
    const SceneLoadInfo* info = target.ctx().find<const SceneLoadInfo>();
    CHECK_MSG(info != nullptr && info->isRestore && info->slot == "saves/Slot 1.sav" && info->mode == LoadMode::Replace && !info->isNew && info->to == "assets/scenes/Cave.scene" &&
                  info->from == SceneManager::kDefaultScene && info->generation == generationNow(target),
              "a SceneLoadInfo says it was a restore, of which slot, as a Replace, from which scene to which");
    CHECK_MSG(generationNow(target) > generationBefore, "the scene generation moved, so every layer is told the scene was replaced");
    CHECK_MSG(manager.CurrentPath() == "assets/scenes/Cave.scene" && manager.IsDirty(), "the slot's scene is the open one, and it has unsaved changes against its file");
    CHECK_MSG(!manager.ApplyPending(target, result), "a second apply has nothing to do");

    // A load of a scene FILE publishes no restore, so the flag is not sticky.
    CHECK(SceneSerializer::Serialize(original, (folder.parent_path() / "plain.scene").string()).ok);
    manager.RequestLoad((folder.parent_path() / "plain.scene").string());
    CHECK(manager.ApplyPending(target, result) && result.ok);
    const SceneLoadInfo* later = target.ctx().find<const SceneLoadInfo>();
    CHECK_MSG(later != nullptr && !later->isRestore && later->slot.empty(), "the next load of a scene file is not a restore");

    // A request made after a restore replaces it, and the other way round: one pending thing at a time, the later one wins.
    CHECK(sg::Restore(target, folder, "Slot 1").queued);
    manager.RequestNew();
    CHECK(manager.ApplyPending(target, result) && target.ctx().find<const SceneLoadInfo>()->isNew && !target.ctx().find<const SceneLoadInfo>()->isRestore);
    CHECK_MSG(!manager.HasPending(), "the restore that a New scene replaced is gone");
    manager.RequestNew();
    CHECK(sg::Restore(target, folder, "Slot 1").queued && manager.ApplyPending(target, result) && target.ctx().find<const SceneLoadInfo>()->isRestore);
    // The same with a load of a scene file, in both orders: the later request wins and the earlier one is gone, not run a frame later.
    const std::string plainPath = (folder.parent_path() / "plain.scene").string();
    CHECK(sg::Restore(target, folder, "Slot 1").queued);
    manager.RequestLoad(plainPath);
    CHECK_MSG(manager.ApplyPending(target, result) && !target.ctx().find<const SceneLoadInfo>()->isRestore && !manager.HasPending(), "a load requested after a restore replaces it");
    manager.RequestLoad(plainPath);
    CHECK(sg::Restore(target, folder, "Slot 1").queued);
    CHECK_MSG(manager.ApplyPending(target, result) && target.ctx().find<const SceneLoadInfo>()->isRestore, "a restore requested after a load replaces it");
    CHECK_MSG(!manager.HasPending() && !manager.ApplyPending(target, result), "and the load it replaced is gone and does not run a frame later");

    // The scene a slot did not record leaves the open scene as it was; the scene of a registry with a manager is what a game that named none gets written.
    entt::registry named;
    buildWorld(named, 1);
    SceneManager namedManager;
    namedManager.AdoptLoaded("assets/scenes/Named.scene");
    named.ctx().emplace<SceneManager*>(&namedManager);
    sg::WriteOptions noScene = optionsFor("No scene");
    noScene.slot.scene.clear();
    CHECK(sg::Write(folder, "named", named, noScene).ok);
    CHECK_MSG(sg::Read(folder, "named").envelope.slot.scene == "assets/scenes/Named.scene", "a slot that was given no scene records the open one");
    entt::registry bare;
    buildWorld(bare, 1);
    CHECK(sg::Write(folder, "bare", bare, noScene).ok);
    CHECK_MSG(sg::Read(folder, "bare").envelope.slot.scene.empty(), "and where there is no manager, none");
    SceneManager open;
    open.AdoptLoaded("assets/scenes/Open.scene");
    entt::registry restoring;
    restoring.ctx().emplace<SceneManager*>(&open);
    CHECK(sg::Restore(restoring, folder, "bare").queued && open.ApplyPending(restoring, result) && result.ok);
    CHECK_MSG(open.CurrentPath() == "assets/scenes/Open.scene", "a slot that names no scene does not rename the open one");
    drop(folder.parent_path());
}

// The slot's `Scene` becomes the manager's open path, which "Save Scene" writes to and the editor reloads from: it is a string out of a file the player may have edited or got from
// somebody else. An absolute path, a drive, a `..` or a control character is not a scene of the game, and is not adopted (the slot still lists it as its words); a path of the
// game's own is.
static void testASlotsSceneNameIsAdoptedOnlyIfItIsAPlausibleRelativePath() {
    const std::vector<std::pair<std::string, bool>> rows = {
        {"assets/scenes/Cave.scene", true},   {"Cave.scene", true},          {"assets\\scenes\\Cave.scene", true}, {"scenes/a b/c.scene", true},     {"a..b/c.scene", true},
        {"/etc/cron.d/x", false},             {"\\\\server\\share\\x.scene", false}, {"C:/Windows/x.scene", false}, {"c:x.scene", false},    {"../../x.scene", false},
        {"scenes/../../x.scene", false},      {"scenes/..", false},          {"scenes\\..\\x.scene", false},  {"a\nb.scene", false},               {std::string("a\0b", 3), false},
        {"a\x7f.scene", false},               {"a\x1f.scene", false},        {"a\x20.scene", true},          {"a\xC3\xA9.scene", true},   // DEL and the last control character are not; a space and a UTF-8 letter are
    };
    for (const auto& row : rows) {
        const bool plausible = sg::PlausibleScenePath(row.first);
        CHECK_MSG(plausible == row.second, "'" + row.first + "' " + (row.second ? "is" : "is not") + " a path a slot may name");
    }
    CHECK_MSG(!sg::PlausibleScenePath("") && !sg::PlausibleScenePath(std::string(sg::kMaxSceneBytes + 1, 'a')), "an empty path and one past the cap are not");

    const fs::path folder = scratch("scenepath") / "saves";
    for (const auto& row : rows) {
        const std::string text = envelopeText("1", std::string(R"({"Name": "N", "PlayTime": 1, "Scene": )") + "\"" + Json::Escape(row.first) + "\"" + "}");
        const sg::ReadResult read = sg::ParseEnvelope(text, "scene.sav");
        CHECK_MSG(read.ok(), read.error);
        entt::registry registry;
        SceneManager manager;
        manager.AdoptLoaded("assets/scenes/Open.scene");
        registry.ctx().emplace<SceneManager*>(&manager);
        std::string why;
        CHECK_MSG(sg::Queue(manager, read.envelope, "saves/scene.sav", &why), why);
        SerializationResult applied;
        CHECK(manager.ApplyPending(registry, applied) && applied.ok);
        CHECK_MSG(manager.CurrentPath() == (row.second ? row.first : std::string("assets/scenes/Open.scene")), "a slot that names '" + row.first + "' leaves the open path as '" + manager.CurrentPath() + "'");
    }
    // Through Restore the answer says what was not adopted, and the slot still tells a menu what it said.
    spit(folder / "odd.sav", envelopeText("1", R"({"Name": "N", "PlayTime": 1, "Scene": "../../elsewhere.scene"})"));
    entt::registry target;
    SceneManager open;
    open.AdoptLoaded("assets/scenes/Open.scene");
    target.ctx().emplace<SceneManager*>(&open);
    const sg::RestoreResult restored = sg::Restore(target, folder, "odd");
    CHECK_MSG(restored.queued && restored.read.envelope.slot.scene == "../../elsewhere.scene", "the slot's own words are kept: " + restored.error);
    bool said = false;
    for (const std::string& warning : restored.read.warnings) said = said || (contains(warning, "scene") && contains(warning, "not adopted"));
    CHECK_MSG(said, "and the answer says the scene was not adopted: " + joined(restored.read.warnings));
    drop(folder.parent_path());
}

static void testARestoreThatCannotBeAppliedDestroysNothingAndSaysSo() {
    const fs::path folder = scratch("restorefail") / "saves";
    entt::registry target;
    buildWorld(target, 2);
    SceneManager manager;
    manager.AdoptLoaded("assets/scenes/Open.scene");
    target.ctx().emplace<SceneManager*>(&manager);
    const std::string before = SceneSerializer::SerializeSnapshot(target);
    const std::uint64_t generationBefore = generationNow(target);
    SceneLoadInfo infoBefore;
    infoBefore.to = "an earlier load";
    target.ctx().insert_or_assign<SceneLoadInfo>(std::move(infoBefore));

    // A slot that reads whole and is not a scene: two entities with one Id. The slot is Ok to Read (it is a document); the loader refuses it.
    const sg::ReadResult duplicate = sg::ParseEnvelope(envelopeText("1", R"({"Name": "N", "Scene": "assets/scenes/Other.scene"})", R"({"Version": 3, "Entities": [{"Id": 5}, {"Id": 5}]})"), "dup.sav");
    CHECK_MSG(duplicate.ok(), duplicate.error);
    std::string why;
    CHECK(sg::Queue(manager, duplicate.envelope, "saves/dup.sav", &why));
    SerializationResult result;
    CHECK_MSG(manager.ApplyPending(target, result) && !result.ok && contains(result.message, "repeats the Id"), "refused by the loader, with its words: " + result.message);
    CHECK_MSG(manager.LastLoadFailed() && contains(manager.LastLoadMessage(), "repeats the Id"), "and it is SceneManager::LastLoadFailed, which is where a script that asked reads it");
    CHECK_MSG(SceneSerializer::SerializeSnapshot(target) == before, "nothing was destroyed: the world is as it was");
    CHECK_MSG(GlobalState::Find(target) != nullptr && GlobalState::Find(target)->GetFloat("score") == 12.0f, "nor were the globals touched");
    CHECK_MSG(manager.CurrentPath() == "assets/scenes/Open.scene" && !manager.HasPending(), "the open scene is still the open scene");
    CHECK_MSG(generationNow(target) == generationBefore && target.ctx().find<const SceneLoadInfo>()->to == "an earlier load", "no generation moved and no SceneLoadInfo was published for a load that did not happen");
    // And the next good restore clears the failure.
    entt::registry good;
    buildWorld(good, 1);
    CHECK(sg::Write(folder, "good", good, optionsFor("good")).ok);
    CHECK(sg::Restore(target, folder, "good").queued && manager.ApplyPending(target, result) && result.ok && !manager.LastLoadFailed());

    // The refusals that never reach the manager: nothing is queued, so nothing can be applied.
    const sg::RestoreResult missing = sg::Restore(target, folder, "no-such-slot");
    CHECK_MSG(!missing.queued && missing.read.status == sg::ReadStatus::Missing && !missing.error.empty() && !manager.HasPending(), "a slot that is not there queues nothing: " + missing.error);
    spit(folder / "future.sav", envelopeText("9"));
    const sg::RestoreResult future = sg::Restore(target, folder, "future");
    CHECK_MSG(!future.queued && future.read.status == sg::ReadStatus::TooNew && contains(future.error, "newer build") && !manager.HasPending(), "a slot from the future queues nothing: " + future.error);
    spit(folder / "cut.sav", slurp(folder / "good.sav").substr(0, 80));
    const sg::RestoreResult cut = sg::Restore(target, folder, "cut");
    CHECK_MSG(!cut.queued && cut.read.status == sg::ReadStatus::Damaged && !manager.HasPending(), "a damaged slot with nothing older to recover from queues nothing: " + cut.error);
    // A damaged primary with whole older generations behind it is recovered by default, and left alone when the caller said not to.
    for (int i = 0; i < 2; ++i) CHECK(sg::Write(folder, "good", good, optionsFor("good " + std::to_string(i))).ok);
    const std::string goodText = slurp(folder / "good.sav");
    spit(folder / "good.sav", goodText.substr(0, goodText.size() / 3));
    sg::RestoreOptions keepAsIs;
    keepAsIs.recover = false;
    const sg::RestoreResult refused = sg::Restore(target, folder, "good", keepAsIs);
    CHECK_MSG(!refused.queued && refused.read.status == sg::ReadStatus::Damaged && !manager.HasPending() && !fs::exists(folder / "good.sav.bad-1"), "told not to recover, a damaged primary queues nothing and is not moved: " + refused.error);
    const sg::RestoreResult recovered = sg::Restore(target, folder, "good");
    CHECK_MSG(recovered.queued && recovered.read.recovered && recovered.read.generation == 1 && fs::exists(folder / "good.sav.bad-1"), "a damaged primary is recovered from the generation behind it, and kept as evidence: " + recovered.error);
    CHECK_MSG(manager.ApplyPending(target, result) && result.ok && sg::Read(folder, "good").ok(), "and the recovered slot is the one restored, and is the primary again");
    entt::registry noManager;
    const sg::RestoreResult orphan = sg::Restore(noManager, folder, "good");
    CHECK_MSG(!orphan.queued && contains(orphan.error, "SceneManager"), "a registry that publishes no SceneManager says so: " + orphan.error);
    drop(folder.parent_path());
}

static void testARestoreReplacesThePersistentEntitiesWhereASwitchWouldRestoreEachTwice() {
    const fs::path folder = scratch("persist") / "saves";
    entt::registry world;
    const World built = buildWorld(world, 2);
    world.emplace<PersistOnLoadComponent>(built.crates.front());
    CHECK(sg::Write(folder, "keeper", world, optionsFor("keeper")).ok);
    CHECK(persistentCount(world) == 1);

    // The restore, into the registry that still holds the entity the slot was written from.
    SceneManager manager;
    world.ctx().emplace<SceneManager*>(&manager);
    SerializationResult result;
    CHECK(sg::Restore(world, folder, "keeper").queued && manager.ApplyPending(world, result) && result.ok);
    CHECK_MSG(persistentCount(world) == 1 && world.view<TagComponent>().size() == 4, "after a Restore there is one persistent entity and the four the slot had: " + std::to_string(persistentCount(world)));

    // The control: the same world as a scene FILE, loaded as a Switch over the world that has it. The kept entity stays and the file's copy is loaded beside it.
    const fs::path file = folder.parent_path() / "same.scene";
    CHECK(SceneSerializer::Serialize(world, file.string()).ok);
    manager.RequestLoad(file.string(), LoadMode::Switch);
    CHECK(manager.ApplyPending(world, result) && result.ok);
    CHECK_MSG(persistentCount(world) == 2, "a Switch of the same world leaves two persistent entities, which is why a restore is a Replace: " + std::to_string(persistentCount(world)));
    drop(folder.parent_path());
}

// ---- restore in a recorded run -----------------------------------------------------------------------------------------------------

namespace {

// A layer that writes a slot, restores one, or both, on the run tick it is told to (the tick the clock names inside the layers step, which is the index of the tick that is running + 1).
struct SlotLayer final : EngineLayer {
    fs::path folder;
    std::string slot{"slot"};
    std::uint64_t restoreAt{0};
    std::uint64_t writeAt{0};
    int asked{0};
    bool queued{false};
    bool wrote{false};
    std::string error;
    const char* Name() const override { return "SlotProbe"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const SimulationClock* clock = registry.ctx().find<SimulationClock>();
        if (clock == nullptr) return;
        if (restoreAt != 0 && clock->runTick == restoreAt) {
            const sg::RestoreResult result = sg::Restore(registry, folder, slot);
            ++asked;
            queued = result.queued;
            error = result.error;
        }
        if (writeAt != 0 && clock->runTick == writeAt) wrote = sg::Write(folder, "mid", registry, optionsFor("mid")).ok;
    }
};

struct SlotRun {
    std::uint64_t hash{0};
    std::uint64_t tick{0};
    bool diverged{false};
    std::uint64_t divergedAt{0};
    std::string verdict;
    int asked{0};
    bool queued{false};
    bool wrote{false};
};

SlotRun runWithSlots(const fs::path& folder, int frames, std::uint64_t restoreAt, std::uint64_t writeAt, const std::string& record, const std::string& replay) {
    restProcess();
    LaunchOptions options = headlessOptions(frames);
    options.recordPath = record;
    options.replayPath = replay;
    SlotRun run;
    {
        SimulationHost host(options);
        auto layer = std::make_unique<SlotLayer>();
        layer->folder = folder;
        layer->restoreAt = restoreAt;
        layer->writeAt = writeAt;
        SlotLayer* probe = layer.get();
        host.PushLayer(std::move(layer));
        host.RunFrames(frames);
        run.hash = host.Hash();
        run.tick = host.Tick();
        std::ostringstream said;
        host.Finish(said);
        run.verdict = said.str();
        run.diverged = host.Session().Diverged();
        run.divergedAt = host.Session().DivergedAtTick();
        run.asked = probe->asked;
        run.queued = probe->queued;
        run.wrote = probe->wrote;
    }
    restProcess();
    return run;
}

// MainScene as it is after `ticks` ticks, written as slot `slot` in `folder` (whose own name must be "saves": the label a recording writes is built from it).
void makeSlotOfMainScene(const fs::path& folder, int ticks, const std::string& slot = "slot") {
    restProcess();
    {
        SimulationHost host(headlessOptions(ticks));
        host.RunFrames(ticks);
        CHECK(sg::Write(folder, slot, host.Registry(), optionsFor(slot)).ok);
    }
    restProcess();
}

} // namespace

static void testARecordedRestoreIsALoadLineAndTheNextCheckpointHoldsTheSlot() {
    const fs::path root = scratch("replay_restore");
    const fs::path folder = root / "run" / "saves";
    makeSlotOfMainScene(folder, 30);
    const fs::path file = root / "run.replay";

    const SlotRun recorded = runWithSlots(folder, 150, 60, 0, file.string(), "");
    CHECK_MSG(recorded.asked == 1 && recorded.queued && recorded.tick == 150, "the run restored once: " + recorded.verdict);
    const std::string text = slurp(file);
    CHECK_MSG(text.rfind("SUPERSONICREPLAY 3\n", 0) == 0 && contains(text, "\nload 60 replace saves/slot.sav\n"), "the recording holds `load 60 replace saves/slot.sav`: a Replace, keyed by the run tick, the label and not a path");
    CHECK_MSG(!contains(text, root.string()) && !contains(text, "Cave") && !contains(text, "\"Entities\""), "and nothing of the machine, the slot's scene or the slot's bytes");
    const InputRecording read = InputRecording::Parse(text, "restore.replay");
    CHECK_MSG(read.ok && read.sceneLoads.size() == 1 && read.sceneLoads[0] == (ReplaySceneLoad{60, LoadMode::Replace, false, "saves/slot.sav"}), "and reads back as that one load: " + read.error);
    std::vector<std::uint64_t> at;
    for (const ReplayCheckpoint& checkpoint : read.checkpoints) at.push_back(checkpoint.tick);
    CHECK_MSG((at == std::vector<std::uint64_t>{0, 60, 120, 150}), "with checkpoints at 0, 60, 120 and the end: the one at 60 is taken AFTER the restore of tick 60 (found " + std::to_string(at.size()) + ")");

    const SlotRun same = runWithSlots(folder, 150, 60, 0, "", file.string());
    CHECK_MSG(!same.diverged && same.hash == recorded.hash && same.tick == 150 && same.verdict.rfind("Replay reproduced 150 of 150", 0) == 0, "the same slot reproduces the run: " + same.verdict);

    // The slot is NOT in the recording. A different slot of the same name is a different world after the restore, and the checkpoint of tick 60 sees it.
    const fs::path otherFolder = root / "other" / "saves";
    makeSlotOfMainScene(otherFolder, 20);
    const SlotRun other = runWithSlots(otherFolder, 150, 60, 0, "", file.string());
    CHECK_MSG(other.diverged && other.divergedAt == 60 && other.verdict.rfind("Replay diverged at tick 60", 0) == 0, "another slot diverges AT tick 60, the load's own tick (found " + std::to_string(other.divergedAt) + "): " + other.verdict);

    // A restore on a tick that is not a checkpoint's is seen at the next checkpoint, up to 59 ticks later: the `load` line holds the tick, the mode and the label, and no hash of the
    // slot (a hash on the line would change the replay format; card S20, open question 5). The deviation is stated, and held here.
    const fs::path file30 = root / "run30.replay";
    const SlotRun recorded30 = runWithSlots(folder, 150, 30, 0, file30.string(), "");
    CHECK_MSG(recorded30.queued && contains(slurp(file30), "\nload 30 replace saves/slot.sav\n"), "a restore on tick 30 is recorded at 30");
    const SlotRun other30 = runWithSlots(otherFolder, 150, 30, 0, "", file30.string());
    CHECK_MSG(other30.diverged && other30.divergedAt == 60, "and a different slot is found at the checkpoint of tick 60, not at 30 (found " + std::to_string(other30.divergedAt) + "): " + other30.verdict);
    const SlotRun same30 = runWithSlots(folder, 150, 30, 0, "", file30.string());
    CHECK_MSG(!same30.diverged && same30.hash == recorded30.hash, "while the same slot reproduces");

    // A replay that cannot restore (the slot is gone) never makes the load the file lists, and diverges at the tick the file lists it at.
    const fs::path emptyFolder = root / "empty" / "saves";
    fs::create_directories(emptyFolder);
    const SlotRun gone = runWithSlots(emptyFolder, 150, 60, 0, "", file.string());
    CHECK_MSG(gone.asked == 1 && !gone.queued && gone.diverged && gone.divergedAt == 60, "a slot that is missing at replay diverges at tick 60 (found " + std::to_string(gone.divergedAt) + "): " + gone.verdict);

    // A restore in the replay of a run that restored nothing: the load nobody listed is found AT the tick it happens.
    const fs::path flat = root / "flat.replay";
    const SlotRun flatRun = runWithSlots(folder, 150, 0, 0, flat.string(), "");
    const SlotRun unlisted = runWithSlots(folder, 150, 60, 0, "", flat.string());
    CHECK_MSG(flatRun.asked == 0 && unlisted.diverged && unlisted.divergedAt == 60, "a restore the recording does not list diverges at its tick (found " + std::to_string(unlisted.divergedAt) + "): " + unlisted.verdict);
    drop(root);
}

static void testARunThatUsesNoSlotAndARunThatOnlyWritesOneAreTheRunsTheyWere() {
    const fs::path root = scratch("replay_noslot");
    const fs::path folder = root / "run" / "saves";
    const fs::path idle = root / "idle.replay";
    const fs::path writing = root / "writing.replay";
    const SlotRun a = runWithSlots(folder, 120, 0, 0, idle.string(), "");
    const SlotRun b = runWithSlots(folder, 120, 0, 40, writing.string(), "");
    CHECK_MSG(b.wrote && fs::exists(folder / "mid.sav"), "the second run wrote its slot in the middle of the run");
    CHECK_MSG(a.hash == b.hash && a.tick == b.tick, "writing a slot changes nothing the run computes: the same hash");
    const std::string text = slurp(idle);
    CHECK_MSG(text.rfind("SUPERSONICREPLAY 2\n", 0) == 0 && !contains(text, "\nload ") && !contains(text, "saves/"), "a run that restored nothing is the version 2 file it always was, with no load line");
    CHECK_MSG(slurp(writing) == text, "and a run that wrote a slot records the same bytes");
    CHECK_MSG(!runWithSlots(folder, 120, 0, 40, "", idle.string()).diverged, "and replays the recording of a run that wrote none");
    drop(root);
}

// ---- step 5, measured: what a slot does and does not bring back ----------------------------------------------------------------------

namespace {

// The measured world, its probe script and its layer are tests/CheckpointWorlds.hpp's, which test_checkpoint runs too.
using checkpointworlds::DrifterLayer;
using checkpointworlds::kContinue;
using checkpointworlds::kSaveAt;
using checkpointworlds::registerProbe;

// The hidden state, by the name of the entity that holds it.
struct Facets {
    struct Body {
        bool sleeping{false};
        float timer{0.0f};
        glm::vec3 sleepPosition{0.0f};
        bool stirring{false};
    };
    struct Script {
        std::vector<std::pair<std::string, float>> state;
        float elapsed{0.0f};
        float clockOrigin{0.0f};
        bool clockStarted{false};
    };
    std::map<std::string, Body> bodies;
    std::map<std::string, Script> scripts;
    SimulationClock clock;
    std::string random;

    int sleeping() const {
        int count = 0;
        for (const auto& entry : bodies) count += entry.second.sleeping ? 1 : 0;
        return count;
    }
    float stateOf(const std::string& entity, const std::string& name) const {
        const auto script = scripts.find(entity);
        if (script == scripts.end()) return -1.0f;
        for (const auto& entry : script->second.state) {
            if (entry.first == name) return entry.second;
        }
        return -1.0f;
    }
};

enum Facet : unsigned { kSleep = 1, kScript = 2, kClock = 4, kRandom = 8, kAll = 15 };

Facets captureFacets(entt::registry& registry) {
    Facets facets;
    for (auto [entity, tag, body] : registry.view<TagComponent, RigidBodyComponent>().each()) {
        facets.bodies[tag.tag] = Facets::Body{body.isSleeping, body.sleepTimer, body.sleepPosition, body.stirringAtStepStart};
    }
    for (auto [entity, tag, script] : registry.view<TagComponent, ScriptComponent>().each()) {
        facets.scripts[tag.tag] = Facets::Script{script.state, script.elapsed, script.clockOrigin, script.clockStarted};
    }
    if (const SimulationClock* clock = registry.ctx().find<const SimulationClock>()) facets.clock = *clock;
    facets.random = RandomService::Get(registry).ToBytes();
    return facets;
}

void patchFacets(entt::registry& registry, const Facets& facets, unsigned which) {
    if ((which & kSleep) != 0) {
        for (auto [entity, tag, body] : registry.view<TagComponent, RigidBodyComponent>().each()) {
            const auto found = facets.bodies.find(tag.tag);
            if (found == facets.bodies.end()) continue;
            body.isSleeping = found->second.sleeping;
            body.sleepTimer = found->second.timer;
            body.sleepPosition = found->second.sleepPosition;
            body.stirringAtStepStart = found->second.stirring;
        }
    }
    if ((which & kScript) != 0) {
        for (auto [entity, tag, script] : registry.view<TagComponent, ScriptComponent>().each()) {
            const auto found = facets.scripts.find(tag.tag);
            if (found == facets.scripts.end()) continue;
            script.state = found->second.state;
            script.elapsed = found->second.elapsed;
            script.clockOrigin = found->second.clockOrigin;
            script.clockStarted = found->second.clockStarted;
        }
    }
    if ((which & kClock) != 0) {
        SimulationClock& clock = registry.ctx().get<SimulationClock>();
        const std::uint64_t runTick = clock.runTick;
        clock = facets.clock;
        clock.runTick = runTick;   // the run's own count is the run's, and is in no hash
    }
    if ((which & kRandom) != 0) CHECK(RandomService::Get(registry).FromBytes(facets.random));
}

struct Measured {
    std::vector<std::uint64_t> trail;   // the hash after the save (or the restore), then after each of kContinue ticks
    Facets atSave;                      // the facets when the slot was written (or, for a restored run, right after the restore and any patch)
};


// The original: kSaveAt ticks, the slot, then kContinue more, the hash of every tick kept.
Measured runOriginal(const fs::path& world, const fs::path& folder) {
    restProcess();
    registerProbe();
    Measured measured;
    {
        SimulationHost host(headlessOptions(kSaveAt + kContinue, Shape{world.string()}));
        host.PushLayer(std::make_unique<DrifterLayer>());
        host.RunFrames(kSaveAt);
        measured.atSave = captureFacets(host.Registry());
        CHECK(sg::Write(folder, "measured", host.Registry(), optionsFor("measured")).ok);
        measured.trail.push_back(host.Hash());
        for (int i = 0; i < kContinue; ++i) {
            host.RunFrames(1);
            measured.trail.push_back(host.Hash());
        }
    }
    restProcess();
    return measured;
}

// A fresh run in `startScene`, the slot restored over it at the end of its first frame, `which` facets of the original put back by hand, then kContinue ticks.
Measured runRestored(const fs::path& startScene, const fs::path& folder, const Facets& original, unsigned which) {
    restProcess();
    registerProbe();
    Measured measured;
    {
        SimulationHost host(headlessOptions(kContinue + 2, Shape{startScene.string()}));
        host.PushLayer(std::make_unique<DrifterLayer>());
        CHECK(sg::Restore(host.Registry(), folder, "measured").queued);
        host.RunFrames(1);
        patchFacets(host.Registry(), original, which);
        measured.atSave = captureFacets(host.Registry());
        measured.trail.push_back(host.Hash());
        for (int i = 0; i < kContinue; ++i) {
            host.RunFrames(1);
            measured.trail.push_back(host.Hash());
        }
    }
    restProcess();
    return measured;
}

// The first index at which two trails differ, -1 when they do not, and how many of the indices differ.
std::pair<int, int> compareTrails(const std::vector<std::uint64_t>& a, const std::vector<std::uint64_t>& b) {
    int first = -1;
    int differing = 0;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
        if (a[i] == b[i]) continue;
        if (first < 0) first = static_cast<int>(i);
        ++differing;
    }
    return {first, differing};
}

} // namespace

static void testWhatASlotDoesNotBringBackIsMeasuredAndTheContractIsNotMet() {
    const fs::path root = scratch("measure");
    const fs::path world = root / "world.scene";
    const fs::path floorOnly = root / "floor.scene";
    checkpointworlds::writeMeasuredWorld(world.string(), true);
    checkpointworlds::writeMeasuredWorld(floorOnly.string(), false);

    // The control: the original, run twice from a fresh start, is the same run. A trail that differed here would make every comparison below meaningless.
    const Measured first = runOriginal(world, root / "a" / "saves");
    const Measured second = runOriginal(world, root / "b" / "saves");
    CHECK_MSG(first.trail == second.trail && first.trail.size() == kContinue + 1, "the original continued twice gives the same sixty-one hashes (the control)");
    CHECK_MSG(first.trail.front() != first.trail.back(), "and the world moves in those sixty ticks (a world that stood still would prove nothing)");

    // What the world was holding when it was saved, none of which the snapshot has.
    const Facets& saved = first.atSave;
    CHECK_MSG(saved.sleeping() == 5, "five crates are asleep when the slot is written: " + std::to_string(saved.sleeping()));
    CHECK_MSG(saved.stateOf("Conductor", "counter") == static_cast<float>(kSaveAt) && std::fabs(saved.stateOf("Conductor", "timer") - static_cast<float>(kSaveAt) / 60.0f) < 0.01f,
              "the script has counted " + std::to_string(kSaveAt) + " ticks: counter " + std::to_string(saved.stateOf("Conductor", "counter")) + ", timer " + std::to_string(saved.stateOf("Conductor", "timer")));
    CHECK_MSG(saved.clock.tick == static_cast<std::uint64_t>(kSaveAt) && !saved.random.empty(), "the scene's clock is at " + std::to_string(kSaveAt) + " and one random stream has been drawn from");

    struct Row {
        std::string name;
        unsigned which;
    };
    const std::vector<Row> rows = {{"restore only", 0}, {"+ sleep state", kSleep}, {"+ script state", kScript}, {"+ scene clock", kClock}, {"+ random streams", kRandom}, {"+ all four", kAll}};
    std::vector<std::pair<int, int>> answers;
    std::printf("[S20 measured] original continued %d ticks after a save at tick %d; a fresh host restores the slot at the end of its first frame\n", kContinue, kSaveAt);
    std::printf("[S20 measured]   %-18s %-22s %s\n", "what is put back", "first tick that differs", "ticks of 61 that differ");
    for (const Row& row : rows) {
        const Measured restored = runRestored(floorOnly, root / "a" / "saves", saved, row.which);
        const auto answer = compareTrails(first.trail, restored.trail);
        answers.push_back(answer);
        std::printf("[S20 measured]   %-18s %-22d %d\n", row.name.c_str(), answer.first, answer.second);
        if (row.which == 0) {
            const Facets& after = restored.atSave;
            std::printf("[S20 measured]   after a restore alone: %d of 5 crates asleep, counter %g, timer %g, scene clock tick %llu (saved %llu), random streams %s\n", after.sleeping(), after.stateOf("Conductor", "counter"),
                        after.stateOf("Conductor", "timer"), static_cast<unsigned long long>(after.clock.tick), static_cast<unsigned long long>(saved.clock.tick),
                        after.random == saved.random ? "the saved ones" : "not the saved ones");
            CHECK_MSG(after.sleeping() == 0 && after.stateOf("Conductor", "counter") < 0.0f && after.stateOf("Conductor", "timer") < 0.0f && after.random != saved.random,
                      "a restore alone brings back no sleeping body, no script counter or timer (the script has no state at all) and not the random streams");
            CHECK_MSG(after.clock.tick < saved.clock.tick, "and the scene's clock starts again");
        }
    }

    // THE CONTRACT the item asked for - "run N ticks, save, restore into a fresh registry, run M ticks: the same hash as the original continuing M ticks" - is NOT met by a restore
    // alone, and the first sixty-one hashes say where: from the very first (the restored world is not the saved one by hash).
    CHECK_MSG(answers[0].first == 0 && answers[0].second == kContinue + 1, "a restore alone differs from the original at every one of the sixty-one hashes, from the first");

    // And no ONE of the four hidden facets is enough (measured, GCC 13.3 Release, this world): putting back any single one still differs from the first hash on, and all four together are the original's trail
    // exactly. So for this world the four are the whole of what a slot leaves behind, and every one of them is needed.
    for (std::size_t i = 1; i < 5; ++i) {
        CHECK_MSG(answers[i].first == 0 && answers[i].second == kContinue + 1, "with only '" + rows[i].name + "' put back the trail still differs from the first hash on");
    }
    CHECK_MSG(answers[5].first == -1 && answers[5].second == 0, "with all four put back the trail is the original's, hash for hash: the four facets are everything a slot leaves behind in this world");
    std::printf("[S20 measured] END\n");
    drop(root);
}

namespace {

// A layer that counts the trigger ENTER edges the tracker reports for "Crate" on each tick (the tracker's step is before the layers', so a layer reads this tick's).
struct TriggerCounter final : EngineLayer {
    int ticks = 0;
    std::vector<int> enterTicks;
    const char* Name() const override { return "TriggerCounter"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        ++ticks;
        const entt::entity crate = EntityLookup::FindByName(registry, "Crate");
        ContactTracker* const* tracker = registry.ctx().find<ContactTracker*>();
        if (crate == entt::null || tracker == nullptr || *tracker == nullptr) return;
        if (const std::vector<ContactTracker::Event>* events = (*tracker)->For(crate)) {
            for (const ContactTracker::Event& event : *events) {
                if (event.phase == ContactTracker::Phase::Enter && event.isTrigger) enterTicks.push_back(ticks);
            }
        }
    }
};

// A floor, a trigger volume and a crate lying in it (so it touches the trigger and the floor from the start).
void writeTriggerWorld(const fs::path& file, bool full) {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity floor = registry.create();
    registry.emplace<TagComponent>(floor, TagComponent{"Floor"});
    registry.emplace<TransformComponent>(floor).position = glm::vec3(0.0f, -0.5f, 0.0f);
    registry.emplace<BoxColliderComponent>(floor).size = glm::vec3(40.0f, 1.0f, 40.0f);
    EntityIds::Assign(registry, floor);
    if (full) {
        const entt::entity zone = registry.create();
        registry.emplace<TagComponent>(zone, TagComponent{"Zone"});
        registry.emplace<TransformComponent>(zone).position = glm::vec3(0.0f, 0.5f, 0.0f);
        BoxColliderComponent& volume = registry.emplace<BoxColliderComponent>(zone);
        volume.size = glm::vec3(4.0f, 1.0f, 4.0f);
        volume.isTrigger = true;
        EntityIds::Assign(registry, zone);
        const entt::entity crate = registry.create();
        registry.emplace<TagComponent>(crate, TagComponent{"Crate"});
        registry.emplace<TransformComponent>(crate).position = glm::vec3(0.0f, 0.6f, 0.0f);
        registry.emplace<BoxColliderComponent>(crate);
        registry.emplace<RigidBodyComponent>(crate);
        EntityIds::Assign(registry, crate);
    }
    CHECK(SceneSerializer::Serialize(registry, file.string()).ok);
}

} // namespace

// What a restore does that the table above does not show, because it is not in the world's hash of that case and not in the slot either. Each fact below is a thing a game has at the
// moment it saves that a slot neither holds nor reports: the engine's own memory (what was touching, what was emitted and not yet heard), the dial of time, the audio ledger, the
// frame's animation events, the collision exceptions. A restore RESETS each of them, as a scene load does (SceneSerializer's load, SimulationDriver::ApplyPendingSceneLoad), and the
// case measures the reset so that ARCHITECTURE.md 8j states what it saw and not what the code's comments say.
static void testWhatElseARestoreResetsIsMeasured() {
    const fs::path root = scratch("resets");
    entt::registry registry;
    buildWorld(registry, 1);
    SceneManager manager;
    registry.ctx().emplace<SceneManager*>(&manager);
    const fs::path folder = root / "saves";
    CHECK(sg::Write(folder, "state", registry, optionsFor("state")).ok);

    // The state a game holds when it saves.
    TimeControl& dial = TimeControl::Get(registry);
    dial.scale = 0.25f;
    dial.paused = true;
    dial.worldHeld = true;
    dial.holdTicksRemaining = 30;
    dial.hitStopRemaining = 0.5f;
    dial.unscaledSeconds = 12.5;
    EventQueue::BeginTick(registry);
    EventQueue::Event boss;
    boss.name = EventQueue::NameId("boss_dead");
    CHECK(EventQueue::Emit(registry, boss));
    EventQueue::EndTick(registry);
    const std::size_t pendingBefore = EventQueue::Pending(registry).size();
    AudioLedger& ledger = AudioLedger::For(registry);
    const AudioHandle handle = ledger.Play("assets/audio/there_is_no_such_clip.wav", AudioPlayParams{});
    AnimationEvents& animation = registry.ctx().emplace<AnimationEvents>();
    animation.sprite.push_back(AnimationEvent{});
    animation.skeletal.push_back(AnimationEvent{});
    const auto crates = registry.view<TagComponent, RigidBodyComponent>();
    entt::entity a = entt::null;
    entt::entity b = entt::null;
    for (const entt::entity entity : registry.view<TagComponent>()) {
        if (a == entt::null) a = entity;
        else if (b == entt::null) b = entity;
    }
    (void)crates;
    CHECK(PhysicsSystem::IgnoreCollision(registry, a, b));
    const std::size_t exceptionsBefore = registry.ctx().get<CollisionExceptions>().pairs.size();
    CHECK_MSG(dial.Held() && dial.Stopped() && pendingBefore == 1 && handle != 0 && ledger.EntryCount() == 1 && !animation.sprite.empty() && exceptionsBefore == 1, "the state a game holds when it saves is set (the control)");

    CHECK(sg::Restore(registry, folder, "state").queued);
    SerializationResult applied;
    CHECK(manager.ApplyPending(registry, applied) && applied.ok);

    const TimeControl& after = TimeControl::Get(registry);
    CHECK_MSG(after.scale == 1.0f && !after.paused && !after.worldHeld && after.holdTicksRemaining == 0 && after.hitStopRemaining == 0.0f && !after.Held() && !after.Stopped(),
              "the dial of time is back at real time: no scale, pause, hold, counted hold or hit-stop survives a restore");
    CHECK_MSG(after.unscaledSeconds == 12.5, "except the process's own clock of unscaled seconds, which stays");
    CHECK_MSG(EventQueue::Pending(registry).empty() && EventQueue::Current(registry).empty(), "an event emitted and not yet delivered is gone with the world it was about");
    EventQueue::BeginTick(registry);
    CHECK_MSG(EventQueue::Current(registry).size() == 1 && EventQueue::Current(registry)[0].kind == EventQueue::kSceneLoaded, "and the first tick after a restore is told the scene was loaded, once, by a SCENE_LOADED event");
    EventQueue::EndTick(registry);
    CHECK_MSG(AudioLedger::For(registry).EntryCount() == 0 && AudioLedger::For(registry).NextHandle() == 1, "the audio ledger is empty and counts from 1 again: a handle a game kept names nothing");
    CHECK_MSG(registry.ctx().get<AnimationEvents>().sprite.empty() && registry.ctx().get<AnimationEvents>().skeletal.empty(), "the frame's animation events are empty");
    CHECK_MSG(registry.ctx().get<CollisionExceptions>().pairs.empty(), "and so are the collision exceptions: a game that uses them sets them again from its own state");
    std::printf("[S20 measured] reset by a restore, with what each held before: time dial (scale 0.25, paused, hold 30) -> real time; pending events %zu -> 0, then one SCENE_LOADED; audio ledger entries 1 -> 0, next handle -> 1; "
                "animation events 2 -> 0; collision exceptions %zu -> 0\n", pendingBefore, exceptionsBefore);

    // The tracker's memory, through a real host: what was touching is not carried, so a pair that was already touching when the slot was written is announced as an ENTER again.
    const fs::path world = root / "trigger.scene";
    const fs::path floorOnly = root / "trigger_floor.scene";
    writeTriggerWorld(world, true);
    writeTriggerWorld(floorOnly, false);
    constexpr int kBefore = 90;
    constexpr int kAfter = 30;
    std::vector<int> originalEnters;
    int originalEntersAfterSave = 0;
    {
        SimulationHost host(headlessOptions(kBefore + kAfter, Shape{world.string()}));
        auto layer = std::make_unique<TriggerCounter>();
        TriggerCounter* counter = layer.get();
        host.PushLayer(std::move(layer));
        host.RunFrames(kBefore);
        CHECK(sg::Write(root / "tracker", "touching", host.Registry(), optionsFor("touching")).ok);
        const std::size_t seenAtSave = counter->enterTicks.size();
        host.RunFrames(kAfter);
        originalEnters = counter->enterTicks;
        originalEntersAfterSave = static_cast<int>(counter->enterTicks.size() - seenAtSave);
    }
    restProcess();
    std::vector<int> restoredEnters;
    {
        SimulationHost host(headlessOptions(kAfter + 2, Shape{floorOnly.string()}));
        auto layer = std::make_unique<TriggerCounter>();
        TriggerCounter* counter = layer.get();
        host.PushLayer(std::move(layer));
        CHECK(sg::Restore(host.Registry(), root / "tracker", "touching").queued);
        host.RunFrames(1 + kAfter);
        restoredEnters = counter->enterTicks;
    }
    restProcess();
    std::printf("[S20 measured] tracker: the original saw %zu trigger ENTER(s) in its first %d ticks and %d more in the %d after the save; the restored run saw %zu in its first %d ticks (first at tick %d)\n",
                originalEnters.size(), kBefore, originalEntersAfterSave, kAfter, restoredEnters.size(), kAfter, restoredEnters.empty() ? -1 : restoredEnters.front());
    CHECK_MSG(originalEnters.size() == 1 && originalEntersAfterSave == 0, "the original: one ENTER when the crate first touched the trigger, and none after the save, because it was already touching");
    CHECK_MSG(!restoredEnters.empty() && restoredEnters.front() <= 2, "the restored run: the same pair is announced as an ENTER again, on the first tick after the restore (the tracker's memory of what was touching is not in a slot, and a load clears it)");
    drop(root);
}

static void testWhatASlotDoesBringBackIsBroughtBackBitForBit() {
    const fs::path root = scratch("brings");
    const fs::path world = root / "world.scene";
    const fs::path floorOnly = root / "floor.scene";
    checkpointworlds::writeMeasuredWorld(world.string(), true);
    checkpointworlds::writeMeasuredWorld(floorOnly.string(), false);

    struct Seen {
        glm::vec3 position{0.0f}, rotation{0.0f}, scale{0.0f}, velocity{0.0f}, angular{0.0f}, size{0.0f};
        float mass{0.0f};
        std::uint64_t id{0};
        bool parented{false};
    };
    std::map<std::string, Seen> original;
    std::string snapshot;
    const auto seeIn = [](entt::registry& registry) {
        std::map<std::string, Seen> seen;
        for (auto [entity, tag, transform] : registry.view<TagComponent, TransformComponent>().each()) {
            Seen s;
            s.position = transform.position;
            s.rotation = transform.rotation;
            s.scale = transform.scale;
            if (const auto* body = registry.try_get<RigidBodyComponent>(entity)) {
                s.velocity = body->velocity;
                s.angular = body->angularVelocity;
                s.mass = body->mass;
            }
            if (const auto* box = registry.try_get<BoxColliderComponent>(entity)) s.size = box->size;
            s.id = EntityIds::Of(registry, entity);
            s.parented = registry.all_of<HierarchyComponent>(entity) && registry.get<HierarchyComponent>(entity).parent != entt::null;
            seen[tag.tag] = s;
        }
        return seen;
    };

    restProcess();
    registerProbe();
    {
        SimulationHost host(headlessOptions(30, Shape{world.string()}));
        host.PushLayer(std::make_unique<DrifterLayer>());
        host.RunFrames(8);   // eight ticks: the crates have fallen part of a hundredth of a metre, and are moving and awake
        entt::registry& registry = host.Registry();
        const entt::entity crate = EntityLookup::FindByName(registry, "Crate 2");
        registry.get<RigidBodyComponent>(crate).angularVelocity = glm::vec3(0.0f, 1.25f, 0.0f);
        registry.get<RigidBodyComponent>(crate).mass = 3.5f;
        registry.get<TransformComponent>(crate).rotation = glm::vec3(0.1f, 0.2f, 0.3f);
        const entt::entity drifter = EntityLookup::FindByName(registry, "Drifter");
        TransformSystem::SetParent(registry, drifter, crate);
        GlobalState::Of(registry).SetFloat("gold", 7.0f);
        GlobalState::Of(registry).SetString("chapter", "two");
        PhysicsSettings physics = registry.ctx().contains<PhysicsSettings>() ? registry.ctx().get<PhysicsSettings>() : PhysicsSettings{};
        physics.gravity = glm::vec3(0.0f, -3.0f, 0.0f);
        physics.hasGroundPlane = true;
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(physics));
        EnvironmentSettings environment;
        environment.intensity = 0.25f;
        registry.ctx().insert_or_assign<EnvironmentSettings>(std::move(environment));
        original = seeIn(registry);
        snapshot = SceneSerializer::SerializeSnapshot(registry);
        CHECK(sg::Write(root / "saves", "moving", registry, optionsFor("moving")).ok);
    }
    restProcess();
    CHECK_MSG(original.size() == 8 && original["Crate 0"].velocity.y < 0.0f && original["Crate 2"].parented == false && original["Drifter"].parented, "the original: eight entities, the crates in motion, the drifter parented to a crate");

    restProcess();
    registerProbe();
    {
        SimulationHost host(headlessOptions(10, Shape{floorOnly.string()}));
        host.PushLayer(std::make_unique<DrifterLayer>());
        CHECK(sg::Restore(host.Registry(), root / "saves", "moving").queued);
        host.RunFrames(1);
        entt::registry& registry = host.Registry();
        const std::map<std::string, Seen> restored = seeIn(registry);
        bool same = restored.size() == original.size();
        for (const auto& [name, was] : original) {
            const auto found = restored.find(name);
            if (found == restored.end()) {
                same = false;
                continue;
            }
            const Seen& now = found->second;
            const bool equal = now.position == was.position && now.rotation == was.rotation && now.scale == was.scale && now.velocity == was.velocity && now.angular == was.angular &&
                               now.size == was.size && now.mass == was.mass && now.id == was.id && now.parented == was.parented;
            CHECK_MSG(equal, name + ": position, rotation, scale, velocity, spin, mass, collider size, stable id and parent are what they were");
        }
        CHECK_MSG(same, "and the same eight entities, by name");
        CHECK_MSG(SceneSerializer::SerializeSnapshot(registry) == snapshot, "the snapshot of the restored world is the saved one, byte for byte");
        const GlobalState* globals = GlobalState::Find(registry);
        CHECK_MSG(globals != nullptr && globals->GetFloat("gold") == 7.0f && globals->GetString("chapter") == "two", "the globals");
        const PhysicsSettings* physics = registry.ctx().find<PhysicsSettings>();
        const EnvironmentSettings* environment = registry.ctx().find<EnvironmentSettings>();
        CHECK_MSG(physics != nullptr && physics->gravity == glm::vec3(0.0f, -3.0f, 0.0f) && physics->hasGroundPlane && environment != nullptr && environment->intensity == 0.25f, "the world's settings: gravity, the ground plane, the environment");
        const entt::entity crate = EntityLookup::FindByName(registry, "Crate 2");
        const entt::entity drifter = EntityLookup::FindByName(registry, "Drifter");
        CHECK_MSG(registry.valid(crate) && registry.valid(drifter) && registry.get<HierarchyComponent>(drifter).parent == crate, "the parent link points at the restored crate, not at a handle of the registry it was saved from");
    }
    restProcess();
    drop(root);
}

// ---- a slot written under a locale whose decimal point is a comma ---------------------------------------------------------------------

static void testASlotIsWrittenAndReadWithAPointUnderALocaleWithAComma() {
    const char* candidates[] = {"de_DE.UTF-8", "de_DE", "German_Germany.1252", "German", "fr_FR.UTF-8"};
    const char* current = std::setlocale(LC_NUMERIC, nullptr);
    const std::string saved = current != nullptr ? current : "C";
    bool changed = false;
    for (const char* name : candidates) {
        if (std::setlocale(LC_NUMERIC, name) != nullptr && std::string(std::localeconv()->decimal_point) != ".") {
            changed = true;
            break;
        }
    }
    if (!changed) {
        std::setlocale(LC_NUMERIC, saved.c_str());
        ::test::notChecked("a save slot under a locale whose decimal point is a comma (none installed: localedef -i de_DE -f UTF-8 <dir>/de_DE.UTF-8 and LOCPATH=<dir> make one)");
        return;
    }
    const fs::path folder = scratch("slotcomma") / "saves";
    entt::registry registry;
    buildWorld(registry, 2);
    GlobalState::Of(registry).SetFloat("ratio", 0.75f);
    sg::WriteOptions options = optionsFor("Comma", 1234.5, 1798000000.5);
    const sg::WriteResult written = sg::Write(folder, "comma", registry, options);
    CHECK_MSG(written.ok, written.error);
    const std::string text = slurp(folder / "comma.sav");
    CHECK_MSG(!std::regex_search(text, std::regex("[0-9],[0-9]")) && contains(text, "\"PlayTime\": 1234.5") && contains(text, "\"ratio\": 0.75"), "every number is written with a point: " + text.substr(0, 300));
    const sg::ReadResult underComma = sg::Read(folder, "comma");
    CHECK_MSG(underComma.ok() && underComma.envelope.slot.playTime == 1234.5 && underComma.envelope.slot.savedAt == 1798000000.5 && underComma.envelope.globals["Floats"]["ratio"].AsNumber() == 0.75, "and reads back under the same locale");
    std::setlocale(LC_NUMERIC, saved.c_str());
    const sg::ReadResult underC = sg::Read(folder, "comma");
    CHECK_MSG(underC.ok() && underC.envelope.slot.playTime == 1234.5 && SceneSerializer::SerializeSnapshot(registry).size() > 100, "and under the C locale");
    const sg::ListResult listed = sg::List(folder);
    CHECK_MSG(listed.entries.size() == 1 && listed.entries[0].readable && listed.entries[0].info.playTime == 1234.5, "List too");
    drop(folder.parent_path());
}

static void runTests() {
    testAnEmptyDocumentStatesNothingAndWritesOnlyItsVersion();
    testWhatIsWrittenReadsBackWithoutAWarning();
    testEveryFieldRoundTripsAndTheSecondSaveIsTheFirstsBytes();
    testADamagedFieldDropsOnlyItselfAndNamesItsPath();
    testWhatIsNotAnObjectIsRefusedWholeAndLeavesTheSettingsAlone();
    testUnknownKeysAreKeptAndWrittenBack();
    testANewerVersionReadsWhatItKnowsAndIsWrittenBackAsItWas();
    testLoadMergesAndAMissingFileIsAFirstRun();
    testARefusedPrimaryIsMovedAsideAndTheBackupRead();
    testAnOversizeSettingsFileIsNeverCutAndIsKeptBeforeASaveReplacesIt();
    testSaveKeepsABackupAndNeverBacksUpAFileThatDoesNotRead();
    testApplyAsksTheStringsForTheSavedLanguage();
    testApplyAsksTheWindowForWhatIsStated();
    testApplyAsksTheRenderScaleTheUiScaleAndTheVolumes();
    testApplyToTheManifestSetsWhatExistsBeforeTheWindowDoes();
    testTheShadowChoicesAreThreeMoreVideoKeys();
    testTheControlsAreThePlayersDifferenceFromTheAuthoredMap();
    testASettingsFileDoesNotChangeWhatARunComputes();
    testAGameThatReadsASettingIntoTheSimulationIsSeenByTheHarness();
    testADocumentWithNoMemberAtAllIsNotASettingsFile();
    testTheSettingsWrittenAreNeverMoreThanTheReaderTakes();
    testTheKeysAGameKeepsAreCapped();
    testTheVolumesNeverPassTheGroupLimit();
    testANameIsUtf8AndAWarningNamesItWithoutRawBytes();
    testARecordedPressIsReplayedWhateverTheControlsAre();
    testASettingThatReachesTheSimulationByTheEnginesOwnDoorIsSeen();
    testTheWindowAGameIsToldItHasReachesAWorldThatReadsTheViewAndTheRecordingCarriesIt();
    testAReplayAtAnotherFrameCadenceIsOnlyAsGoodAsTheWorldIsAtThat();
    testTheFileIsWrittenAndReadWithAPointUnderALocaleWithAComma();
    testASlotNameNeverLeavesTheFolder();
    testTheSlotFolderIsInsideTheUserDataFolder();
    testAWrittenSlotReadsBackWithEverythingItSaid();
    testASlotWrittenBetweenTicksHoldsTheSimulationsPoseAndNotThePicture();
    testAnEmptyNameAndAHostileNameAreRefusedBeforeAnythingIsWritten();
    testTheSnapshotComesBackByteForByteIntoAnotherRegistry();
    testWhatANullGlobalsBlockDoesAndANoGlobalsSlotEmptiesTheStore();
    testTheGlobalsOfAHostileSlotAreSkippedOrTheSlotIsDamaged();
    testEverySlotThatIsNotWholeIsRefusedWithAReason();
    testASlotThatIsNotAWorldIsRefusedBeforeItWipesOne();
    testARestoreMovesTheSnapshotOnAndDoesNotCopyItTwice();
    testASlotGivesBackAJointThatLetsItsEndsCollide();
    testNoSlotAsksTheRegistryForMoreEntitiesThanItHas();
    testTheMetadataOfASlotIsReadTolerantlyAndCapped();
    testWhatTheGameSaysIsSanitisedAndNoClockIsRead();
    testRunSecondsIsTheRunsTicksTimesTheStep();
    testRotationKeepsExactlyTheGenerationsAskedFor();
    testADamagedPrimaryIsNotRotatedOverTheGoodGenerations();
    testAKilledWriterLeavesEveryGenerationWholeOrOnePlaceOlder();
    testASaveThatFailsToCommitLosesNoGeneration();
    testASlotTheReaderWouldRefuseIsNotWritten();
    testASaveDoesNotDestroyASlotFromANewerBuild();
    testASaveDoesNotWriteThroughALinkedSlotAndStillWorksInALinkedFolder();
    testADamagedPrimaryIsRecoveredFromAnOlderGenerationAndPutBack();
    testARecoveryNeverLeavesTheSlotWithoutAFile();
    testAMissingSlotIsNotAnsweredFromABackup();
    testASlotFromAnotherBuildIsRefusedAndLeftWhereItIs();
    testASlotOverTheCapIsNeverReadAndNeverWritten();
    testAFolderOrAHeldFileWhereTheSlotShouldBeIsAnAnswerAndNotAThrow();
    testAReadOnlyFolderIsAnErrorAndTheSlotIsLeftAlone();
    testMigrationIsOnePureFunctionPerHopAndAGapIsRefused();
    testListGlancesAtTheHeadAndTheTailAndNeverParsesASnapshot();
    testAListOfThousandsOfSlotsIsCapped();
    testAListOfAFolderPastTheCandidateLimitIsTheFirstNamesInOrder();
    testAListStopsLookingAfterAsManyEntriesAsItMayVisit();
    testAListAndAReadAgreeAboutABOMAndTheListIsAHint();
    testDeleteRemovesTheOldestGenerationFirstAndTheSlotLast();
    testARestoreIsQueuedAtOnceAndAppliedAtTheFrameBoundaryAsAReplace();
    testASlotsSceneNameIsAdoptedOnlyIfItIsAPlausibleRelativePath();
    testARestoreThatCannotBeAppliedDestroysNothingAndSaysSo();
    testARestoreReplacesThePersistentEntitiesWhereASwitchWouldRestoreEachTwice();
    testARecordedRestoreIsALoadLineAndTheNextCheckpointHoldsTheSlot();
    testARunThatUsesNoSlotAndARunThatOnlyWritesOneAreTheRunsTheyWere();
    testWhatElseARestoreResetsIsMeasured();
    testWhatASlotDoesBringBackIsBroughtBackBitForBit();
    testWhatASlotDoesNotBringBackIsMeasuredAndTheContractIsNotMet();
    testASlotIsWrittenAndReadWithAPointUnderALocaleWithAComma();
    std::printf("[S20] checks that exist only where a process can fork or drop its privileges: %d\n", g_posixOnlyChecks);
}

// THE FLOOR is the count reachable in every configuration, and says which configuration measured it. Measured on Linux (GCC 13.3, Release, run as root and as nobody, the same
// number both ways) after the mutation pass of the S20 review pass: 2104 in the configuration that runs the fewest checks, which has no GameScripts beside the test binary (the
// camera demo's window case says NOT CHECKED) and no locale whose decimal point is a comma (two cases say so), where the suite ends Skipped; 2109 with the plugin beside it, which
// the build puts there; 2122 with a de_DE.UTF-8 made by localedef (LOCPATH, LC_ALL) as well, which ends green. 132 of the 2104 are checks that exist only where a process can fork
// or be dropped to another user, a link can be made or a folder of 66,000 files is cheap (the killed writers, the read-only folder, the symlinks, the big List: `[S20] checks that
// exist only where ...` is printed at the end), so the WINDOWS floor is 1972, DERIVED from that count and not measured (no MSVC here): the first MSVC run records the real one and
// puts it here (docs/planning/2026-12-19-s20-local-handoff.md, V14). Before the cases of List's allowance and of what looksWhole keeps it was 2070 (1938 on Windows), before the mutation pass of the review 2023 (1895 on Windows, 128 POSIX-only), before the review pass
// 1729 (1653 on Windows, 76 POSIX-only); before round 2, 1131 (1136 with the plugin, 1145 with the locale). A case that falls out of runTests() leaves the suite green and under
// its floor, which this exists to catch; raised with the cases. The oversize settings file (the slot store's rule, held for the settings): 29 checks more, 7 of them POSIX-only (2,138
// measured here with the plugin and no locale, where the run before it measured 2,109), so the floors are 2104 + 29 and 1972 + 22.
// HK5: the shadow choices add 86 checks that every platform runs.
// The joint that lets its ends collide, through a slot: 6 more that every platform runs.
#if defined(_WIN32)
constexpr int kMinChecks = 1994 + 86 + 6;
#else
constexpr int kMinChecks = 2133 + 86 + 6;
#endif
TEST_MAIN("test_savegame", kMinChecks)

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
// Windows behaviours (rename over a held file, flush on close, %APPDATA%) are not here: tests/test_userdata.cpp and the S20 handoff.

#include "TestHarness.hpp"

#include "core/Application.hpp"
#include "core/AudioEngine.hpp"
#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/GameRuntime.hpp"
#include "core/Input.hpp"
#include "core/InputMap.hpp"
#include "core/Json.hpp"
#include "core/JsonWriter.hpp"
#include "core/LaunchOptions.hpp"
#include "core/PlayerSettings.hpp"
#include "core/InputRecording.hpp"
#include "core/RenderScaleControl.hpp"
#include "core/ScriptPluginPath.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateHash.hpp"
#include "core/UICanvas.hpp"
#include "core/WindowControl.hpp"
#include "platform/ExecutablePath.hpp"
#include "platform/UserFile.hpp"

#include <algorithm>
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
#include <vector>

using namespace Supersonic;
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
        {"over a mebibyte", [&](const fs::path& p) { spit(p, "{\"Pad\": \"" + std::string(PlayerSettings::kMaxBytes + 10, 'x') + "\"}"); }, "not used"},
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
    testSaveKeepsABackupAndNeverBacksUpAFileThatDoesNotRead();
    testApplyAsksTheWindowForWhatIsStated();
    testApplyAsksTheRenderScaleTheUiScaleAndTheVolumes();
    testApplyToTheManifestSetsWhatExistsBeforeTheWindowDoes();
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
}

// 1131 is the count measured on Linux (GCC 13.3, Release, run as root) in the configuration that runs the fewest checks: no GameScripts beside the test binary (the camera demo's window
// case says NOT CHECKED) and no locale whose decimal point is a comma (its case says so too), where the suite ends Skipped. With the plugin beside it, which the build puts there, it is
// 1136; with a de_DE.UTF-8 made by localedef (LOCPATH) as well, 1145. Nothing else varies by configuration (there is no POSIX-only leg here; the fault injection that needs one is
// test_userdata's). A case that falls out of runTests() leaves the suite green and under its floor, which this exists to catch; raised with the cases.
TEST_MAIN("test_savegame", 1131)

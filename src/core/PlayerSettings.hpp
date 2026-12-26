#pragma once

// PLAYER SETTINGS (S20): the options a player chose, kept in one file that a game reads at startup and writes when the player
// changes them - the window, the picture, the sound, the controls, and (HU10) what makes a game readable and playable.
//
//     PlayerSettings settings;                                   // what the game defaults to: fill what it wants set
//     settings.volumes["Music"] = 0.7f;
//     LoadReport report;
//     settings.Load(UserDataFile("MyGame", "settings.json", &why), report);   // merges; a missing file is not an error
//     ...
//     GameManifest manifest = ...;
//     settings.ApplyToManifest(manifest);                        // before the window exists: size, fullscreen, present, limit
//     ...
//     settings.Apply(registry);                                  // once the engine's controls are published: OnAttach is the place
//     ...
//     settings.Save(path, error);                                // when the player leaves the options screen
//
// NOTHING HERE IS SIMULATION STATE. Nothing reaches StateHash, a snapshot, a recording or a replay, and the engine never calls
// it: a game opts in from a layer or `main`, never from a tick step (ARCHITECTURE.md 8f). Apply touches the window, the
// swapchain choice, the UI scale, the audio gains, the live bindings, the AccessibilitySettings and which actions are
// switches (Input::SetToggleActions: a recording holds the switched levels and names the actions). A recording stores RESOLVED input values by name and
// audio is outside the hash, so a replay reproduces under any controls and any volumes, and under any window (the view of each
// tick is recorded). A replay therefore reproduces under any settings file FOR A GAME WHOSE TICKS DO NOT READ ONE, and three
// things let a tick read one: a game's own layer reading a setting into the simulation (a difficulty: put it in the game's own
// state and record it with the run), the script ABI's widgets.uiScale, which returns UIScaleSettings::userScale, and the frame
// cadence, which the frame limit and the present mode change in a real-time run, for a world a cadence reaches (a parented
// collider, an interpolated entity: H1 and H3 of ARCHITECTURE.md 8f). ARCHITECTURE.md 8j has the table and tests/test_savegame.cpp
// holds a case for each.
//
// THE FILE is JSON, written only through UserFile::WriteAtomic (a kill leaves the old file or the new, never half), and READ
// TOLERANTLY PER FIELD: a wrong type, a number that is not finite, an absurd size or an unknown name drops THAT field with a
// warning that names its path, and the rest is kept. Only a document that is not an object (or not JSON, or over 1 MiB, or an
// object with no member) is refused whole, moved aside as <name>.bad-N, and the backup read instead.
//
//     {
//       "Version": 1,
//       "Video": { "Fullscreen": true, "WindowWidth": 1600, "WindowHeight": 900,
//                  "FullscreenWidth": 2560, "FullscreenHeight": 1440, "FullscreenRefresh": 144,
//                  "Present": "vsync", "FrameLimit": 120,
//                  "RenderScale": { "Mode": "fixed", "Fraction": 0.75 }, "UiScale": 1.25 },
//       "Audio": { "Volumes": { "Master": 0.8, "Music": 0.5 } },
//       "Language": "sr",
//       "Controls": { ...the player's difference from the authored map, as controls.inputmap writes it... },
//       "Accessibility": { "TextScale": 1.25, "ReduceMotion": true, "FlashLimit": 0.5, "HighContrast": false,
//                          "ColourVision": "deuteranopia", "Captions": true, "CaptionSize": 32, "CaptionBacking": 0.8,
//                          "HoldToToggle": ["Aim", "Sprint"] },
//       "MyGame": { ...a game's own key, any JSON... }
//     }
//
// Each key is written only when it is stated. UNKNOWN KEYS ARE KEPT and written back: at the top level as `extras` (a game's own
// keys), inside Video, Audio, RenderScale and Accessibility as a private copy, so a newer build's field survives an older build's save.
// `Version` is 1; a larger one reads what it knows, warns, and is written back as it was.

#include "core/Accessibility.hpp"
#include "core/InputMap.hpp"
#include "core/Json.hpp"
#include "core/PresentChoice.hpp"
#include "core/RenderScaleControl.hpp"

#include <entt/entt.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Supersonic {

class AudioVoiceControl;
class WindowControl;
class ShadowQualityControl;
struct GameManifest;
class Localisation;
namespace UICanvas { struct UIScaleSettings; }

// What a load or a parse found, for a log line and for a test.
struct LoadReport {
    enum class Source { None, Primary, Backup };

    // A settings document was read and merged. False: nothing changed (no file, or nothing usable in it or in its backup).
    bool ok{false};
    // Where the document came from: None with no file at all (the normal first run), Backup when the primary was refused.
    Source source{Source::None};
    // One sentence per field that was dropped or looked wrong, each naming its path ("Video.WindowWidth: ...").
    std::vector<std::string> warnings;
    // What recovery did, when it did something ("settings.json was not used (...); moved to settings.json.bad-1; read settings.json.bak instead").
    std::string note;
    // Why the document was refused whole, when it was (a Parse's own error).
    std::string error;
    // The file name the refused primary was moved to, when it was.
    std::string movedTo;
    // The `Version` the document carried (0 when it carried none).
    int fileVersion{0};
};

// What Apply asked of the engine, one item per thing, so a game can log it and a test can read it.
struct ApplyReport {
    struct Item {
        std::string what;     // "Video.Fullscreen", "Audio.Volumes.Music", "Controls"
        bool requested{false};   // the engine was asked (the request is deferred, as every WindowControl request is)
        std::string detail;      // what was asked, or why it was not
    };
    std::vector<Item> items;

    bool Requested(const std::string& what) const;
    bool Skipped(const std::string& what) const;   // named and not requested
    const Item* Find(const std::string& what) const;
    std::size_t RequestedCount() const;
    std::size_t SkippedCount() const;
};

struct PlayerSettings {
    static constexpr int kVersion = 1;
    static constexpr std::uint64_t kMaxBytes = 1024ull * 1024ull;   // a larger file is not read
    static constexpr float kMinUiScale = 0.25f;
    static constexpr float kMaxUiScale = 4.0f;
    static constexpr std::uint32_t kMaxRefreshRate = 1000;          // Hz; 0 is "the desktop's"
    static constexpr std::size_t kMaxVolumes = 16;                  // AudioGroups::kSlots
    static constexpr std::size_t kMaxNameBytes = 64;                // a volume group's name, and a game's extra key
    static constexpr std::size_t kMaxLanguageBytes = 32;
    static constexpr std::size_t kMaxKeptKeys = 1024;               // a game's own top-level keys, and the unknown keys of each section: more are left out, and said
    static constexpr std::size_t kMaxToggles = 64;                  // actions that are switches (Accessibility.HoldToToggle)

    struct Size {
        std::uint32_t width{0};
        std::uint32_t height{0};
        bool operator==(const Size& other) const { return width == other.width && height == other.height; }
    };

    // ---- Video: everything optional, so a file states only what the player chose. ----
    std::optional<bool> fullscreen;
    std::optional<Size> windowSize;                // the size the window has windowed (WindowControl::IsUsableWindowSize)
    std::optional<Size> fullscreenSize;            // the mode fullscreen runs at; absent: the monitor's current one
    std::optional<std::uint32_t> fullscreenRefresh;   // 0 (the desktop's) or 1 to 1000 Hz, with fullscreenSize
    std::optional<PresentPreference> present;
    std::optional<std::uint32_t> frameLimit;       // 0 (none) or 15 to 1000 (FramePacer::IsValidLimit)
    std::optional<RenderScaleRequest> renderScale; // mode, and the fraction in (0, 1] for Fixed and Capped
    std::optional<float> uiScale;                  // UIScaleSettings::userScale, in [kMinUiScale, kMaxUiScale]
    std::optional<std::uint32_t> shadowMapSize;      // the sun's shadow map, texels a side, 16 to 4096
    std::optional<std::uint32_t> lampShadowMapSize;  // the point and spot lamps' maps, the same range
    std::optional<float> shadowDistance;             // how far the sun casts at most, world units, above 0: a cap on the scene's own

    // ---- Audio: a linear gain in [0, 1] by the engine's group name; a game's own groups (DefineGroup) persist by name too. ----
    std::map<std::string, float> volumes;

    // ---- The player's language, as a tag a game maps itself ("en", "sr-Latn"): 1 to 32 of [A-Za-z0-9_-]. ----
    std::optional<std::string> language;

    // ---- The player's controls: the DIFFERENCE from the authored map, in controls.inputmap's format (ExportPlayerControls). ----
    std::optional<InputMap> controls;

    // ---- Accessibility (HU10, core/Accessibility.hpp): each optional, as Video's; the ranges are AccessibilitySettings'. ----
    std::optional<float> textScale;                  // 0.5 to 3
    std::optional<bool> reduceMotion;
    std::optional<float> flashLimit;                 // 0 to 1
    std::optional<bool> highContrast;
    std::optional<ColourVision> colourVision;
    std::optional<bool> captions;
    std::optional<float> captionSize;                // 12 to 96
    std::optional<float> captionBacking;             // 0 to 1
    std::optional<std::vector<std::string>> holdToToggle;   // the actions that are switches (Input::SetToggleActions); empty is "none"

    // ---- A game's own keys, in file order, any JSON. ----
    // A name must be 1 to kMaxNameBytes printable bytes, ASCII or UTF-8, and not one of the engine's (Version, Video, Audio,
    // Language, Controls, Accessibility). False, with `why`, and nothing stored otherwise, and the same when there are kMaxKeptKeys already and
    // the name is not one of them. A name already there is replaced in place.
    bool SetExtra(const std::string& name, Json::Value value, std::string* why = nullptr);
    const Json::Value* Extra(const std::string& name) const;
    bool RemoveExtra(const std::string& name);
    const std::vector<std::pair<std::string, Json::Value>>& Extras() const { return m_extras; }
    static bool IsReservedName(const std::string& name);

    // The `Version` of the document last read (kVersion for a settings made in memory). Save writes the larger of this and kVersion.
    int FileVersion() const { return m_version; }

    // ---- Reading ----
    // Merges the document in `text` into this: a field the document lacks or has wrong keeps what is here, a volume merges by
    // name, an extra by key. False, with report.error and THIS UNTOUCHED, when the text is not an object, not JSON, over
    // kMaxBytes or an object with no member at all ({}: this engine writes a Version into every file, so a document that says nothing
    // was not written by it, and read as settings it would stand as the last good file). The warnings go to report.warnings;
    // report.ok is set. The limits: at most kMaxVolumes names in `volumes` (a name already there is updated at any count, a new one
    // past the limit is left out and said), and at most kMaxKeptKeys keys of a game's own at the top level and unknown keys in each
    // of Video, Video.RenderScale and Audio (the first ones in file order are kept; one warning says the rest were not).
    bool Parse(const std::string& text, LoadReport& report);

    // The file at `path`, merged by Parse. A missing file is source None and not an error (report.ok false, nothing changed);
    // one that is refused is moved aside (UserFile::ReadRecovering) and the .bak is read; neither usable leaves this untouched
    // and says why in report.note. A file over kMaxBytes is not damaged: it is left where it is, whole (report.movedTo stays empty), and the .bak is read. Returns report.ok.
    bool Load(const std::filesystem::path& path, LoadReport& report);

    // ---- Writing ----
    // The document, pretty-printed, in a fixed order. WHAT IS WRITTEN READS BACK WITHOUT A WARNING: a field that is stated and would be
    // refused by Parse (a frame limit of 7, a gain of 2, a NaN scale, a language with a space) is left out and named in `skipped`
    // ("Video.FrameLimit: not 0 (no limit) or ...; not written"), so one bad value from a game's options screen costs that value and
    // not the player's file. False, with `error`, only when something cannot be written so that it reads: an extra nested past the
    // parser's depth, or a document over kMaxBytes even written without a layout (the layout is dropped first, and then the text is the
    // same document on one line). `text` and `skipped` are left as they were when it is false.
    bool Serialize(std::string& text, std::string* error = nullptr, std::vector<std::string>* skipped = nullptr) const;

    // Serialize through UserFile::WriteAtomic with a .bak of the file it replaces, kept only when that file reads as a settings
    // document (a damaged primary never replaces a good backup). A game loads before it saves. A file over kMaxBytes at `path` is first copied
    // whole to <name>.bad-N and then replaced; when it cannot be copied it is not replaced and Save is false. `warning` gets what Serialize left
    // out, what the layer says without failing (a stale temp it could not sweep) and where that copy went.
    bool Save(const std::filesystem::path& path, std::string& error, std::string* warning = nullptr) const;

    // ---- Applying ----
    struct Targets {
        WindowControl* window{nullptr};
        RenderScaleControl* renderScale{nullptr};
        UICanvas::UIScaleSettings* uiScale{nullptr};
        AudioVoiceControl* audio{nullptr};
        ShadowQualityControl* shadowQuality{nullptr};
        Localisation* localisation{nullptr};   // HU4: nullptr (a game with no string tables) says nothing about the language
        bool applyControls{true};   // the controls and the hold-to-toggle actions
        AccessibilitySettings* accessibility{nullptr};   // HU10
        float volumeRampSeconds{0.1f};   // AudioVoiceControl::SetGroupGain's ramp; before the first frame it applies at once
    };

    // Asks each target for what is stated here; a field that is not stated asks for nothing, a target that is not there is
    // reported as skipped. A refused fullscreen mode (a size another monitor had) falls back to the same size at the highest
    // rate the monitor offers it at, then to SetFullscreen(true), as WindowControl.hpp prescribes. Requests are deferred: the
    // window changes at the top of the next frame.
    ApplyReport Apply(const Targets& targets) const;
    // The same through the registry's context: WindowControl*, RenderScaleControl* and AudioEngine*, and the UIScaleSettings
    // and AccessibilitySettings values (each made when absent, and only when something of it is stated).
    ApplyReport Apply(entt::registry& registry) const;

    // What exists BEFORE a window does: width and height (windowed), fullscreen, present and frame limit; fitWindowToMonitor
    // is cleared when the player chose a size, which it would otherwise override. A command-line flag still wins, because the
    // manifest is second in the order flag, manifest, default. The report says what changed.
    ApplyReport ApplyToManifest(GameManifest& manifest) const;

private:
    // Serialize's body, in the layout asked for: `left` gets what was not written.
    bool write(bool pretty, std::string& text, std::string* error, std::vector<std::string>& left) const;

    int m_version{kVersion};
    std::vector<std::pair<std::string, Json::Value>> m_extras;
    // The keys of the engine's own sections this build does not know, kept so that they are written back.
    std::vector<std::pair<std::string, Json::Value>> m_keptVideo;
    std::vector<std::pair<std::string, Json::Value>> m_keptRenderScale;
    std::vector<std::pair<std::string, Json::Value>> m_keptAudio;
    std::vector<std::pair<std::string, Json::Value>> m_keptAccessibility;
};

} // namespace Supersonic

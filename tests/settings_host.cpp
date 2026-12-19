// A host for the checks of S20 (the user-file layer and PlayerSettings) that only a real machine can make: what the cloud box cannot say is
// how a save behaves on Windows (a file held open, a process killed by TerminateProcess, a profile folder with a non-ANSI name) and whether a
// fullscreen mode a player chose is applied by the real window. It is built with the suites and is not one.
//
//   settings_host [engine arguments: --user-data <dir> --window WxH --frames N ...]
//   SUPERSONIC_SETTINGS_HOST_MODE=apply|write|check|slot-write|slot-check     what to do (default apply)
//   SUPERSONIC_SETTINGS_HOST_FILE=<path>                the settings file (default: UserDataFile("SettingsHost", "settings.json"), so --user-data moves it)
//
//   apply   Runs the real SupersonicApp (a window; NOT with --hidden, which drops every window request and says so) with one layer that loads the
//           file, prints the modes the window offers and the desktop's, applies the settings through PlayerSettings::Apply, prints what it asked
//           and what it skipped, and at the 8th frame prints what the window IS and a verdict. Pass --frames 30 (or more) so the run ends by
//           itself, and --scene assets/scenes/MainScene.scene from the repository root: a layer's OnUpdate runs only in Play, which --scene enters.
//           Fullscreen is compared as a flag; a size is compared when the settings state one and the window is where that size is meant (windowed,
//           or fullscreen at a mode the apply report says was requested exactly). Exit 1 on a mismatch. A missing file is a first run: it lists the
//           modes, applies nothing and exits 0.
//   write   No window. Writes a settings document with the `Fullscreen`, `Window` and `Generation` it is given (see below), a padding of
//           PADDING_KB, through PlayerSettings::Save (the .bak kept, the temp unique and synced); with STALL_MS it writes through UserFile::WriteAtomic
//           with the same options and waits STALL_MS after the first half of the bytes, printing `[SettingsHost] HALF <temp>` first, so that a
//           script can kill the process there (Windows: Stop-Process -Force is TerminateProcess; POSIX: kill -9).
//   check   No window. Loads the file as a game would (a refused primary is moved aside and the .bak read), prints where the document came from,
//           its generation, every warning and the folder's listing. Exit 0 when a document was read, 1 when none was.
//
//   slot-write  (S20, round 2) No window. Writes the save slot "host" of a small world (a floor, a crate, the global "generation" = GENERATION) into the folder
//           (SUPERSONIC_SETTINGS_HOST_SLOT_FOLDER, default UserDataFile("SettingsHost", "saves")) through SaveGame::Write with 3 generations (GENERATIONS). With
//           STALL_STEP=<step> (temp-half, rotate-2-3, rotate-1-2, rotated, commit, committed, pruned: the name is given BEFORE the step is done) and STALL_MS it prints `[SettingsHost] STEP <step>` and waits there, so that a
//           script can kill the process (Windows: Stop-Process -Force is TerminateProcess; POSIX: kill -9) in the middle of a rotation.
//   slot-check  (S20, round 2) No window. Lists the folder's slots, reads "host" WITH recovery as Restore would, prints the status, the generation read and the global
//           "generation" it holds, the StateHash of the slot's world read into a registry of its own, and the folder's listing. Exit 0 when the slot was read, 1 when it was not.
//
//   SUPERSONIC_SETTINGS_HOST_SLOT_NAME=<name>  (slot-write, slot-check) the slot's name (default host): "Save" and "save" are two slots on a file system that keeps case and one on one that does not
//   SUPERSONIC_SETTINGS_HOST_GENERATION=<n>    (write) the number written as the extra key "HostGeneration" (default 1); (slot-write) the global "generation"
//   SUPERSONIC_SETTINGS_HOST_PADDING_KB=<n>    (write) a string of n KiB beside it, up to 512, so that a write is long enough to be caught in (default 0)
//   SUPERSONIC_SETTINGS_HOST_STALL_MS=<ms>     (write) the pause after the first half (default 0: none, and Save is used)
//   SUPERSONIC_SETTINGS_HOST_FULLSCREEN=<WxH@HZ|desktop|off>  (write) Video.Fullscreen and the mode, "desktop" is fullscreen at the monitor's own
//   SUPERSONIC_SETTINGS_HOST_WINDOW=<WxH>      (write) Video.WindowWidth and Video.WindowHeight

#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/GlobalState.hpp"
#include "core/LaunchOptions.hpp"
#include "core/PlayerSettings.hpp"
#include "core/SaveGame.hpp"
#include "core/SceneSerializer.hpp"
#include "core/StateHash.hpp"
#include "core/SupersonicApp.hpp"
#include "core/WindowControl.hpp"
#include "platform/ExecutablePath.hpp"
#include "platform/UserFile.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace Supersonic;

// The value of an environment variable, or `fallback` when it is unset or empty. getenv is what MSVC calls unsafe (C4996, an error under /WX, which
// SUPERSONIC_WERROR gives this target), so the Windows branch asks the CRT for a copy, as tests/DeviceFixture.hpp and the other hosts do.
std::string envText(const char* name, const char* fallback) {
#ifdef _WIN32
    std::string out;
    char* text = nullptr;
    size_t length = 0;
    if (_dupenv_s(&text, &length, name) == 0 && text != nullptr) out = text;
    std::free(text);
    return out.empty() ? std::string(fallback) : out;
#else
    const char* value = std::getenv(name);
    return value != nullptr && *value != '\0' ? std::string(value) : std::string(fallback);
#endif
}

std::string setting(const char* suffix, const char* fallback) { return envText((std::string("SUPERSONIC_SETTINGS_HOST_") + suffix).c_str(), fallback); }

// An unsigned decimal number at `at`, which moves past it; false when there is none or it does not fit.
bool takeNumber(const std::string& text, size_t& at, std::uint32_t& out) {
    std::uint64_t value = 0;
    const size_t start = at;
    while (at < text.size() && text[at] >= '0' && text[at] <= '9') {
        value = value * 10 + static_cast<std::uint64_t>(text[at] - '0');
        if (value > 0xFFFFFFFFull) return false;
        ++at;
    }
    out = static_cast<std::uint32_t>(value);
    return at > start;
}

// "1920x1080", and with `refresh` also "2560x1440@144": false when the text is not exactly that.
bool parseSize(const std::string& text, std::uint32_t& width, std::uint32_t& height, std::uint32_t* refresh) {
    size_t at = 0;
    if (!takeNumber(text, at, width) || at >= text.size() || text[at] != 'x') return false;
    ++at;
    if (!takeNumber(text, at, height)) return false;
    if (at == text.size()) return true;
    if (refresh == nullptr || text[at] != '@') return false;
    ++at;
    return takeNumber(text, at, *refresh) && at == text.size();
}

fs::path settingsPath() {
    const std::string chosen = setting("FILE", "");
    if (!chosen.empty()) return fs::path(chosen);
    std::string why;
    const fs::path path = UserDataFile("SettingsHost", "settings.json", &why);
    if (path.empty()) std::cerr << "[SettingsHost] no folder for the settings: " << why << std::endl;
    return path;
}

const char* sourceName(LoadReport::Source source) {
    switch (source) {
    case LoadReport::Source::Primary: return "primary";
    case LoadReport::Source::Backup: return "backup";
    default: return "none";
    }
}

void printLoad(const LoadReport& report) {
    std::cout << "[SettingsHost] load: ok=" << (report.ok ? "yes" : "no") << " source=" << sourceName(report.source)
              << " version=" << report.fileVersion << std::endl;
    if (!report.note.empty()) std::cout << "[SettingsHost] load note: " << report.note << std::endl;
    if (!report.error.empty()) std::cout << "[SettingsHost] load error: " << report.error << std::endl;
    if (!report.movedTo.empty()) std::cout << "[SettingsHost] load moved the refused file to: " << report.movedTo << std::endl;
    for (const std::string& warning : report.warnings) std::cout << "[SettingsHost] load warning: " << warning << std::endl;
}

std::string generationOf(const PlayerSettings& settings) {
    const Json::Value* value = settings.Extra("HostGeneration");
    return value != nullptr && value->IsNumber() ? std::to_string(static_cast<long long>(value->AsNumber())) : std::string("-");
}

// ---- apply -----------------------------------------------------------------------------------------------------------------------------------

class SettingsLayer final : public EngineLayer {
public:
    SettingsLayer(PlayerSettings settings, bool haveFile) : m_settings(std::move(settings)), m_haveFile(haveFile) {}
    const char* Name() const override { return "SettingsHost"; }

    bool Failed() const { return m_failed; }

    void OnAttach(entt::registry& registry) override {
        WindowControl** found = registry.ctx().find<WindowControl*>();
        m_window = found != nullptr ? *found : nullptr;
        if (m_window == nullptr) {
            std::cout << "[SettingsHost] the app published no WindowControl" << std::endl;
            m_failed = true;
            return;
        }
        const DisplayMode desktop = m_window->DesktopMode();
        std::cout << "[SettingsHost] desktop mode: " << desktop.width << "x" << desktop.height << "@" << desktop.refreshRate << std::endl;
        for (const DisplayMode& mode : m_window->DisplayModes()) {
            std::cout << "[SettingsHost] offered mode: " << mode.width << "x" << mode.height << "@" << mode.refreshRate << std::endl;
        }
        std::cout << "[SettingsHost] window now: " << (m_window->IsFullscreen() ? "fullscreen " : "windowed ") << m_window->WindowSize().x << "x"
                  << m_window->WindowSize().y << std::endl;
        if (!m_haveFile) {
            std::cout << "[SettingsHost] no settings file: a first run, nothing is applied." << std::endl;
            return;
        }
        m_report = m_settings.Apply(registry);
        for (const ApplyReport::Item& item : m_report.items) {
            std::cout << "[SettingsHost] apply " << (item.requested ? "asked  " : "skipped") << " " << item.what << ": " << item.detail << std::endl;
        }
        m_applied = true;
    }

    void OnUpdate(entt::registry&, float) override {
        if (++m_frame != kReportFrame || m_window == nullptr) return;
        const bool fullscreen = m_window->IsFullscreen();
        const glm::uvec2 size = m_window->WindowSize();
        std::cout << "[SettingsHost] window at frame " << m_frame << ": " << (fullscreen ? "fullscreen " : "windowed ") << size.x << "x" << size.y
                  << ", desktop " << m_window->DesktopMode().width << "x" << m_window->DesktopMode().height << "@" << m_window->DesktopMode().refreshRate
                  << std::endl;
        if (!m_applied) return;
        bool pass = true;
        if (m_settings.fullscreen.has_value() && fullscreen != *m_settings.fullscreen) {
            std::cout << "[SettingsHost] MISMATCH: Video.Fullscreen is " << (*m_settings.fullscreen ? "true" : "false") << " and the window is "
                      << (fullscreen ? "fullscreen" : "windowed") << std::endl;
            pass = false;
        }
        if (!fullscreen && m_settings.windowSize.has_value() && m_report.Requested("Video.WindowSize") &&
            (size.x != m_settings.windowSize->width || size.y != m_settings.windowSize->height)) {
            std::cout << "[SettingsHost] MISMATCH: Video.WindowSize is " << m_settings.windowSize->width << "x" << m_settings.windowSize->height
                      << " and the window is " << size.x << "x" << size.y << std::endl;
            pass = false;
        }
        if (fullscreen && m_settings.fullscreenSize.has_value() && m_report.Requested("Video.FullscreenMode") &&
            (size.x != m_settings.fullscreenSize->width || size.y != m_settings.fullscreenSize->height)) {
            std::cout << "[SettingsHost] MISMATCH: Video.FullscreenSize is " << m_settings.fullscreenSize->width << "x" << m_settings.fullscreenSize->height
                      << " and the window is " << size.x << "x" << size.y << std::endl;
            pass = false;
        }
        m_failed = !pass;
        std::cout << "[SettingsHost] apply verdict: " << (pass ? "PASS" : "FAIL") << " (" << m_report.RequestedCount() << " asked, "
                  << m_report.SkippedCount() << " skipped; what was not compared: the refresh rate, which the window does not report back)" << std::endl;
    }

private:
    static constexpr int kReportFrame = 8;
    PlayerSettings m_settings;
    bool m_haveFile;
    WindowControl* m_window{nullptr};
    ApplyReport m_report;
    bool m_applied{false};
    bool m_failed{false};
    int m_frame{0};
};

int runApply(const LaunchOptions& options) {
    const fs::path path = settingsPath();
    if (path.empty()) return EXIT_FAILURE;
    PlayerSettings settings;
    LoadReport report;
    const bool haveFile = settings.Load(path, report);
    std::cout << "[SettingsHost] settings file: " << path.string() << std::endl;
    printLoad(report);
    try {
        SupersonicApp app(options);
        auto layer = std::make_unique<SettingsLayer>(std::move(settings), haveFile);
        SettingsLayer* raw = layer.get();
        app.PushLayer(std::move(layer));
        app.Run();
        return raw->Failed() ? EXIT_FAILURE : EXIT_SUCCESS;
    } catch (const std::exception& e) {
        std::cerr << "[Host] " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
}

// ---- write -----------------------------------------------------------------------------------------------------------------------------------

int runWrite() {
    const fs::path path = settingsPath();
    if (path.empty()) return EXIT_FAILURE;

    PlayerSettings settings;
    // The previous file, when there is one, is loaded first: a store loads before it saves, so that its .bak and its unknown keys are what they should be.
    LoadReport before;
    settings.Load(path, before);
    printLoad(before);

    const std::string generation = setting("GENERATION", "1");
    settings.SetExtra("HostGeneration", Json::Value(static_cast<double>(std::atoll(generation.c_str()))));
    const int paddingKb = std::atoi(setting("PADDING_KB", "0").c_str());
    if (paddingKb > 0) settings.SetExtra("HostPadding", Json::Value(std::string(static_cast<size_t>(std::min(paddingKb, 512)) * 1024, 'x')));

    const std::string fullscreen = setting("FULLSCREEN", "");
    if (fullscreen == "off") {
        settings.fullscreen = false;
    } else if (fullscreen == "desktop") {
        settings.fullscreen = true;
        settings.fullscreenSize.reset();
        settings.fullscreenRefresh.reset();
    } else if (!fullscreen.empty()) {
        std::uint32_t w = 0, h = 0, hz = 0;
        if (!parseSize(fullscreen, w, h, &hz)) {
            std::cerr << "[SettingsHost] SUPERSONIC_SETTINGS_HOST_FULLSCREEN is not WxH, WxH@HZ, desktop or off: " << fullscreen << std::endl;
            return EXIT_FAILURE;
        }
        settings.fullscreen = true;
        settings.fullscreenSize = PlayerSettings::Size{w, h};
        settings.fullscreenRefresh = hz;
    }
    const std::string window = setting("WINDOW", "");
    if (!window.empty()) {
        std::uint32_t w = 0, h = 0;
        if (!parseSize(window, w, h, nullptr)) {
            std::cerr << "[SettingsHost] SUPERSONIC_SETTINGS_HOST_WINDOW is not WxH: " << window << std::endl;
            return EXIT_FAILURE;
        }
        settings.windowSize = PlayerSettings::Size{w, h};
    }

    const int stallMs = std::atoi(setting("STALL_MS", "0").c_str());
    if (stallMs <= 0) {
        std::string error, warning;
        if (!settings.Save(path, error, &warning)) {
            std::cout << "[SettingsHost] write failed: " << error << std::endl;
            return EXIT_FAILURE;
        }
        if (!warning.empty()) std::cout << "[SettingsHost] write warning: " << warning << std::endl;
        std::cout << "[SettingsHost] wrote generation " << generation << " to " << path.string() << std::endl;
        return EXIT_SUCCESS;
    }

    // The same bytes and the same options as Save, with the pause a script can kill the process in.
    std::string text, serializeError;
    if (!settings.Serialize(text, &serializeError)) {
        std::cout << "[SettingsHost] write failed: " << serializeError << std::endl;
        return EXIT_FAILURE;
    }
    UserFile::WriteOptions options;
    options.keepBackup = true;
    options.backupIf = [](const std::string& existing) {
        PlayerSettings probe;
        LoadReport ignored;
        return probe.Parse(existing, ignored);
    };
    options.afterFirstHalf = [stallMs](const fs::path& temp) {
        std::cout << "[SettingsHost] HALF " << temp.string() << std::endl;
        std::cout.flush();
        std::this_thread::sleep_for(std::chrono::milliseconds(stallMs));
    };
    const UserFile::WriteResult result = UserFile::WriteAtomic(path, text, options);
    if (!result.ok) {
        std::cout << "[SettingsHost] write failed: " << result.error << std::endl;
        return EXIT_FAILURE;
    }
    if (!result.warning.empty()) std::cout << "[SettingsHost] write warning: " << result.warning << std::endl;
    std::cout << "[SettingsHost] wrote generation " << generation << " to " << path.string() << std::endl;
    return EXIT_SUCCESS;
}

// ---- check -----------------------------------------------------------------------------------------------------------------------------------

int runCheck() {
    const fs::path path = settingsPath();
    if (path.empty()) return EXIT_FAILURE;
    PlayerSettings settings;
    LoadReport report;
    const bool ok = settings.Load(path, report);
    std::cout << "[SettingsHost] settings file: " << path.string() << std::endl;
    printLoad(report);
    std::cout << "[SettingsHost] check: " << (ok ? "a document was read" : "no document was read") << ", generation " << generationOf(settings) << std::endl;
    std::error_code ec;
    std::vector<std::string> names;
    for (fs::directory_iterator it(path.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code sizeError;
        const auto size = it->is_regular_file(sizeError) ? it->file_size(sizeError) : 0;
        names.push_back(it->path().filename().string() + " (" + std::to_string(static_cast<unsigned long long>(size)) + " bytes)");
    }
    for (const std::string& name : names) std::cout << "[SettingsHost] folder holds: " << name << std::endl;
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

// ---- slots (S20, round 2) --------------------------------------------------------------------------------------------------------------------

fs::path slotFolder() {
    const std::string chosen = setting("SLOT_FOLDER", "");
    if (!chosen.empty()) return fs::path(chosen);
    std::string why;
    const fs::path path = SaveGame::SlotFolder("SettingsHost", &why);
    if (path.empty()) std::cerr << "[SettingsHost] no folder for the slots: " << why << std::endl;
    return path;
}

void printFolder(const fs::path& folder) {
    std::error_code ec;
    std::vector<std::string> names;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code sizeError;
        const auto size = it->is_regular_file(sizeError) ? it->file_size(sizeError) : 0;
        names.push_back(it->path().filename().string() + " (" + std::to_string(static_cast<unsigned long long>(size)) + " bytes)");
    }
    std::sort(names.begin(), names.end());
    for (const std::string& name : names) std::cout << "[SettingsHost] folder holds: " << name << std::endl;
}

int runSlotWrite() {
    const fs::path folder = slotFolder();
    if (folder.empty()) return EXIT_FAILURE;
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity floor = registry.create();
    registry.emplace<TagComponent>(floor, TagComponent{"Floor"});
    registry.emplace<TransformComponent>(floor).position = glm::vec3(0.0f, -0.5f, 0.0f);
    EntityIds::Assign(registry, floor);
    const entt::entity crate = registry.create();
    registry.emplace<TagComponent>(crate, TagComponent{"Crate"});
    registry.emplace<TransformComponent>(crate).position = glm::vec3(1.0f, 0.5f, 0.0f);
    EntityIds::Assign(registry, crate);
    const std::string generation = setting("GENERATION", "1");
    GlobalState::Of(registry).SetFloat("generation", static_cast<float>(std::atoll(generation.c_str())));

    SaveGame::WriteOptions options;
    options.slot.name = "Host slot " + generation;
    options.slot.savedAt = static_cast<double>(std::atoll(generation.c_str()));   // the host's own number: the engine reads no clock for it
    options.generations = std::max(1, std::atoi(setting("GENERATIONS", "3").c_str()));
    const std::string stallStep = setting("STALL_STEP", "");
    const int stallMs = std::atoi(setting("STALL_MS", "0").c_str());
    if (!stallStep.empty() && stallMs > 0) {
        options.atStep = [stallStep, stallMs](const std::string& step) {
            if (step != stallStep) return;
            std::cout << "[SettingsHost] STEP " << step << std::endl;
            std::cout.flush();
            std::this_thread::sleep_for(std::chrono::milliseconds(stallMs));
        };
    }
    const SaveGame::WriteResult result = SaveGame::Write(folder, setting("SLOT_NAME", "host"), registry, options);
    if (!result.ok) {
        std::cout << "[SettingsHost] slot write failed: " << result.error << std::endl;
        return EXIT_FAILURE;
    }
    if (!result.warning.empty()) std::cout << "[SettingsHost] slot write warning: " << result.warning << std::endl;
    std::cout << "[SettingsHost] wrote slot generation " << generation << " to " << result.path.string() << " (" << result.generations << " file(s) of the slot, rotated "
              << (result.rotated ? "yes" : "no") << ")" << std::endl;
    return EXIT_SUCCESS;
}

int runSlotCheck() {
    const fs::path folder = slotFolder();
    if (folder.empty()) return EXIT_FAILURE;
    std::cout << "[SettingsHost] slot folder: " << folder.string() << std::endl;
    const SaveGame::ListResult listed = SaveGame::List(folder);
    std::cout << "[SettingsHost] list: " << listed.entries.size() << " entr" << (listed.entries.size() == 1 ? "y" : "ies") << ", truncated=" << (listed.truncated ? "yes" : "no") << std::endl;
    for (const SaveGame::ListEntry& entry : listed.entries) {
        std::cout << "[SettingsHost] list: " << entry.slot << " readable=" << (entry.readable ? "yes" : "no") << " name='" << entry.info.name << "' older=" << entry.olderGenerations;
        if (!entry.readable) std::cout << " reason: " << entry.reason;
        std::cout << std::endl;
    }
    SaveGame::ReadOptions read;
    read.recover = true;
    const SaveGame::ReadResult result = SaveGame::Read(folder, setting("SLOT_NAME", "host"), read);
    static const char* const kStatus[] = {"Ok", "Missing", "Damaged", "TooLarge", "TooNew", "Unreadable"};
    std::cout << "[SettingsHost] read: " << kStatus[static_cast<int>(result.status)] << " generation=" << result.generation << " recovered=" << (result.recovered ? "yes" : "no");
    if (result.ok() && result.envelope.hasGlobals) {
        const Json::Value& floats = result.envelope.globals["Floats"];
        if (floats.Has("generation")) std::cout << " generation-global=" << static_cast<long long>(floats["generation"].AsNumber());
    }
    std::cout << std::endl;
    if (result.ok()) {
        // The slot's world read into a registry of its own, the way Restore's load applies it, and hashed: the number is the same on every machine that reads the same bytes.
        Json::Value snapshot = result.envelope.snapshot;
        snapshot.Set("Globals", result.envelope.hasGlobals ? result.envelope.globals : Json::Value{});
        entt::registry fresh;
        const SerializationResult applied = SceneSerializer::DeserializeSnapshot(fresh, snapshot, true, "slot");
        char hex[32];
        std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(StateHash::Compute(fresh)));
        std::cout << "[SettingsHost] restored hash=" << hex << " (" << (applied.ok ? "applied" : "NOT applied: " + applied.message) << ")" << std::endl;
    }
    if (!result.error.empty()) std::cout << "[SettingsHost] read error: " << result.error << std::endl;
    for (const std::string& warning : result.warnings) std::cout << "[SettingsHost] read warning: " << warning << std::endl;
    printFolder(folder);
    return result.ok() ? EXIT_SUCCESS : EXIT_FAILURE;
}

} // namespace

int main(int argc, char** argv) {
    const auto options = LaunchOptions::Parse(argc, argv);
    if (!options.ok) {
        std::cerr << "[Host] " << options.error << std::endl;
        return EXIT_FAILURE;
    }
    options.ApplyUserDataRoot();
    const std::string mode = setting("MODE", "apply");
    if (mode == "apply") return runApply(options);
    if (mode == "write") return runWrite();
    if (mode == "check") return runCheck();
    if (mode == "slot-write") return runSlotWrite();
    if (mode == "slot-check") return runSlotCheck();
    std::cerr << "[SettingsHost] SUPERSONIC_SETTINGS_HOST_MODE is apply, write, check, slot-write or slot-check, not '" << mode << "'" << std::endl;
    return EXIT_FAILURE;
}

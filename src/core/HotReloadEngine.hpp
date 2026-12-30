#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

#include "core/ScriptPluginApi.h"

namespace Supersonic {

// What a replay that diverged is told when the plugin was loaded `reloads` times after the run started: empty for none.
std::string PluginReloadNote(uint32_t reloads);

// Watches a native script plugin and reloads it when it changes on disk.
//
// The previous implementation had an empty CheckForScriptUpdates body, no file
// watcher, no compiler invocation and no symbol lookup, and nothing anywhere in
// the engine called it - the whole class had zero references.
class HotReloadEngine {
public:
    HotReloadEngine() = default;
    ~HotReloadEngine();

    HotReloadEngine(const HotReloadEngine&) = delete;
    HotReloadEngine& operator=(const HotReloadEngine&) = delete;

    // Sets the plugin to watch. Attempts an immediate load; a missing plugin is
    // not an error, the engine simply runs with built-in scripts only.
    //
    // A load is made from a copy beside the plugin. Where no file can be made
    // there (a game installed where its player may not write, as under Program
    // Files), the plugin is loaded from its own path, as LoadInPlace does, and
    // is not watched.
    void WatchPlugin(const std::filesystem::path& pluginPath);

    // Loads the plugin FROM ITS OWN PATH, for a run that has no window and no one rebuilding the plugin (HU17, C6: the headless host). WatchPlugin
    // copies it to `<stem>.loaded<pid>-<serial><ext>` beside it (staged as `<shadow>.staged`), deletes the copy at unload, and first sweeps the copies
    // that processes which are gone left there: a run that uses it writes into the plugin's folder where it can. The copy
    // exists so that a build can relink the original while a copy is mapped, which matters on Windows and not for a run nobody rebuilds under.
    //
    // This opens the plugin from the path it is given, runs the SAME ABI gate on what dlopen answers (CheckPlugin, through the same function the copying
    // path calls after its copy), registers its scripts the same way, WRITES NOTHING AND DELETES NOTHING, and NEVER WATCHES: Poll does nothing after it,
    // since reloading is the copy this path exists to avoid. On Windows the loaded DLL stays locked for the run, which a headless run accepts. A plugin that
    // is not there is not an error (built-in scripts only, logged); a plugin the gate refuses is logged as an error, once, and is a permanent failure.
    // True when the plugin is loaded.
    bool LoadInPlace(const std::filesystem::path& pluginPath);

    // Cheap: stats the file and reloads only when the write time moved. Call
    // once per frame.
    void Poll();

    bool IsLoaded() const { return m_library != nullptr; }
    const std::string& GetStatus() const { return m_status; }
    const std::filesystem::path& GetPluginPath() const { return m_pluginPath; }
    uint32_t GetReloadCount() const { return m_reloadCount; }

    // How many times a load has been ATTEMPTED, successful or not. A failed attempt
    // copies the whole plugin and opens it, so this is what a retry storm is
    // measured in; a reload count only moves when one works.
    uint32_t GetLoadAttempts() const { return m_loadAttempts; }

    // Forces a reload attempt regardless of timestamps. Returns false when the
    // attempt failed; a locked file is retryable and Poll will try again.
    bool ReloadNow();

    // Whether `filename` is a copy of the plugin `<stem><ext>` that an engine made (or was making: `.staged`), and of which process. A copy is
    // `<stem>.loaded<pid>-<serial><ext>`; the older form `<stem>.loaded<serial><ext>` names no process and gives pid 0. Anything else is not a copy, and the sweep
    // that asks this leaves it alone.
    static bool ParseShadowName(const std::string& filename, const std::string& stem, const std::string& ext, unsigned long long& pid, bool& staged);

    // Why the Windows loader would not take `file` as an image: not a PE file, or one cut short. An empty string when it is a whole one. On Windows every library is
    // checked with this before LoadLibraryW sees it, because the loader can answer such a file (a text file, a DLL a linker had written half of) with a modal
    // "Bad Image" box that stops the process until somebody clicks it. It reads the file's headers and nothing else, on every platform, so a suite can hold it where
    // there is no Windows loader to ask. It does not look at what the image imports or which machine it is for: those are the loader's to refuse.
    static std::string CheckImageFile(const std::filesystem::path& file);

    // Whether a plugin may be loaded, from what its exports said, and if not why: the whole
    // of the version gate as a pure function, so a suite can hold it to every case without
    // loading a library (and without a freshly linked DLL for Smart App Control to block).
    // Each argument is what the plugin answered, or nullopt if it exports no such symbol.
    //
    // In this order, because the first thing wrong is the thing to say:
    //  1. a plugin missing the version or the register symbol is refused, naming EVERY symbol
    //     that is missing - the symbols are what makes it a plugin at all. The minor is named
    //     too wherever the plugin is, or may be, of the engine's major (no version to say
    //     otherwise, or the same major), so a plugin that lacks the minor and the register is
    //     told about both at once; a plugin whose version names another major is not told
    //     about a minor it could not have had;
    //  2. a different MAJOR is refused, naming both numbers. This is before the minor is
    //     looked at, so a plugin of an older major (which never had a minor export) is told
    //     its version is stale and not that a symbol it could not have had is missing;
    //  3. a plugin of this major with NO minor export is refused naming the symbol: reading it
    //     as 0 would accept a plugin built against minor N that merely forgot the export, which
    //     would then call slots past the blocks an older engine built;
    //  4. a plugin built against a HIGHER minor than the engine's is refused, naming both: it
    //     may call a slot the engine lacks;
    //  5. otherwise accepted. A LOWER or equal minor loads, because every block is a prefix of
    //     the engine's (ScriptPluginApi.h, the rules at its top).
    struct PluginVerdict {
        bool accepted{false};
        std::string message;   // why it was refused; empty when accepted
    };
    static PluginVerdict CheckPlugin(std::optional<int> major, std::optional<int> minor,
                                     bool hasRegister,
                                     int engineMajor = SUPERSONIC_SCRIPT_API_VERSION,
                                     int engineMinor = SUPERSONIC_SCRIPT_API_MINOR);

private:
    // Opens and validates a candidate module WITHOUT disturbing the one already
    // loaded, so a failed attempt leaves the running plugin intact.
    bool openPlugin(uint32_t serial, void*& outHandle, SupersonicScriptPluginRegisterFn& outRegister,
                    std::filesystem::path& outShadow);

    // The part of a load that follows opening the library, shared by the copying path and LoadInPlace: the entry points and the version gate. A refusal sets
    // the status, closes the library and makes the failure permanent (the file is the problem, not getting at it); the caller deletes whatever copy it made.
    bool checkOpened(void* handle, SupersonicScriptPluginRegisterFn& outRegister);

    // The part that follows a library that passed: tell the plugin about the host, let it register its scripts, count the load and say so.
    void announceLoaded(SupersonicScriptPluginRegisterFn registerFn);

    void unload();

    // The plugin is shadow-copied before loading so the build system can relink
    // the original while a copy is still mapped. Every copy has a name this process
    // has not opened a library under before (glibc matches loaded libraries by name
    // first), and is deleted when its module is.
    std::filesystem::path shadowPathFor(uint32_t serial) const;

    // Deletes the copies of this plugin that processes which are gone left beside it (ParseShadowName says what a copy is).
    void sweepCopies() const;

    std::filesystem::path m_pluginPath;
    std::string m_status{"no plugin configured"};

    void* m_library{nullptr};
    // The copy m_library was opened from; empty when nothing is loaded.
    std::filesystem::path m_shadowPath;
    std::filesystem::file_time_type m_lastWriteTime{};
    bool m_haveWriteTime{false};
    uint32_t m_reloadCount{0};
    uint32_t m_loadAttempts{0};

    // LoadInPlace was used: nothing is watched, so Poll has nothing to do.
    bool m_inPlace{false};

    // Set by a failed openPlugin when no file can be made where the copy goes, so no retry of the copy can work.
    bool m_noCopyCanBeMade{false};

    // Set by a failed openPlugin when the failure is in the FILE - a missing entry
    // point, a different API version - rather than in getting at it. The same file
    // fails the same way every time, so retrying it is not patience, it is a copy and
    // an open per retry for as long as the game runs.
    bool m_failureIsPermanent{false};

    // A retryable failure (a locked file, a library that will not open) is tried
    // again, but not on every second frame.
    std::chrono::steady_clock::time_point m_nextRetry{};

    // Debounce: a linker writes its output in passes, so the timestamp and size
    // must hold steady across two polls before the file is considered complete.
    bool m_pendingSeen{false};
    std::filesystem::file_time_type m_pendingWriteTime{};
    uintmax_t m_pendingSize{0};

    // A reload stays pending until it succeeds, and its failure is reported
    // once rather than every frame the file remains locked.
    bool m_reloadPending{false};
    bool m_reportedFailure{false};
};

} // namespace Supersonic

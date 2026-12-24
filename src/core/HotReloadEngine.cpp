#include "core/HotReloadEngine.hpp"
#include "core/Log.hpp"
#include "core/ScriptRegistry.hpp"
#include "core/ScriptPluginApi.h"

#include <atomic>
#include <iostream>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace fs = std::filesystem;

namespace Supersonic {

namespace {

// How a path is printed, in a status or a log line: its UTF-8 bytes. NOT path::string(), which under MSVC converts through the ANSI code page and THROWS for a
// character outside it, and not the path streamed into a line, which quotes it. On Linux a path is bytes and this is what was printed before.
std::string displayPath(const fs::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(utf8.begin(), utf8.end());
}

// The path stays a std::filesystem::path all the way to the loader: on Windows it is wide there, so a folder outside the ANSI code page is not lost on the way.
void* openLibrary(const fs::path& path) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(LoadLibraryW(path.c_str()));
#else
    return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
}

void closeLibrary(void* handle) {
#if defined(_WIN32)
    FreeLibrary(reinterpret_cast<HMODULE>(handle));
#else
    dlclose(handle);
#endif
}

void* findSymbol(void* handle, const char* name) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(handle), name));
#else
    return dlsym(handle, name);
#endif
}

std::string lastLibraryError() {
#if defined(_WIN32)
    return "OS error " + std::to_string(static_cast<unsigned long>(GetLastError()));
#else
    const char* err = dlerror();
    return err ? std::string(err) : std::string("unknown");
#endif
}

// Trampoline the plugin calls to announce a script.
void registerScriptThunk(void* /*opaque*/, const char* name, SupersonicScriptUpdateFn update) {
    if (!name || !update) return;
    ScriptRegistry::Get().Register(name, update, ScriptRegistry::Origin::Plugin);
}

} // namespace

namespace {

// How long a retryable failure waits. Frames are ~16 ms and a build tool that still
// has the plugin open lets go in well under a second, so this loses nothing a person
// can see - and a copy and a dlopen every second frame was the alternative.
constexpr std::chrono::milliseconds kRetryInterval{250};

} // namespace

// Process-wide, not per engine: a suite builds several engines in one process, and
// the property below is about the process.
std::atomic<uint32_t> g_shadowSerial{0};

HotReloadEngine::~HotReloadEngine() {
    unload();
}

// A name this process has never opened a library under.
//
// glibc decides whether dlopen needs to map anything by walking the libraries it
// already holds and comparing NAMES, and only then looking at the file. A library
// that dlclose could not unmap - any with a STB_GNU_UNIQUE symbol, which every C++
// plugin with a template static or an inline-function static has - stays in that
// list under the name it was opened with. A reload that opened the same path again,
// whatever the file now holds, was handed the old image back, and the engine
// reported "loaded (reload #N)" while running the code it had before. Two names
// alternated, as they used to be, are reused every second reload; a serial is not.
// The packager skips anything whose stem contains ".loaded", which this keeps.
std::filesystem::path HotReloadEngine::shadowPathFor(uint32_t serial) const {
    // Built with path operations only: a stem outside the ANSI code page stays as it is.
    fs::path name = m_pluginPath.stem();
    name += ".loaded" + std::to_string(serial);
    name += m_pluginPath.extension();
    return m_pluginPath.parent_path() / name;
}

void HotReloadEngine::WatchPlugin(const fs::path& pluginPath) {
    m_pluginPath = pluginPath;

    std::error_code ec;
    if (!fs::exists(m_pluginPath, ec)) {
        m_status = "plugin not present (" + displayPath(m_pluginPath) + "); built-in scripts only";
        SUPERSONIC_LOG_INFO("HotReload") << m_status << "." << std::endl;
        return;
    }

    if (ReloadNow()) {
        m_lastWriteTime = fs::last_write_time(m_pluginPath, ec);
        m_haveWriteTime = !ec;
    } else if (m_failureIsPermanent) {
        // Seen, and wrong. Poll should wait for the file to change rather than
        // meet this same write time as news and try it a second time.
        m_lastWriteTime = fs::last_write_time(m_pluginPath, ec);
        m_haveWriteTime = !ec;

        // And SAID, here, because Poll never will: it reports a failure only for a file it saw
        // change, and it has just been told that this write time is not news. This is the path
        // of every game started beside a plugin built against another major - the case the
        // version bump exists for - and in a packaged game there is no Statistics panel to show
        // the status, so without this line a stale GameScripts means missing scripts and
        // silence. A RETRYABLE failure at launch needs nothing here: it leaves no write time
        // behind, so Poll treats the file as new and reports it itself, once.
        SUPERSONIC_LOG_ERROR("HotReload") << m_status << std::endl;
    }
}

bool HotReloadEngine::LoadInPlace(const fs::path& pluginPath) {
    m_pluginPath = pluginPath;
    m_inPlace = true;

    std::error_code ec;
    if (!fs::exists(m_pluginPath, ec)) {
        m_status = "plugin not present (" + displayPath(m_pluginPath) + "); built-in scripts only";
        SUPERSONIC_LOG_INFO("HotReload") << m_status << "." << std::endl;
        return false;
    }

    ++m_loadAttempts;
    m_failureIsPermanent = false;

    // From the plugin's own path: no copy, so nothing here is written and there is nothing to delete if it does not load.
    void* handle = openLibrary(m_pluginPath);
    if (!handle) {
        m_status = "failed to load " + displayPath(m_pluginPath) + ": " + lastLibraryError();
        SUPERSONIC_LOG_ERROR("HotReload") << m_status << std::endl;
        return false;
    }
    SupersonicScriptPluginRegisterFn registerFn = nullptr;
    if (!checkOpened(handle, registerFn)) {
        // Nothing polls, so nothing else would ever say it: the status is the only account of why a run has no plugin scripts.
        SUPERSONIC_LOG_ERROR("HotReload") << m_status << std::endl;
        return false;
    }

    // A second call replaces the first plugin; a first one has nothing to unload (and must not unregister scripts a caller registered as plugin-origin before).
    if (m_library) unload();
    m_library = handle;
    // m_shadowPath stays empty: unload() deletes the copy a module was opened from, and this module has none.
    announceLoaded(registerFn);
    return true;
}

void HotReloadEngine::Poll() {
    // A plugin opened in place is not watched: the copy a reload needs is what LoadInPlace exists to avoid.
    if (m_pluginPath.empty() || m_inPlace) return;

    std::error_code ec;
    const auto writeTime = fs::last_write_time(m_pluginPath, ec);
    if (ec) return; // mid-build, or the file went away; try again next frame

    const auto size = fs::file_size(m_pluginPath, ec);
    if (ec || size == 0) return;

    if (!m_haveWriteTime || writeTime != m_lastWriteTime) {
        // A linker writes its output in several passes, so a changed timestamp
        // does not mean the file is finished. Wait until timestamp and size hold
        // steady across two polls before touching it.
        if (!m_pendingSeen || writeTime != m_pendingWriteTime || size != m_pendingSize) {
            m_pendingSeen = true;
            m_pendingWriteTime = writeTime;
            m_pendingSize = size;
            return;
        }

        if (!m_reloadPending) {
            SUPERSONIC_LOG_INFO("HotReload") << "Detected change in " << displayPath(m_pluginPath) << "; reloading." << std::endl;
            m_reloadPending = true;
            m_reportedFailure = false;
        }
        m_pendingSeen = false;
    }

    if (!m_reloadPending) return;

    // A failed attempt waits before the next: see kRetryInterval.
    if (std::chrono::steady_clock::now() < m_nextRetry) return;

    // Retry until it succeeds: a build tool can hold the file open for a moment
    // after its final write, and that is not a reason to give up. The previously
    // loaded plugin stays live and working throughout.
    if (ReloadNow()) {
        m_lastWriteTime = writeTime;
        m_haveWriteTime = true;
        m_reloadPending = false;
        return;
    }

    if (!m_reportedFailure) {
        // Once per reload attempt, not once per frame.
        SUPERSONIC_LOG_ERROR("HotReload") << m_status << std::endl;
        m_reportedFailure = true;
    }

    if (m_failureIsPermanent) {
        // The file is the problem, not getting at it, so it will fail the same way
        // until it is replaced. Record that this write time has been seen - exactly
        // as a success does - and nothing more happens until the next one. The
        // running plugin, if there is one, stays live.
        m_lastWriteTime = writeTime;
        m_haveWriteTime = true;
        m_reloadPending = false;
    } else {
        m_nextRetry = std::chrono::steady_clock::now() + kRetryInterval;
    }
}

bool HotReloadEngine::ReloadNow() {
    if (m_pluginPath.empty()) return false;
    ++m_loadAttempts;
    m_failureIsPermanent = false;

    // Open the NEW module before tearing down the old one.
    //
    // Unloading first meant every failed retry left the plugin's scripts
    // unregistered for as long as the file stayed locked, so entities using
    // them silently fell back to nothing in the meantime.
    void* newHandle = nullptr;
    SupersonicScriptPluginRegisterFn registerFn = nullptr;
    fs::path newShadow;

    if (!openPlugin(++g_shadowSerial, newHandle, registerFn, newShadow)) {
        return false; // m_status explains why; the old plugin is still live
    }

    // Only now is it safe to drop the previous module and its function pointers -
    // and its copy: unload() deletes the file the OLD module was opened from.
    unload();

    m_library = newHandle;
    m_shadowPath = newShadow;

    announceLoaded(registerFn);
    return true;
}

// Tell the plugin about the host, let it register its scripts, count the load and say so: what follows a module that was opened and passed the gate, whether
// it was opened from its shadow copy (ReloadNow) or from its own path (LoadInPlace).
void HotReloadEngine::announceLoaded(SupersonicScriptPluginRegisterFn registerFn) {
    SupersonicScriptHost host{};
    host.apiVersion = SUPERSONIC_SCRIPT_API_VERSION;
    host.apiMinor = SUPERSONIC_SCRIPT_API_MINOR;
    host.opaque = this;
    host.registerScript = &registerScriptThunk;
    registerFn(&host);

    ++m_reloadCount;
    m_status = "loaded " + displayPath(m_pluginPath.filename()) + " with " +
               std::to_string(ScriptRegistry::Get().PluginScriptCount()) + " script(s)";
    SUPERSONIC_LOG_INFO("HotReload") << m_status << " (reload #" << m_reloadCount << ")." << std::endl;
}

bool HotReloadEngine::openPlugin(uint32_t serial, void*& outHandle,
                                 SupersonicScriptPluginRegisterFn& outRegister,
                                 fs::path& outShadow) {
    std::error_code ec;

    if (!fs::exists(m_pluginPath, ec)) {
        m_status = "plugin not found: " + displayPath(m_pluginPath);
        return false;
    }

    // Copy before loading. On Windows a mapped DLL is locked, so rebuilding the
    // plugin would fail while the engine is running; loading a private copy
    // leaves the build output free to be replaced.
    //
    // Under a name never used before in this process (see shadowPathFor), so a
    // library the loader could not unmap is never matched by name against the
    // new one - and never overwritten in place either: the copy used to land on
    // top of the file the module from two reloads ago was mapped from, which on
    // Linux (a STB_GNU_UNIQUE plugin survives dlclose) wrote into a mapped image.
    // Staged and renamed, so a copy that dies part-way is never a file a later
    // load could open half written.
    const fs::path shadow = shadowPathFor(serial);
    fs::path staged = shadow;
    staged += ".staged";
    fs::remove(staged, ec);
    ec.clear();
    fs::copy_file(m_pluginPath, staged, fs::copy_options::overwrite_existing, ec);
    if (!ec) fs::rename(staged, shadow, ec);
    if (ec) {
        fs::remove(staged, ec);
        m_status = "plugin is still locked by another process; will retry";
        return false;
    }

    // From here the copy is ours to delete if this load does not become the live
    // one. Unlinking a file that is still mapped is harmless on Linux, and on
    // Windows the module is closed first, so the delete is of an unmapped file.
    const auto discard = [&shadow]() {
        std::error_code removeError;
        fs::remove(shadow, removeError);
    };

    void* handle = openLibrary(shadow);
    if (!handle) {
        m_status = "failed to load " + displayPath(shadow) + ": " + lastLibraryError();
        discard();
        return false;
    }

    SupersonicScriptPluginRegisterFn registerFn = nullptr;
    if (!checkOpened(handle, registerFn)) {
        discard();
        return false;
    }

    outHandle = handle;
    outRegister = registerFn;
    outShadow = shadow;
    return true;
}

bool HotReloadEngine::checkOpened(void* handle, SupersonicScriptPluginRegisterFn& outRegister) {
    auto versionFn = reinterpret_cast<SupersonicScriptPluginVersionFn>(
        findSymbol(handle, SUPERSONIC_SCRIPT_PLUGIN_VERSION_SYMBOL));
    auto minorFn = reinterpret_cast<SupersonicScriptPluginMinorFn>(
        findSymbol(handle, SUPERSONIC_SCRIPT_PLUGIN_MINOR_SYMBOL));
    auto registerFn = reinterpret_cast<SupersonicScriptPluginRegisterFn>(
        findSymbol(handle, SUPERSONIC_SCRIPT_PLUGIN_REGISTER_SYMBOL));

    // What the plugin said, and nothing the gate has to guess at. Each export is called only
    // if it exists; CheckPlugin decides what a missing one means.
    std::optional<int> pluginMajor;
    std::optional<int> pluginMinor;
    if (versionFn) pluginMajor = versionFn();
    if (minorFn) pluginMinor = minorFn();

    const PluginVerdict verdict = CheckPlugin(pluginMajor, pluginMinor, registerFn != nullptr);
    if (!verdict.accepted) {
        // A stale plugin built against a different context layout would otherwise scribble
        // over the wrong fields. The file is the problem, not getting at it, so this is not
        // retried until the file changes.
        m_status = verdict.message;
        closeLibrary(handle);
        m_failureIsPermanent = true;
        return false;
    }

    outRegister = registerFn;
    return true;
}

HotReloadEngine::PluginVerdict HotReloadEngine::CheckPlugin(std::optional<int> major,
                                                            std::optional<int> minor,
                                                            bool hasRegister,
                                                            int engineMajor, int engineMinor) {
    const auto refuse = [](std::string message) {
        PluginVerdict verdict;
        verdict.accepted = false;
        verdict.message = std::move(message);
        return verdict;
    };
    const std::string engineVersion = std::to_string(engineMajor) + "." + std::to_string(engineMinor);

    // 1. Without these it is not a plugin. Every missing one is named, because a plugin that
    // lacks the version is one this engine cannot judge, and one that lacks several was most
    // likely not built from the header at all. The minor counts as missing wherever the plugin
    // is, or may be, of the major that requires it: with no version to say otherwise, and for a
    // plugin of this major. Not for one whose version names an older major, which never had a
    // minor to export and is told its version is stale in step 2 instead.
    if (!major || !hasRegister) {
        std::string missing;
        const auto add = [&missing](const char* symbol) {
            if (!missing.empty()) missing += ", ";
            missing += symbol;
        };
        if (!major) add(SUPERSONIC_SCRIPT_PLUGIN_VERSION_SYMBOL);
        if (!minor && (!major || *major == engineMajor)) add(SUPERSONIC_SCRIPT_PLUGIN_MINOR_SYMBOL);
        if (!hasRegister) add(SUPERSONIC_SCRIPT_PLUGIN_REGISTER_SYMBOL);
        return refuse("plugin is missing " + missing + "; it must export the three entry points the header names");
    }

    // 2. A different major is a different layout.
    if (*major != engineMajor) {
        return refuse("plugin API version " + std::to_string(*major) +
                      " does not match engine version " + std::to_string(engineMajor) +
                      "; rebuild the plugin against this engine's header");
    }

    // 3. From 14 the minor is required, so that a plugin that forgot the export fails loudly
    // here instead of being taken for one that knows no more than 14.0.
    if (!minor) {
        return refuse(std::string("plugin is missing ") + SUPERSONIC_SCRIPT_PLUGIN_MINOR_SYMBOL +
                      ", which every plugin of API " + std::to_string(engineMajor) +
                      " must export; define it with SUPERSONIC_SCRIPT_PLUGIN_EXPORTS and rebuild");
    }
    if (*minor < 0) {
        return refuse("plugin API minor " + std::to_string(*minor) + " is not a minor version; rebuild the plugin");
    }

    // 4. Built against a header with slots this engine does not have.
    if (*minor > engineMinor) {
        return refuse("plugin API " + std::to_string(*major) + "." + std::to_string(*minor) +
                      " is newer than the engine's " + engineVersion +
                      ": it may call a slot this engine does not have; rebuild the plugin against"
                      " this engine's header, or update the engine");
    }

    PluginVerdict accepted;
    accepted.accepted = true;
    return accepted;
}

void HotReloadEngine::unload() {
    // Order matters: the registry holds function pointers into this module, so
    // they must go before the module does.
    //
    // And only for a module THIS engine opened (S26 review): the registry is the process's, and an engine that opened nothing - a SimulationHost whose constructor
    // threw for other input bindings, one beside a live host, an engine that was never asked to load - owns none of the pointers in it. It used to unregister every
    // plugin script of the process all the same, which took the live host's world's scripts with it.
    if (m_library) {
        ScriptRegistry::Get().UnregisterPluginScripts();
        closeLibrary(m_library);
        m_library = nullptr;
    }

    // The copy the closed module was opened from. Two of them used to sit beside
    // the plugin for ever; now one does, while it is loaded. A failure to delete
    // (Windows keeping a module mapped a moment longer) is not worth reporting:
    // the next load is under a different name, and the packager skips ".loaded".
    if (!m_shadowPath.empty()) {
        std::error_code ec;
        fs::remove(m_shadowPath, ec);
        m_shadowPath.clear();
    }
}

} // namespace Supersonic

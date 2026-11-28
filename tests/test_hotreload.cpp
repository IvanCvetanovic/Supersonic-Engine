// Hot reload of the script plugin: what the engine does with a plugin that cannot
// work.
//
// HotReloadEngine had no suite. The case that matters is the one a person hits while
// iterating on a plugin: they build something that loads but is wrong - the wrong API
// version, a missing entry point - and the engine has to say so ONCE and then wait to
// be given a different file, not copy and re-open the broken one every other frame
// for as long as the game runs.
//
// The "plugin" here is a real shared library that is not a plugin: hotreload_stub,
// built beside this suite (tests/CMakeLists.txt hands its path over as
// SUPERSONIC_TEST_STUB_LIBRARY). It loads fine and has none of the entry points,
// which is exactly a plugin that fails for a reason no retry will cure.
//
// A system library stood in before - the maths library, or kernel32 on Windows -
// and that was wrong on Windows: the engine loads a COPY of the file, and a second
// kernel32 initialising in one process is unsupported and crashed the suite. The
// fallback below is kept for a build of this file without the definition. Not a
// function the sanitizers intercept, for the fallback: under ASan the address of
// printf is inside libasan, and loading a second copy of the sanitizer runtime
// aborts the process ("Shadow memory range interleaves with an existing memory
// mapping").

#include "TestHarness.hpp"
#include "core/Components.hpp"
#include "core/HotReloadEngine.hpp"
#include "core/Log.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptPluginApi.h"
#include "core/ScriptRegistry.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <initializer_list>
#include <string>

#if !defined(SUPERSONIC_TEST_STUB_LIBRARY)
#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#endif

using namespace Supersonic;
namespace fs = std::filesystem;

namespace {

// The path of some shared library on this machine that is not a script plugin, or
// empty if there is no way to find one.
std::string aSharedLibraryThatIsNotAPlugin() {
#if defined(SUPERSONIC_TEST_STUB_LIBRARY)
    return SUPERSONIC_TEST_STUB_LIBRARY;
#elif defined(_WIN32)
    char buffer[MAX_PATH] = {0};
    const HMODULE module = GetModuleHandleA("kernel32.dll");
    if (!module || GetModuleFileNameA(module, buffer, MAX_PATH) == 0) return {};
    return buffer;
#else
    double (*const cosine)(double) = &std::cos;
    Dl_info info{};
    if (dladdr(reinterpret_cast<void*>(cosine), &info) == 0 || !info.dli_fname) return {};
    return info.dli_fname;
#endif
}

fs::path scratch() {
    const fs::path dir = fs::temp_directory_path() / "supersonic-test-hotreload";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

// A copy of that library under a name of our own, so the test owns the file it
// touches the timestamp of. Empty if it cannot be made.
std::string aBrokenPlugin(const char* name) {
    const std::string source = aSharedLibraryThatIsNotAPlugin();
    if (source.empty()) return {};
    const fs::path target = scratch() / name;
    std::error_code ec;
    fs::copy_file(source, target, fs::copy_options::overwrite_existing, ec);
    return ec ? std::string{} : target.string();
}

} // namespace

static void testABrokenPluginIsTriedOnceAndNotEveryOtherFrame() {
    const std::string plugin = aBrokenPlugin("broken_plugin.so");
    if (plugin.empty()) {
        CHECK_MSG(true, "no shared library to stand in for a plugin on this machine");
        return;
    }

    HotReloadEngine engine;
    engine.WatchPlugin(plugin);
    CHECK_MSG(!engine.IsLoaded(), "a library with no plugin entry points is not loaded");
    CHECK_MSG(engine.GetLoadAttempts() == 1, "and the first attempt is the watch itself");
    CHECK_MSG(engine.GetStatus().find("missing") != std::string::npos,
              "the status says what is wrong: " + engine.GetStatus());

    // A game runs for thousands of frames after this. The file is not going to
    // change, and neither will the answer.
    for (int frame = 0; frame < 200; ++frame) engine.Poll();

    CHECK_MSG(engine.GetLoadAttempts() <= 2,
              "200 frames with the same broken file is not 100 more copies and loads (attempts: " +
                  std::to_string(engine.GetLoadAttempts()) + ")");
    CHECK(!engine.IsLoaded());
}

static void testABrokenPluginThatChangesIsTriedAgain() {
    const std::string plugin = aBrokenPlugin("changing_plugin.so");
    if (plugin.empty()) {
        CHECK_MSG(true, "no shared library to stand in for a plugin on this machine");
        return;
    }

    HotReloadEngine engine;
    engine.WatchPlugin(plugin);
    for (int frame = 0; frame < 50; ++frame) engine.Poll();
    const uint32_t before = engine.GetLoadAttempts();

    // Rebuilding the plugin is a new write time. That IS a reason to look again.
    std::error_code ec;
    fs::last_write_time(plugin, fs::file_time_type::clock::now() + std::chrono::seconds(30), ec);
    CHECK_MSG(!ec, "the test can move the file's write time");
    for (int frame = 0; frame < 50; ++frame) engine.Poll();

    CHECK_MSG(engine.GetLoadAttempts() > before,
              "a new write time is tried, so fixing the plugin does not need a restart");
    CHECK_MSG(engine.GetLoadAttempts() <= before + 2,
              "and once, not on every frame after it (attempts: " +
                  std::to_string(engine.GetLoadAttempts()) + ")");
}

static void testACopyThatIsNotKeptIsNotLeftBehind() {
    // Every load is made from a private copy beside the plugin, and a load that
    // fails left its copy there: with two reused names that was two files for
    // ever, and with a name per load it would be one more for every failed
    // attempt - a plugin that cannot work, polled for a day, a file per rebuild.
    // A copy is deleted when the module it was opened for is not kept.
    const std::string plugin = aBrokenPlugin("tidy_plugin.so");
    if (plugin.empty()) {
        CHECK_MSG(true, "no shared library to stand in for a plugin on this machine");
        return;
    }

    const auto copiesBesidePlugin = [&]() {
        size_t found = 0;
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(fs::path(plugin).parent_path(), ec)) {
            const std::string stem = entry.path().stem().string();
            if (stem.rfind("tidy_plugin.loaded", 0) == 0) ++found;
        }
        return found;
    };

    HotReloadEngine engine;
    engine.WatchPlugin(plugin);
    CHECK(!engine.IsLoaded());
    for (int attempt = 0; attempt < 5; ++attempt) engine.ReloadNow();
    CHECK_MSG(engine.GetLoadAttempts() >= 6, "the attempts were made");
    CHECK_EQ(copiesBesidePlugin(), size_t{0});
}

static void testAMissingPluginIsNotAnError() {
    HotReloadEngine engine;
    engine.WatchPlugin((scratch() / "no_such_plugin.so").string());
    for (int frame = 0; frame < 20; ++frame) engine.Poll();
    CHECK_MSG(engine.GetLoadAttempts() == 0, "a plugin that is not there is never loaded");
    CHECK(!engine.IsLoaded());
}

// --- real plugins, and the version gate in front of them -----------------------------
//
// The cases above load a library that is not a plugin at all. These load libraries that ARE
// plugins - built from tests/hotreload_plugin.cpp with nothing but the ABI header, as a game's
// plugin is - so the gate runs against what dlopen and dlsym really answer: a plugin of the
// last major, one that forgot its minor, one from a newer header, and one that fits.

namespace {

// A copy of a built test plugin under a name of our own, in the scratch directory: the engine
// writes its shadow copies beside the plugin it is given, and the build tree is not the place.
std::string copyOfPlugin(const char* built, const char* name) {
    const fs::path target = scratch() / name;
    std::error_code ec;
    fs::copy_file(built, target, fs::copy_options::overwrite_existing, ec);
    return ec ? std::string{} : target.string();
}

bool mentions(const std::string& text, const std::string& needle) {
    return text.find(needle) != std::string::npos;
}

} // namespace

static void testAPluginBuiltAgainstTheOldMajorIsRefusedNamingBothVersions() {
    // THE CASE THE MAJOR BUMP EXISTS FOR. A plugin built against 13 has an entity as 32 bits and
    // a context whose entityId sits at 44; loaded into an engine that fills 64 bits at 48 it
    // would read the wrong field on every call. It must not load, and it must say why.
    const std::string plugin = copyOfPlugin(SUPERSONIC_TEST_PLUGIN_OLD, "old_major_plugin.so");
    CHECK_MSG(!plugin.empty(), "the old-major test plugin was built and can be copied");
    if (plugin.empty()) return;

    HotReloadEngine engine;
    engine.WatchPlugin(plugin);
    CHECK_MSG(!engine.IsLoaded(), "a plugin of version 13 is not loaded by an engine of version 14");
    CHECK_MSG(mentions(engine.GetStatus(), "13") && mentions(engine.GetStatus(), "14"),
              "the status names both versions: " + engine.GetStatus());
    CHECK_MSG(mentions(engine.GetStatus(), "rebuild"), "and says what to do: " + engine.GetStatus());
    CHECK_MSG(ScriptRegistry::Get().Find("HotReloadProbeScript") == nullptr,
              "nothing of it was registered: its register function never ran");

    // A refusal is permanent: the file will say the same thing every time, so it is not retried.
    for (int frame = 0; frame < 200; ++frame) engine.Poll();
    CHECK_MSG(engine.GetLoadAttempts() <= 2,
              "200 frames with the same refused plugin is not 100 more loads (attempts: " +
                  std::to_string(engine.GetLoadAttempts()) + ")");
}

static void testAPluginWithoutAMinorOrWithANewerOneIsRefused() {
    const std::string noMinor = copyOfPlugin(SUPERSONIC_TEST_PLUGIN_NO_MINOR, "no_minor_plugin.so");
    const std::string newer = copyOfPlugin(SUPERSONIC_TEST_PLUGIN_NEWER, "newer_minor_plugin.so");
    CHECK_MSG(!noMinor.empty() && !newer.empty(), "the test plugins were built and can be copied");
    if (noMinor.empty() || newer.empty()) return;

    {
        HotReloadEngine engine;
        engine.WatchPlugin(noMinor);
        CHECK_MSG(!engine.IsLoaded(), "a plugin of this major with no minor export is refused, not read as minor 0");
        CHECK_MSG(mentions(engine.GetStatus(), "SupersonicScriptPluginMinor"),
                  "and the refusal names the symbol: " + engine.GetStatus());
    }
    {
        HotReloadEngine engine;
        engine.WatchPlugin(newer);
        CHECK_MSG(!engine.IsLoaded(), "a plugin built against a newer minor may call a slot this engine lacks");
        CHECK_MSG(mentions(engine.GetStatus(), "14.99") &&
                      mentions(engine.GetStatus(), std::to_string(SUPERSONIC_SCRIPT_API_VERSION) + "." +
                                                       std::to_string(SUPERSONIC_SCRIPT_API_MINOR)),
                  "naming both: " + engine.GetStatus());
    }
    CHECK(ScriptRegistry::Get().Find("HotReloadProbeScript") == nullptr);
}

static void testAPluginOfThisVersionLoadsAndItsScriptSeesTheLayoutItWasBuiltWith() {
    const std::string plugin = copyOfPlugin(SUPERSONIC_TEST_PLUGIN_GOOD, "good_plugin.so");
    CHECK_MSG(!plugin.empty(), "the test plugin was built and can be copied");
    if (plugin.empty()) return;

    {
        HotReloadEngine engine;
        engine.WatchPlugin(plugin);
        CHECK_MSG(engine.IsLoaded(), "a plugin of this version loads: " + engine.GetStatus());
        CHECK_MSG(ScriptRegistry::Get().Find("HotReloadProbeScript") != nullptr, "and registers its script");

        // Run its script through the real engine pass, across the real library boundary.
        entt::registry registry;
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        registry.emplace<ScriptComponent>(entity).scriptName = "HotReloadProbeScript";
        ScriptEngine::Update(registry, 1.0f / 60.0f);

        const SupersonicEntity token = ScriptEngine::TokenOf(registry, entity);
        const auto& transform = registry.get<TransformComponent>(entity);
        CHECK_MSG(token > 0xFFFFFFFFull, "the entity the script was handed is wider than 32 bits");
        CHECK_MSG(transform.position.x == static_cast<float>(token & 0xFFFFFFu),
                  "its 64-bit entityId, read across the boundary, is the engine's token");
        CHECK_MSG(transform.position.y == static_cast<float>(token >> 53), "including the generation");
        CHECK_MSG(transform.position.z == static_cast<float>(SUPERSONIC_SCRIPT_API_MINOR) + 0.5f,
                  "the host told it the minor");
        CHECK_MSG(transform.rotation.x == 1.0f,
                  "a call through the last slot of the world block, with its own token, answers yes");
    }
    CHECK_MSG(ScriptRegistry::Get().Find("HotReloadProbeScript") == nullptr,
              "unloading takes the plugin's scripts with it");
}

static void testARefusedReloadLeavesTheRunningPluginAlone() {
    // The plugin is rebuilt against the wrong version while the engine is running: the one
    // that works must keep working. (The new module is opened before the old one is let go.)
    const std::string plugin = copyOfPlugin(SUPERSONIC_TEST_PLUGIN_GOOD, "swap_plugin.so");
    const std::string stale = copyOfPlugin(SUPERSONIC_TEST_PLUGIN_OLD, "swap_stale_plugin.so");
    CHECK_MSG(!plugin.empty() && !stale.empty(), "the test plugins were built and can be copied");
    if (plugin.empty() || stale.empty()) return;

    HotReloadEngine engine;
    engine.WatchPlugin(plugin);
    CHECK_MSG(engine.IsLoaded(), "the good plugin is loaded first: " + engine.GetStatus());

    std::error_code ec;
    fs::copy_file(stale, plugin, fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "the test can overwrite the watched file");
    fs::last_write_time(plugin, fs::file_time_type::clock::now() + std::chrono::seconds(30), ec);
    for (int frame = 0; frame < 50; ++frame) engine.Poll();

    CHECK_MSG(engine.IsLoaded(), "the plugin that worked is still the live one");
    CHECK_MSG(ScriptRegistry::Get().Find("HotReloadProbeScript") != nullptr, "and its script is still registered");
    CHECK_MSG(mentions(engine.GetStatus(), "13") && mentions(engine.GetStatus(), "14"),
              "while the refusal is what the status says: " + engine.GetStatus());
}

namespace {

// The engine's error lines in the HotReload category that mention every one of `needles`.
size_t hotReloadErrors(std::initializer_list<const char*> needles) {
    size_t found = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level != Log::Level::Error || entry.category != "HotReload") continue;
        bool all = true;
        for (const char* needle : needles) all = all && mentions(entry.message, needle);
        if (all) ++found;
    }
    return found;
}

} // namespace

static void testAPluginRefusedAtLaunchIsReportedInTheLogOnce() {
    // THE PATH EVERY USER WITH A PRE-14 GameScripts TAKES AFTER THE BUMP. The refusal used to be
    // logged only by Poll, which sees a file that CHANGED while the engine runs; WatchPlugin, the
    // launch path, stored the message as the status and said nothing. In a packaged game there is
    // no Statistics panel to show a status, so a game started beside a stale plugin simply had no
    // scripts and no line saying why.
    const std::string stale = copyOfPlugin(SUPERSONIC_TEST_PLUGIN_OLD, "launch_stale_plugin.so");
    CHECK_MSG(!stale.empty(), "the old-major test plugin was built and can be copied");
    if (stale.empty()) return;

    Log::Clear();
    HotReloadEngine engine;
    engine.WatchPlugin(stale);
    CHECK_MSG(!engine.IsLoaded(), "the stale plugin is not loaded");
    CHECK_EQ(hotReloadErrors({"13", "14", "rebuild"}), size_t{1});

    // A permanent refusal is not retried and is not said again: it is one line, not one per frame.
    for (int frame = 0; frame < 200; ++frame) engine.Poll();
    CHECK_MSG(hotReloadErrors({"13", "14"}) == 1,
              "200 frames beside the same refused file add no second line");

    // The other permanent refusals at launch say so too: a plugin with no minor, one from a newer
    // header, and a library that is not a plugin at all.
    Log::Clear();
    const std::string noMinor = copyOfPlugin(SUPERSONIC_TEST_PLUGIN_NO_MINOR, "launch_no_minor_plugin.so");
    const std::string newer = copyOfPlugin(SUPERSONIC_TEST_PLUGIN_NEWER, "launch_newer_plugin.so");
    const std::string notAPlugin = aBrokenPlugin("launch_not_a_plugin.so");
    CHECK_MSG(!noMinor.empty() && !newer.empty(), "the other test plugins can be copied");
    if (noMinor.empty() || newer.empty()) return;
    HotReloadEngine a, b, c;
    a.WatchPlugin(noMinor);
    b.WatchPlugin(newer);
    CHECK_EQ(hotReloadErrors({"SupersonicScriptPluginMinor"}), size_t{1});
    CHECK_EQ(hotReloadErrors({"14.99"}), size_t{1});
    if (!notAPlugin.empty()) {
        c.WatchPlugin(notAPlugin);
        CHECK_EQ(hotReloadErrors({"SupersonicScriptPluginVersion", "SupersonicScriptPluginRegister"}), size_t{1});
    }

    // A plugin that loads logs no error, and a file that is not there is not an error.
    Log::Clear();
    const std::string good = copyOfPlugin(SUPERSONIC_TEST_PLUGIN_GOOD, "launch_good_plugin.so");
    if (!good.empty()) {
        HotReloadEngine ok;
        ok.WatchPlugin(good);
        CHECK(ok.IsLoaded());
    }
    HotReloadEngine absent;
    absent.WatchPlugin((scratch() / "launch_absent_plugin.so").string());
    CHECK_MSG(hotReloadErrors({""}) == 0, "a plugin that loads, and one that is absent, log no error");
}

static void runTests() {
    testAPluginRefusedAtLaunchIsReportedInTheLogOnce();
    testAPluginBuiltAgainstTheOldMajorIsRefusedNamingBothVersions();
    testAPluginWithoutAMinorOrWithANewerOneIsRefused();
    testAPluginOfThisVersionLoadsAndItsScriptSeesTheLayoutItWasBuiltWith();
    testARefusedReloadLeavesTheRunningPluginAlone();
    testABrokenPluginIsTriedOnceAndNotEveryOtherFrame();
    testABrokenPluginThatChangesIsTriedAgain();
    testACopyThatIsNotKeptIsNotLeftBehind();
    testAMissingPluginIsNotAnError();
}

TEST_MAIN("test_hotreload", 8)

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
#include "core/AssetDatabase.hpp"
#include "core/Components.hpp"
#include "core/HotReloadEngine.hpp"
#include "core/Log.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/SceneManager.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptPluginApi.h"
#include "core/ScriptRegistry.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <cwchar>
#else
#include <dlfcn.h>
#include <unistd.h>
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

// The engine's lines of one level in the HotReload category that mention every one of `needles`.
size_t hotReloadLines(Log::Level level, std::initializer_list<const char*> needles) {
    size_t found = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level != level || entry.category != "HotReload") continue;
        bool all = true;
        for (const char* needle : needles) all = all && mentions(entry.message, needle);
        if (all) ++found;
    }
    return found;
}

// The engine's error lines in the HotReload category that mention every one of `needles`.
size_t hotReloadErrors(std::initializer_list<const char*> needles) {
    return hotReloadLines(Log::Level::Error, needles);
}

} // namespace

static void testASwappedPluginIsTheOneThatRunsAndTheScriptStateCrossesTheSwap() {
    // THE SUCCESSFUL SWAP (S30): the whole point of hot reload, and no case held it. The plugin is rebuilt (here: replaced by the other half of the swap) while the
    // engine runs, the second load is the one the scripts run in, what a script kept in its state is still there, the copy the old module was opened from is gone, and
    // a script the new build no longer has is said to be missing once.
    const std::string plugin = copyOfPlugin(SUPERSONIC_TEST_PLUGIN_SWAP_A, "round_trip_plugin.so");
    const std::string next = copyOfPlugin(SUPERSONIC_TEST_PLUGIN_SWAP_B, "round_trip_next.so");
    CHECK_MSG(!plugin.empty() && !next.empty(), "the test plugins were built and can be copied");
    if (plugin.empty() || next.empty()) return;

    const auto goneWarnings = [] {
        size_t found = 0;
        for (const Log::Entry& entry : Log::Snapshot()) {
            if (entry.level == Log::Level::Warning && mentions(entry.message, "No script named 'HotReloadGoneScript'")) ++found;
        }
        return found;
    };
    const auto copiesOfThePlugin = [&]() {
        size_t found = 0;
        std::error_code error;
        for (const auto& entry : fs::directory_iterator(fs::path(plugin).parent_path(), error)) {
            if (entry.path().filename().string().rfind("round_trip_plugin.loaded", 0) == 0) ++found;
        }
        return found;
    };

    HotReloadEngine engine;
    engine.WatchPlugin(plugin);
    CHECK_MSG(engine.IsLoaded() && engine.GetReloadCount() == 1, "the first half loads: " + engine.GetStatus());

    entt::registry registry;
    const entt::entity counter = registry.create();
    registry.emplace<TransformComponent>(counter);
    registry.emplace<ScriptComponent>(counter).scriptName = "HotReloadSwapScript";
    const entt::entity leftBehind = registry.create();
    registry.emplace<TransformComponent>(leftBehind);
    registry.emplace<ScriptComponent>(leftBehind).scriptName = "HotReloadGoneScript";

    for (int pass = 0; pass < 3; ++pass) ScriptEngine::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(registry.get<TransformComponent>(counter).position.x == 3.0f, "three passes of the first build counted to three");
    CHECK_MSG(registry.get<TransformComponent>(counter).position.y == 1.0f, "and it is the first build");
    const size_t warnedBefore = goneWarnings();

    std::error_code ec;
    fs::copy_file(next, plugin, fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "the test can overwrite the watched file");
    fs::last_write_time(plugin, fs::file_time_type::clock::now() + std::chrono::seconds(30), ec);
    for (int frame = 0; frame < 50 && engine.GetReloadCount() < 2; ++frame) engine.Poll();
    CHECK_MSG(engine.GetReloadCount() == 2, "the changed file was loaded: " + engine.GetStatus());
    // The line that says a change was seen names the file as it is written, without the quotes a std::filesystem::path streams itself in.
    CHECK_MSG(hotReloadLines(Log::Level::Info, {("Detected change in " + plugin + "; reloading.").c_str()}) == 1, "the change is said once, naming the file plainly");

    ScriptEngine::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(registry.get<TransformComponent>(counter).position.x == 103.0f, "the second build runs and found the first's three in the state");
    CHECK_MSG(registry.get<TransformComponent>(counter).position.y == 2.0f, "and it is the second build");
    CHECK_MSG(copiesOfThePlugin() == 1, "one copy is left, the live one: the old module's went with it (found " + std::to_string(copiesOfThePlugin()) + ")");

    for (int pass = 0; pass < 2; ++pass) ScriptEngine::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(goneWarnings() == warnedBefore + 1, "the script the new build lacks is said to be missing once (" + std::to_string(goneWarnings() - warnedBefore) + " warnings)");
}

// The level a Switch loads: one entity running the swap script.
static std::string swapLevelFile(const char* name) {
    const std::string path = (scratch() / name).string();
    entt::registry level;
    const entt::entity fresh = level.create();
    level.emplace<TagComponent>(fresh, "Fresh");
    level.emplace<TransformComponent>(fresh);
    level.emplace<ScriptComponent>(fresh).scriptName = "HotReloadSwapScript";
    return SceneSerializer::Serialize(level, path).ok ? path : std::string{};
}

static entt::entity taggedEntity(const entt::registry& registry, const char* tag) {
    for (const auto [entity, component] : registry.view<const TagComponent>().each()) {
        if (component.tag == tag) return entity;
    }
    return entt::null;
}

static void testAReloadAndASwitchCarryAKeptScriptsStateAndBindTheNewLevelsScripts() {
    // S19 with S30: a level changes as a Switch (the player stays) while the script plugin is hot reloaded. A script is looked up by name each pass and its state
    // lives on the component, so a kept entity goes on with its count, and an entity the new level brought runs whatever build is loaded, in either order.
    const std::string plugin = copyOfPlugin(SUPERSONIC_TEST_PLUGIN_SWAP_A, "switch_trip_plugin.so");
    const std::string next = copyOfPlugin(SUPERSONIC_TEST_PLUGIN_SWAP_B, "switch_trip_next.so");
    const std::string level = swapLevelFile("switch_level.scene");
    CHECK_MSG(!plugin.empty() && !next.empty() && !level.empty(), "the test plugins and the level file were made");
    if (plugin.empty() || next.empty() || level.empty()) return;

    HotReloadEngine engine;
    engine.WatchPlugin(plugin);
    CHECK_MSG(engine.IsLoaded(), "the first build loads: " + engine.GetStatus());

    entt::registry registry;
    const entt::entity kept = registry.create();
    registry.emplace<TagComponent>(kept, "Kept");
    registry.emplace<TransformComponent>(kept);
    registry.emplace<PersistOnLoadComponent>(kept);
    registry.emplace<ScriptComponent>(kept).scriptName = "HotReloadSwapScript";
    const entt::entity left = registry.create();
    registry.emplace<TagComponent>(left, "Left");
    registry.emplace<TransformComponent>(left);
    registry.emplace<ScriptComponent>(left).scriptName = "HotReloadSwapScript";

    const auto countOf = [&](entt::entity entity) { return registry.get<TransformComponent>(entity).position.x; };
    const auto buildOf = [&](entt::entity entity) { return registry.get<TransformComponent>(entity).position.y; };
    const auto pass = [&]() { ScriptEngine::Update(registry, 1.0f / 60.0f); };

    pass();
    pass();
    CHECK_MSG(countOf(kept) == 2.0f && countOf(left) == 2.0f, "the premise: both count in the first level");

    SceneManager scenes;
    SerializationResult result;
    const auto switchTo = [&](const char* when) {
        scenes.RequestLoad(level, LoadMode::Switch);
        CHECK_MSG(scenes.ApplyPending(registry, result) && result.ok, std::string("the Switch ") + when + " applies: " + result.message);
    };

    // The Switch, then the reload.
    switchTo("before the reload");
    CHECK_MSG(registry.valid(kept) && !registry.valid(left), "the kept entity stays and the other goes");
    const entt::entity fresh = taggedEntity(registry, "Fresh");
    CHECK_MSG(fresh != entt::null, "the new level's entity is there");
    if (fresh == entt::null) return;
    pass();
    CHECK_MSG(countOf(kept) == 3.0f && buildOf(kept) == 1.0f, "the kept script goes on counting across the Switch");
    CHECK_MSG(countOf(fresh) == 1.0f && buildOf(fresh) == 1.0f, "the new level's script starts at its own zero, in the loaded build");

    std::error_code ec;
    fs::copy_file(next, plugin, fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "the test can overwrite the watched file");
    fs::last_write_time(plugin, fs::file_time_type::clock::now() + std::chrono::seconds(30), ec);
    for (int frame = 0; frame < 50 && engine.GetReloadCount() < 2; ++frame) engine.Poll();
    CHECK_MSG(engine.GetReloadCount() == 2, "the changed file was loaded after the Switch: " + engine.GetStatus());

    pass();
    CHECK_MSG(countOf(kept) == 103.0f && buildOf(kept) == 2.0f, "the kept script runs the new build and keeps its three");
    CHECK_MSG(countOf(fresh) == 101.0f && buildOf(fresh) == 2.0f, "and so does the new level's one, with its own one");

    // The reload, then another Switch: what is kept goes on, and a level loaded after a reload binds to the build that is loaded.
    switchTo("after the reload");
    CHECK_MSG(registry.valid(kept) && !registry.valid(fresh), "the kept entity stays through a second Switch and the last level's entity goes");
    const entt::entity second = taggedEntity(registry, "Fresh");
    CHECK_MSG(second != entt::null, "the new level's entity is there again");
    if (second == entt::null) return;
    pass();
    CHECK_MSG(countOf(kept) == 203.0f && buildOf(kept) == 2.0f, "the kept script still runs the new build");
    CHECK_MSG(countOf(second) == 100.0f && buildOf(second) == 2.0f, "and the level loaded after the reload runs it from its own zero");
    std::remove(level.c_str());
}

// PLUGIN IDENTITY (S30): every load says which file was opened by its bytes, so two machines, or a recording and its replay, can be held against each other.
static std::string identityOf(const fs::path& file) {
    char hex[17];
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(AssetDatabase::HashFile(file.string())));
    return ", " + std::to_string(fs::file_size(file)) + " bytes, fnv1a " + hex + ".";
}

static void testEveryLoadSaysWhichFileWasOpenedByItsBytes() {
    const std::string plugin = copyOfPlugin(SUPERSONIC_TEST_PLUGIN_GOOD, "identity_plugin.so");
    const std::string asLoaded = identityOf(plugin);
    CHECK_MSG(AssetDatabase::HashFileAt(plugin) == AssetDatabase::HashFile(plugin) && AssetDatabase::HashFileAt(plugin) != 0, "the path and the string hash the same bytes");
    CHECK_MSG(AssetDatabase::HashFileAt(scratch() / "no_such_plugin.so") == 0, "a file that cannot be read hashes to nothing");

    Log::Clear();
    {
        HotReloadEngine engine;
        engine.WatchPlugin(plugin);
        CHECK_MSG(engine.IsLoaded(), engine.GetStatus());
        // The copy is what was opened, its bytes are the plugin's, and the line names the plugin: a copy's name carries the process's number, which would differ run to run.
        const std::string named = "plugin identity: identity_plugin.so" + asLoaded;
        CHECK_MSG(hotReloadLines(Log::Level::Info, {named.c_str()}) == 1, "one identity line for the copied load: " + named);
        CHECK_MSG(hotReloadLines(Log::Level::Info, {"loaded identity_plugin.so with "}) == 1, "beside the line that was there before, unchanged");

        // Other bytes, another line.
        std::error_code ec;
        fs::copy_file(SUPERSONIC_TEST_PLUGIN_SWAP_B, plugin, fs::copy_options::overwrite_existing, ec);
        const std::string rebuilt = identityOf(plugin);
        CHECK_MSG(!ec && rebuilt != asLoaded && engine.ReloadNow(), "a rebuilt plugin loads: " + engine.GetStatus());
        const std::string again = "plugin identity: identity_plugin.so" + rebuilt;
        CHECK_MSG(hotReloadLines(Log::Level::Info, {again.c_str()}) == 1, "and says its own bytes: " + again);
    }

    Log::Clear();
    {
        HotReloadEngine engine;
        CHECK_MSG(engine.LoadInPlace(plugin), engine.GetStatus());
        const std::string line = "plugin identity: identity_plugin.so" + identityOf(plugin);
        CHECK_MSG(hotReloadLines(Log::Level::Info, {line.c_str()}) == 1, "the plugin opened in place says the same: " + line);
    }

    // What a replay that diverged is told when the plugin was loaded again while it ran.
    CHECK_MSG(PluginReloadNote(0).empty(), "nothing to say when it was not");
    CHECK(PluginReloadNote(1) == "Note: the script plugin was reloaded 1 time(s) during this run, so the scripts that ran may not be the ones recorded.");
    CHECK(PluginReloadNote(3) == "Note: the script plugin was reloaded 3 time(s) during this run, so the scripts that ran may not be the ones recorded.");
}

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

// --- LoadInPlace: the plugin opened from its own path (HU17, C6) ------------------------------------------------------------------
//
// WatchPlugin copies the plugin to `<stem>.loaded<serial><ext>` beside it, staged as `<shadow>.staged`, under a serial that is unique only inside one process, and deletes the copy at
// unload: two processes started together beside one plugin write the same two file names and the first to exit deletes the other's, and a read-only plugin folder takes no copy
// (WatchPlugin then loads from where the plugin is, at the end of this file).
// A run with no window and nobody rebuilding the plugin has no need of the copy (it exists so that a build can relink the original while a copy is mapped, which matters on Windows).
// LoadInPlace opens the plugin from its own path, runs the same ABI gate on what dlopen answers, writes nothing, deletes nothing and never watches.

namespace {

// What is in a folder, by name, so that a case can say the folder is as it was.
std::vector<std::string> namesIn(const fs::path& folder) {
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(folder, ec)) names.push_back(entry.path().filename().string());
    std::sort(names.begin(), names.end());
    return names;
}

// A scratch folder of its own, empty, for the plugin a case loads in place.
fs::path freshFolder(const char* name) {
    const fs::path folder = scratch() / name;
    std::error_code ec;
    fs::permissions(folder, fs::perms::owner_all, ec);
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    return folder;
}

} // namespace

static void testLoadInPlaceOpensThePluginFromItsOwnPathAndWritesNothing() {
    const fs::path folder = freshFolder("in_place_good");
    const std::string plugin = (folder / "GameScripts.so").string();
    std::error_code ec;
    fs::copy_file(SUPERSONIC_TEST_PLUGIN_GOOD, plugin, fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "the test plugin was built and can be copied");
    if (ec) return;
    const auto before = namesIn(folder);
    const auto writeTime = fs::last_write_time(plugin);
    const auto size = fs::file_size(plugin);
    {
        HotReloadEngine engine;
        CHECK_MSG(engine.LoadInPlace(plugin), "a plugin of this version loads in place: " + engine.GetStatus());
        CHECK_MSG(engine.IsLoaded() && engine.GetReloadCount() == 1 && engine.GetLoadAttempts() == 1, "and counts as one load of one attempt");
        CHECK_MSG(ScriptRegistry::Get().Find("HotReloadProbeScript") != nullptr, "it registered its script");
        CHECK_MSG(mentions(engine.GetStatus(), "loaded"), "the status says it loaded: " + engine.GetStatus());
        CHECK_MSG(namesIn(folder) == before, "NOTHING was written beside it: no `.loaded` copy and no `.staged` one");
        // Run its script through the real engine pass, across the real library boundary, as the case for a watched plugin does.
        entt::registry registry;
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        registry.emplace<ScriptComponent>(entity).scriptName = "HotReloadProbeScript";
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        CHECK_MSG(registry.get<TransformComponent>(entity).position.z == static_cast<float>(SUPERSONIC_SCRIPT_API_MINOR) + 0.5f,
                  "its script ran, and was told the minor");
    }
    CHECK_MSG(ScriptRegistry::Get().Find("HotReloadProbeScript") == nullptr, "unloading takes the plugin's scripts with it");
    CHECK_MSG(namesIn(folder) == before && fs::exists(plugin), "and DELETES NOTHING: the plugin is where it was, in a folder that is as it was");
    CHECK_MSG(fs::last_write_time(plugin) == writeTime && fs::file_size(plugin) == size, "unchanged");
}

static void testLoadInPlaceNeverWatches() {
    const fs::path folder = freshFolder("in_place_watch");
    const std::string plugin = (folder / "GameScripts.so").string();
    const std::string stale = copyOfPlugin(SUPERSONIC_TEST_PLUGIN_OLD, "in_place_watch_stale.so");
    std::error_code ec;
    fs::copy_file(SUPERSONIC_TEST_PLUGIN_GOOD, plugin, fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec && !stale.empty(), "the test plugins were built and can be copied");
    if (ec || stale.empty()) return;
    HotReloadEngine engine;
    CHECK(engine.LoadInPlace(plugin));
    auto before = namesIn(folder);
    // The plugin is rebuilt (replaced, with a time in the future) while the run is going: nothing notices, because nothing polls. Poll is never called by a host, and one
    // that was would not reload, since reloading is the copy this path exists to avoid. The new file REPLACES the old one's directory entry (a rename), as a linker's
    // output does: the file a library is mapped from is never written to, which is what the shadow copy is for and what this path gives up.
    const std::string replacement = (folder / "GameScripts.rebuilt").string();
    fs::copy_file(stale, replacement, fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "the rebuilt plugin was written");
#if defined(_WIN32)
    // Windows will not replace a file that is mapped as a library, but lets it be renamed: the old one is put aside first.
    fs::rename(plugin, plugin + ".old", ec);
    before.push_back("GameScripts.so.old");
    std::sort(before.begin(), before.end());
    if (!ec) fs::rename(replacement, plugin, ec);
#else
    fs::rename(replacement, plugin, ec);
#endif
    CHECK_MSG(!ec, "and put where the plugin was");
    fs::last_write_time(plugin, fs::file_time_type::clock::now() + std::chrono::seconds(30), ec);
    for (int frame = 0; frame < 50; ++frame) engine.Poll();
    CHECK_MSG(engine.IsLoaded() && engine.GetReloadCount() == 1 && engine.GetLoadAttempts() == 1, "a plugin loaded in place is not reloaded by Poll: " + engine.GetStatus());
    CHECK_MSG(namesIn(folder) == before, "and Poll wrote no copy");
    CHECK_MSG(ScriptRegistry::Get().Find("HotReloadProbeScript") != nullptr, "its script is still registered");
}

static void testLoadInPlaceRefusesAWrongPluginWithTheVerdictOfTheCopyingPath() {
    // The gate is the same function on the same answers: the old major names both versions, and the three refusals are permanent (the file is the problem).
    const struct {
        const char* built;
        const char* name;
        const char* mention;
    } wrong[] = {
        {SUPERSONIC_TEST_PLUGIN_OLD, "in_place_old", "13"},
        {SUPERSONIC_TEST_PLUGIN_NO_MINOR, "in_place_no_minor", "SupersonicScriptPluginMinor"},
        {SUPERSONIC_TEST_PLUGIN_NEWER, "in_place_newer", "newer"},
    };
    for (const auto& plugin : wrong) {
        const fs::path folder = freshFolder(plugin.name);
        const std::string path = (folder / "GameScripts.so").string();
        std::error_code ec;
        fs::copy_file(plugin.built, path, fs::copy_options::overwrite_existing, ec);
        CHECK_MSG(!ec, "the test plugin was built and can be copied");
        if (ec) continue;
        const auto before = namesIn(folder);
        HotReloadEngine engine;
        CHECK_MSG(!engine.LoadInPlace(path), std::string(plugin.name) + " is refused");
        CHECK_MSG(!engine.IsLoaded() && mentions(engine.GetStatus(), plugin.mention), std::string(plugin.name) + ": the status says why: " + engine.GetStatus());
        CHECK_MSG(ScriptRegistry::Get().Find("HotReloadProbeScript") == nullptr, std::string(plugin.name) + ": no script was registered");
        CHECK_MSG(namesIn(folder) == before && fs::exists(path), std::string(plugin.name) + ": and nothing was written or deleted");
    }
    // A file that is not a plugin at all, and one that is not there.
    const std::string broken = aBrokenPlugin("in_place_broken.so");
    if (!broken.empty()) {
        HotReloadEngine engine;
        CHECK_MSG(!engine.LoadInPlace(broken) && !engine.IsLoaded(), "a library that is not a plugin is refused");
        CHECK_MSG(fs::exists(broken), "and left where it is");
    }
    HotReloadEngine absent;
    CHECK_MSG(!absent.LoadInPlace((scratch() / "in_place_absent.so").string()) && absent.GetLoadAttempts() == 0 && mentions(absent.GetStatus(), "not present"),
              "a plugin that is not there is not an error and is not an attempt: " + absent.GetStatus());
}

static void testAPluginInAFolderNobodyCanWriteInIsLoaded() {
    // THE READ-ONLY PLUGIN FOLDER (a game installed where its player may not write, as under Program Files): the copy beside the plugin cannot be made, so both the
    // watching path and the load in place load it from where it is, and write nothing. A process that may write there regardless (root) cannot put the watching path
    // there, and says so: NOT CHECKED, never a pass. testAPluginWhoseCopyCannotBeMadeIsLoadedFromWhereItIs holds the same path where any process can.
    const fs::path folder = freshFolder("in_place_readonly");
    const std::string plugin = (folder / "GameScripts.so").string();
    std::error_code ec;
    fs::copy_file(SUPERSONIC_TEST_PLUGIN_GOOD, plugin, fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "the test plugin was built and can be copied");
    if (ec) return;
    const auto before = namesIn(folder);
    fs::permissions(folder, fs::perms::owner_read | fs::perms::owner_exec, ec);
    CHECK_MSG(!ec, "the folder is made read-only");
    bool writableAnyway = false;
    {
        std::ofstream probe(folder / "probe", std::ios::binary);
        writableAnyway = probe.is_open();
    }
    std::error_code removeError;
    fs::remove(folder / "probe", removeError);
    if (writableAnyway) {
#if defined(_WIN32)
        const std::string why = "a file can be made in a folder whose read-only attribute is set (Windows does not honour it on a folder)";
#else
        const std::string why = "this process can write into a read-only folder (it is privileged)";
#endif
        ::test::notChecked(why + ", so the watching path was not tried against a folder that really is read-only");
    } else {
        HotReloadEngine watching;
        watching.WatchPlugin(plugin);
        CHECK_MSG(watching.IsLoaded() && namesIn(folder) == before, "the watching path loads it and writes nothing: " + watching.GetStatus());
    }
    HotReloadEngine engine;
    CHECK_MSG(engine.LoadInPlace(plugin), "the load in place does: " + engine.GetStatus());
    CHECK(engine.IsLoaded());
    fs::permissions(folder, fs::perms::owner_all, ec);
}

static void bystanderScript(SupersonicScriptContext*) {}

static void testLoadInPlaceLeavesScriptsRegisteredBeforeItAlone() {
    // The first load has nothing to unload, and `unload()` unregisters EVERY plugin-origin script: a caller that registered one before (a host's own, a suite's) must not lose it
    // to a load that replaced nothing.
    const fs::path folder = freshFolder("in_place_bystander");
    const std::string plugin = (folder / "GameScripts.so").string();
    std::error_code ec;
    fs::copy_file(SUPERSONIC_TEST_PLUGIN_GOOD, plugin, fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "the test plugin was built and can be copied");
    if (ec) return;
    ScriptRegistry::Get().Register("InPlaceBystander", &bystanderScript, ScriptRegistry::Origin::Plugin);
    {
        HotReloadEngine engine;
        CHECK_MSG(engine.LoadInPlace(plugin), "the plugin loads: " + engine.GetStatus());
        CHECK_MSG(ScriptRegistry::Get().Find("InPlaceBystander") != nullptr, "and a plugin-origin script registered before it is still registered");
        CHECK_MSG(ScriptRegistry::Get().Find("HotReloadProbeScript") != nullptr, "beside the plugin's own");
    }
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// Whether a module is still mapped into this process from `path`: what dlclose (FreeLibrary) decided, which nothing else shows, since a mapping that was not given back changes no
// number a suite can read. RTLD_NOLOAD answers without loading anything.
static bool isMapped(const std::string& path) {
#if defined(_WIN32)
    return GetModuleHandleA(path.c_str()) != nullptr;
#else
    void* handle = dlopen(path.c_str(), RTLD_NOW | RTLD_NOLOAD);
    if (handle == nullptr) return false;
    dlclose(handle);
    return true;
#endif
}

static void testLoadInPlaceSaysWhatItDidAndGivesBackWhatItOpened() {
    // A packaged game has no Statistics panel and nothing polls, so the log lines are the only account of why a run has or has not got its plugin's scripts; and what the engine
    // opened and did not keep (a refused plugin, the first of two loads) must be closed, which only the process's own table of mapped modules can say.
    {   // the plugin that is not there: said once, at Info, and not an attempt
        Log::Clear();
        HotReloadEngine absent;
        CHECK(!absent.LoadInPlace((scratch() / "in_place_log_absent.so").string()));
        CHECK_MSG(hotReloadLines(Log::Level::Info, {"plugin not present"}) == 1, "a plugin that is not there is said once, as information");
        CHECK_MSG(hotReloadErrors({""}) == 0, "and is not an error");
    }
    {   // a file that is not a library at all: an attempt, an error line with the loader's words, nothing loaded
        const fs::path folder = freshFolder("in_place_not_a_library");
        const std::string path = (folder / "GameScripts.so").string();
        { std::ofstream(path, std::ios::binary) << "this is not a shared library"; }
        Log::Clear();
        HotReloadEngine engine;
        CHECK_MSG(!engine.LoadInPlace(path) && !engine.IsLoaded(), "a file that is not a library is refused");
        CHECK_MSG(engine.GetLoadAttempts() == 1, "and it was an attempt");
        CHECK_MSG(mentions(engine.GetStatus(), "failed to load") && mentions(engine.GetStatus(), path), "the status says it failed to load, and which file: " + engine.GetStatus());
        CHECK_MSG(hotReloadErrors({"failed to load", "GameScripts.so"}) == 1, "and the error is in the log once, since nothing polls to say it");
        CHECK_MSG(ScriptRegistry::Get().Find("HotReloadProbeScript") == nullptr, "no script was registered");
    }
    {   // a plugin the gate refuses: an error line once, and the module is closed again
        const fs::path folder = freshFolder("in_place_refused_mapped");
        const std::string path = (folder / "GameScripts.so").string();
        std::error_code ec;
        fs::copy_file(SUPERSONIC_TEST_PLUGIN_OLD, path, fs::copy_options::overwrite_existing, ec);
        CHECK_MSG(!ec, "the old-major test plugin can be copied");
        if (!ec) {
            Log::Clear();
            HotReloadEngine engine;
            CHECK_MSG(!engine.LoadInPlace(path), "the old major is refused");
            CHECK_MSG(hotReloadErrors({"13", "14", "rebuild"}) == 1, "and said once in the log: nothing polls, so nothing else would");
            CHECK_MSG(!isMapped(path), "and the library the gate opened to ask is closed again");
        }
    }
    {   // a good plugin: said at Info with its count, and given back at the end; a second load replaces the first and gives that one back too
        const fs::path folder = freshFolder("in_place_mapped");
        const std::string path = (folder / "GameScripts.so").string();
        std::error_code ec;
        fs::copy_file(SUPERSONIC_TEST_PLUGIN_GOOD, path, fs::copy_options::overwrite_existing, ec);
        CHECK_MSG(!ec, "the test plugin can be copied");
        if (!ec) {
            Log::Clear();
            {
                HotReloadEngine engine;
                CHECK(engine.LoadInPlace(path));
                CHECK_MSG(isMapped(path), "the plugin is mapped while the engine holds it");
                CHECK_MSG(hotReloadLines(Log::Level::Info, {"loaded GameScripts.so", "reload #1"}) == 1, "the load is said once, with its count");
                CHECK_MSG(engine.LoadInPlace(path), "a second call loads again: " + engine.GetStatus());
                CHECK_MSG(engine.GetReloadCount() == 2 && engine.GetLoadAttempts() == 2, "and counts as the second load of two attempts");
                CHECK_MSG(hotReloadLines(Log::Level::Info, {"reload #2"}) == 1, "and says so");
                CHECK_MSG(ScriptRegistry::Get().Find("HotReloadProbeScript") != nullptr, "its script is registered (once: the first load's was unregistered)");
            }
            CHECK_MSG(!isMapped(path), "the engine's end closes it, and the first of the two loads was closed by the second: nothing is left mapped");
            CHECK_MSG(ScriptRegistry::Get().Find("HotReloadProbeScript") == nullptr, "and its scripts went with it");
        }
    }
}

namespace {

// The bytes of the smallest thing CheckImageFile takes for an image: a DOS header that points at a PE header, a file header with one section and no optional header, the
// section's header, and the 32 bytes it names.
std::string aMinimalImage() {
    std::string bytes(64 + 24 + 40 + 32, '\0');
    const auto put = [&bytes](size_t at, uint32_t value, size_t width) {
        for (size_t i = 0; i < width; ++i) bytes[at + i] = static_cast<char>((value >> (8 * i)) & 0xFFu);
    };
    bytes[0] = 'M';
    bytes[1] = 'Z';
    put(0x3C, 64, 4);
    bytes[64] = 'P';
    bytes[65] = 'E';
    put(64 + 6, 1, 2);        // one section
    put(64 + 24 + 16, 32, 4); // SizeOfRawData
    put(64 + 24 + 20, 128, 4); // PointerToRawData
    return bytes;
}

} // namespace

static void testAFileThatIsNotAWholeImageIsNeverHandedToTheWindowsLoader() {
    // On Windows the loader answers a file that is not an image, or one cut short, with a modal "Bad Image" box, so the engine reads the headers first. The reading is the same
    // code everywhere and is held here on every platform; that the engine asks it BEFORE the loader can only be seen on Windows, by the refusal's words (below).
    const fs::path folder = freshFolder("image_check");
    const auto verdict = [&folder](const std::string& bytes) {
        const fs::path file = folder / "candidate.dll";
        { std::ofstream(file, std::ios::binary | std::ios::trunc) << bytes; }
        return HotReloadEngine::CheckImageFile(file);
    };
    const std::string whole = aMinimalImage();
    CHECK_MSG(verdict(whole).empty(), "a whole image is taken: " + verdict(whole));
    CHECK_MSG(mentions(verdict(""), "no MZ header"), "an empty file");
    CHECK_MSG(mentions(verdict("this is not a shared library"), "no MZ header"), "a text file");
    CHECK_MSG(mentions(verdict(std::string(200, 'x')), "no MZ header"), "a longer one");
    std::string elsewhere = whole;
    elsewhere[0x3D] = '\x7f';   // the PE header is said to be far past the end
    CHECK_MSG(mentions(verdict(elsewhere), "no PE header"), "a DOS header that points past the end: " + verdict(elsewhere));
    std::string notPe = whole;
    notPe[64] = 'Q';
    CHECK_MSG(mentions(verdict(notPe), "no PE header"), "no PE signature where it points");
    CHECK_MSG(mentions(verdict(whole.substr(0, 64 + 24 + 39)), "section table"), "cut inside the section table");
    CHECK_MSG(mentions(verdict(whole.substr(0, whole.size() - 1)), "one of its sections"), "cut one byte short of its last section");
    CHECK_MSG(!HotReloadEngine::CheckImageFile(folder / "there_is_none.dll").empty(), "a file that is not there is not an image");

#if defined(_WIN32)
    // What the linker really writes is taken, the engine's own plugin among it, and half of it is not.
    CHECK_MSG(HotReloadEngine::CheckImageFile(SUPERSONIC_TEST_PLUGIN_GOOD).empty(), HotReloadEngine::CheckImageFile(SUPERSONIC_TEST_PLUGIN_GOOD));
    CHECK_MSG(HotReloadEngine::CheckImageFile(SUPERSONIC_TEST_STUB_LIBRARY).empty(), HotReloadEngine::CheckImageFile(SUPERSONIC_TEST_STUB_LIBRARY));
    const fs::path half = folder / "half.dll";
    std::error_code ec;
    fs::copy_file(SUPERSONIC_TEST_PLUGIN_GOOD, half, ec);
    fs::resize_file(half, fs::file_size(SUPERSONIC_TEST_PLUGIN_GOOD) / 2, ec);
    CHECK_MSG(!ec, "the half file was made");
    CHECK_MSG(mentions(HotReloadEngine::CheckImageFile(half), "cut short"), HotReloadEngine::CheckImageFile(half));
    // The engine's load answers with the check's words, not with the loader's "OS error": without this an openLibrary that no longer asked passed every case here.
    HotReloadEngine refusing;
    CHECK_MSG(!refusing.LoadInPlace(half) && mentions(refusing.GetStatus(), "cut short"), "the half file is refused before the loader: " + refusing.GetStatus());
    // And loading leaves this thread's error mode as it found it.
    const DWORD mode = GetThreadErrorMode();
    HotReloadEngine engine;
    CHECK(engine.LoadInPlace(SUPERSONIC_TEST_PLUGIN_GOOD));
    CHECK_MSG(GetThreadErrorMode() == mode, "the error mode is put back");
#endif
}

static void testAPluginInAFolderWithLettersOutsideAsciiLoadsAndIsNamedPlainly() {
    // S30: the plugin's path stays a std::filesystem::path to the loader (LoadLibraryW on Windows, where a narrow string could not name such a folder at all).
    // On Linux a path is bytes and this passed before: it is the guard, and the Windows run is what it is for.
    const fs::path folder = scratch() / fs::path(u8"plug-\u00e9\u0142-\u3042");
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    const fs::path plugin = folder / "GameScripts.so";
    fs::copy_file(SUPERSONIC_TEST_PLUGIN_GOOD, plugin, fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "the test plugin can be copied into the folder: " + ec.message());
    if (ec) return;
    {
        HotReloadEngine engine;
        engine.WatchPlugin(plugin);
        CHECK_MSG(engine.IsLoaded(), "it loads from its shadow copy: " + engine.GetStatus());
        CHECK_MSG(engine.GetPluginPath() == plugin, "and the path it watches is the one given");
    }
    {
        HotReloadEngine engine;
        CHECK_MSG(engine.LoadInPlace(plugin), "and in place: " + engine.GetStatus());
    }
    fs::remove(plugin, ec);
    HotReloadEngine engine;
    engine.WatchPlugin(plugin);
    const std::u8string spelled = plugin.u8string();
    CHECK_MSG(engine.GetStatus() == "plugin not present (" + std::string(spelled.begin(), spelled.end()) + "); built-in scripts only",
              "a missing one is named as it is written, in UTF-8 and without quotes: " + engine.GetStatus());
    fs::remove_all(folder, ec);
}

// --- the names of the copies, and the sweep of the ones a dead process left (S30) -------------------------------------------------

static void testOnlyACopyNameOfThisPluginIsReadAsOne() {
    struct Case {
        const char* file;
        bool copy;
        unsigned long long pid; // 0: the old form, which names no process
        bool staged;
    };
    const Case cases[] = {
        {"GameScripts.loaded42-1.so", true, 42, false},
        {"GameScripts.loaded42-17.so.staged", true, 42, true},
        {"GameScripts.loaded3.so", true, 0, false},          // the old form: a serial alone
        {"GameScripts.loaded3.so.staged", true, 0, true},
        {"GameScripts.so", false, 0, false},                 // the plugin itself
        {"GameScripts.so.staged", false, 0, false},
        {"GameScripts.loadedx.so", false, 0, false},         // near misses, each a file somebody else's
        {"GameScripts.loaded.so", false, 0, false},
        {"GameScripts.loaded42-.so", false, 0, false},
        {"GameScripts.loaded-1.so", false, 0, false},
        {"GameScripts.loaded42-1-2.so", false, 0, false},
        {"GameScripts.loaded42-1.dll", false, 0, false},
        {"GameScripts.loaded42-1.so.bak", false, 0, false},
        {"other.loaded1.so", false, 0, false},
        {"MyGameScripts.loaded1.so", false, 0, false},
        {"GameScripts.loaded99999999999999999999999-1.so", false, 0, false}, // no process has a number that long
    };
    for (const Case& c : cases) {
        unsigned long long pid = 12345;
        bool staged = !c.staged;
        const bool copy = HotReloadEngine::ParseShadowName(c.file, "GameScripts", ".so", pid, staged);
        CHECK_MSG(copy == c.copy, std::string(c.file) + " read as " + (copy ? "a copy" : "not a copy"));
        if (copy && c.copy) CHECK_MSG(pid == c.pid && staged == c.staged, std::string(c.file) + ": pid " + std::to_string(pid) + (staged ? ", staged" : ""));
    }
}

static unsigned long long thisProcess() {
#if defined(_WIN32)
    return static_cast<unsigned long long>(GetCurrentProcessId());
#else
    return static_cast<unsigned long long>(getpid());
#endif
}

#if defined(_WIN32)
// A process that is there and is somebody else's, as process 1 is elsewhere: the service control manager, which Windows always runs.
static unsigned long long somebodyElsesProcess() {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    unsigned long long found = 0;
    for (BOOL more = Process32FirstW(snapshot, &entry); more && found == 0; more = Process32NextW(snapshot, &entry)) {
        if (_wcsicmp(entry.szExeFile, L"services.exe") == 0) found = entry.th32ProcessID;
    }
    CloseHandle(snapshot);
    return found;
}
#endif

static void testWatchingSweepsTheCopiesADeadProcessLeftAndNothingElse() {
    const fs::path folder = freshFolder("sweep");
    const fs::path plugin = folder / "GameScripts.so";
    std::error_code ec;
    fs::copy_file(SUPERSONIC_TEST_PLUGIN_GOOD, plugin, fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "the test plugin was built and can be copied");
    if (ec) return;
    // No process is numbered above 4,194,304 on Linux (PID_MAX_LIMIT), and none this large on Windows in practice.
    const std::string dead = "4194999";
    const std::string mine = std::to_string(thisProcess());
    std::vector<std::string> swept = {"GameScripts.loaded" + dead + "-1.so", "GameScripts.loaded" + dead + "-2.so.staged", "GameScripts.loaded7.so",
                                      "GameScripts.loaded8.so.staged"};
    std::vector<std::string> kept = {"GameScripts.loaded" + mine + "-99.so", "GameScripts.loadedx.so", "other.loaded1.so"};
#if defined(_WIN32)
    kept.push_back("GameScripts.loaded" + std::to_string(somebodyElsesProcess()) + "-5.so"); // alive, and somebody else's
#else
    kept.push_back("GameScripts.loaded1-5.so"); // process 1 is alive (and somebody else's: kill answers EPERM to an unprivileged process)
#endif
    for (const std::string& name : swept) std::ofstream(folder / name).put('x');
    for (const std::string& name : kept) std::ofstream(folder / name).put('x');

    {
        HotReloadEngine engine;
        engine.LoadInPlace(plugin);
        for (const std::string& name : swept) CHECK_MSG(fs::exists(folder / name), "a load in place writes and DELETES NOTHING: " + name);
    }
    {
        HotReloadEngine engine;
        engine.WatchPlugin(plugin);
        CHECK_MSG(engine.IsLoaded(), "it loads: " + engine.GetStatus());
        for (const std::string& name : swept) CHECK_MSG(!fs::exists(folder / name), "left by a process that is gone, so deleted: " + name);
        for (const std::string& name : kept) CHECK_MSG(fs::exists(folder / name), "not this plugin's dead copy, so kept: " + name);
        // The engine's own copy names this process, so another process's sweep keeps it while this one runs.
        size_t live = 0;
        for (const std::string& name : namesIn(folder)) {
            unsigned long long pid = 0;
            bool staged = false;
            if (HotReloadEngine::ParseShadowName(name, "GameScripts", ".so", pid, staged) && pid == thisProcess() && name != kept.front()) ++live;
        }
        CHECK_MSG(live == 1, "the live copy is named for this process");
    }
    std::vector<std::string> left = kept;
    left.push_back("GameScripts.so");
    std::sort(left.begin(), left.end());
    CHECK_MSG(namesIn(folder) == left, "and the engine's own copy went with it: nothing but the plugin and what was kept is left");
}

// --- a plugin whose copy cannot be made ------------------------------------------------------------------------------------------

// Puts a folder with something in it where the copy of each of the next loads would be staged, so that no copy's file can be made: what a folder that takes no new
// file looks like to the engine, and one that a process which may write anywhere can make, on every platform. The serial in a name counts the names this process has
// taken (one for each try at a copy, one more for the probe after a try that failed); a case that uses this checks that two attempts were made, so a serial past
// these cannot pass as a load from where the plugin is.
static void blockEveryCopy(const fs::path& folder) {
    const std::string prefix = "GameScripts.loaded" + std::to_string(thisProcess()) + "-";
    std::error_code ec;
    for (int serial = 1; serial <= 1000; ++serial) {
        const fs::path staged = folder / (prefix + std::to_string(serial) + ".so.staged");
        fs::create_directory(staged, ec);
        std::ofstream(staged / "x").put('x');
    }
}

static void testAPluginWhoseCopyCannotBeMadeIsLoadedFromWhereItIs() {
    const fs::path folder = freshFolder("copy_blocked");
    const std::string plugin = (folder / "GameScripts.so").string();
    std::error_code ec;
    fs::copy_file(SUPERSONIC_TEST_PLUGIN_GOOD, plugin, fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "the test plugin was built and can be copied");
    if (ec) return;
    blockEveryCopy(folder);
    const auto before = namesIn(folder);
    Log::Clear();
    {
        HotReloadEngine engine;
        engine.WatchPlugin(plugin);
        CHECK_MSG(engine.IsLoaded(), "a plugin whose copy cannot be made is loaded from where it is: " + engine.GetStatus());
        CHECK_MSG(engine.GetLoadAttempts() == 2 && engine.GetReloadCount() == 1, "one try at the copy, then one load in place");
        CHECK_MSG(mentions(engine.GetStatus(), "not reloaded"), "the status says it will not be reloaded: " + engine.GetStatus());
        CHECK_MSG(hotReloadLines(Log::Level::Info, {"no file can be made in", "will not be reloaded"}) == 1, "and the log says so once");
        CHECK_MSG(ScriptRegistry::Get().Find("HotReloadProbeScript") != nullptr, "its script is registered");
        fs::last_write_time(plugin, fs::file_time_type::clock::now() + std::chrono::seconds(30), ec);
        for (int frame = 0; frame < 50; ++frame) engine.Poll();
        CHECK_MSG(engine.GetLoadAttempts() == 2, "nothing is watched, so a later write time is not tried");
        CHECK_MSG(namesIn(folder) == before, "and nothing was written");
    }
    CHECK_MSG(namesIn(folder) == before && fs::exists(plugin), "unloading deletes nothing: the plugin is still there");
}

static void testAWrongPluginWhoseCopyCannotBeMadeIsRefusedOnce() {
    const fs::path folder = freshFolder("copy_blocked_wrong");
    const std::string plugin = (folder / "GameScripts.so").string();
    std::error_code ec;
    fs::copy_file(SUPERSONIC_TEST_PLUGIN_OLD, plugin, fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "the test plugin was built and can be copied");
    if (ec) return;
    blockEveryCopy(folder);
    Log::Clear();
    HotReloadEngine engine;
    engine.WatchPlugin(plugin);
    CHECK_MSG(!engine.IsLoaded() && mentions(engine.GetStatus(), "rebuild"), "the gate still refuses it: " + engine.GetStatus());
    for (int frame = 0; frame < 200; ++frame) engine.Poll();
    CHECK_MSG(engine.GetLoadAttempts() == 2, "and it is not tried again (attempts: " + std::to_string(engine.GetLoadAttempts()) + ")");
    CHECK_MSG(hotReloadErrors({engine.GetStatus().c_str()}) == 1, "and said once");
}

static void testAPluginThatCannotBeCopiedYetIsStillWatched() {
    // The other way a copy fails, and the one that must NOT end the watch: the folder takes files and the plugin cannot be read yet (a linker that still holds its
    // output). A folder where the plugin should be stands in for it, on every platform and for every user.
    const fs::path folder = freshFolder("copy_later");
    const fs::path plugin = folder / "GameScripts.so";
    std::error_code ec;
    fs::create_directory(plugin, ec);
    CHECK_MSG(!ec, "the stand-in is made");
    HotReloadEngine engine;
    engine.WatchPlugin(plugin);
    CHECK_MSG(!engine.IsLoaded() && engine.GetLoadAttempts() == 1, "no load from where it is: the folder takes files, so a later copy can work");
    std::error_code reason;
    fs::copy_file(plugin, folder / "asked", fs::copy_options::overwrite_existing, reason);
    CHECK_MSG(reason && mentions(engine.GetStatus(), "could not copy") && mentions(engine.GetStatus(), reason.message().c_str()),
              "the status says what failed, in the system's words: " + engine.GetStatus());
    fs::remove(plugin, ec);
    fs::copy_file(SUPERSONIC_TEST_PLUGIN_GOOD, plugin, fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "the plugin arrives");
    for (int frame = 0; frame < 5; ++frame) engine.Poll();
    size_t copies = 0;
    for (const std::string& name : namesIn(folder)) {
        unsigned long long pid = 0;
        bool staged = false;
        if (HotReloadEngine::ParseShadowName(name, "GameScripts", ".so", pid, staged) && pid == thisProcess()) ++copies;
    }
    CHECK_MSG(engine.IsLoaded() && copies == 1, "and the watch picks it up, from a copy: " + engine.GetStatus());
}

static void testWatchingAgainAfterALoadFromWhereItIsWatchesAgain() {
    const fs::path blocked = freshFolder("copy_blocked_then_not");
    const fs::path open = freshFolder("copy_open");
    const fs::path first = blocked / "GameScripts.so";
    const fs::path second = open / "GameScripts.so";
    std::error_code ec;
    fs::copy_file(SUPERSONIC_TEST_PLUGIN_GOOD, first, fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "the test plugin was built and can be copied");
    fs::copy_file(SUPERSONIC_TEST_PLUGIN_GOOD, second, fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "twice");
    if (ec) return;
    blockEveryCopy(blocked);
    HotReloadEngine engine;
    engine.WatchPlugin(first);
    CHECK_MSG(engine.GetLoadAttempts() == 2 && mentions(engine.GetStatus(), "not reloaded"), "the first one is loaded from where it is: " + engine.GetStatus());
    engine.WatchPlugin(second);
    CHECK_MSG(engine.IsLoaded() && engine.GetReloadCount() == 2, "the second plugin replaces the first: " + engine.GetStatus());
    fs::last_write_time(second, fs::file_time_type::clock::now() + std::chrono::seconds(30), ec);
    for (int frame = 0; frame < 5; ++frame) engine.Poll();
    CHECK_MSG(engine.GetReloadCount() == 3, "and is watched: " + engine.GetStatus());
}

// B1 of the review: one copy that cannot be written is not the folder refusing. The real case is a virus scanner holding the file that was just written; a folder
// with something in it, at the one name the next copy is staged under, stands in for it.
static void testOneCopyThatCannotBeWrittenIsTriedAgainAndNotTakenForTheFolder() {
    const fs::path before = freshFolder("serial_now");
    const fs::path folder = freshFolder("one_copy_blocked");
    std::error_code ec;
    fs::copy_file(SUPERSONIC_TEST_PLUGIN_GOOD, before / "GameScripts.so", fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "the test plugin was built and can be copied");
    fs::copy_file(SUPERSONIC_TEST_PLUGIN_GOOD, folder / "GameScripts.so", fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "twice");
    if (ec) return;
    // The number this process has got to, read off the copy it has just made: the one after it is the next copy's.
    const std::string prefix = "GameScripts.loaded" + std::to_string(thisProcess()) + "-";
    unsigned long long serial = 0;
    {
        HotReloadEngine engine;
        engine.WatchPlugin(before / "GameScripts.so");
        for (const std::string& name : namesIn(before)) {
            if (name.rfind(prefix, 0) == 0) serial = std::stoull(name.substr(prefix.size()));
        }
    }
    CHECK_MSG(serial != 0, "the copy's number was read");
    const fs::path staged = folder / (prefix + std::to_string(serial + 1) + ".so.staged");
    fs::create_directory(staged, ec);
    std::ofstream(staged / "x").put('x');
    HotReloadEngine engine;
    engine.WatchPlugin(folder / "GameScripts.so");
    CHECK_MSG(!engine.IsLoaded() && engine.GetLoadAttempts() == 1 && mentions(engine.GetStatus(), "could not copy"),
              "that copy fails and nothing is loaded from where it is: " + engine.GetStatus());
    for (int frame = 0; frame < 5; ++frame) engine.Poll();
    CHECK_MSG(engine.IsLoaded() && !mentions(engine.GetStatus(), "not reloaded"), "the next try makes its copy, and the plugin stays watched: " + engine.GetStatus());
}

// TC3 of the review: what one watch found out about its folder is not carried into the next one.
static void testAWrongPluginWatchedAfterALoadFromWhereItIsIsOnlyRefused() {
    const fs::path blocked = freshFolder("refused_after_blocked");
    const fs::path open = freshFolder("refused_after_open");
    std::error_code ec;
    fs::copy_file(SUPERSONIC_TEST_PLUGIN_GOOD, blocked / "GameScripts.so", fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "the test plugin was built and can be copied");
    fs::copy_file(SUPERSONIC_TEST_PLUGIN_OLD, open / "GameScripts.so", fs::copy_options::overwrite_existing, ec);
    CHECK_MSG(!ec, "and the old one");
    if (ec) return;
    blockEveryCopy(blocked);
    HotReloadEngine engine;
    engine.WatchPlugin(blocked / "GameScripts.so");
    Log::Clear();
    engine.WatchPlugin(open / "GameScripts.so");
    CHECK_MSG(engine.GetLoadAttempts() == 3 && hotReloadLines(Log::Level::Info, {"no file can be made in"}) == 0,
              "a refused plugin in a folder that takes files is tried once, from a copy: " + engine.GetStatus());
    fs::last_write_time(open / "GameScripts.so", fs::file_time_type::clock::now() + std::chrono::seconds(30), ec);
    for (int frame = 0; frame < 5; ++frame) engine.Poll();
    CHECK_MSG(engine.GetLoadAttempts() == 4, "and watched: a rebuilt one is tried (attempts: " + std::to_string(engine.GetLoadAttempts()) + ")");
}

static void runTests() {
    const ::test::OwnTempFolder ownTemp("hotreload");
    testAPluginRefusedAtLaunchIsReportedInTheLogOnce();
    testAPluginBuiltAgainstTheOldMajorIsRefusedNamingBothVersions();
    testAPluginWithoutAMinorOrWithANewerOneIsRefused();
    testAPluginOfThisVersionLoadsAndItsScriptSeesTheLayoutItWasBuiltWith();
    testASwappedPluginIsTheOneThatRunsAndTheScriptStateCrossesTheSwap();
    testAReloadAndASwitchCarryAKeptScriptsStateAndBindTheNewLevelsScripts();
    testEveryLoadSaysWhichFileWasOpenedByItsBytes();
    testARefusedReloadLeavesTheRunningPluginAlone();
    testABrokenPluginIsTriedOnceAndNotEveryOtherFrame();
    testABrokenPluginThatChangesIsTriedAgain();
    testACopyThatIsNotKeptIsNotLeftBehind();
    testAMissingPluginIsNotAnError();
    testLoadInPlaceOpensThePluginFromItsOwnPathAndWritesNothing();
    testLoadInPlaceNeverWatches();
    testLoadInPlaceLeavesScriptsRegisteredBeforeItAlone();
    testLoadInPlaceRefusesAWrongPluginWithTheVerdictOfTheCopyingPath();
    testAPluginInAFolderNobodyCanWriteInIsLoaded();
    testLoadInPlaceSaysWhatItDidAndGivesBackWhatItOpened();
    testAFileThatIsNotAWholeImageIsNeverHandedToTheWindowsLoader();
    testAPluginInAFolderWithLettersOutsideAsciiLoadsAndIsNamedPlainly();
    testOnlyACopyNameOfThisPluginIsReadAsOne();
    testWatchingSweepsTheCopiesADeadProcessLeftAndNothingElse();
    testAPluginWhoseCopyCannotBeMadeIsLoadedFromWhereItIs();
    testAWrongPluginWhoseCopyCannotBeMadeIsRefusedOnce();
    testAPluginThatCannotBeCopiedYetIsStillWatched();
    testWatchingAgainAfterALoadFromWhereItIsWatchesAgain();
    testOneCopyThatCannotBeWrittenIsTriedAgainAndNotTakenForTheFolder();
    testAWrongPluginWatchedAfterALoadFromWhereItIsIsOnlyRefused();
}

// The floor is the count (238, the same whether the read-only-folder case could be tried or said NOT CHECKED; Windows makes a few more): it was 8, and the six
// LoadInPlace cases could fall out of runTests() with the suite still green. Raised in step with the cases, never lowered.
TEST_MAIN("test_hotreload", 238)

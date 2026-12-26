#include "core/SimulationHost.hpp"

#include "core/Activation.hpp"
#include "core/Application.hpp"
#include "core/AssetDatabase.hpp"
#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/Input.hpp"
#include "core/InputMap.hpp"
#include "core/Log.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptPluginPath.hpp"
#include "core/ScriptRegistry.hpp"
#include "core/SimulationClock.hpp"
#include "core/StartupWorld.hpp"
#include "core/StateHash.hpp"
#include "platform/ExecutablePath.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <locale>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <utility>

namespace Supersonic {

namespace {

// WHICH INPUT BINDINGS this process's live hosts share (S26, step 1). Input's statics are process-global, so two live hosts have one set of devices and one set of bindings between them;
// that is harmless for a host whose every tick is FED (a queue, a replay: the devices are ignored and a fed tick reads only what it was handed), and a host that set the bindings up
// again would erase what the first one's layers bound. So the second host is accepted when it asks for the same bindings as the first and takes them as they are, and refused when it
// asks for others. The key is what ApplyStartupInputMap reads: the map the manifest names, whether it is a game and its title. Guarded by a mutex because a host is built and destroyed
// by whoever owns it, on whichever thread that is, though never two at once (Input is not thread safe either).
std::mutex g_liveMutex;
int g_liveClaims = 0;
std::string g_liveBindings;

std::string BindingsKey(const GameManifest& manifest) {
    return "inputMap='" + manifest.inputMap + "' game=" + (manifest.isGame ? "yes" : "no") + " title='" + manifest.title + "'";
}

} // namespace

bool SimulationHost::LiveHost::ClaimBindings(const std::string& key) {
    std::lock_guard<std::mutex> lock(g_liveMutex);
    if (g_liveClaims == 0) {
        g_liveBindings = key;
        ++g_liveClaims;
        m_claimed = true;
        return true;
    }
    if (g_liveBindings != key) {
        throw std::logic_error("a SimulationHost is already alive in this process with other input bindings: Input is process-global, so a second host can only share the first one's (" +
                               g_liveBindings + ") and this one asks for " + key + ". Two hosts built from the same manifest's inputMap, game flag and title may be alive together");
    }
    ++g_liveClaims;
    m_claimed = true;
    return false;
}

SimulationHost::LiveHost::~LiveHost() {
    std::lock_guard<std::mutex> lock(g_liveMutex);
    if (m_claimed && --g_liveClaims == 0) g_liveBindings.clear();
}

// THE CONSTRUCTOR, statement for statement against SupersonicApp's, in the app's order, minus what needs a window (HU17, C6). The app's text is the reference, and each
// block below names the app's statement it answers. What is not here is listed in the header, each with why it cannot move a hash.
SimulationHost::SimulationHost(const LaunchOptions& options, const GameManifest* manifest) : m_options(options) {
    // What the command line accepted but probably did not mean (the app's first act, after its own refusal).
    for (const std::string& warning : m_options.warnings) {
        SUPERSONIC_LOG_WARN("LaunchOptions") << warning;
    }

    // A DECLARED manifest wins and skips the lookup, as for the app.
    m_manifest = manifest ? *manifest : GameRuntime::Load();

    // Which bindings this host needs, said before anything of Input's is touched: a host beside another that has the same ones shares them, and one that asks for others throws
    // here with the first still whole (core/SimulationHost.hpp, "A SECOND HOST").
    const bool setsUpBindings = m_live.ClaimBindings(BindingsKey(m_manifest));

    // HU12, as the app does: a game's pack is mounted before anything reads, and a run that cannot open it is refused.
    bool packHoldsAssets = false;
    if (!m_manifest.pack.empty()) {
        std::string why;
        if (!GameRuntime::MountPack(m_manifest.pack, ExecutableDirectory(), m_pack, packHoldsAssets, why)) throw HeadlessRefusal(why);
    }

    // A game settles where its assets resolve from before anything opens a file by relative path, and the editor is left alone: the app's reasons
    // (SupersonicApp.cpp) hold here unchanged, and so do its words.
    if (m_manifest.isGame) {
        const AssetRootChoice anchored = AnchorAssetRoot(packHoldsAssets);
        switch (anchored.source) {
        case AssetRootSource::PackagedFolder:
            SUPERSONIC_LOG_INFO("SimulationHost") << "Packaged game: assets resolve from " << AssetRoot().string();
            break;
        case AssetRootSource::WorkingDirectory:
            SUPERSONIC_LOG_INFO("SimulationHost") << "No assets beside the executable; they resolve from " << AssetRoot().string() << " as the editor's do.";
            break;
        case AssetRootSource::ConfiguredRoot:
            SUPERSONIC_LOG_INFO("SimulationHost")
                << "No assets beside the executable or in the working directory; they resolve from the engine the build named (SUPERSONIC_ASSET_ROOT), "
                << AssetRoot().string() << ".";
            break;
        case AssetRootSource::MountedSources:
            SUPERSONIC_LOG_INFO("SimulationHost") << "The mounted sources hold the assets; relative paths resolve from " << AssetRoot().string() << ".";
            break;
        case AssetRootSource::Unresolved:
            SUPERSONIC_LOG_WARN("SimulationHost")
                << "No assets/shaders beside the executable, in the working directory or at the build's SUPERSONIC_ASSET_ROOT; they resolve from "
                << AssetRoot().string() << ".";
            break;
        }
    }

    // A tick has no clock to follow here, so the step is the one asked for, and 1/60 where none was (a parsed --headless always has one). A caller that built its options without
    // the parser gets the parser's rule: a step that is set is in (0, 1] seconds. An infinite one is fed to a frame as 0 s (RunFrame says so), so no tick would ever run, and with a
    // replay and no --frames nothing would end the run; a NaN or a negative one is no step at all.
    if (m_options.fixedDelta != 0.0f) {
        if (!(m_options.fixedDelta > 0.0f && m_options.fixedDelta <= 1.0f)) {
            std::ostringstream said;
            said.imbue(std::locale::classic());
            said << m_options.fixedDelta;
            throw HeadlessRefusal("--fixed-step wants a step in (0, 1] seconds, got " + said.str());
        }
        m_step = m_options.fixedDelta;
    }

    // The virtual view a layer's ViewportInfo reports, published after pass 1 of every frame by RunFrame, where BuildUI publishes the real one: --window WxH, else the
    // manifest's size, else 1280x720 (GameRuntime::ResolveWindowSize, the rule the window's size follows).
    uint32_t viewWidth = 0;
    uint32_t viewHeight = 0;
    GameRuntime::ResolveWindowSize(m_manifest, m_options.windowWidth, m_options.windowHeight, viewWidth, viewHeight);
    m_driver.SetVirtualView(static_cast<int>(viewWidth), static_cast<int>(viewHeight));

    // Before any system can ask for input, and before the first frame. (Not again for a host that shares the bindings of one alive: they are set, and its layers added theirs.)
    if (setsUpBindings) {
        Input::LoadDefaultBindings();

        // The map the manifest names, or the editor's own default map, over those defaults (core/InputMap.hpp). Before any
        // layer attaches, so a game's own Bind* calls still add on top; a map that cannot be read leaves the defaults.
        ApplyStartupInputMap(m_manifest.inputMap, m_manifest.isGame, m_manifest.title);
    }

    // Scripts: built-ins first, then the plugin, IN PLACE: it is opened from its own path, written beside by nobody and never watched, so two headless
    // processes started together beside one plugin share nothing and a read-only plugin folder loads.
    //
    // A host built BESIDE a live one does not open it again when the live host's scripts are in the registry (S26 review): the registry is the process's, one set of pointers
    // into one module, so there is nothing for a second load to add, and a host that loaded it would take every plugin script of the process away when it went, including a
    // host that failed to build after this line (a scene that did not load, a replay that could not be read), which would end the live host's world. Only the host that loaded the
    // plugin takes the scripts with it when it goes (core/SimulationHost.hpp, "A SECOND HOST"). If the live host has none (no plugin there, or it went first) a peer loads as any host does.
    // And a GAME loads it only when its manifest asks (S30), the app's gate.
    ScriptEngine::RegisterBuiltInScripts();
    const std::filesystem::path plugin = ScriptPluginPath();
    if (!GameRuntime::WantsScriptPlugin(m_manifest)) GameRuntime::WarnOfAPluginNotLoaded(plugin);
    else if (setsUpBindings || ScriptRegistry::Get().PluginScriptCount() == 0) m_hotReload.LoadInPlace(plugin);

    // Answer as a hidden window does (the app's `if (m_options.hidden) Input::IgnoreLiveDevices(true)` and the polling layer's focus from the window each frame): no live
    // pointer, no pad, and a window that never has focus, so the cursor mode never takes hold.
    Input::IgnoreLiveDevices(true);
    Input::SetWindowFocused(false);

    // The contact tracker and the scene manager, for the layers and the script ABI.
    m_driver.PublishContext();

    // The rigs for the animators that run on the tick (HP5), as the app publishes them. Read when one is first met.
    m_registry.ctx().insert_or_assign<AnimationLibrary*>(&m_animationLibrary);

    // Stable entity ids, BEFORE the load (StartupWorld.hpp: the order decides how the load numbers entities and how the hash seeds them).
    EntityIds::Attach(m_registry);

    // Asset identities, before the first scene is read: a SCAN, which writes nothing.
    {
        const auto scanned = AssetDatabase::Instance().Scan("assets");
        if (scanned.ok) {
            SUPERSONIC_LOG_INFO("AssetDatabase")
                << "Assets: " << scanned.identified << " with an identity, " << scanned.unidentified << " without"
                << (scanned.orphaned > 0 ? ", " + std::to_string(scanned.orphaned) + " orphaned sidecar(s) - run --import-assets to recover them" : std::string())
                << "." << std::endl;
        }
    }

    // The scene the run starts in (--scene wins over the manifest) and the world it makes: the load, the manager adopting it and Play, as the app's constructor
    // calls it and the same function. What the app ignores, this refuses.
    m_startupScene = m_options.scenePath.empty() ? m_manifest.startupScene : m_options.scenePath;
    const StartupWorldResult world =
        LoadStartupWorld(m_registry, m_sceneManager, m_playMode, m_startupScene, m_manifest.isGame || !m_options.scenePath.empty());
    if (!world.attempted) {
        throw HeadlessRefusal("nothing to run: no --scene was given and this is not a game, so there is no world to start (a window-less run has no edit mode to sit in)");
    }
    if (!world.loaded.ok) {
        throw HeadlessRefusal("the scene did not load: " + world.loaded.message);
    }
    if (!world.started.ok) {
        throw HeadlessRefusal("the world did not start (Play): " + world.started.message);
    }

    // A scene that names a script nobody registered runs without it, and the app only warns, once, when its tick reaches it: a run nobody watches would read
    // clean about a different world. Checked once, after the load, against the registry, with the words verify-replay.sh greps for (which it maps to NOT CHECKED).
    // LightFlickerScript is the one script the engine drives by name and never through the registry (ScriptEngine.cpp). A DISABLED script is skipped: ScriptEngine looks a name up
    // only for an enabled one, so the app says nothing about it either, and a refusal where the app is silent would stop a scene the windowed app runs without a word. So is a
    // script on an entity that is SWITCHED OFF (core/Activation.hpp): ScriptEngine::Update skips it before the lookup too. One switched on later and then reaching the lookup warns
    // once in the app, as any missing script does.
    {
        std::set<std::string> unresolved;
        for (const auto entity : m_registry.view<ScriptComponent>()) {
            const ScriptComponent& script = m_registry.get<ScriptComponent>(entity);
            if (!script.isEnabled) continue;
            if (!Activation::IsActive(m_registry, entity)) continue;
            if (script.scriptName != "LightFlickerScript" && ScriptRegistry::Get().Find(script.scriptName) == nullptr) unresolved.insert(script.scriptName);
        }
        if (!unresolved.empty()) {
            // The first name leads the sentence (the words the scripts grep); the list of every name the scene lacks follows only where there is more than one.
            std::string others;
            if (unresolved.size() > 1) {
                std::string names;
                for (const std::string& name : unresolved) {
                    if (!names.empty()) names += ", ";
                    names += "'" + name + "'";
                }
                others = " (the scene names " + names + ")";
            }
            const char* remedy = GameRuntime::WantsScriptPlugin(m_manifest)
                                     ? "build the plugin (GameScripts) beside this program"
                                     : "a game loads the plugin (GameScripts) only when game.manifest has \"ScriptPlugin\": true";
            throw HeadlessRefusal("No script named '" + *unresolved.begin() + "' is registered" + others + ", so that behaviour would not run: " + remedy);
        }
    }

    // The recording session, last: it pins the tick length and the run seed from a replay file before any layer attaches, and reads the world just made. False is
    // a replay file that did not load, which the app logs and goes on from as a plain run, and a run nobody watches must not.
    m_session.SetStateDump(m_options.stateDumpPath, m_options.stateDumpTick);
    m_session.SetRecordLimit(m_options.recordLimit);
    if (!m_session.SetUp(m_registry, {m_options.replayPath, m_options.recordPath}, m_startupScene)) {
        throw HeadlessRefusal("the replay file did not load: " + m_options.replayPath + " (the log above says why)");
    }
    if (m_session.Replaying() && m_session.ReplayTickCount() == 0) {
        throw HeadlessRefusal("the replay holds no recorded tick: " + m_options.replayPath + ", so there is nothing to reproduce");
    }

    // A recording that cannot be written is logged by the app at the END of the run, which then exits 0. Here it is found before the first frame, so that a run of
    // a hundred thousand frames is not spent to learn that the disk said no: what InputRecording::Save does before it writes (creates the parent folder, opens the
    // path) is done now, and a file this opened and nothing wrote to is removed again (the folder stays: Save would have made it).
    if (!m_options.recordPath.empty()) {
        const std::filesystem::path target(m_options.recordPath);
        std::error_code ec;
        if (target.has_parent_path()) std::filesystem::create_directories(target.parent_path(), ec);
        bool opened = false;
        if (!ec) {
            const bool existed = std::filesystem::exists(target, ec);
            {
                std::ofstream probe(target, std::ios::binary | std::ios::app);
                opened = probe.is_open();
            }
            if (opened && !existed) std::filesystem::remove(target, ec);
        }
        if (!opened) throw HeadlessRefusal("the recording cannot be written: " + m_options.recordPath);
    }
}

// The app's destructor, in its order: the layers FIRST, so that OnDetach still sees entities; then the registry; then the pointers the registry's context holds
// to members that go below. (The members that go with it are destroyed in reverse of their declaration, the driver first.) The one difference from the app's: OnDetach is game
// code and a destructor is noexcept, so a throw from it stops HERE, said once in the log, where the app's lets it reach std::terminate. A caller that wants to SEE the throw calls
// Detach first (RunHeadless does, inside its own try); what is left for the destructor is then nothing.
SimulationHost::~SimulationHost() {
    try {
        Detach();
    } catch (const std::exception& error) {
        SUPERSONIC_LOG_ERROR("SimulationHost") << "a layer's OnDetach threw while the host was being destroyed: " << error.what() << std::endl;
    } catch (...) {
        SUPERSONIC_LOG_ERROR("SimulationHost") << "a layer's OnDetach threw something that is not a std::exception while the host was being destroyed" << std::endl;
    }
    m_registry.clear();
    m_registry.ctx().erase<ContactTracker*>();
    m_registry.ctx().erase<SceneManager*>();
    m_registry.ctx().erase<AnimationLibrary*>();
}

// LayerStack::Clear with the registry (OnDetach, in reverse push order), once. The flag is set BEFORE the call, so a layer that threw is not asked a second time by the destructor
// (it would throw again, and this time from a destructor); the layers pushed before it are then destroyed without an OnDetach, which is what a throw out of a detach loop means.
void SimulationHost::Detach() {
    if (m_detached) return;
    m_detached = true;
    m_layers.Clear(&m_registry);
}

void SimulationHost::PushLayer(std::unique_ptr<EngineLayer> layer) {
    m_layers.Push(std::move(layer), m_registry);
}

void SimulationHost::RunFrame(float deltaTime) {
    m_driver.RunFrame(deltaTime);
}

int SimulationHost::RunFrames(int n) {
    int ran = 0;
    while (ran < n && !Application::QuitRequested()) {
        m_driver.RunFrame(m_step);
        ++ran;
    }
    return ran;
}

int SimulationHost::RunUntil(const std::function<bool(const SimulationHost&)>& done, int maxFrames) {
    int ran = 0;
    while (ran < maxFrames && !Application::QuitRequested() && !(done && done(*this))) {
        m_driver.RunFrame(m_step);
        ++ran;
    }
    return ran;
}

uint64_t SimulationHost::Hash() const {
    return StateHash::Compute(m_registry);
}

uint64_t SimulationHost::Tick() const {
    const auto* clock = m_registry.ctx().find<SimulationClock>();
    return clock != nullptr ? clock->runTick : 0;
}

bool SimulationHost::Finish(std::ostream& out) {
    return m_session.Finish(m_registry, m_options.recordPath, out);
}

bool SimulationHost::ReplayExhausted() const {
    return m_session.ReplayExhausted(Tick());
}

} // namespace Supersonic

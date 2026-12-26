#pragma once

#include "core/AnimationLibrary.hpp"
#include "core/ContactTracker.hpp"
#include "core/GameRuntime.hpp"
#include "core/HotReloadEngine.hpp"
#include "core/LaunchOptions.hpp"
#include "core/LayerStack.hpp"
#include "core/PlayMode.hpp"
#include "core/RecordingSession.hpp"
#include "core/SceneManager.hpp"
#include "core/SimulationDriver.hpp"
#include "core/TickPacer.hpp"

#include <entt/entt.hpp>

#include <cstdint>
#include <functional>
#include <iosfwd>
#include <memory>
#include <stdexcept>
#include <string>

namespace Supersonic {

class EngineLayer;

// WHY A HOST WILL NOT RUN (HU17, C6). Thrown by SimulationHost's constructor for a start that the app would LOG and go on from, and that a run nobody
// watches must not: a scene that did not load ("Falling back to the built-in scene" and Play), no scene at all outside a game (the app sits in Edit mode and
// never ticks), Play that failed, a replay file that did not load or holds no tick, a recording that cannot be written, a scene that names a script
// nobody registered (an enabled one: the app is silent about a disabled script, and so is the host), and a fixed step that is set and is not in (0, 1] seconds (the parser's rule,
// for a caller that built its options without it). RunHeadless turns it into `[Headless] <what>` on stderr and an exit status of 2; any other exception is
// `[Headless] fatal: <what>`, also 2.
class HeadlessRefusal : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// A WORLD WITH NO WINDOW, no device and no audio (HU17, C6): the simulation's owner for a caller that wants frames of virtual time and a hash.
//
// It owns what SupersonicApp owns of the simulation (a registry, a layer stack, a scene manager, a contact tracker, a pacer, a recording session and a
// PlayMode) and a SimulationDriver declared LAST, so it is destroyed first and nothing it borrows is gone while it exists, and its constructor is the app's, statement
// for statement and in the app's order, minus what needs a window: it logs the options' warnings, reads the manifest, anchors the asset root for a game, loads
// the default input bindings, registers the built-in scripts and loads the plugin IN PLACE (HotReloadEngine::LoadInPlace: no shadow copy, so two headless processes
// beside one plugin write nothing, a read-only plugin folder loads, and the plugin is never watched), answers as a hidden window does (the live devices ignored, the window
// unfocused), publishes the driver's two pointers, attaches the registry's ids BEFORE the load (the order is a determinism property: StartupWorld.hpp says why),
// scans `assets`, starts the world (the scene load and Play) and sets the recording session up, which pins the tick length and the run's seed from a replay file
// before any layer attaches. PushLayer is LayerStack::Push and nothing more.
//
// WHAT IT DOES NOT DO, each of them something that cannot move a hash: it starts no job system (JobSystem::Dispatch runs inline when no pool is up; the one dispatch a tick
// can reach is a hull collider's tangent generation (MeshData::computeTangents, when the collider's model is loaded inside a tick). That loop writes only its own vertex, and the
// collider reads positions alone, so the hash cannot see a tangent. What holds that the pool changes no byte of a tangent is test_meshgen's
// testLargeMeshIsIdenticalWithAndWithoutWorkers (16,384 vertices, eight dispatch groups, a pool of four against none). Corpus line K21 and
// testTheHullColliderLoadsTheSameHeadless do NOT hold it: their model has 48 vertices, which is ONE group of the 2048 Dispatch is given, and one group runs inline even with a pool
// up; they hold that a hull collider loaded inside a tick works in a host with no pool), builds no demo scene (initECS is the editor's), opens no audio
// engine and installs no AudioSystem hook, builds no material library (the animation library it publishes is read only by the animators marked `simulated`, whose tick is in the
// driver, HP5: the frame's animation system never runs here), keeps no SimCounts, no time-travel recorder and no asset watcher, calls
// HotReloadEngine::Poll never, runs no self-check, and publishes no ctx pointer the renderer or the window owns (MeshRegistry*, TextureRegistry*, UIImageStore*, WindowControl*,
// RenderScaleControl*, ScreenOverlay*, WorldShapes*, the render stats and the GPU timings): a layer must `find<>` them, as both live games' layers do in the sites sampled, and
// one that dereferences one unguarded in OnFixedUpdate would crash here. The script ABI's animation block reads as absent for a skinned mesh whose scene wrote no `Animator` (`playClip`
// does nothing, `isPlayingClip` answers 0), since that one is made by the per-frame animation system; a frame-clocked animator the scene did write does not move here and is in no
// hash, so a script that branches on it and writes hashed state drifts here only. One marked `simulated` runs on the tick here as in a window and is hashed (HP5).
//
// A SECOND HOST (S26, step 1; it was "one live host at a time, temporarily" until then). Input is process-global (core/Input.cpp's statics: 42 of them, read at 309 sites), so two
// live hosts have ONE set of devices and ONE set of bindings between them. That is harmless for a host whose every tick is FED (a TickInputProvider: a queue the network fills, a
// replay): a fed tick reads only what it was handed, through the bracketed swap of `Input::BeginReplayedTick` to `EndReplayedTick`, never the devices, and a host ignores the live
// devices anyway. The hosts take turns by FRAME (a frame runs its ticks to the end, so the brackets never overlap), so each world is handed its own input and its hash at every tick is
// the hash of the same host run alone (test_simdriver, "PEERS": three schedules, the live devices pressed, a control that swaps what they are fed). What the hosts share they share on
// purpose, so the rule is about the bindings: a second host is accepted when its manifest asks for the SAME ones as the live host (the same `inputMap`, `isGame` and `title`, which is
// what ApplyStartupInputMap reads), takes them as they are and does not set them up again (a second LoadDefaultBindings would erase what the first host's layers bound); a host that
// asks for others throws std::logic_error naming both ("already alive ... other input bindings"), before it has touched Input. The key is cleared when the last host is gone.
//
// WHAT IS STILL THE PROCESS'S, each of them measured: Application's quit latch (a quit asked by a layer of either host stops every host's RunFrames until it is cleared), and the script
// registry, which holds the PLUGIN's scripts: HotReloadEngine::unload, run by the destructor of a host that LOADED the plugin, unregisters all of them, so that host, if it is destroyed first,
// takes the survivors' plugin scripts with it. A host built beside a live one that has the plugin's scripts in the registry opens nothing (the scripts are the process's, so there is nothing
// to add) and so takes nothing when it goes, however it goes: destroyed first, refused for other bindings, or failed to build (a scene that is not there, a replay that cannot be read);
// and an engine that opened no module unregisters nothing. In-process peers of a plugin world are therefore for peers that end together or in the order they were built; a plugin game's
// peers are processes (S26, round 3). A SupersonicApp beside a host is not counted by the rule and shares Input the same way. A host built from another thread than the one running the
// other is not supported: Input is not thread safe either. Sequential reuse (construct, run, destroy, construct) is supported, and THE CONSTRUCTOR RESETS NO PROCESS GLOBAL: not the quit
// latch (Application::ClearQuitRequest), not the Input statics, not the script registry. A caller that wants a clean slate (a suite between cases) clears them itself.
class SimulationHost {
public:
    // `manifest` is a game's declared self, as SupersonicApp takes it (null: GameRuntime::Load(), the game.manifest beside the executable).
    // Throws HeadlessRefusal for a start the app would only log, std::logic_error for a second live host that asks for other input bindings than the first, and whatever a layer's OnAttach
    // or the loaders throw.
    explicit SimulationHost(const LaunchOptions& options, const GameManifest* manifest = nullptr);
    ~SimulationHost();

    SimulationHost(const SimulationHost&) = delete;
    SimulationHost& operator=(const SimulationHost&) = delete;

    // Attached at once (LayerStack::Push: OnAttach, then the scene generation is recorded), in push order. Nothing else: no log line, no event pump.
    void PushLayer(std::unique_ptr<EngineLayer> layer);

    entt::registry& Registry() { return m_registry; }
    const entt::registry& Registry() const { return m_registry; }
    SimulationDriver& Driver() { return m_driver; }
    RecordingSession& Session() { return m_session; }
    const RecordingSession& Session() const { return m_session; }

    // ONE FRAME of virtual time of `deltaTime` seconds (SimulationDriver::RunFrame, whose contract says what is fed and what is omitted).
    void RunFrame(float deltaTime);

    // `n` frames at the run's step (the options' --fixed-step, 1/60 when it was not given: a host has no clock to follow), stopping early when
    // Application::QuitRequested() becomes true (checked before each frame). Returns the frames it ran. The unit of work is the FRAME, because only the frame is
    // cadence-exact: a tick count would not say how a run was cut.
    int RunFrames(int n);

    // Frames at the run's step until `done(*this)` is true or `maxFrames` have run or the quit latch is set. `done` is evaluated BETWEEN frames: before the first
    // and after each, so it never starts a frame once true. Returns the frames it ran; a caller that needs to know why it stopped asks `done` again.
    int RunUntil(const std::function<bool(const SimulationHost&)>& done, int maxFrames);

    // StateHash::Compute over the registry now: the value a final checkpoint of a replay would hold after the last frame's last phase.
    uint64_t Hash() const;

    // The RUN's tick (`SimulationClock::runTick`): the ticks the host has run, which a scene load does not restart (`SimulationClock::tick`, the scene's, does).
    // Since S19 this is the number a replay's end, the result line's `ticks=` and a recording's index are measured in; equal to the scene's for a run that never loads.
    uint64_t Tick() const;

    // The recording session's end: writes the recording (false when it could not be saved: logged, as in the app) or says on `out` whether the replay reproduced,
    // in the words tools/verify-replay.sh greps. Call once, after the last frame.
    bool Finish(std::ostream& out);

    // Whether a replay has no recorded tick for the clock's tick now (RecordingSession::ReplayExhausted): what a loop with no --frames asks at the TOP of each frame.
    bool ReplayExhausted() const;

    // Detaches the layers NOW, with the world whole (LayerStack::Clear with the registry: OnDetach in reverse push order), once: a second call does nothing. It is what the destructor
    // does first. OnDetach is game code that may throw and a destructor cannot let it out (that is std::terminate), so RunHeadless calls this inside its own try, after it has read
    // the hash and before it prints the result line, and a throw is `[Headless] fatal: <what>` with exit 2 like any other. A layer that threw ends the detaching: the layers pushed
    // before it are destroyed without an OnDetach, and it is not asked again. The destructor of a host that was never detached does the same and swallows (and logs) what comes out.
    void Detach();

    // The scene the run started in (--scene, else the manifest's), the frame step in seconds, and the options and manifest as the host holds them.
    const std::string& StartupScene() const { return m_startupScene; }
    float Step() const { return m_step; }
    const LaunchOptions& Options() const { return m_options; }
    const GameManifest& Manifest() const { return m_manifest; }

private:
    // The first member, so that it is constructed first and destroyed last: the claim on the process's input bindings, which a throwing constructor must give back. (A constructor that throws
    // never runs its destructor, so whatever it built has to be owned by a member that was already constructed.)
    struct LiveHost {
        LiveHost() = default;
        ~LiveHost();
        LiveHost(const LiveHost&) = delete;
        LiveHost& operator=(const LiveHost&) = delete;

        // Says which input bindings this host needs, once its manifest is known and BEFORE anything of Input's is touched. True: no other host is alive, so this one sets them up. False:
        // another is alive with the same ones, so this one shares them and must not set them up again (a second LoadDefaultBindings would erase what the first one's layers bound).
        // std::logic_error when another is alive with other ones: one process has one set.
        bool ClaimBindings(const std::string& key);

    private:
        bool m_claimed{false};
    } m_live;

    // The game's pack (HU12, GameManifest::pack), mounted for as long as the host lives.
    AssetIO::ScopedMount m_pack;

    // Declared in the app's order where the app declares them (the tracker before the registry, which holds a raw pointer to it and dies first), and the
    // driver LAST.
    ContactTracker m_contactTracker;
    LaunchOptions m_options;
    SceneManager m_sceneManager;
    HotReloadEngine m_hotReload;
    PlayMode m_playMode;
    GameManifest m_manifest;
    // The rigs of the animators that run on the tick (HP5), read on the CPU: published as `AnimationLibrary*`, before the registry that holds the pointer.
    AnimationLibrary m_animationLibrary;
    entt::registry m_registry;
    LayerStack m_layers;
    bool m_detached{false};
    TickPacer m_pacer;
    RecordingSession m_session;
    float m_step{1.0f / 60.0f};
    std::string m_startupScene;
    SimulationDriver m_driver{SimulationDriver::Parts{m_registry, m_layers, m_pacer, m_contactTracker, m_sceneManager, m_session}};
};

} // namespace Supersonic

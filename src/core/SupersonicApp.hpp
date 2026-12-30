#pragma once

#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include <entt/entt.hpp>

#include "core/DynamicResolution.hpp"
#include "core/PerfOverlay.hpp"
#include "core/RenderScaleControl.hpp"
#include "core/ResourceControl.hpp"
#include "core/SceneDepthControl.hpp"
#include "core/ShadowQualityControl.hpp"
#include "core/CursorDriver.hpp"
#include "core/DebugDraw.hpp"
#include "core/WorldShapes.hpp"
#include "core/ScreenOverlay.hpp"

#include "platform/Window.hpp"
#include "platform/NativeWindowControl.hpp"
#include "renderer/VulkanContext.hpp"
#include "renderer/VulkanDevice.hpp"
#include "renderer/VulkanSwapchain.hpp"
#include "renderer/VulkanRenderer.hpp"
#include "editor/EditorLayer.hpp"
#include "core/AudioEngine.hpp"
#include "core/HotReloadEngine.hpp"
#include "core/AssetRefs.hpp"
#include "core/AssetWatcher.hpp"
#include "core/PlayMode.hpp"
#include "core/GameRuntime.hpp"
#include "core/Components.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/ContactTracker.hpp"
#include "core/SimCounts.hpp"
#include "core/InputRecording.hpp"
#include "core/RecordingSession.hpp"
#include "core/SimulationDriver.hpp"
#include "core/LayerStack.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/MaterialLibrary.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SceneManager.hpp"
#include "core/UISystem.hpp"
#include "core/FrameLimiter.hpp"
#include "core/FrameRateControl.hpp"
#include "core/TickPacer.hpp"

namespace Supersonic {

class SupersonicApp {
public:
    // `manifest` lets a game DECLARE ITSELF rather than be discovered.
    //
    // Without it the only way to be a game was to have a `game.manifest` beside
    // the executable, which is what the packager writes - so a game linking the
    // engine and building its own world in a layer was, on its own developer's
    // machine, the editor: it got the demo scene it did not ask for, sat in edit
    // mode, and never ran a tick. Its layer's OnFixedUpdate was never called,
    // which is a game that does not start.
    //
    // Passing one skips the file lookup entirely. Null keeps the old behaviour
    // and is what the engine's own main() does.
    explicit SupersonicApp(const LaunchOptions& options = {},
                           const GameManifest* manifest = nullptr);
    ~SupersonicApp();

    SupersonicApp(const SupersonicApp&) = delete;
    SupersonicApp& operator=(const SupersonicApp&) = delete;

    void Run();

    // ---- The seam a game lives in ----
    //
    // The registry was private and the frame was a closed sequence, so there
    // was nowhere for anyone else's code to be. These are the whole of the
    // opening: somewhere to put systems, and access to the world they operate
    // on.
    //
    // Push before Run. A layer pushed after it starts is attached correctly,
    // but the frame it lands in has already begun.
    void PushLayer(std::unique_ptr<EngineLayer> layer);

    // The scene. Handed out deliberately: an ECS whose registry is private is
    // an ECS only its author can use, and every alternative - a wrapper
    // re-exporting a chosen subset, a message queue, a component registration
    // API - is a smaller EnTT that a game has to learn instead of the one it
    // already knows.
    entt::registry& Registry() { return m_registry; }

    // The editor's UI layer, for a host that drives it: the viewport tool and the selection a scripted run starts with
    // (tests/collider_tool_host.cpp, which makes the editor's collider tool visible to --screenshot-ui). The app always owns one, in a
    // game too (it draws the game view), so this is never null. Defined in SupersonicApp.cpp, not here: test_simdriver reads this header as
    // text and holds that nothing in it takes the editor layer's pointer early (the scene-loaded hook must read it when it is called).
    EditorLayer* Editor();

    // How many layers are attached, for the editor and for tests.
    std::size_t LayerCount() const { return m_layers.Size(); }

private:
    void initECS();

    // Reads the window's events during the constructor and while a layer is
    // attached, when the game asked (GameManifest::pumpEventsDuringStartup).
    // A no-op otherwise, and on a platform whose window is not GLFW's.
    void pumpStartupEvents();

    // Before the swapchain is made: waits out a minimised window and clears the
    // resized flag the pumps may have raised. A no-op unless the game opted in.
    void settleWindowForSwapchain();

    // Read the frame just presented back and write it as a PNG. One function
    // for --screenshot and --screenshot-every: on the last frame both read the
    // same presented image, through this function, in the same loop iteration,
    // so the two files cannot differ by a byte.
    void writeScreenshot(const std::string& path);

    // The same for --screenshot-ui, from the swapchain copy the renderer made
    // of that frame (VulkanRenderer::ReadSwapchainCapture). Not consuming, so
    // the last stamped frame and the final file are one copy, twice.
    void writeUiScreenshot(const std::string& path);

    // What a game asked of the resources (ResourceControl.hpp) and what --report-resources prints, run at the frame's safe point and once at the end.
    void serviceResources(bool worldChanged, bool endOfRun);

    // S9. What a game asked of the present mode and the frame limit since last frame, handed on: the swapchain's request (a
    // rebuild at the top of the next DrawFrame, only if it differs from what is in force) and the limiter's limit; and, for
    // `--present a,b`, the one switch, made through the same call a game makes at a frame that is not owed a capture. Called once
    // a frame with the number of the frame about to be drawn, after the window's own requests and before anything is polled.
    void applyPresentRequests(long long frame);

    // What a game asked through FrameRateControl (core/FrameRateControl.hpp) goes into the limiter, and what is in force is published
    // back. Called once a frame, after applyPresentRequests, which drops a request here older than the limit it applied, so that of
    // the two doors the one asked last wins.
    void applyFrameRateRequest();

    // Tells DynamicResolution the frame limit in force (its cap), from whichever source. With `startAgain`, a changed one
    // restarts the automatic picture (restartDynamicResolution); a held size only takes the new cap.
    void followFrameCap(bool startAgain);
    void restartDynamicResolution();

    // Tells WindowControl and DynamicResolution what the swapchain was built with, when it was rebuilt since last told (its
    // BuildCount moved): the mode in force and the modes offered, and whether the display now paces the loop. Called once an
    // iteration after DrawFrame, where a rebuild happens, and once before the first.
    void reportPresentChange();

public:
    // Whether a --replay run disagreed with the hashes it was checked against.
    //
    // Read by main() to choose the exit status, because a verification that
    // reports failure only in its own log is one no CI job can act on - and
    // being runnable without a person watching is the whole point of a replay.
    bool ReplayDiverged() const;

    // Whether a --replay run with --frames STOPPED ADVANCING, with recorded ticks left: the game
    // was paused (or its time scale set to 0) from per-frame code and nothing resumed it. A tick cannot
    // pause the game - the dial refuses that, because no tick runs while paused and a hidden replay
    // has no live device to resume - but a layer's OnUpdate can ("the player died"), and the loop would
    // then sit still and the run end as "Replay reproduced X of N" with exit status 0: a verification
    // that passes without checking most of what it was asked to. After TickPacer::kReplayStallFrames
    // such frames the run logs an error naming the tick, stops, and main() fails it. A watched replay
    // (no --frames) is never failed: a person can resume it.
    bool ReplayStalled() const;

    // How many PNGs --screenshot, --screenshot-ui and --screenshot-every
    // actually wrote. Read by main() against LaunchOptions::CapturesOwed,
    // counted on success rather than on failure so that no failure path,
    // present or future, can be missed by the count.
    long long CapturesWritten() const;

private:

    // The game's pack (HU12, GameManifest::pack). Before the job system's lifetime, so that it is destroyed after it: a worker's decode may still be reading it.
    AssetIO::ScopedMount m_pack;

    // The job system's workers are started in the constructor and stopped in the destructor's body, and a constructor that
    // throws never runs its destructor. A start that failed after the workers came up (a shader that will not open, no
    // GPU the engine accepts, a refused swapchain) therefore left them waiting on the pool's condition variable, and the
    // process hung at exit in the pool's own destructor instead of returning its error: a script or a CI job waiting on
    // that exit code waited forever. A member IS destroyed when the constructor throws, and this one is declared first (after the pack
    // mount, which outlives it) so it is destroyed last, after every member a worker could still be holding a reference to. JobSystem::Shutdown is safe
    // to call twice and without Initialize, so the destructor's own call and a start that never got that far are both fine.
    struct JobSystemLifetime {
        ~JobSystemLifetime();
    } m_jobSystemLifetime;

    ContactTracker m_contactTracker;
    AssetWatcher m_assetWatcher;
    // When the frame tells the watcher what the scene names (S31): the first frame, every eighth after it, after a scene load (SceneGeneration moved)
    // and when a drag-drop ends.
    AssetSweepPacer m_assetSweepPacer;
    AssetRefs::SweepSignal m_sweepSignal;
    std::string m_watchedScenePath;   // the open scene's file, as the sweep last told the watcher (the editor only; S31)
    bool m_dragDropWasActive{false};
    LaunchOptions m_options;

    // Which scene is open. Owned here rather than by the editor, and published
    // into the registry context as a pointer, because a scene switch is a GAME
    // operation: a menu opening a level, a level loading the next one, a death
    // restarting the current one. While the editor owned it, a packaged game
    // was exactly one scene for the whole of its life - the manifest named a
    // startup scene and nothing could ever ask for a different one.
    SceneManager m_sceneManager;

    std::unique_ptr<Window> m_window;

    // What a game may ask of the window - fullscreen, a size, the modes its
    // monitor offers - published into the registry context as WindowControl*.
    // Its requests are applied at the top of the frame, before events are
    // polled; see NativeWindowControl::ApplyPending.
    std::unique_ptr<NativeWindowControl> m_windowControl;
    // The game's custom cursor (HS21): the table is the window control's; this shows it through the platform (m_cursorDevice, made with the renderer's UI images).
    CursorDriver m_cursorDriver;
    std::unique_ptr<CursorDevice> m_cursorDevice;

    std::unique_ptr<VulkanContext> m_vulkanContext;
    std::unique_ptr<VulkanDevice> m_vulkanDevice;
    std::unique_ptr<VulkanSwapchain> m_swapchain;
    std::unique_ptr<VulkanRenderer> m_renderer;

    // The editor owns the offscreen viewport target and is driven by Run(),
    // not by the renderer. See EditorLayer for why that ordering matters.
    std::unique_ptr<EditorLayer> m_editorLayer;
    std::unique_ptr<DynamicResolution> m_dynamicResolution;
    // The controller's configuration as the game gave it (with the start size the budget chose), kept so that the overlay's
    // Auto preset can restore it after a fixed size was tried.
    DynamicResolutionConfig m_resolutionConfig;
    // What a game may ask of the size (RenderScaleControl.hpp), published into the registry context. The scale the controller
    // started at (a fixed request is a share of it), the floor as the game declared it before the pixel floor raised it, the
    // window height that floor was last worked out for, and whether the picture is held at a fixed size (by a request or by
    // the overlay's presets) so that a window's resize does not move the floor under it.
    RenderScaleControl m_renderScaleControl;
    ShadowQualityControl m_shadowQualityControl;   // HK5: published into the registry context
    SceneDepthControl m_sceneDepthControl;         // HK6: published into the registry context
    ResourceControl m_resourceControl;             // HU13: published into the registry context
    AssetRefs::SweepSignal m_resourceSignal;       // and when the loaded world is another one, for its scene budget and report
    float m_controllerStartScale{1.0f};
    DynamicResolutionConfig m_declaredResolution;   // as the game gave it, with the start size its budget chose
    std::uint32_t m_floorWindowHeight{0};
    bool m_scalePinned{false};
    float m_pinnedFraction{0.0f};   // the share of the start size a request pinned the picture at; 0 where the overlay pinned it
    // E50: the share of the start size a Capped request put the ceiling at; 0 for none. m_resolutionConfig stays the game's
    // own (uncapped), so the overlay's Auto preset still means the game's configuration; the ceiling is worked out from this
    // whenever a controller is configured under it (DynamicResolution::ForRequest), a new window height included.
    float m_cappedFraction{0.0f};
    // E50: the scene the game last noted (RenderScaleControl::NoteScene), kept so that a controller built anew (a pick of
    // Automatic) takes it up again. Empty until a game notes one.
    std::string m_sceneKey;
    std::uint32_t m_sceneLines{0};
    // The app came back from the background since the controller last observed a frame (a borrowed window only).
    bool m_resumeForController{false};

    // The readout and log of how the frames run (PerfOverlay.hpp); null unless the manifest asks. The ticks the last
    // iteration ran, because the loop reads the previous iteration's profiler zones at the top of the next.
    std::unique_ptr<PerfOverlay> m_perf;
    int m_perfTicks{0};
    // GameManifest::gpuTimers or --gpu-timers was set (whether the device could honour it is the renderer's to say).
    bool m_gpuTimersAsked{false};
    // The SimCounts of the last frame that stepped physics, for the editor's statistics panel (a frame with no tick would
    // otherwise blank its rows).
    SimCounts m_lastSteppedSimCounts{};
    // What the overlay needs to know about where the numbers are taken: the strings once, the numbers each frame.
    PerfOverlay::Environment m_perfEnv;
    // When the sound's lines in it are next made (S34): once a second, not once a frame.
    std::chrono::steady_clock::time_point m_audioReadoutDue{};
    void RefreshPerfEnvironment();

    // Real output device. Degrades to a documented no-op where no backend is
    // compiled, instead of silently discarding every computed volume.
    std::unique_ptr<AudioEngine> m_audioEngine;
    std::unique_ptr<AnimationLibrary> m_animationLibrary;
    std::unique_ptr<MaterialLibrary> m_materialLibrary;

    // Watches the script plugin and swaps it in when it is rebuilt.
    std::unique_ptr<HotReloadEngine> m_hotReload;
    uint32_t m_pluginLoadsAtStartup{0}; // what GetReloadCount said once startup was done: a load after that happened during the run (S30)

    // Edit / Play / Paused, with a scene snapshot restored on Stop.
    PlayMode m_playMode;

    // Empty (isGame false) in the editor, which is the usual case.
    GameManifest m_manifest;

    entt::registry m_registry;

    // Immediate-mode world-space shapes, owned here rather than in the
    // registry: the registry is CLEARED by a scene load, and a buffer a game
    // layer holds a pointer to must not be one of the things that goes.
    WorldShapes m_worldShapes;

    // The screen overlay, owned here for the same reason: a game's HUD is
    // emitted from a layer, into a buffer that must survive a scene load.
    ScreenOverlay m_screenOverlay;

    // A game's own systems. Empty in the editor, which is why nothing else in
    // this file changes shape when there is no game.
    LayerStack m_layers;

    // Escape was pressed while a game held the pointer, so the editor has it
    // back until the viewport is clicked again. Latched rather than momentary:
    // a game asks for the lock every frame, so a one-frame release would be
    // swallowed before anyone could move the mouse. Editor only.
    bool m_escapeReleasedCursor{false};

    // Whether a --hidden run has said once that it dropped a game's window
    // request. Once, because a game re-applying its settings every frame
    // would otherwise write the same line sixty times a second.
    bool m_droppedHiddenWindowRequest{false};

    // Run has begun: the frame loop reads the window's events itself, and the
    // startup pumps stop.
    bool m_running{false};

    // Physics runs on a fixed step fed by this accumulator, so a stalled frame
    // cannot integrate a two-second delta in one go. The accumulator, the tick cap and the
    // write-off of what the cap refuses live in TickPacer, so a suite can run the very
    // arithmetic the loop runs.
    TickPacer m_pacer;

    // The frame limit (S9): waits at the END of an iteration, after DrawFrame and never inside a tick. The resolution controller
    // is fed the whole iteration, that wait included, and is told the limit (followFrameCap). With no limit, the default, it
    // reads no clock and sleeps never.
    FrameLimiter m_limiter;
    // The same limiter's other front door, published into the registry context as FrameRateControl*.
    FrameRateControl m_frameRateControl;
    bool m_overlayCapReported{false};   // HP2: said once that a scene has more overlay cameras than are drawn
    // The swapchain's build count the last time WindowControl was told (reportPresentChange).
    uint32_t m_reportedPresentBuilds{0};
    // `--present a,b` has made its switch.
    bool m_presentSwitched{false};
    // A game's limit was ignored under --fixed-step, and said so once.
    bool m_notedFixedStepLimit{false};

    // The run being written down, or the one being played back, and what a replay decided about itself
    // (core/RecordingSession.hpp: SetUp at the end of the constructor, Step at the top of every tick, Finish after the loop).
    // At most one of recording and replaying is ever set - LaunchOptions refuses both, because a run recording the input
    // it is being fed writes a file that agrees with itself by construction.
    RecordingSession m_recordingSession;

    // writeScreenshot and writeUiScreenshot, each file that reached the disk.
    long long m_capturesWritten{0};
    // writeScreenshot has said that its picture holds no screen overlay (the overlay was drawn on the window).
    bool m_screenshotOverlayNoted{false};

    // THE TICK AND THE FRAME'S OTHER PHASES (core/SimulationDriver.hpp), borrowing the registry, the layers, the pacer, the contact
    // tracker, the scene manager and the recording session above, and owning what the moved text alone writes: the tick's two contact
    // lists, the frame's list for the editor's count, the debug view's held copy of the last tick's, and the dial's pause as the frame
    // saw it. Declared LAST, so it is destroyed FIRST and nothing it borrows is gone while it exists: the tracker in particular is
    // declared before the registry and dies after it, with a raw pointer to it in the registry's context, and stays where it is.
    //
    // THE HOOK is the editor's reaction to a scene load (selection and undo describe a scene that is no longer open). It reads
    // `m_editorLayer` WHEN IT IS CALLED: the editor layer is made later in the constructor than this member, so a capture of
    // `m_editorLayer.get()` taken here would be null for ever, and the null guard (the original's) would turn that into silence.
    SimulationDriver m_driver{SimulationDriver::Parts{m_registry, m_layers, m_pacer, m_contactTracker, m_sceneManager, m_recordingSession},
                              [this](const SerializationResult& result) {
                                  // S13: a loaded scene's HUD pictures are read now, not on the first frame that draws them.
                                  if (result.ok) UISystem::PrefetchImages(m_registry);
                                  if (m_editorLayer) {
                                      m_editorLayer->OnSceneLoaded(m_registry, result);
                                  }
                              }};
};

} // namespace Supersonic

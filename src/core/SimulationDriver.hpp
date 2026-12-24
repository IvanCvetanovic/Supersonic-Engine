#pragma once

#include "core/DebugDraw.hpp"
#include "core/PhysicsSystem.hpp"

#include <entt/entity/fwd.hpp>

#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace Supersonic {

class ContactTracker;
class LayerStack;
class RecordingSession;
class SceneManager;
class TickPacer;
struct SerializationResult;
namespace RuntimeState {
struct Block;
}

// THE TICK, AS ONE FUNCTION (HU17, C3).
//
// The simulation half of a frame lived in the middle of SupersonicApp::Run, a 1500-line function that also holds the window, the
// swapchain, the editor and the renderer, so nothing could run the tick without a window and a device, and a suite that wanted
// the app's order wrote a copy of it (tests/test_determinism.cpp, test_timecontrol.cpp, test_events.cpp, tests/SpeedScenes.hpp,
// a game's own pump, and the frozen transcription in tests/test_simdriver.cpp). Simulate is that block MOVED, not
// rewritten: the clock and the values taken once a frame, TickPacer::BeginFrame, the loop with its twenty named steps and BOTH of
// its breaks, EndFrame, the dropped seconds, alpha and the stall guard, in the app's order, with the app's profile scopes. The
// only edits are the renames a move forces (`m_registry` is `m_p.registry`, `m_pacer` is `m_p.pacer`, the frame's three locals are
// the fields of `in`, `m_options.maxFrames > 0` is `in.nobodyWatching`, and the recording session's accessors are the session's)
// and the one statement a move forces (the dial's reference, `TimeControl::Get`, which Run holds for the code outside the block).
//
// IT BORROWS. The registry, the layer stack, the pacer, the contact tracker, the scene manager and the recording session stay
// owned by whoever owned them: the app declares them before the driver and the driver LAST, so the driver is destroyed first and
// nothing changes owner or destruction order. The tracker is deliberately not here: it is declared before the registry and dies
// after it, with a raw `ContactTracker*` in the registry's context, and inside a driver declared late it would die first.
//
// WHAT IT OWNS is exactly what the moved text alone writes: the two scratch lists of the tick (the contacts of one physics step
// and of one tick), the frame's contacts for the editor's count, the debug view's held copy of the last tick's, and whether the
// dial was paused when the frame's ticks were paced. Their names are the names they had in the app (the source-text case of
// tests/test_debugdraw.cpp reads `m_frameContacts.insert(...); m_debugContacts.OnTick(m_contacts);` in this file's .cpp).
//
// ONE TICK FUNCTION, not a function per tick: the two `break`s (a replay out of recorded ticks, and a scene load asked for by a
// tick) would become return values, which is where a slip hides. The TICK takes no std::function and no per-tick hook; the one std::function
// of the class is the host's per-LOAD hook (SceneLoadedHook, below), called once for a scene load the frame applied and by nothing in the tick.
//
// THE FRAME'S OTHER PHASES (C4). Every other statement of the frame that needs no window, device, audio or editor is a phase of this class,
// LIFTED out of Run at the statement where it stood, and Run calls it where it stood, with every condition evaluated where it was evaluated:
// PreSimulate (the input discard, SyncScene, the paused flag's clear), Interpolate, UpdateLayers, ResolveWorldTransforms (both passes),
// ApplyPendingSceneLoad and CloseFrameInput (the click discard and the tracker's republish). Run hands them the values it had in hand, as plain
// bools, so a phase never reads the editor's play state: the gate (`ShouldSimulate() || stepping`, not rewinding) and the edit-mode clears
// stay Run's, and so does everything that writes the app's own members.
//
// RunFrame (below) is the ONE definition of the frame minus presentation, for a caller with no window: the same phases in the same order, with
// the editor's operands fixed to what a headless run has (playing, not stepping, nothing thrown away by a clamp, nobody watching). The app's
// Run and RunFrame are two statements of one order; tests/test_simdriver.cpp holds them together by a source-text case (order and spelling)
// and holds RunFrame to the frozen transcription of the old frame, world by world.
//
// WHAT STAYS IN Run: the window, the devices (InputPolling::Poll, the camera), the editor's gates, audio, animation and particles, the
// time-travel record, the editor wiring and BuildUI, the edit-mode clears, ImGui::Render, and everything after. The driver never sets a wall
// clock on the pacer, which is what makes RunFrame virtual time.
//
// THE START OF A RUN (C5). PublishContext publishes the two pointers the layers read (the contact tracker and the scene manager) once, at the place the
// app's constructor published them; with LoadStartupWorld (core/StartupWorld.hpp) and ScriptPluginPath (core/ScriptPluginPath.hpp), which are the rest of
// the constructor's startup moved out word for word, it is what a host with no window calls instead of retyping the constructor.
class SimulationDriver {
public:
    // What it borrows. References, so a driver cannot be built without them and cannot be pointed elsewhere.
    struct Parts {
        entt::registry& registry;
        LayerStack& layers;
        TickPacer& pacer;
        ContactTracker& contactTracker;
        SceneManager& sceneManager;
        RecordingSession& recording;
    };

    // What the frame hands the simulation: values Run had as locals when it reached the block. EVERY field has a default,
    // because a frame handed none of them (a default-constructed input) must read as the quiet frame it is, and the original
    // carries `bool framePaused = false;` for the same reason.
    struct FrameInput {
        float deltaTime{0.0f};          // what the simulation is fed this frame (ComputeFrameDelta's deltaTime)
        double clampedAway{0.0};        // the real seconds the clamp threw away, for the dial to scale and the clock to count
        bool stepping{false};           // the editor's Step: exactly one tick, whatever the display rate
        bool nobodyWatching{false};     // --frames was given: nobody is there to resume a paused replay (the stall guard)
    };

    // Called once for every scene load the frame applied, successful or not, with its result (ApplyPendingSceneLoad).
    using SceneLoadedHook = std::function<void(const SerializationResult&)>;

    // The hooks a Runtime save reads this driver through (core/RuntimeState.hpp) are published in the registry's context here.
    explicit SimulationDriver(const Parts& parts, SceneLoadedHook onSceneLoaded = {});
    SimulationDriver(const SimulationDriver&) = delete;
    SimulationDriver& operator=(const SimulationDriver&) = delete;

    // The frame's ticks, from the clock and the pacer's BeginFrame to the stall guard. The caller has decided the frame
    // simulates (the editor's Play state, the scrub), exactly as it did when this was inline.
    void Simulate(const FrameInput& in);

    // THE FRAME, phase by phase. Each is the statement or statements Run had at that place, lifted unchanged.
    //
    // PreSimulate: where the frame turns to the simulation. `discard` is Run's expression, evaluated at the statement where the old
    // discard stood: true when nothing is going to consume this frame's input edges (the editor's Pause, a scrub, the game's own pause menu),
    // and then the edges queued since the last tick are dropped, so the first tick after the resume is not handed a key touched a minute
    // earlier. Then every layer whose scene was replaced since it last looked is told (LayerStack::SyncScene: one call covers a game's
    // loadScene, a New scene, an undo and Stop, here between the frame's last replacement and the first tick that could read a stale handle),
    // and the paused flag is cleared where the local used to be declared, so a frame whose simulate block does not run reads not paused.
    void PreSimulate(bool discard);

    // The frame is drawn between the last two ticks, by the alpha the pacer ended the frame with (the float Simulate stored in the clock).
    void Interpolate();

    // The layers' per-frame half, handed the delta the frame was fed (not the tick's), in the profile scope GameLayers.
    void UpdateLayers(float deltaTime);

    // One pass of the parent/child graph, in the profile scope Transform. The frame makes two, on purpose (before the editor runs, and after
    // it), and a scene loaded in the frame has a cache only because the second is after the load.
    void ResolveWorldTransforms();

    // A scene load a layer or a script queued, applied below the UI (a panel iterating the registry while a load clears it is the crash that
    // placement avoids): on success the tracker and the held contact list are cleared (what was touching in the level just left is not touching in
    // this one), on a failure only a report is logged (the old scene is still open); then the host's hook is called, once, with the result,
    // whether it worked or not; then the pacer is reset, so the new scene starts from a whole tick. Nothing pending does nothing at all.
    void ApplyPendingSceneLoad();

    // The end of the frame's input: clicks nothing will consume are dropped (`shouldSimulateNow` is the play state AS THE UI LEFT IT, which the
    // caller reads after the call that builds the UI, because the editor can press Stop there; the paused flag is the state the frame began
    // with; the dial is as it stands), then the tracker's pointer is published again, because a scene load clears the registry.
    void CloseFrameInput(bool shouldSimulateNow);

    // THE HEADLESS COMPOSITE (C4): ONE FRAME minus presentation, for a caller with no window, device, audio or editor, in virtual time: the
    // devices are fed the snapshot of nothing held (`Input::Update(RawInputState{})`, which under Input::IgnoreLiveDevices is the away snapshot),
    // then PreSimulate (the discard is only the game's own pause), Simulate (the frame's delta, nothing clamped away, no Step, nobody watching),
    // Interpolate, UpdateLayers, the first transform pass, the virtual view if one is configured (where BuildUI publishes the real one: after
    // pass 1 and before the load, so tick 1 of frame 1 sees none, as in the app), ApplyPendingSceneLoad, CloseFrameInput(true) and the second
    // pass. OMITTED, and said here as the contract: CameraSystem::Update (all keys up and the pointer away: it changes nothing a hash reads), audio,
    // animation, particles, the time-travel record, material sync and the sprite uv apply (they write fields no hash folds), UIInput::Update (it is
    // called inside the editor's BuildUI; clicks reach a headless run only from a replay) and the edit-mode clears. This driver never sets a wall
    // clock on the pacer, which is what makes the frame virtual time. `SupersonicApp::Run` and RunFrame are two statements of one order: the
    // source-text case of tests/test_simdriver.cpp requires their phase calls equal, modulo the omissions above.
    //
    // `deltaTime` is the seconds this frame is fed: finite and not below zero. Run's own frame takes its delta from ComputeFrameDelta, which clamps a
    // free-running one to [0, 0.10 s], and --fixed-step is bounded to (0, 1] by LaunchOptions; a caller of RunFrame has neither guard, and one bad
    // number would poison the pacer for the rest of the run (a NaN never leaves its accumulator, so no tick runs again; a negative one is a debt of
    // ticks that are then not run; an infinity is dropped as infinite seconds). A delta that is NaN, infinite or negative is therefore a host's bug that
    // RunFrame answers with a frame of 0 seconds (no tick, the world as it stood), after logging it once per driver. It is not clamped to 0.10 s: a
    // fixed step above that is a legitimate delta here, and a large finite one is the pacer's to cap (five ticks a frame, the rest counted as dropped).
    void RunFrame(float deltaTime);

    // The size of the virtual view RunFrame publishes (PublishVirtualViewport, core/ViewportInfo.hpp) in the place the editor publishes the real
    // one. A width or a height below one pixel is no view: nothing is published, as in a driver whose view was never set.
    void SetVirtualView(int width, int height);

    // THE TWO POINTERS THE LAYERS READ, published once at the start of a run (C5): the contact tracker as `ContactTracker*` (what touched what this
    // tick: ScriptEngine and EngineLayer ask the registry's context for it) and the scene manager as `SceneManager*` (a scene change asked for from
    // wherever a game's code lives, applied at the frame boundary by ApplyPendingSceneLoad). Pointers and not values, because a scene load clears the
    // registry and the object doing it must not live inside the thing being cleared. Nothing else is published: the window's, the renderer's and the
    // screen's pointers are the app's, and a host with no window has none. CloseFrameInput republishes the tracker alone, every frame, and never this.
    void PublishContext();

    // THIS FRAME's contacts, for the editor's count: every tick's, appended. A frame with no tick has none.
    const std::vector<PhysicsSystem::Contact>& FrameContacts() const { return m_frameContacts; }

    // The last tick's contacts, kept so that a frame with no tick still draws the debug view's contact arrows.
    const DebugContactMemory& DebugContacts() const { return m_debugContacts; }

    // Whether the dial was paused when the frame's ticks were paced, read by the click discard after the UI. False for a frame
    // whose simulate block did not run.
    bool FramePaused() const { return m_framePaused; }

    // The edit-mode clears (the frame's list, then the debug memory, in that order: Run's, because the clear of the tracker beside them writes the
    // app's own member), and the clear a scene load does (ApplyPendingSceneLoad's).
    void ClearContactViews();
    void ClearDebugContacts();

    // Where Run declared its local: after SyncScene, before the gate, so a frame whose simulate block does not run reads false. PreSimulate makes
    // the call; it stays public because a suite reads what it does.
    void ClearFramePaused();

private:
    Parts m_p;
    SceneLoadedHook m_onSceneLoaded;

    // Reused between frames so the tick does not allocate per step.
    std::vector<PhysicsSystem::Contact> m_stepContacts;

    // The pairs the solver saw coming (PhysicsSystem::Update's outApproaching, S1): the last step's, and THIS TICK's over all of its substeps, which is what the
    // contact tracker is handed beside the contacts to keep the closing speed of a pair the solver brakes before it touches. Cleared with the physics step's own
    // block, once per tick, and not part of the editor's count or the debug view's contacts, which stay what they were.
    std::vector<PhysicsSystem::Contact> m_stepApproaching;
    std::vector<PhysicsSystem::Contact> m_approaching;

    // THIS TICK's contacts, which is what the contact tracker is fed and therefore what a script sees when it asks what it
    // touched. Cleared at the top of every tick.
    std::vector<PhysicsSystem::Contact> m_contacts;

    // THIS FRAME's, for the editor's count (FrameContacts). Two vectors because the two consumers want different things: a
    // tracker turning contacts into Enter/Stay/Exit has to be handed exactly one tick's worth or the phases depend on how many
    // ticks the frame ran, while a panel showing a number to a person wants the frame, or it flickers whenever the frame runs
    // more than one. One vector served both, and served the tracker wrongly.
    std::vector<PhysicsSystem::Contact> m_frameContacts;

    // The last tick's contacts, kept for the physics debug view (core/DebugDraw.hpp): a frame that runs no tick has an empty
    // m_frameContacts, and a view drawn from it would blink. Replaced at the end of every tick, cleared when the editor stops
    // and when a scene load succeeds.
    DebugContactMemory m_debugContacts;

    // Whether the game's dial was paused when this frame's ticks were paced: read again after the layers, which may have resumed
    // it, by the discard of clicks below the UI.
    bool m_framePaused{false};
    // A restored checkpoint's block (core/RuntimeState.hpp), kept from the frame that applied it until PreSimulate has given its contributors their state.
    std::shared_ptr<const RuntimeState::Block> m_restored;

    // The virtual view RunFrame publishes (SetVirtualView); 0 by 0 is none.
    int m_viewWidth{0};
    int m_viewHeight{0};

    // Whether RunFrame has already said it was handed a delta it cannot feed (once per driver: a host that does it does it every frame).
    bool m_badDeltaLogged{false};
};

} // namespace Supersonic

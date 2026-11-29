#pragma once

#include "core/DebugDraw.hpp"
#include "core/PhysicsSystem.hpp"

#include <entt/entity/fwd.hpp>

#include <vector>

namespace Supersonic {

class ContactTracker;
class LayerStack;
class RecordingSession;
class SceneManager;
class TickPacer;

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
// tick) would become return values, which is where a slip hides. No std::function, no per-tick hook.
//
// WHAT STAYS IN Run: the window, the devices, the camera, the editor's gates (`ShouldSimulate() || stepping`, not rewinding), the
// input discard, SyncScene, Apply, audio, animation, particles, the layers' OnUpdate, the time-travel record, both transform
// passes, the editor, the scene load, the click discard and everything after. C4 lifts those that need no window into this class
// as phases, each at the statement where it stood.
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

    explicit SimulationDriver(const Parts& parts) : m_p(parts) {}
    SimulationDriver(const SimulationDriver&) = delete;
    SimulationDriver& operator=(const SimulationDriver&) = delete;

    // The frame's ticks, from the clock and the pacer's BeginFrame to the stall guard. The caller has decided the frame
    // simulates (the editor's Play state, the scrub), exactly as it did when this was inline.
    void Simulate(const FrameInput& in);

    // THIS FRAME's contacts, for the editor's count: every tick's, appended. A frame with no tick has none.
    const std::vector<PhysicsSystem::Contact>& FrameContacts() const { return m_frameContacts; }

    // The last tick's contacts, kept so that a frame with no tick still draws the debug view's contact arrows.
    const DebugContactMemory& DebugContacts() const { return m_debugContacts; }

    // Whether the dial was paused when the frame's ticks were paced, read by the click discard after the UI. False for a frame
    // whose simulate block did not run.
    bool FramePaused() const { return m_framePaused; }

    // The edit-mode clears (the frame's list, then the debug memory, in that order), and the clear a scene load does.
    void ClearContactViews();
    void ClearDebugContacts();

    // Where Run declared its local: after SyncScene, before the gate, so a frame whose simulate block does not run reads false.
    void ClearFramePaused();

private:
    Parts m_p;

    // Reused between frames so the tick does not allocate per step.
    std::vector<PhysicsSystem::Contact> m_stepContacts;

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
};

} // namespace Supersonic

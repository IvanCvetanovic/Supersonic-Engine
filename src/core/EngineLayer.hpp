#pragma once

#include <entt/entt.hpp>

#include <string>

namespace Supersonic {

// Somewhere for a game to be.
//
// Until this existed the engine was an application with an editor fused into
// it, and there was nowhere for anyone else's code to run. `SupersonicApp` owned
// the registry privately, and the frame was a fixed sequence of calls to engine
// systems with no seam in it. A game built on this had exactly two options:
// edit SupersonicApp.cpp, or write its logic as script plugins through the C
// ABI - which is deliberately narrow, POD-only, and not the place for a
// simulation's own data structures.
//
// The two real games this was measured against both need this and neither is
// unusual. One has a chain of twenty-two systems it runs in a fixed order every
// tick; the other has nine long-lived singletons that own the match. Neither
// shape fits inside a script component, and neither should have to.
//
// A layer is not a subsystem of the engine. It is a peer: it gets the registry,
// it gets called at defined points in the frame, and the engine makes no other
// assumption about it.
//
// WHAT A LAYER CAN REACH. The registry is the real one and not a wrapper, and
// SupersonicApp publishes what else a layer may need in the registry's context
// (registry.ctx().get<T*>(), absent in a suite that has no app):
//
//     ContactTracker*       what touched what this tick: Enter, Stay, Exit by entity (on a tick under
//                           a world hold, which skips physics, every pair that was touching reads as a Stay
//                           and no edge is delivered twice: ContactTracker::HoldTick)
//     SceneManager*         ask for a scene change: RequestLoad, applied at the frame boundary
//     WindowControl*        fullscreen, size and cursor requests; the frame applies them
//     RenderScaleControl*   the size of the scene target, for an options screen
//     WorldShapes*          immediate world-space lines and shapes, for effects and debug
//     ScreenOverlay*        a HUD drawn over the finished image, in display values
//     UIImageStore*         images the UI canvas draws
//     MeshRegistry*         put generated geometry on the GPU (Replace)
//     TextureRegistry*      put generated pixels on the GPU (ReplaceRGBA)
//     const RenderSystem::Stats*   last frame's render counters, read only
//
// plus the values the engine keeps there itself (SimulationClock, PhysicsSettings,
// SceneGeneration, the entity-id allocator, and the event queue: reach it through the
// functions in core/EventQueue.hpp, not the context entry). Pointers rather than values where
// clearing the registry - which is what a scene load does - must not take the thing away.
// SupersonicApp.cpp publishes each of them next to the comment that says why.
//
// FINDING ENTITIES AND SIGNALLING. core/EntityLookup.hpp finds an entity by name or by group;
// core/EventQueue.hpp is where parts of a game signal each other. Read what the queue was
// delivered with EventQueue::Current(registry) in OnFixedUpdate, and emit with EventQueue::Emit
// from OnFixedUpdate: an event is delivered one tick later, in an order that does not depend on
// who emitted first, and Emit from OnUpdate (once per frame) is refused and logged - a frame-rate-
// dependent event is the one thing the queue exists to make impossible.
class EngineLayer {
public:
    virtual ~EngineLayer() = default;

    EngineLayer(const EngineLayer&) = delete;
    EngineLayer& operator=(const EngineLayer&) = delete;

    // For the log, the profiler and anything that has to say which layer did
    // something. Required rather than defaulted: an unnamed layer in a stack of
    // twenty is a layer nobody can find.
    virtual const char* Name() const = 0;

    // Once, when the layer joins the stack, and once when it leaves.
    //
    // Attach is where a game builds the entities and singletons it owns.
    // Detach is where it releases anything the registry does not own for it,
    // and it runs BEFORE the registry is destroyed - a layer holding raw
    // handles can still use them here.
    virtual void OnAttach(entt::registry& registry) { (void)registry; }
    virtual void OnDetach(entt::registry& registry) { (void)registry; }

    // The registry's entities were replaced.
    //
    // A scene load, an editor undo or redo, Stop after Play and a New scene all clear the
    // registry and refill it from a file, so every entity handle a layer kept now names
    // nothing, or - worse, EnTT recycles slots - names something else. A layer was told
    // nothing: the app told the editor and nobody else. This is the notice, and it is the
    // cue to forget handles and look the scene up again (EntityIds::Find, by the stable id a
    // layer kept, finds an entity again across a load).
    //
    // Called from LayerStack::SyncScene, which SimulationDriver::PreSimulate runs once a frame
    // (the app and the headless frame both) before its tick loop, for every layer whose last-told scene is not the registry's current one: so once
    // however many replacements happened since, in push order, and never for the scene the
    // layer was pushed into. The default does nothing, so a layer that holds no handles
    // overrides nothing and an existing game compiles and behaves as before.
    //
    // Runs between ticks, so everything a tick can rely on is where it was left. A layer may
    // push another layer from here; it is attached at once and is not told about the scene it
    // was pushed into.
    virtual void OnSceneChanged(entt::registry& registry) { (void)registry; }

    // Simulation, on the fixed step, exactly as often as physics.
    //
    // This is where a deterministic game belongs, and the reason it is separate
    // from OnUpdate: it is called with the SAME delta every time, zero or more
    // times per frame, so a tick counter here advances at a rate that does not
    // depend on how fast the machine drew the last frame. A simulation driven
    // from a variable delta cannot be replayed, and cannot agree with itself
    // across two machines.
    //
    // Runs only while the scene is simulating - play mode, or a single step -
    // and never while the time-travel debugger is scrubbing, for the same
    // reason physics does not: the frames being replayed have already happened.
    virtual void OnFixedUpdate(entt::registry& registry, float fixedDelta) {
        (void)registry;
        (void)fixedDelta;
    }

    // Once per frame, with the real elapsed time.
    //
    // For everything whose job is to keep up with the display rather than to be
    // reproducible: interpolation, input, camera work, anything reading a clock
    // to animate. Called after the engine's own per-frame systems and before
    // the world transforms are resolved, so a layer that moves something sees
    // it rendered on the same frame rather than the next one.
    virtual void OnUpdate(entt::registry& registry, float deltaTime) {
        (void)registry;
        (void)deltaTime;
    }

protected:
    EngineLayer() = default;
};

} // namespace Supersonic

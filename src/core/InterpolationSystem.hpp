#pragma once

#include <entt/entt.hpp>

#include <memory>

namespace Supersonic {

// Draws the world between two ticks instead of on them.
//
// A simulation that thinks twenty times a second and is drawn a hundred and
// forty-four times a second draws the same twenty positions seven times each,
// and it looks exactly like that: motion in steps. The fix is not to think more
// often - that is the cost the tick rate was chosen to avoid - it is to draw
// each frame somewhere between the last two ticks, using the fraction of a tick
// the frame arrived at.
//
// WHY THE AUTHORITATIVE VALUE LIVES HERE and not in TransformComponent. The
// obvious arrangement is to interpolate TransformComponent in place, and it
// destroys the simulation: the next tick would read the drawn position rather
// than the simulated one, so the world's state would depend on the frame rate -
// which is the entire thing the fixed tick exists to prevent, reintroduced by
// the feature meant to hide it.
//
// So TransformComponent holds the interpolated value only while a frame is
// being drawn, and this component holds the two ticks it sits between. Every
// tick begins by putting the authoritative value back.
//
// OPT-IN, by adding the component. An entity without it draws at its simulated
// position exactly as before, which is the right default for scenery, for a UI
// element, and for anything a script moves per frame rather than per tick.
//
// A CAMERA is the one thing drawn from something other than its transform: the
// renderer builds the view from CameraComponent's position, yaw and pitch. So a
// game that moves its camera on the tick - which it must, if a click resolved
// against that camera is to replay - adds InterpolatedCameraComponent, and the
// same three calls restore, capture and lerp the camera's pose. Without it the
// only smooth camera was one moved per frame, outside the tick and outside the
// replay.
class InterpolationSystem {
public:
    // Start of a tick, BEFORE anything moves. Restores the authoritative
    // transform over whatever the last frame drew, then records it as the
    // tick's starting point.
    //
    // Called inside the tick loop rather than once per frame, and that is the
    // difference between working and appearing to. A frame that runs no ticks
    // would, on the per-frame version, copy the current state onto the previous
    // one - so the lerp below would run between two identical values and the
    // result would be a still image at every frame rate, which reads as
    // interpolation working perfectly.
    static void BeginTick(entt::registry& registry);

    // End of a tick. What the tick produced becomes the value to interpolate
    // towards.
    static void EndTick(entt::registry& registry);

    // Between ticks: write the drawn transform, `alpha` of the way from the
    // previous tick to the current one.
    //
    // Called once per frame after the tick loop, with SimulationClock::alpha.
    static void Apply(entt::registry& registry, float alpha);

    // A CUT: the entity (or camera) is drawn at its new place with nothing in between, instead of sliding there from where the last
    // tick left it. For a teleport, a respawn, a door, a camera cut. Call it from the tick that moves the entity (a script, a layer's
    // OnFixedUpdate), before or after the move: it writes nothing, it only asks, and the tick's EndTick makes the cut by setting the
    // previous value to the current one. Called between ticks it cuts the NEXT tick's move. So it never changes what the simulation
    // reads, and a run with Snap calls hashes like the run without them.
    //
    // An entity with neither interpolated component is left as it is (a Snap does not add one). A game that would rather not call
    // anything sets InterpolatedTransformComponent::teleportDistance, which cuts any single-tick move longer than it.
    static void Snap(entt::registry& registry, entt::entity entity);

    // Snap for every interpolated entity and camera: a scene change, a level load, a respawn of the whole party.
    static void SnapAll(entt::registry& registry);

    // THE WORLD'S POSE FOR ONE ENTITY, between ticks (card S19, review pass). BeginTick's put-back, for a caller that has to READ a transform when no tick is running and
    // must not read the picture: TransformComponent holds the pose Apply drew at the frame's alpha, which a number the simulation continues from must never depend on. After it
    // the entity's TransformComponent is what the next BeginTick would restore (the engine-made component's rule included: a write made since the draw is the world's value),
    // and the drawing history is cleared as BeginTick clears it. An entity with no interpolated component, or one that has not run a whole tick (`captured`), is left as it is:
    // its transform IS the world's pose. The one caller is a scene Switch that re-roots a kept entity (core/SceneSwitch.cpp), which reads the pose of the entity and of each ancestor.
    static void PutWorldPoseBack(entt::registry& registry, entt::entity entity);

    // The entity's TransformComponent is now its pose in the simulation, written by something other than a tick (a Switch re-rooting it at its world placement): the
    // interpolation's `current` and `previous` are made it, so the next BeginTick restores THIS pose over the picture and not the one the entity had before the write, and a frame
    // that runs no tick before the next draw draws it there, with no slide from the old one. Nothing for an entity with no interpolated component. A cut asked for (Snap) stays asked for.
    static void AdoptPose(entt::registry& registry, entt::entity entity);

    // A BRACKET FOR A READER OF THE SIMULATION'S STATE THAT MAY RUN BETWEEN TICKS (card S20, review pass: SaveGame::Write). Between two ticks the TransformComponent of an
    // interpolated entity and the CameraComponent of an interpolated camera hold the picture Apply drew at the frame's alpha, and a file that is later restored and continued
    // from must hold the simulation's pose and never the picture: the same state, saved at another place of the frame, would otherwise be another file, and a replay (which writes
    // at its own cadence) would diverge from the run it replays. For the life of the object every entity that has run a whole tick has the pose the next BeginTick would put back
    // (PutWorldPoseBack's rule, the engine-made component's included), every interpolated camera has its authoritative pose, and the destructor puts the picture back exactly as
    // it was: the registry is left as the frame drew it, nothing is written for good.
    //
    // INSIDE A TICK (EventQueue::InTick: a layer's OnFixedUpdate, a script) it does nothing: BeginTick already put the world's pose back and the tick may have moved things since,
    // so the live transform IS the simulation's and `current` is the previous tick's. A reader inside a tick sees what the tick has made of the world, as every other reader does.
    class WorldPoseScope {
    public:
        explicit WorldPoseScope(entt::registry& registry);
        ~WorldPoseScope();
        WorldPoseScope(const WorldPoseScope&) = delete;
        WorldPoseScope& operator=(const WorldPoseScope&) = delete;

    private:
        struct State;
        entt::registry& m_registry;
        std::unique_ptr<State> m_state;
    };
};

} // namespace Supersonic

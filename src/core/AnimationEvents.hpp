#pragma once

// What an animation told the game this tick or this frame, kept to be ASKED for, as contacts are (ContactTracker),
// not delivered by a callback and not put through the EventQueue (S18).
//
// WHY NOT THE EVENT QUEUE. A queued event is delivered in the NEXT tick and is state while it is pending (the hash folds
// it), so a flipbook's "footstep" would arrive a tick after the cell it names, and the queue would hold, and the hash would
// carry, a fact the sprite's own hashed frame already implies. The list here is DERIVED: it is a pure function of the state
// the hash holds (the sprite's frame, carried time and playing flag before the tick) and the tick's step, so it is not in
// the hash, a replay reproduces it from any checkpoint, and a layer or script that runs after the sprites step of tick k
// reads the list of tick k.
//
// TWO LISTS, TWO CLOCKS.
//   sprite   - TICK scope. Filled by SpriteEvents::Collect inside the tick's `sprites` step and cleared at the start of the next
//              (also on a held tick, which advances nothing). Simulation may read it. In the entities' own order (EntityIds::Before:
//              stable id, an id before none) and one entity's events in the order they fired, never in the view's, which is a
//              property of how components were added and removed.
//   skeletal - FRAME scope. Filled by AnimationSystem::Advance, which runs once per frame on the frame clock, outside the hash
//              and outside the replay. PRESENTATION ONLY (a footstep sound, a dust puff): a game must not decide a hit, a
//              score or any state a replay would have to reproduce by reading it. It is valid from AnimationSystem::Advance
//              to the next one, and the ticks of a frame run BEFORE it, so a tick never sees the list of its own frame. It is
//              read by a LAYER, in OnUpdate (the frame's callback), and the script ABI does not carry it: a script runs only
//              inside a tick, where a read of it would make the simulation (the audio ledger a footstep enters, the hash)
//              depend on how many frames the machine drew (ScriptPluginApi.h, 14.12).

#include <entt/entt.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace Supersonic {

struct AnimationEvent {
    enum Kind : uint8_t {
        SpriteFrame = 0,      // a flipbook step entered the cell an authored event names
        SpriteFinished = 1,   // a non-looping flipbook stopped on its last cell this tick
        SkeletalKey = 2,      // an authored key of a clip was crossed
        SkeletalFinished = 3, // a non-looping clip reached its end
        GraphState = 4,       // a layer of an animation graph entered a state (HP13): `name` is the state, `frame` the layer
    };
    entt::entity entity{entt::null};
    uint8_t kind{SpriteFrame};
    uint32_t nameId{0};  // EventQueue::NameId(name); 0 for a Finished entry
    uint32_t frame{0};   // the cell (counted from the run's first frame) for a sprite entry; 0 for a skeletal one
    float time{0.0f};    // a skeletal entry's key time in the clip, seconds; 0 for a sprite entry
    std::string name;    // empty for a Finished entry
    std::string clip;    // a skeletal entry's clip name; empty for a sprite entry
};

struct AnimationEvents {
    std::vector<AnimationEvent> sprite;
    std::vector<AnimationEvent> skeletal;
    // Entries refused because a list was full (kMaxEventsPerList), flipbook steps past the per-tick step budget whose
    // events were not produced, and looping clips that went round more than ClipEvents::kMaxLapsPerAdvance times in one frame
    // (one count per such advance). Cumulative since the context was made; read by a test and the statistics, never hashed.
    uint32_t dropped{0};
};

// The most entries one list holds at a time. A scene that fills it has events firing every step on thousands of sprites;
// the rest are counted in `dropped`.
constexpr size_t kMaxEventsPerList = 4096;

// The registry's lists, or null when nothing has asked for one (no entity has an authored event track).
inline const AnimationEvents* FindAnimationEvents(const entt::registry& registry) {
    return registry.ctx().find<AnimationEvents>();
}

} // namespace Supersonic

#pragma once

// SKELETAL ANIMATION ON THE SIMULATION TICK (HP5), for the animators that ask for it (AnimatorComponent::simulated).
//
// An animator that is not marked is presentation, as it always was: its clock is the frame's, it is in no hash and no replay, and a
// headless run does not pose it. A marked one is SIMULATION STATE:
//   * the tick's `sprites` step moves its clock and its cross-fade (Tick), by the same rules as the frame path (a clip change, the
//     start phase, the finish), with the time a COUNT: `anchor + ticks * tick * speed`, wrapped or clamped, so a value does not drift
//     with the length of a run;
//   * its pose is computed with AnimationSystem::SamplePoseDet (no libm), which the picture uses too;
//   * a headless host loads its rig and runs it.
//
// The rig comes from an AnimationLibrary a host publishes in the registry's context as `AnimationLibrary*` (SupersonicApp and
// SimulationHost do). A registry without one poses nothing.

#include "core/AnimationEvents.hpp"

#include <entt/entt.hpp>

#include <cstdint>
#include <vector>

namespace Supersonic {

// The tick clock of one simulated animator. Made and removed by SimAnimationSystem::Tick (and restored from a Runtime checkpoint);
// never authored, never in a scene file.
struct SimAnimatorComponent {
    std::uint64_t ticks{0};      // ticks advanced since the anchor
    float anchorTime{0.0f};      // the clip's clock at the anchor
    float anchorFromTime{0.0f};  // the outgoing clip's, while a cross-fade runs
    float anchorRemaining{0.0f}; // the cross-fade's seconds left at the anchor
    float anchorSpeed{1.0f};
    float anchorDelta{0.0f};     // the tick's length
    bool anchorLoop{true};
    // What the last tick wrote to the animator. Anything else found there came from outside (a script, the Inspector, a load), and
    // the count starts again from it.
    float lastTime{0.0f};
    float lastFromTime{0.0f};
    float lastRemaining{0.0f};
    // Presentation only, in no hash and no checkpoint: the tick's length when the last tick advanced the clock and 0 when it did
    // not (paused, held, missing clip), for the picture between two ticks.
    float stepSeconds{0.0f};
};

// The animation events the simulated animators' ticks crossed since the last frame listed them. Presentation: the frame path's
// Advance moves them into AnimationEvents::skeletal, and a host that never runs it (headless) keeps at most one list's worth.
struct SimAnimationEvents {
    std::vector<AnimationEvent> pending;
    std::uint32_t dropped{0};
};

class SimAnimationSystem {
public:
    // One tick the world advances: every active entity with a MeshComponent and a simulated AnimatorComponent, and the
    // SimAnimatorComponent of one that is no longer simulated removed. A registry with no AnimationLibrary* poses nothing.
    static void Tick(entt::registry& registry, float tickSeconds);

    // A tick the world does not advance (a world hold): nothing moves, and the picture is not drawn between two different ticks.
    static void Hold(entt::registry& registry);
};

} // namespace Supersonic

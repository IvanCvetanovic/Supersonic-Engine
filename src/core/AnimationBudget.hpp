#pragma once

#include <cstdint>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

namespace Supersonic {

// A distance tier of the budget below: a unit farther from the camera than `distance` is posed every `interval`th frame (0: not again until it is closer).
struct AnimationTier {
    float distance{0.0f};
    uint32_t interval{1};
};

// The cameras the last frame was drawn with, published by the renderer into the registry's context while a budget with a level of detail is there. Without it (a
// run with no window) every unit is posed every frame.
struct AnimationView {
    // Another view of the frame: an overlay camera (HP2), or a camera drawing into a picture that something showed (HP3).
    struct Also {
        glm::mat4 viewProjection{1.0f};
        glm::vec3 position{0.0f};
        uint32_t layerMask{0xFFFFFFFFu};
    };
    glm::mat4 viewProjection{1.0f};   // the main camera's
    glm::vec3 position{0.0f};
    std::vector<Also> also{};         // a unit one of these sees is posed as often as that view would pose it
};

// What the last pose pass did, for a panel or a test. Written by AnimationSystem::EvaluatePoses whenever the budget below is in the registry.
struct AnimationBudgetStats {
    uint32_t evaluated{0};   // poses sampled and composed
    uint32_t shared{0};      // units that took another's pose
    uint32_t held{0};        // units not due, which kept their pose
    uint32_t parallel{0};    // of the evaluated, the ones posed by jobs
};

// How much a skinned crowd is allowed to cost (HS14), in the registry's context. A registry without one, and a default one, is posed and gathered exactly as it
// always was; a game's layer sets what it wants and it takes effect at the next frame. Presentation only: none of it is saved, hashed or read by a tick, and
// GAMEPLAY NEVER READS AnimatorComponent::time or the drawn pose (hit zones and sockets on the tick pose from the tick's own clock, HP5).
struct AnimationBudget {
    // Units whose pose is the same function of (rig, clip, time) are sampled once and drawn from one palette slot. A unit that is blending, on the tick, driven by
    // a graph, turned by a joint override or solved by IK is never shared.
    bool sharePoses{false};

    // With sharing, and for a unit that is playing: the time it is SAMPLED at is the start of the phase bucket it is in, of this many in the clip's length (a loop wraps,
    // a clip played once reaches its end), so units a few frames apart are one pose. 0 does not quantise. The clock is never touched: events, sounds and cross-fades
    // are where they were.
    uint32_t phaseBuckets{0};

    // With buckets, a whole number of them is added to a looping unit's phase, chosen by its stable id (else its entity index), so that a crowd that spawned together
    // does not march in step. A spread unit keeps its offset in every state (cross-fading, paused, turned by an override or solved by IK; the old clip of a fade
    // keeps the one it was drawn with), so it never pops to another point of its loop; a unit on the tick or driven by a graph is not moved. A spread unit's sound
    // events keep the real clock.
    bool spreadPhases{false};

    // LEVEL OF DETAIL. A unit's interval is the slower of two: `offscreenInterval` when last frame's camera did not see its posed bounds (or it is not visible),
    // and that of the farthest tier it is beyond. 1 is every frame, N every Nth (units take turns by entity index), 0 not again until it is seen or nearer. A unit
    // not due keeps its matrices and posed bounds. Its CLOCK runs all the same, so events, sounds and cross-fades are on time; it is posed whatever the interval
    // when it has never been posed, when its rig or clip changed, while it cross-fades, and once when a clip played once reaches its end. A graph's unit likewise when
    // its graph or a layer's state changes, while a layer cross-fades and once when a state played once ends; a change of a blend parameter alone waits its turn.
    uint32_t offscreenInterval{1};
    std::vector<AnimationTier> tiers;

    uint32_t frame{0};   // counted by the pose pass while a level of detail is set: whose turn it is

    // Sample and compose on the job system, one writer a unit (presentation only: thread timing cannot reach the simulation). Plain clip units only, the rest on the
    // calling thread; off while any entity has IK or foot IK, since a solver may read another unit's drawn joints through a socket, and without a job system.
    bool parallel{false};

    AnimationBudgetStats stats;

    bool LevelsOfDetail() const {
        if (offscreenInterval != 1) return true;
        for (const AnimationTier& tier : tiers) {
            if (tier.interval != 1) return true;
        }
        return false;
    }

    bool Active() const { return sharePoses || parallel || LevelsOfDetail(); }

    // The budget of the registry, made default if there is none.
    static AnimationBudget& Get(entt::registry& registry) {
        if (AnimationBudget* found = registry.ctx().find<AnimationBudget>()) return *found;
        return registry.ctx().emplace<AnimationBudget>();
    }
};

} // namespace Supersonic

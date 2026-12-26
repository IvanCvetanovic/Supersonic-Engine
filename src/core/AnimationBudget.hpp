#pragma once

#include <cstdint>

#include <entt/entt.hpp>

namespace Supersonic {

// What the last pose pass did, for a panel or a test. Written by AnimationSystem::EvaluatePoses whenever the budget below is in the registry.
struct AnimationBudgetStats {
    uint32_t evaluated{0};   // poses sampled and composed
    uint32_t shared{0};      // units that took another's pose
};

// How much a skinned crowd is allowed to cost (HS14), in the registry's context. A registry without one, and a default one, is posed and gathered exactly as it
// always was; a game's layer sets what it wants and it takes effect at the next frame. Presentation only: none of it is saved, hashed or read by a tick, and
// GAMEPLAY NEVER READS AnimatorComponent::time or the drawn pose (hit zones and sockets on the tick pose from the tick's own clock, HP5).
struct AnimationBudget {
    // Units whose pose is the same function of (rig, clip, time) are sampled once and drawn from one palette slot. A unit that is blending, on the tick, driven by
    // a graph, turned by a joint override or solved by IK is never shared.
    bool sharePoses{false};

    AnimationBudgetStats stats;

    bool Active() const { return sharePoses; }

    // The budget of the registry, made default if there is none.
    static AnimationBudget& Get(entt::registry& registry) {
        if (AnimationBudget* found = registry.ctx().find<AnimationBudget>()) return *found;
        return registry.ctx().emplace<AnimationBudget>();
    }
};

} // namespace Supersonic

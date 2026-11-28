#include "core/TimeControl.hpp"

#include "core/Log.hpp"

#include <algorithm>
#include <cmath>

namespace Supersonic {

namespace {
// What a refusal is about, for the once-per-kind log line.
enum Refusal : unsigned {
    kRefusedPause = 1u << 0,
    kRefusedHold = 1u << 1,
    kIgnoredBadValue = 1u << 2,
};
} // namespace

void TimeControl::refuse(unsigned kind, const char* message) {
    ++refusedRequests;
    if ((m_loggedRefusals & kind) != 0) return;
    m_loggedRefusals |= kind;
    SUPERSONIC_LOG_WARN("TimeControl") << message
                                       << " (said once; TimeControl::refusedRequests counts every one.)"
                                       << std::endl;
}

void TimeControl::SetScale(float newScale) {
    // NaN and a negative are not a request. They are ignored rather than clamped: -1 clamped to 0 would
    // be a stop nobody asked for.
    if (std::isnan(newScale) || newScale < 0.0f) {
        if (!(m_loggedRefusals & kIgnoredBadValue)) {
            m_loggedRefusals |= kIgnoredBadValue;
            SUPERSONIC_LOG_WARN("TimeControl")
                << "A time scale that is NaN or negative was ignored (said once)." << std::endl;
        }
        return;
    }
    float clamped = std::min(newScale, kMaxScale);
    // RULE 2: a tick cannot stop the clock, because no tick runs while it is stopped and only code that
    // runs per frame could ever start it again. It can slow it as far as the floor.
    if (inTick && clamped < kMinTickScale) clamped = kMinTickScale;
    scale = clamped;
}

void TimeControl::SetPaused(bool shouldPause) {
    if (shouldPause && inTick) {
        refuse(kRefusedPause,
               "SetPaused(true) from inside a tick was refused: no tick runs while paused, so only code that "
               "runs per frame could resume, and a replay has no live device to do it. Pause from OnUpdate, "
               "or hold the world (SetWorldHeld, RequestWorldHold) from the tick.");
        return;
    }
    paused = shouldPause;
}

void TimeControl::RequestHitStop(float seconds) {
    // NaN, zero and a negative are not a freeze. Infinity is the longest there is.
    if (std::isnan(seconds) || !(seconds > 0.0f)) return;
    const float clamped = std::min(seconds, kMaxHitStopSeconds);
    // The longer wins and they never add: two hits in the same moment are one freeze, and a stream of
    // requests every tick (a flamethrower) must not stack into a stop that never ends.
    hitStopRemaining = std::max(hitStopRemaining, clamped);
}

void TimeControl::SetWorldHeld(bool held) {
    if (!inTick) {
        refuse(kRefusedHold,
               "A world hold from outside a tick was refused: it changes what ticks do, so it has to be a "
               "function of tick state, which a replay reproduces. Ask from OnFixedUpdate (or a script).");
        return;
    }
    worldHeld = held;
}

void TimeControl::RequestWorldHold(uint32_t ticks) {
    if (!inTick) {
        refuse(kRefusedHold,
               "A world hold from outside a tick was refused: it changes what ticks do, so it has to be a "
               "function of tick state, which a replay reproduces. Ask from OnFixedUpdate (or a script).");
        return;
    }
    if (ticks == 0) return;
    holdTicksRemaining = std::max(holdTicksRemaining, std::min(ticks, kMaxHoldTicks));
}

TimeControl::TickPlan TimeControl::Plan() const {
    TickPlan plan;
    if (Held()) {
        plan.held = true;
        plan.runPhysics = false;
        plan.runSprites = false;
        plan.runScripts = false;
        plan.updateContacts = false;
        plan.runAnimation = false;
        plan.runParticles = false;
    }
    return plan;
}

void TimeControl::ResetRequests() {
    scale = 1.0f;
    paused = false;
    worldHeld = false;
    holdTicksRemaining = 0;
    hitStopRemaining = 0.0f;
    // A refusal is said again in the next scene: it is a different game state.
    m_loggedRefusals = 0;
}

TimeControl& TimeControl::Get(entt::registry& registry) {
    if (auto* existing = registry.ctx().find<TimeControl>()) return *existing;
    return registry.ctx().emplace<TimeControl>();
}

const TimeControl* TimeControl::Find(const entt::registry& registry) {
    return registry.ctx().find<const TimeControl>();
}

} // namespace Supersonic

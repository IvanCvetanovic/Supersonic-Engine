#include "core/TickPacer.hpp"

#include <algorithm>
#include <cmath>

namespace Supersonic {

void TickPacer::BeginFrame(TimeControl& time, float unscaledDelta, float gameTick, double clampedAwaySeconds,
                           bool grantOneTick) {
    m_time = &time;
    m_gameTick = gameTick;
    m_ticks = 0;
    m_dropped = 0.0;
    m_budgetCut = false;
    m_lastTickHeld = false;
    m_grant = grantOneTick;
    m_framePaused = time.paused;

    // What the dial publishes for everyone else, first, so a layer reading it later in the frame reads this
    // frame's.
    time.unscaledDelta = unscaledDelta;
    time.unscaledSeconds += static_cast<double>(unscaledDelta);
    time.effectiveScale = time.paused ? 0.0f : time.scale;

    // A hit-stop is REAL time: it is used up by the wall clock even while the game is paused, and only what
    // is left of the frame after it is fed to the world.
    float leftover = unscaledDelta;
    if (time.hitStopRemaining > 0.0f) {
        const float spent = std::min(time.hitStopRemaining, unscaledDelta);
        time.hitStopRemaining -= spent;
        leftover = unscaledDelta - spent;
    }

    // Real seconds become simulated seconds. The multiply is skipped at exactly 1 - it would be exact anyway
    // in IEEE, and skipping it keeps the default path visibly the old one.
    float feed = 0.0f;
    if (!grantOneTick && time.effectiveScale > 0.0f) {
        feed = time.effectiveScale == 1.0f ? leftover : leftover * time.effectiveScale;
    }
    m_feed = feed;

    // The time the app's clamp threw away is time the SIMULATION did not get, so it is reported in the
    // simulation's seconds: a hitch while paused loses nothing, and one at 0.5x loses half of it.
    m_clampDropped = time.effectiveScale == 1.0f ? clampedAwaySeconds
                                                 : clampedAwaySeconds * static_cast<double>(time.effectiveScale);

    // The ceiling follows the scale, so 4x does not turn into dropped time: 5 up to a scale of 1, then
    // ceil(5 * scale).
    m_cap = time.effectiveScale > 1.0f
                ? static_cast<int>(std::ceil(static_cast<float>(kMaxTicksPerFrame) * time.effectiveScale))
                : kMaxTicksPerFrame;
    if (m_wallClock && m_cap > kMaxTicksPerFrame) m_budgetStart = m_wallClock();

    if (grantOneTick) {
        // A Step: one tick owed on top of the fraction that already was, so it is paid for by the grant and
        // not out of what the frame owed, and alpha does not jump when it ends.
        if (m_gameTick > 0.0f) m_accumulator = std::fmod(m_accumulator, m_gameTick);
        m_accumulator += m_gameTick;
        return;
    }

    m_accumulator += feed;
}

bool TickPacer::NextTick() {
    if (m_time == nullptr) return false;
    // A granted tick: exactly one, whatever the accumulator, the cap, the budget or a stop says.
    if (m_grant) return m_ticks == 0;
    // Re-read from the dial every time, so a hit-stop requested inside tick k ends the frame's ticks after k.
    // A hold is deliberately not part of this: held ticks run.
    if (m_time->Stopped()) return false;
    if (!(m_accumulator >= m_gameTick)) return false;
    if (m_ticks >= m_cap) return false;
    if (m_ticks >= kMaxTicksPerFrame && m_wallClock &&
        m_wallClock() - m_budgetStart >= kExtraTickBudgetSeconds) {
        m_budgetCut = true;
        return false;
    }
    return true;
}

TimeControl::TickPlan TickPacer::BeginTick() {
    // The plan is the dial as the tick BEGINS, and the counted hold is paid down now, before anything in the
    // tick can ask for a new one: a hold requested during tick k (after this point) is intact and holds
    // exactly the next N ticks, and a request made inside a held tick is not eaten by that tick's own count.
    const TimeControl::TickPlan plan = m_time->Plan();
    if (m_time->holdTicksRemaining > 0) --m_time->holdTicksRemaining;
    m_time->inTick = true;
    m_lastTickHeld = plan.held;
    return plan;
}

void TickPacer::EndTick() {
    m_time->inTick = false;
    m_accumulator -= m_gameTick;
    ++m_ticks;
}

void TickPacer::EndFrame() {
    if (m_time == nullptr) return;
    TimeControl& time = *m_time;
    const bool stopped = time.Stopped();

    if (stopped) {
        // STOPPED - already in force when the frame began, or asked for by one of its own ticks (a hit-stop).
        // The accumulator keeps only its fraction of one tick, and the ticks it still owed are not counted as
        // dropped. Time owed before a stop is not spent after it - the reason a scene load starts from a whole
        // tick (SimulationDriver::ApplyPendingSceneLoad) - so resuming never bursts, and alpha holds still while
        // the world is frozen. fmod is exact, so this is a function of the numbers and nothing else.
        if (m_gameTick > 0.0f) m_accumulator = std::fmod(m_accumulator, m_gameTick);
    } else if ((m_ticks >= m_cap || m_budgetCut) && m_accumulator > 0.0f) {
        // What the loop could not run, DROPPED AND COUNTED rather than dropped in silence.
        //
        // There is no third option: catching up under sustained load never catches up, and this is the guard
        // against that. What was wrong before was not the drop but that nothing recorded it - a machine that
        // could not keep up ran every mission timer short and said nothing to anyone.
        m_dropped = static_cast<double>(m_accumulator);
        m_accumulator = 0.0f;
    }

    // HOW FAR INTO THE NEXT TICK THIS FRAME IS. Written after the drop, because it is exactly the remainder
    // the loop could not consume.
    m_alpha = m_gameTick > 0.0f ? std::clamp(m_accumulator / m_gameTick, 0.0f, 1.0f) : 0.0f;

    // What the engine's per-frame animation and particles advance by: the time the world was fed, or nothing
    // while it is stopped or held, so they freeze with it. A held FRAME is one that ends held, or whose last
    // tick was: a hold's final tick is held, and the animation must not run ahead of the world by it.
    const bool held = time.Held() || m_lastTickHeld;
    if (m_grant) {
        time.worldDelta = held ? 0.0f : m_gameTick;
    } else {
        time.worldDelta = (stopped || held) ? 0.0f : m_feed;
    }

    // Frames in a row that ran nothing because of a pause or a scale of 0 and so could be a run that nothing
    // will resume. A hit-stop and a counted hold are not stops that can strand anything: they expire.
    if (time.paused || time.scale <= 0.0f) {
        m_stalledFrames = m_ticks == 0 ? m_stalledFrames + 1 : 0;
    } else {
        m_stalledFrames = 0;
    }
}

void TickPacer::Reset() {
    m_accumulator = 0.0f;
    m_stalledFrames = 0;
}

} // namespace Supersonic

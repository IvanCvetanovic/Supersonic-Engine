#pragma once

#include <cstdint>

#include <entt/entt.hpp>

namespace Supersonic {

// A PACING DIAL, and nothing else: how many ticks run per second of real time, and - for the
// world hold - which of the engine's own systems a tick runs. It never changes WHAT A TICK DOES,
// how long it is, what input it is handed or in what order its parts run, so a run reproduces itself
// tick for tick under any pacing, and nothing about it is recorded in a replay.
//
// It lives in the registry's context (TimeControl::Get), is read and written by the app's frame
// loop through TickPacer (core/TickPacer.hpp), and can be driven from anywhere that has the
// registry: a game layer, the editor's toolbar, and - through three requests that cannot hurt
// - a script (the ABI's timeControl block).
//
// WHAT A GAME CAN ASK FOR
//   scale        0 to 16. 1 is real time. 0.5 runs half as many ticks per second, 4 runs four times as
//                many. Ticks are never made longer or shorter: slow motion is FEWER ticks, drawn smoothly
//                by interpolation, not a stretched step that would change what physics computes.
//   paused       no ticks run, and the input the player pressed meanwhile is dropped (a pause menu's
//                presses must not reach the world when it closes).
//   hit-stop     a freeze of N seconds of REAL time, then play on. Overlapping requests take the longer
//                and never add. A press made during it is kept for the first tick after.
//   world hold   the engine's physics, sprite flipbooks, scripts and contact events skip while layers keep
//                ticking (a tick-driven pause menu runs under it). Counted, which expires by itself, or
//                indefinite, which a layer releases.
//
// THE THREE RULES, enforced and not only documented, because each is the way a pacing request could make
// a replay fail or hang:
//   1. A request that changes what ticks do (a hold) is accepted ONLY INSIDE A TICK. A hold asked for from
//      OnUpdate, which runs once per frame, would make tick content depend on frame timing, and a replay
//      (which has other frames) would diverge. Inside a tick it is a function of tick state, which a
//      replay reproduces.
//   2. A stop that no tick could ever undo is REFUSED INSIDE A TICK: SetPaused(true), and a scale of zero
//      (a tick that asks for 0 gets 1/16 instead). No tick runs while stopped, so only code that runs per
//      frame could release it, and a hidden replay has no live device to do that with: the run would sit
//      there, blind, and end as "Replay reproduced X of N" with exit status 0.
//   3. A script can only make requests that expire by themselves: a time scale of at least 1/16, a hit-stop,
//      a counted hold. No pause, no indefinite hold, and no way to READ pacing state, which would let the
//      simulation depend on something a replay does not carry.
//
// WHAT A LAYER MUST NOT DO, which a read cannot be refused for: branch on Stopped(), scale or the
// published deltas inside OnFixedUpdate. They are pacing, which differs between a run and its replay.
//
// WHAT IS STATE. scale, paused, the hit-stop and the published deltas are NOT, and stay out of StateHash and
// out of snapshots: two valid runs of one recording differ in them (a hit-stop lasts a different number of
// frames at 60 and at 144 Hz), and hashing them would call that a divergence. The world hold IS - it decides
// what a tick does, and a tick writes it and a later tick reads it - and is folded in only while any of it
// is non-zero (StateHash.cpp), so no hash that existed before it moves.
//
// A scene load resets every request (ResetRequests) and keeps unscaledSeconds.
struct TimeControl {
    // The top of the dial. Anything above is clamped.
    static constexpr float kMaxScale = 16.0f;
    // The floor a TICK may set the scale to. 1/16, the reciprocal of the top, so the whole dial is reachable
    // from inside a tick in both directions and a tick can always undo what it set.
    static constexpr float kMinTickScale = 1.0f / 16.0f;
    // The longest hit-stop one request may ask for, in seconds of real time.
    static constexpr float kMaxHitStopSeconds = 10.0f;
    // The longest counted hold one request may ask for, in ticks (a minute at 60 Hz).
    static constexpr uint32_t kMaxHoldTicks = 3600;

    // --- Requests: what a game asks for -----------------------------------------------------
    float scale{1.0f};
    bool paused{false};
    // Held until a layer releases it: the world hold that a tick-driven pause menu uses.
    bool worldHeld{false};
    // Held for this many more ticks, counted by the engine, which a script cannot count for itself
    // because it is not run while held.
    uint32_t holdTicksRemaining{0};
    // Real seconds of freeze still owed. Used up by wall time, even while paused (BeginFrame).
    float hitStopRemaining{0.0f};

    // --- Published by TickPacer, once per frame, read-only for everyone else ----------------
    // The clamped frame delta in real seconds: the very number a layer's OnUpdate receives.
    float unscaledDelta{0.0f};
    // The delta the engine's per-frame animation (skeletal animation, engine particles) advances by: the
    // time the world was fed, or 0 while it is stopped or held, so they freeze with it.
    float worldDelta{0.0f};
    // 0 while paused, else the scale: what the frame's real time was multiplied by.
    float effectiveScale{1.0f};
    // The sum of every frame's unscaledDelta since the process began; kept across scene loads, for
    // anything that must keep running while the world is frozen (a menu's own animation). It stands
    // still on a frame the app did not simulate (the editor in Edit mode, or paused by its own button).
    double unscaledSeconds{0.0};
    // Whether a tick is running, as TickPacer::BeginTick and EndTick bracket it. What the rules above read.
    bool inTick{false};
    // How many requests the rules refused, over the registry's life. A game that prints this at exit finds
    // a layer that pauses from OnFixedUpdate.
    uint32_t refusedRequests{0};

    // --- Setters: the rules live here -------------------------------------------------------

    // Ignores NaN and a negative; clamps to [0, kMaxScale] (infinity is the top). INSIDE A TICK a request
    // below kMinTickScale is raised to it, so a tick can always undo its own slow motion.
    void SetScale(float newScale);

    // False always allowed. True is refused inside a tick (logged, counted).
    void SetPaused(bool shouldPause);

    // Ignores NaN and anything not positive; clamps to kMaxHitStopSeconds; takes the maximum of what is
    // pending and what is asked, and never adds. Allowed anywhere: it expires by itself.
    void RequestHitStop(float seconds);

    // The indefinite hold, either way. Refused OUTSIDE a tick (logged, counted).
    void SetWorldHeld(bool held);

    // A counted hold: the next `ticks` ticks (clamped to kMaxHoldTicks) are held, starting with the tick
    // AFTER this request, and expire by themselves. Takes the maximum of what remains and what is asked.
    // Refused outside a tick; 0 is ignored.
    void RequestWorldHold(uint32_t ticks);

    // --- Queries ----------------------------------------------------------------------------

    // No tick should run: paused, a scale of 0, or a hit-stop pending. A HOLD IS NOT STOPPED: held ticks
    // run, which is the whole point of a hold.
    bool Stopped() const { return paused || scale <= 0.0f || hitStopRemaining > 0.0f; }

    // The engine's own simulation is held: an indefinite hold, or a counted one with ticks remaining.
    bool Held() const { return worldHeld || holdTicksRemaining > 0; }

    // Whether pressing a key while this is so is a press the world must never see. Paused discards queued
    // input (the presses made in a pause menu); hit-stop and a scale of 0 keep it, so a press made during
    // a freeze is buffered for the first tick after, as a fighting game expects.
    bool DiscardsQueuedInput() const { return paused; }

    // What one tick runs. Of the seven fields `held` says the tick is held, four booleans are per tick (physics,
    // sprite flipbooks, scripts and the contact tracker) and two are per frame (the engine's per-frame animation
    // and particles); the six booleans are all false while Held(): that is the hold, as a value.
    //
    // runAnimation and runParticles describe the dial AS IT STANDS when Plan() is called, and SupersonicApp does
    // not read them: the frame's animation and particles take `worldDelta` (published by TickPacer::EndFrame),
    // which is also 0 on the frame whose last tick was a counted hold's final held tick - the count is already
    // 0 by then, so Plan() says "run" for a frame whose animation must still wait. A caller that wants to know
    // whether the world's animation advances this frame reads worldDelta, not these two.
    struct TickPlan {
        bool held{false};
        bool runPhysics{true};
        bool runSprites{true};
        bool runScripts{true};
        bool updateContacts{true};
        bool runAnimation{true};
        bool runParticles{true};
    };
    TickPlan Plan() const;

    // A scene load's reset: every request back to the defaults, and nothing the pacer published. Keeps
    // unscaledSeconds and refusedRequests (they are not requests). Not inTick: the load is not a tick.
    void ResetRequests();

    // The registry's TimeControl, created on first use.
    static TimeControl& Get(entt::registry& registry);
    // The registry's TimeControl, or null when nothing has asked for one.
    static const TimeControl* Find(const entt::registry& registry);

private:
    // Counts a refusal and says so once per kind, so a layer that asks every tick is told once and
    // counted every time.
    void refuse(unsigned kind, const char* message);
    unsigned m_loggedRefusals{0};
};

} // namespace Supersonic

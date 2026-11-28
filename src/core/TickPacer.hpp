#pragma once

namespace Supersonic {

// The accumulator that turns the time a frame took into the whole ticks it owes, moved out of
// SupersonicApp::Run so that it can be tested, and so that a second driver of ticks (a test, a
// headless host, a lockstep session) runs the very same arithmetic instead of a copy of it.
//
// It used to be four statements spread down one function of a 2500-line file - a float in the app,
// its feed, the loop condition and the drop after the loop - and it existed ONLY as copies: the
// determinism suite carried "a transliteration of SupersonicApp's loop", and a game's suite carried
// another. A copy is a claim that two descriptions agree, and nothing compared them.
//
// THE FRAME, in the order the app calls it:
//
//     pacer.BeginFrame(delta, gameTick);          // feed the accumulator
//     while (pacer.NextTick()) {                  // owes a whole tick, and under the cap
//         ... one tick ...                        // (a `break` here leaves the tick uncounted)
//         pacer.EndTick();                        // pay for it
//     }
//     pacer.EndFrame();                           // write off what the cap refused, derive alpha
//
// NextTick only CHECKS. Whether a tick is run is the caller's to say by calling EndTick after it, and
// a tick that is abandoned half way (a replay that has run out of recorded ticks leaves the loop
// before the tick is accepted) is neither paid for nor counted, exactly as the inline loop behaved.
//
// WHAT IT DOES NOT DO. The 0.10 s clamp on a frame's delta, and the bookkeeping of the time that clamp
// threw away, stay upstream in the app: they are about the wall clock, which the pacer never reads.
// The tick body stays in Run too. The game tick is passed in every frame, because the app re-reads
// the clock's authored rate each frame (a scene load can change it).
class TickPacer {
public:
    // The most ticks one frame may run. A machine that cannot keep up is not helped by catching up
    // (the catch-up is more work, which makes the next frame later still), so the rest of what a
    // frame owes is written off at this count and COUNTED (Dropped()).
    static constexpr int kMaxTicksPerFrame = 5;

    // Starts a frame: `delta` seconds of simulation time are owed on top of whatever the accumulator
    // held, and `gameTick` is the length of one tick for this frame.
    void BeginFrame(float delta, float gameTick);

    // Whether another tick is owed this frame: the accumulator holds a whole tick and the frame is
    // under the cap. Changes nothing.
    bool NextTick() const;

    // The tick that NextTick allowed has run: pay for it and count it.
    void EndTick();

    // Ends the frame. A frame that hit the cap with time still owed writes the remainder off (that
    // is Dropped(), and the accumulator is emptied so the next frame does not run the cap again on
    // time that has already been written off), then derives Alpha() from what is left.
    void EndFrame();

    // Forgets what is owed: a new scene starts from a whole tick, not from part of one.
    void Reset();

    // Ticks the frame has run, so far.
    int Ticks() const { return m_ticks; }

    // How far into the next tick the frame is, 0 to 1, as of EndFrame. What the renderer
    // interpolates by (SimulationClock::alpha).
    float Alpha() const { return m_alpha; }

    // Seconds the last EndFrame wrote off because the frame hit the cap; 0 for a frame that did not.
    double Dropped() const { return m_dropped; }

    // What is owed and not yet run, in seconds.
    float Accumulator() const { return m_accumulator; }

private:
    float m_accumulator{0.0f};
    float m_gameTick{1.0f / 60.0f};
    int m_ticks{0};
    double m_dropped{0.0};
    float m_alpha{0.0f};
};

} // namespace Supersonic

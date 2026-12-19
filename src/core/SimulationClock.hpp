#pragma once

#include <cstdint>

namespace Supersonic {

// The simulation's own clock, in the registry's context.
//
// The engine had no notion of simulated time at all. Everything that needed a
// clock read the frame delta - the real, variable, machine-dependent time the
// last frame took to draw - and accumulated it. `ScriptComponent::elapsed` did
// exactly that and drove `std::sin` off the result, so a script's motion was a
// function of how fast the display was keeping up.
//
// That is not a small inaccuracy. It means the same scene, run twice on the
// same machine from the same starting state, does not do the same thing: three
// runs of one binary over one scene produced three different images. Nothing
// can be replayed, no test can assert on what a simulation produced, two
// machines in a network game disagree immediately, and a bug reported by a
// player cannot be reproduced by the person fixing it.
//
// This is the alternative: a counter that advances once per fixed step and a
// time derived from it by multiplication. Same number of ticks in, same number
// out, on any machine at any frame rate.
struct SimulationClock {
    // How many fixed steps have run since the simulation started. The number
    // that identifies a moment - what a replay seeks to, what a desync report
    // names, what a state hash is taken at.
    uint64_t tick{0};

    // How many fixed steps have run since the RUN began (card S19): `tick`'s companion that a scene load does NOT start over. `tick`
    // is the scene's (a load installs a fresh clock, pinned by test_determinism: a script's elapsed time must not depend on what
    // the process ran before), and so a recording that crossed a load indexed its input and took its checkpoints against a number that
    // had started again. The recording session reads this one: the index of the recorded tick, the checkpoint cadence and the
    // end-of-replay rule. Incremented in the tick's `clock` step beside `tick` (and so counted for a held tick too), carried across a
    // load by the loader (every kind: a Stop and an undo too, so the index of a run never goes backwards), in NO hash and in no file.
    // In a run that never loads after its first tick it equals `tick` at every moment, which is what keeps every recording and every
    // pinned checkpoint of a one-scene run as it was.
    uint64_t runTick{0};

    // The step length every tick advances by. Constant for the run.
    //
    // AUTHORED, and no longer the physics step. Those were one number because
    // there was only one loop, which meant a game wanting to simulate at 20 Hz
    // paid for 60 and a game wanting 120 could not have it. Physics keeps its
    // own rate underneath this - a solver has a stability reason for its step
    // that has nothing to do with how often a game wants to think.
    float fixedDelta{1.0f / 60.0f};

    // How far into the NEXT tick the frame being drawn is, 0 to 1.
    //
    // Without it a 20 Hz simulation is drawn at 20 Hz however fast the display
    // runs, and looks it. With it the render transform is a lerp between the
    // last two ticks, which is what makes a low tick rate a simulation decision
    // rather than a visible one.
    //
    // Written once per frame AFTER the tick loop, so it is the remainder the
    // loop could not consume. Deliberately NOT part of the simulation: nothing
    // inside a tick may read it, or the tick's result would depend on the frame
    // rate again and everything below would be undone.
    float alpha{0.0f};

    // Simulated time the loop was unable to run and threw away, in seconds.
    //
    // A frame that arrives late has to be answered one of two ways: run the
    // ticks it owes, which under sustained load never catches up and spirals,
    // or drop them, which makes every timer in the game run slow. There is no
    // third answer, so the engine drops - and RECORDS IT, which is the part
    // that was missing. It used to zero the accumulator silently, so a machine
    // that could not keep up ran its missions short and said nothing.
    //
    // Two sources, both counted here: a tick loop that hit its ceiling, and a
    // frame longer than kMaxFrameDelta, which is clamped before the accumulator
    // ever sees it. The second one is older and easier to miss.
    //
    // A game that cares can read this - to warn, to lower its own detail, or to
    // refuse to keep playing a competitive match. A test asserts it is zero.
    double droppedSeconds{0.0};

    // Derived, not accumulated: tick * fixedDelta computed fresh rather than
    // summed. A float summed sixty times a second drifts measurably within an
    // hour and drifts DIFFERENTLY depending on where it started, which would
    // put the reproducibility back where it was found.
    //
    // Double because the multiply is exact for far longer: at 1/60 s a float
    // stops being able to represent every tick boundary after about nine
    // hours, and a double after longer than anything will run.
    double Seconds() const {
        return static_cast<double>(tick) * static_cast<double>(fixedDelta);
    }

    // Seconds as the float most callers want. The narrowing happens once, here,
    // rather than in every caller with its own opinion about when.
    float SecondsF() const { return static_cast<float>(Seconds()); }

    // How many of those ticks the engine's own simulation was HELD for (core/TimeControl.hpp, the
    // world hold): the clock counted them, the layers ticked, and physics, sprite flipbooks, scripts
    // and contact events did not. Part of the state hash while it is non-zero, because it is what makes
    // a script's elapsed time what it is. Replaced by a fresh clock on a scene load, so it starts at 0.
    uint64_t heldTicks{0};

    // The time the WORLD has lived, which is the simulation's less the ticks it was held for. A script's
    // elapsed time is derived from this and not from Seconds(), so a hold is not a jump in a script's
    // phase when it ends. Identical to Seconds() to the bit for as long as nothing was held: the same
    // double, because tick - 0 converts to the same value tick does.
    double WorldSeconds() const {
        // heldTicks is only ever counted along with tick, so it cannot exceed it; the guard is for a clock
        // somebody wrote by hand, which would otherwise wrap to 2^64 seconds.
        const uint64_t lived = heldTicks <= tick ? tick - heldTicks : 0;
        return static_cast<double>(lived) * static_cast<double>(fixedDelta);
    }
    float WorldSecondsF() const { return static_cast<float>(WorldSeconds()); }
};

// What the SOLVER wants, which is not what a game wants. Physics is stable at
// a rate chosen for the solver; a game thinks at a rate chosen for the game.
// These were one constant because there was one loop, and that made a 20 Hz
// simulation impossible to ask for.
//
// Here and not in SupersonicApp.cpp, where they began as file-local constants.
//
// NOTHING IN THE ENGINE READS kFixedPhysicsStep ANY MORE (S32): the solver's step is the
// scene's PhysicsSettings::solver.stepHz, 60 Hz unless a scene says otherwise, shared out
// by SolverSettings::Substeps in SimulationDriver::Simulate, and the recording session's
// fallback tick is kDefaultGameTick below. It stays declared, and equal to 1 / 60, as the
// documented default of that setting and for a game that names it; a game that tunes the
// solver reads SolverSettings::stepHz, not this.
inline constexpr float kFixedPhysicsStep = 1.0f / 60.0f;

// The default game tick, and deliberately the same as the physics step so a
// scene that says nothing behaves exactly as it did before any of this.
inline constexpr float kDefaultGameTick = 1.0f / 60.0f;

} // namespace Supersonic

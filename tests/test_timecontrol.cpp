// Time control (card S7): the accumulator behind SupersonicApp's tick loop, and the dial that paces it.
//
// THE PROPERTY THIS SUITE EXISTS TO HOLD: a pacing request changes how many ticks run per second of
// real time, and never what a tick does. Everything below is either that claim made testable, or a
// rule that keeps it true.
//
// Step 1 of the card extracted the accumulator out of SupersonicApp::Run into TickPacer, and the first
// test is the guard on that move: the old loop, copied verbatim into this file as LegacyTickPump, is
// the oracle, and TickPacer must agree with it on tick counts, on the bits of the dropped time and on
// the bits of alpha over ten thousand frames of ugly deltas. A refactor guard has no failing-first:
// it passes by construction, and what shows it can fail is a mutation (the card's as-built note
// lists them).
//
// SupersonicApp cannot be constructed by a suite, so its wiring of the pacer (which calls go where) is
// exercised here only as the functions it calls, in the order it calls them, and by
// tools/verify-replay.sh on assets/scenes/TimeStutter.scene, which runs the real ones.

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/Input.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptRegistry.hpp"
#include "core/SimulationClock.hpp"
#include "core/StateHash.hpp"
#include "core/SurfaceClock.hpp"
#include "core/TickPacer.hpp"
#include "core/TimeControl.hpp"
#include "editor/EditorLayer.hpp"
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

uint32_t bitsOf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

uint64_t bitsOf(double value) {
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

// THE ORACLE: SupersonicApp's accumulator loop as it stood before TickPacer, and tests/test_determinism.cpp's
// TickPump before that suite moved onto the pacer - four statements, kept verbatim. If this and TickPacer
// ever disagree, it is TickPacer that is wrong: this is what every recording, replay and hash in the
// repository was made against. MP's tests/test_mp_routes.cpp PlayDisplayed carries a third copy of it, which
// stays faithful for as long as this test passes.
struct LegacyTickPump {
    float accumulator{0.0f};
    float gameTick{1.0f / 60.0f};
    int maxStepsPerFrame{5};
    uint64_t ticks{0};
    double dropped{0.0};
    float alpha{0.0f};

    void Frame(float delta) {
        accumulator += delta;
        int steps = 0;
        while (accumulator >= gameTick && steps < maxStepsPerFrame) {
            ++ticks;
            accumulator -= gameTick;
            ++steps;
        }
        if (steps == maxStepsPerFrame && accumulator > 0.0f) {
            dropped += static_cast<double>(accumulator);
            accumulator = 0.0f;
        }
        alpha = gameTick > 0.0f ? std::clamp(accumulator / gameTick, 0.0f, 1.0f) : 0.0f;
    }
};

// The real pacer, driven the way SupersonicApp drives it, with a TimeControl at its defaults.
struct PacerPump {
    TimeControl time;
    TickPacer pacer;
    uint64_t ticks{0};
    double dropped{0.0};
    float alpha{0.0f};

    void Frame(float delta, float gameTick) {
        pacer.BeginFrame(time, delta, gameTick);
        while (pacer.NextTick()) {
            pacer.BeginTick();
            ++ticks;
            pacer.EndTick();
        }
        pacer.EndFrame();
        dropped += pacer.Dropped();
        alpha = pacer.Alpha();
    }
};

// A frame loop with the dial in reach, for every test below that is about pacing.
struct Loop {
    TimeControl time;
    TickPacer pacer;
    float tick{1.0f / 60.0f};
    uint64_t ticks{0};
    double dropped{0.0};          // what the cap and the budget wrote off, summed like clock.droppedSeconds
    int lastFrameTicks{0};

    // `body` runs inside each tick, after BeginTick, with the tick's index within the frame and its plan.
    using Body = std::function<void(int, const TimeControl::TickPlan&)>;

    int Frame(float delta, const Body& body = {}, bool grant = false, double clampedAway = 0.0) {
        pacer.BeginFrame(time, delta, tick, clampedAway, grant);
        dropped += pacer.ClampDropped();
        int inFrame = 0;
        while (pacer.NextTick()) {
            const TimeControl::TickPlan plan = pacer.BeginTick();
            if (body) body(inFrame, plan);
            ++inFrame;
            ++ticks;
            pacer.EndTick();
        }
        pacer.EndFrame();
        dropped += pacer.Dropped();
        lastFrameTicks = inFrame;
        return inFrame;
    }
};

// A small LCG, so the sequence is the same on every machine and in every build.
struct Lcg {
    uint32_t state;
    explicit Lcg(uint32_t seed) : state(seed) {}
    float Next01() {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8) / static_cast<float>(1u << 24);
    }
};

} // namespace

static void testDefaultsFeedTheAccumulatorBitForBit() {
    // Ten thousand frames of deltas from 0 to a quarter of a second, THROUGH THE APP'S OWN CLAMP (0.10 s,
    // upstream of the pacer) so a long frame arrives as 0.10 and the cap is reached often: the clamp, the
    // cap, the drop and alpha are all on the path. The tick length changes along the way, because the app
    // re-reads the clock's authored rate every frame and a scene load can change it.
    constexpr float kClamp = 0.10f;
    const float rates[] = {1.0f / 60.0f, 1.0f / 20.0f, 1.0f / 120.0f, 1.0f / 64.0f, 1.0f / 480.0f};

    Lcg lcg(12345u);
    LegacyTickPump legacy;
    PacerPump pump;

    int mismatchedFrames = 0;
    int framesThatDropped = 0;
    int firstMismatch = -1;
    for (int frame = 0; frame < 10000; ++frame) {
        // Sometimes a tiny frame, sometimes none at all: the interesting edges are at both ends.
        const float raw = (frame % 17 == 0) ? 0.0f : lcg.Next01() * 0.25f;
        const float delta = std::clamp(raw, 0.0f, kClamp);
        const float tick = rates[(frame / 400) % 5];

        const double droppedBefore = legacy.dropped;
        legacy.gameTick = tick;
        legacy.Frame(delta);
        pump.Frame(delta, tick);
        if (legacy.dropped != droppedBefore) ++framesThatDropped;

        const bool same = legacy.ticks == pump.ticks &&
                          bitsOf(legacy.dropped) == bitsOf(pump.dropped) &&
                          bitsOf(legacy.alpha) == bitsOf(pump.alpha) &&
                          bitsOf(legacy.accumulator) == bitsOf(pump.pacer.Accumulator());
        if (!same) {
            ++mismatchedFrames;
            if (firstMismatch < 0) firstMismatch = frame;
        }
    }

    CHECK_MSG(mismatchedFrames == 0,
              "TickPacer disagrees with the old loop on " + std::to_string(mismatchedFrames) +
                  " frame(s), the first at frame " + std::to_string(firstMismatch));
    CHECK_MSG(legacy.ticks > 5000, "the run exercised the loop: " + std::to_string(legacy.ticks) + " ticks");
    CHECK_MSG(framesThatDropped > 100,
              "and reached the cap often enough to compare the drop: " + std::to_string(framesThatDropped));
    CHECK_EQ(pump.ticks, legacy.ticks);
    CHECK_MSG(bitsOf(pump.dropped) == bitsOf(legacy.dropped), "the dropped time is the same double");
    CHECK_MSG(bitsOf(pump.alpha) == bitsOf(legacy.alpha), "and alpha is the same float");
}

static void testAFrameAbandonedMidTickIsNeitherPaidForNorCounted() {
    // The replay that has run out of recorded ticks leaves the loop BEFORE the tick is accepted: the
    // inline loop never reached its decrement or its ++steps, and a pacer whose NextTick had already
    // charged for the tick - or begun it - would leave a replay's last frame one tick short, or leave the
    // dial marked as inside a tick that never ran.
    TimeControl time;
    TickPacer pacer;
    pacer.BeginFrame(time, 3.0f / 60.0f, 1.0f / 60.0f);
    CHECK_MSG(pacer.NextTick(), "three ticks are owed");
    // ...the app breaks out here, without BeginTick or EndTick...
    pacer.EndFrame();
    CHECK_EQ(pacer.Ticks(), 0);
    CHECK_MSG(!time.inTick, "no tick was begun");
    CHECK_MSG(pacer.Accumulator() >= 3.0f / 60.0f - 1e-6f, "nothing was paid for the tick that never ran");
    CHECK_MSG(pacer.Dropped() == 0.0, "and nothing was written off: the cap was not reached");
}

static void testTheCapWritesOffTheRestAndASceneLoadStartsFromAWholeTick() {
    TimeControl time;
    TickPacer pacer;
    pacer.BeginFrame(time, 1.0f, 1.0f / 60.0f);
    int ran = 0;
    while (pacer.NextTick()) { pacer.BeginTick(); pacer.EndTick(); ++ran; }
    pacer.EndFrame();
    CHECK_EQ(ran, TickPacer::kMaxTicksPerFrame);
    CHECK_MSG(pacer.Dropped() > 0.9, "the fifty-five ticks it could not run were counted");
    CHECK_MSG(pacer.Accumulator() == 0.0f, "and the accumulator was emptied");

    pacer.BeginFrame(time, 0.5f / 60.0f, 1.0f / 60.0f);
    pacer.EndFrame();
    CHECK_MSG(pacer.Accumulator() > 0.0f, "half a tick is owed");
    pacer.Reset();
    CHECK_MSG(pacer.Accumulator() == 0.0f, "a scene load forgets it: the new level begins on a whole tick");
}

// --- a world to run ticks over -----------------------------------------------

namespace {

// Something to get wrong: bodies that land, bounce and settle on a floor, so a tick that was run twice, or
// not at all, or with another step, shows in the state hash.
void buildWorld(entt::registry& registry) {
    const auto floorEntity = registry.create();
    registry.emplace<TransformComponent>(floorEntity, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
    registry.emplace<BoxColliderComponent>(floorEntity);
    for (int i = 0; i < 6; ++i) {
        const auto box = registry.create();
        registry.emplace<TransformComponent>(
            box, glm::vec3(static_cast<float>(i) * 0.9f - 2.0f, 2.0f + static_cast<float>(i) * 1.3f,
                           static_cast<float>(i % 3) * 0.4f));
        registry.emplace<RigidBodyComponent>(box).restitution = 0.1f * static_cast<float>(i);
        registry.emplace<BoxColliderComponent>(box);
    }
    const auto ball = registry.create();
    registry.emplace<TransformComponent>(ball, glm::vec3(0.3f, 8.0f, 0.1f));
    registry.emplace<RigidBodyComponent>(ball).restitution = 0.6f;
    registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;
    registry.ctx().emplace<SimulationClock>().fixedDelta = 1.0f / 60.0f;
}

// What a tick of that world does. The same function in the plain loop and in the paced one: the claim under
// test is that nothing about pacing reaches it.
void tickWorld(entt::registry& registry) {
    auto& clock = registry.ctx().get<SimulationClock>();
    PhysicsSystem::Update(registry, clock.fixedDelta);
    ++clock.tick;
}

} // namespace

static void testHalfSpeedRunsHalfTheTicksAndEachTickIsTheSameTick() {
    // Scale 0.5 at 60 fps for two seconds is 60 ticks, not 120, and the world after N of them is the world
    // after N ticks at scale 1: a tick is the same tick however often it is run.
    entt::registry paced;
    buildWorld(paced);
    Loop half;
    half.time.SetScale(0.5f);
    for (int frame = 0; frame < 120; ++frame) {
        half.Frame(1.0f / 60.0f, [&](int, const TimeControl::TickPlan&) { tickWorld(paced); });
    }
    CHECK_EQ(half.ticks, uint64_t{60});
    CHECK_MSG(half.dropped == 0.0, "slow motion drops nothing");

    entt::registry reference;
    buildWorld(reference);
    for (int i = 0; i < 60; ++i) tickWorld(reference);
    CHECK_MSG(StateHash::Compute(paced) == StateHash::Compute(reference),
              "the world after 60 ticks at half speed is the world after 60 ticks at full speed");

    // And at real time the same two seconds are twice the ticks.
    Loop full;
    for (int frame = 0; frame < 120; ++frame) full.Frame(1.0f / 60.0f);
    CHECK_EQ(full.ticks, uint64_t{120});
}

static void testScaleAboveOneRaisesTheCeilingAndDropsNothing() {
    Loop fast;
    fast.time.SetScale(4.0f);
    for (int frame = 0; frame < 60; ++frame) {
        CHECK_EQ(fast.Frame(1.0f / 60.0f), 4);
    }
    CHECK_EQ(fast.ticks, uint64_t{240});
    CHECK_MSG(fast.dropped == 0.0, "four ticks a frame is not a machine that cannot keep up: nothing dropped");

    // A request past the top is the top, and the top is not dropped time either (no wall clock is set, as in
    // a --fixed-step run).
    Loop top;
    top.time.SetScale(100.0f);
    CHECK_NEAR(top.time.scale, 16.0f);
    top.time.SetScale(std::numeric_limits<float>::infinity());
    CHECK_NEAR(top.time.scale, 16.0f);
    CHECK_EQ(top.Frame(1.0f / 60.0f), 16);
    CHECK_MSG(top.dropped == 0.0, "sixteen ticks owed, sixteen run");

    // A hitch at real time is still written off, as before.
    Loop hitch;
    hitch.Frame(1.0f);
    CHECK_EQ(hitch.ticks, uint64_t{5});
    CHECK_MSG(hitch.dropped > 0.9, "a one second hitch at scale 1 still drops what the cap refuses");

    // And at 16x the ceiling is 80, not 5: a frame owed more than that drops the rest.
    Loop hugeHitch;
    hugeHitch.time.SetScale(16.0f);
    hugeHitch.Frame(1.0f);
    CHECK_EQ(hugeHitch.ticks, uint64_t{80});
    CHECK_MSG(hugeHitch.dropped > 14.0, "16 s owed, 80 ticks run, the rest counted");

    // The ceiling follows the scale: 5 at or below 1, ceil(5 * scale) above.
    Loop below;
    below.time.SetScale(0.5f);
    below.Frame(1.0f);   // 0.5 s owed: far past 5 ticks
    CHECK_EQ(below.ticks, uint64_t{5});

    // And it ROUNDS UP. Every scale above has a whole 5 * scale (4, 16), which a floor passes too: 1.5 is
    // 7.5, so a frame that owes more than that runs 8 and writes off the rest; 2.5 is 12.5, so 13. A frame is
    // never allowed fewer ticks than the scale asks for.
    Loop oneAndAHalf;
    oneAndAHalf.time.SetScale(1.5f);
    CHECK_EQ(oneAndAHalf.Frame(0.1f), 8);                  // 0.15 s of simulated time owed: 9 ticks' worth
    CHECK_MSG(oneAndAHalf.dropped > 0.0, "the ninth is written off at the cap, and counted");
    Loop twoAndAHalf;
    twoAndAHalf.time.SetScale(2.5f);
    CHECK_EQ(twoAndAHalf.Frame(0.1f), 13);                 // 0.25 s owed: 15 ticks' worth
}

static void testASlowTickAtHighScaleEndsTheFrameInsteadOfFreezingIt() {
    // At scale 16 a frame can owe 80 ticks, and a heavy scene's tick is not free: running them all is a
    // freeze, which is the thing slow motion's opposite must not be. Ticks past the base 5 are allowed only
    // while the frame's loop has used less than kExtraTickBudgetSeconds of wall time; the wall clock is
    // injected here so the cost of a tick is a number.
    const auto run = [](double costPerTick, bool withClock, float scale, float delta, int* clockCalls,
                        bool* budgetCut, double* dropped) {
        Loop loop;
        double now = 100.0;
        if (clockCalls != nullptr) *clockCalls = 0;
        if (withClock) {
            loop.pacer.SetWallClock([&now, clockCalls]() {
                if (clockCalls != nullptr) ++*clockCalls;
                return now;
            });
        }
        loop.time.SetScale(scale);
        const int ran = loop.Frame(delta, [&](int, const TimeControl::TickPlan&) { now += costPerTick; });
        if (budgetCut != nullptr) *budgetCut = loop.pacer.BudgetCut();
        if (dropped != nullptr) *dropped = loop.dropped;
        return ran;
    };

    bool cut = false;
    double dropped = 0.0;
    CHECK_EQ(run(0.010, true, 16.0f, 0.1f, nullptr, &cut, &dropped), 5);
    CHECK_MSG(cut, "ten milliseconds a tick: the base five cost 50 ms and nothing past them is run");
    CHECK_MSG(dropped > 1.5, "the owed remainder is counted, not run and not kept: " + std::to_string(dropped));

    // The budget is "used less than 25 ms since the frame began": at 4 ms a tick, five ticks are 20 ms, so
    // the sixth and the seventh are allowed (24 ms, then 28 ms) and the eighth is not.
    CHECK_EQ(run(0.004, true, 16.0f, 0.1f, nullptr, &cut, &dropped), 7);
    CHECK_MSG(cut, "stopped by the budget");

    // A cheap tick runs them all: 80 is the cap at 16x, and a 0.1 s frame owes 96.
    CHECK_EQ(run(0.0001, true, 16.0f, 0.1f, nullptr, &cut, &dropped), 80);
    CHECK_MSG(!cut, "the cap ended this frame, not the budget");
    CHECK_MSG(dropped > 0.2 && dropped < 0.3, "and what the cap refused is counted: " + std::to_string(dropped));

    CHECK_EQ(run(0.0001, true, 16.0f, 1.0f / 60.0f, nullptr, &cut, &dropped), 16);
    CHECK_MSG(dropped == 0.0, "sixteen cheap ticks owed, sixteen run, nothing dropped");

    // --fixed-step has no wall clock for the pacer: the budget is off, so even a slow tick runs them all and
    // the number of ticks stays a function of the tick count.
    CHECK_EQ(run(0.010, false, 16.0f, 0.1f, nullptr, &cut, &dropped), 80);

    // At scale 1 and below the budget is never consulted - not a call of the clock, not a comparison - which
    // is what keeps that path bit-identical to the old loop.
    int calls = 0;
    CHECK_EQ(run(0.010, true, 1.0f, 0.1f, &calls, &cut, &dropped), 5);
    CHECK_EQ(calls, 0);
    CHECK_EQ(run(0.010, true, 0.5f, 0.12f, &calls, &cut, &dropped), 3);   // 0.06 s fed: three ticks
    CHECK_EQ(calls, 0);
}

static void testPausedRunsNoTicksKeepsAlphaAndResumesWithoutABurst() {
    Loop loop;
    loop.Frame(1.5f / 60.0f);               // one tick, and half of the next one owed
    CHECK_EQ(loop.ticks, uint64_t{1});
    const float alphaBefore = loop.pacer.Alpha();
    CHECK_NEAR(alphaBefore, 0.5f);

    loop.time.SetPaused(true);
    // What the dial publishes for layers is the frame's REAL time, paused or not: the number OnUpdate receives.
    loop.Frame(0.0125f);
    CHECK_EQ(bitsOf(loop.time.unscaledDelta), bitsOf(0.0125f));
    int ranWhilePaused = 0;
    bool alphaMoved = false;
    bool worldMoved = false;
    for (int i = 0; i < 100; ++i) {
        ranWhilePaused += loop.Frame(1.0f / 60.0f);
        if (bitsOf(loop.pacer.Alpha()) != bitsOf(alphaBefore)) alphaMoved = true;
        if (loop.time.worldDelta != 0.0f) worldMoved = true;
        CHECK_MSG(loop.pacer.Accumulator() < loop.tick, "the accumulator holds less than a tick while paused");
    }
    CHECK_EQ(ranWhilePaused, 0);
    CHECK_MSG(!alphaMoved, "alpha is frozen while paused, so the drawn pose does not shimmer");
    CHECK_MSG(!worldMoved, "and the world's frame delta is 0 on every paused frame");
    CHECK_NEAR(loop.time.effectiveScale, 0.0f);
    CHECK_MSG(loop.dropped == 0.0, "a pause is not a machine that cannot keep up");
    CHECK_MSG(std::fabs(loop.time.unscaledSeconds - ((1.5 + 100.0) / 60.0 + 0.0125)) < 1e-4,
              "unscaled time keeps running while the world does not");

    loop.time.SetPaused(false);
    CHECK_EQ(loop.Frame(1.0f / 60.0f), 1);
    CHECK_MSG(loop.time.worldDelta > 0.0f, "the first frame after resume feeds the world again");
    CHECK_EQ(loop.Frame(1.0f / 60.0f), 1);

    // Time that was owed when the stop began is not carried across it: a frame that left three ticks owed (a
    // scene load queued from tick one) and then a pause resumes with less than one.
    Loop owed;
    owed.pacer.BeginFrame(owed.time, 3.5f / 60.0f, owed.tick);
    CHECK_MSG(owed.pacer.NextTick(), "three ticks owed");
    owed.pacer.BeginTick();
    owed.pacer.EndTick();
    owed.pacer.EndFrame();               // left the loop after one tick, two owed
    CHECK_MSG(owed.pacer.Accumulator() >= 1.9f / 60.0f, "two ticks still owed");
    owed.time.SetPaused(true);
    owed.Frame(1.0f / 60.0f);
    CHECK_MSG(owed.pacer.Accumulator() < owed.tick, "a stop starts from a whole tick: the two owed ticks are gone");
    CHECK_MSG(owed.dropped == 0.0, "and are not counted as a machine falling behind");
    owed.time.SetPaused(false);
    CHECK_EQ(owed.Frame(1.0f / 60.0f), 1);
}

static void testHitStopFreezesForTheRequestedUnscaledTimeAndLosesNoTime() {
    Loop loop;
    for (int i = 0; i < 100; ++i) loop.Frame(1.0f / 60.0f);
    CHECK_EQ(loop.ticks, uint64_t{100});

    loop.time.RequestHitStop(0.08f);
    int frozenFrames = 0;
    while (frozenFrames < 20) {
        if (loop.Frame(1.0f / 60.0f) > 0) break;
        ++frozenFrames;
    }
    CHECK_MSG(frozenFrames == 5 || frozenFrames == 6,
              "0.08 s at 60 fps freezes 5 or 6 frames: " + std::to_string(frozenFrames));
    CHECK_MSG(loop.time.hitStopRemaining == 0.0f, "and is used up");

    // Over a long run the freeze costs exactly the time it was asked for.
    Loop run;
    const int frames = 3600;
    int stoppedAt = -1;
    for (int i = 0; i < frames; ++i) {
        if (i == 600) run.time.RequestHitStop(0.08f);
        if (i == 1800) run.time.RequestHitStop(0.5f);
        if (i == 1801) run.time.RequestHitStop(0.2f);   // overlapping: the longer holds, it does not add
        run.Frame(1.0f / 60.0f);
        if (i == 600) stoppedAt = static_cast<int>(run.ticks);
    }
    CHECK_MSG(stoppedAt >= 0, "ran");
    const double wall = frames / 60.0;
    const double frozen = 0.08 + 0.5;
    const double expected = std::floor((wall - frozen) / (1.0 / 60.0));
    CHECK_MSG(std::fabs(static_cast<double>(run.ticks) - expected) <= 1.0,
              "ticks equal floor((wall - frozen) / tick) within one: " + std::to_string(run.ticks) + " against " +
                  std::to_string(expected));
    CHECK_MSG(run.dropped == 0.0, "a freeze drops nothing");
}

static void testTheLeftoverOfTheFrameAHitStopEndsInIsFedToTheWorld() {
    // A long frame with a hit-stop shorter than it: the freeze takes its 0.04 s off the front and the rest of
    // the frame, 0.06 s, is the world's. Time is not lost at the edge of a freeze.
    Loop loop;
    loop.time.RequestHitStop(0.04f);
    CHECK_EQ(loop.Frame(0.1f), 3);                      // 0.06 s is three ticks and 0.6 of another
    CHECK_MSG(loop.time.hitStopRemaining == 0.0f, "the freeze was used up by the frame");
    CHECK_NEAR(loop.pacer.Alpha(), 0.6f);

    // A stop longer than the frame takes all of it, whatever it was.
    Loop longer;
    longer.time.RequestHitStop(0.5f);
    CHECK_EQ(longer.Frame(0.1f), 0);
    CHECK_NEAR(longer.time.hitStopRemaining, 0.4f);
    CHECK_MSG(longer.time.worldDelta == 0.0f, "and none of it reaches the engine's animation");

    // And it is used up by real time while the game is paused, so a pause cannot hide a freeze.
    Loop whilePaused;
    whilePaused.time.SetPaused(true);
    whilePaused.time.RequestHitStop(0.05f);
    whilePaused.Frame(0.1f);
    CHECK_MSG(whilePaused.time.hitStopRemaining == 0.0f, "a hit-stop is wall time and expires even while paused");
}

static void testTheTimeTheClampThrewAwayIsReportedInTheWorldsSeconds() {
    // The app clamps a long frame to 0.10 s and says how much it threw away; what that cost the SIMULATION is
    // that much times the scale in force.
    Loop realTime;
    realTime.Frame(0.1f, {}, false, 0.2);
    CHECK_MSG(realTime.pacer.ClampDropped() == 0.2, "at the defaults it is the number the app gave, exactly");

    Loop half;
    half.time.SetScale(0.5f);
    half.Frame(0.1f, {}, false, 0.2);
    CHECK_NEAR(static_cast<float>(half.pacer.ClampDropped()), 0.1f);

    Loop paused;
    paused.time.SetPaused(true);
    paused.Frame(0.1f, {}, false, 0.2);
    CHECK_MSG(paused.pacer.ClampDropped() == 0.0, "a hitch while paused loses the simulation nothing");
    CHECK_MSG(paused.dropped == 0.0, "so nothing is added to the dropped time");

    Loop fast;
    fast.time.SetScale(4.0f);
    fast.Frame(0.1f, {}, false, 0.2);
    CHECK_NEAR(static_cast<float>(fast.pacer.ClampDropped()), 0.8f);
}

static void testAHitStopRequestedInsideATickEndsTheFramesTicksThere() {
    Loop loop;
    int ran = 0;
    loop.Frame(3.5f / 60.0f, [&](int index, const TimeControl::TickPlan&) {
        ++ran;
        if (index == 0) loop.time.RequestHitStop(0.05f);
    });
    CHECK_EQ(ran, 1);
    CHECK_MSG(loop.pacer.Accumulator() < loop.tick,
              "ticks two and three are not run this frame and are not carried across the stop");
    CHECK_MSG(loop.dropped == 0.0, "and are not counted as dropped: the game asked for the freeze");

    // The freeze runs out, and the two owed ticks do not come back as a burst.
    int burst = 0;
    for (int i = 0; i < 8; ++i) burst = std::max(burst, loop.Frame(1.0f / 60.0f));
    CHECK_EQ(burst, 1);
}

static void testAHoldRequestedInsideATickDoesNotEndTheFramesTicks() {
    // A hold changes what a tick does and not whether it runs, so unlike a hit-stop it leaves the frame's
    // remaining ticks alone: they run, held, and the layers still tick.
    Loop loop;
    std::vector<bool> held;
    std::vector<bool> physics;
    loop.Frame(3.5f / 60.0f, [&](int index, const TimeControl::TickPlan& plan) {
        held.push_back(plan.held);
        physics.push_back(plan.runPhysics);
        if (index == 0) loop.time.RequestWorldHold(5);
    });
    CHECK_EQ(loop.lastFrameTicks, 3);
    CHECK_MSG(held.size() == 3 && !held[0] && held[1] && held[2],
              "the tick that asked ran its plan as it began (not held); the two after it are held");
    CHECK_MSG(physics.size() == 3 && physics[0] && !physics[1] && !physics[2], "and physics skips them");
    CHECK_EQ(loop.time.holdTicksRemaining, uint32_t{3});
    CHECK_MSG(loop.time.Held(), "the hold is still in force at the end of the frame");
    CHECK_MSG(loop.time.worldDelta == 0.0f, "so the frame's engine animation and particles are frozen with it");
}

static void testACountedHoldExpiresByItselfAndHoldsExactlyThatManyTicks() {
    Loop loop;
    std::vector<TimeControl::TickPlan> plans;
    int tickNumber = 0;
    for (int frame = 0; frame < 80; ++frame) {
        loop.Frame(1.0f / 60.0f, [&](int, const TimeControl::TickPlan& plan) {
            ++tickNumber;
            plans.push_back(plan);
            if (tickNumber == 10) loop.time.RequestWorldHold(30);
        });
    }
    CHECK_EQ(tickNumber, 80);
    bool shape = true;
    for (int k = 1; k <= 80; ++k) {
        const bool shouldBeHeld = k >= 11 && k <= 40;
        const TimeControl::TickPlan& plan = plans[static_cast<size_t>(k - 1)];
        const bool allFalse = !plan.runPhysics && !plan.runSprites && !plan.runScripts && !plan.updateContacts &&
                              !plan.runAnimation && !plan.runParticles;
        const bool allTrue = plan.runPhysics && plan.runSprites && plan.runScripts && plan.updateContacts &&
                             plan.runAnimation && plan.runParticles;
        if (shouldBeHeld ? !(plan.held && allFalse) : !(!plan.held && allTrue)) shape = false;
    }
    CHECK_MSG(shape, "ticks 11 to 40 are held, tick 41 runs everything, and nothing before 11 is held");
    CHECK_EQ(loop.time.holdTicksRemaining, uint32_t{0});
    CHECK_MSG(!loop.time.Held(), "and it expired with no layer involved");

    // Two requests take the larger, in either order.
    TimeControl time;
    TickPacer pacer;
    pacer.BeginFrame(time, 1.0f / 60.0f, 1.0f / 60.0f);
    CHECK(pacer.NextTick());
    pacer.BeginTick();
    time.RequestWorldHold(10);
    time.RequestWorldHold(20);
    CHECK_EQ(time.holdTicksRemaining, uint32_t{20});
    time.RequestWorldHold(5);
    CHECK_EQ(time.holdTicksRemaining, uint32_t{20});
    time.RequestWorldHold(100000);
    CHECK_EQ(time.holdTicksRemaining, TimeControl::kMaxHoldTicks);
    time.RequestWorldHold(0);
    CHECK_EQ(time.holdTicksRemaining, TimeControl::kMaxHoldTicks);
    pacer.EndTick();
    pacer.EndFrame();

    // A request made DURING a held tick is not eaten by that tick's own decrement: the decrement happens
    // when the tick begins, before anything can ask.
    Loop eaten;
    int n = 0;
    std::vector<bool> heldPerTick;
    for (int frame = 0; frame < 20; ++frame) {
        eaten.Frame(1.0f / 60.0f, [&](int, const TimeControl::TickPlan& plan) {
            ++n;
            heldPerTick.push_back(plan.held);
            if (n == 1) eaten.time.RequestWorldHold(3);    // holds ticks 2, 3, 4
            if (n == 3) eaten.time.RequestWorldHold(10);   // asked in a held tick, 1 remains: now ticks 4 to 13
        });
    }
    bool ok = true;
    for (int k = 1; k <= 20; ++k) {
        const bool shouldBeHeld = k >= 2 && k <= 13;
        if (heldPerTick[static_cast<size_t>(k - 1)] != shouldBeHeld) ok = false;
    }
    CHECK_MSG(ok, "a request in a held tick holds the ticks after it, and the larger of the two wins");
}

static void testNoRequestCanStrandAReplay() {
    TimeControl time;
    TickPacer pacer;
    pacer.BeginFrame(time, 1.0f / 60.0f, 1.0f / 60.0f);
    CHECK(pacer.NextTick());
    pacer.BeginTick();
    CHECK_MSG(time.inTick, "a tick is running");

    // Inside a tick.
    time.SetPaused(true);
    CHECK_MSG(!time.paused, "SetPaused(true) from a tick is refused");
    CHECK_EQ(time.refusedRequests, uint32_t{1});
    time.SetScale(0.0f);
    CHECK_NEAR(time.scale, TimeControl::kMinTickScale);
    time.SetScale(0.001f);
    CHECK_NEAR(time.scale, TimeControl::kMinTickScale);
    time.SetScale(0.5f);
    CHECK_NEAR(time.scale, 0.5f);
    time.SetWorldHeld(true);
    CHECK_MSG(time.worldHeld, "a tick may hold the world");
    time.SetWorldHeld(false);
    CHECK_MSG(!time.worldHeld, "and release it");
    time.SetPaused(false);
    CHECK_MSG(!time.paused, "SetPaused(false) is always allowed");
    CHECK_EQ(time.refusedRequests, uint32_t{1});
    pacer.EndTick();
    pacer.EndFrame();

    // Outside a tick.
    CHECK_MSG(!time.inTick, "no tick is running");
    time.SetScale(0.0f);
    CHECK_NEAR(time.scale, 0.0f);
    time.SetPaused(true);
    CHECK_MSG(time.paused, "a frame may pause");
    time.SetWorldHeld(true);
    CHECK_MSG(!time.worldHeld, "but may not hold the world: that changes what ticks do");
    time.RequestWorldHold(5);
    CHECK_EQ(time.holdTicksRemaining, uint32_t{0});
    time.SetWorldHeld(false);
    CHECK_EQ(time.refusedRequests, uint32_t{4});

    // Values that are not requests.
    time.SetScale(2.0f);
    time.SetScale(std::numeric_limits<float>::quiet_NaN());
    CHECK_NEAR(time.scale, 2.0f);
    time.SetScale(-3.0f);
    CHECK_NEAR(time.scale, 2.0f);
    time.SetScale(-0.0f);
    CHECK_NEAR(time.scale, 0.0f);
}

static void testAFramePauseThatNothingResumesIsCountedAsAStall() {
    Loop loop;
    loop.Frame(1.0f / 60.0f);
    CHECK_EQ(loop.pacer.StalledFrames(), uint32_t{0});

    loop.time.SetPaused(true);
    for (uint32_t i = 1; i <= TickPacer::kReplayStallFrames; ++i) {
        loop.Frame(1.0f / 60.0f);
        CHECK_EQ(loop.pacer.StalledFrames(), i);
    }
    CHECK_EQ(loop.pacer.StalledFrames(), TickPacer::kReplayStallFrames);

    // Resuming and running a tick resets it; a scale of 0 counts like a pause.
    loop.time.SetPaused(false);
    loop.Frame(1.0f / 60.0f);
    CHECK_EQ(loop.pacer.StalledFrames(), uint32_t{0});
    loop.time.SetScale(0.0f);
    for (int i = 0; i < 10; ++i) loop.Frame(1.0f / 60.0f);
    CHECK_EQ(loop.pacer.StalledFrames(), uint32_t{10});
    loop.time.SetScale(1.0f);
    loop.Frame(1.0f / 60.0f);
    CHECK_EQ(loop.pacer.StalledFrames(), uint32_t{0});

    // A hit-stop and a counted hold expire by themselves and never advance it.
    Loop stop;
    stop.Frame(1.0f / 60.0f);
    stop.time.RequestHitStop(0.5f);
    uint32_t most = 0;
    for (int i = 0; i < 60; ++i) {
        stop.Frame(1.0f / 60.0f);
        most = std::max(most, stop.pacer.StalledFrames());
    }
    CHECK_EQ(most, uint32_t{0});
    Loop hold;
    int n = 0;
    for (int i = 0; i < 60; ++i) {
        hold.Frame(1.0f / 60.0f, [&](int, const TimeControl::TickPlan&) {
            if (++n == 1) hold.time.RequestWorldHold(40);
        });
        most = std::max(most, hold.pacer.StalledFrames());
    }
    CHECK_EQ(most, uint32_t{0});

    // A frame that runs a tick while paused - the editor's Step - is not a stall.
    loop.time.SetPaused(true);
    for (int i = 0; i < 3; ++i) loop.Frame(1.0f / 60.0f);
    CHECK_EQ(loop.pacer.StalledFrames(), uint32_t{3});
    loop.Frame(1.0f / 60.0f, {}, /*grant*/ true);
    CHECK_EQ(loop.pacer.StalledFrames(), uint32_t{0});

    // A scene load forgets it.
    for (int i = 0; i < 5; ++i) loop.Frame(1.0f / 60.0f);
    CHECK_EQ(loop.pacer.StalledFrames(), uint32_t{5});
    loop.pacer.Reset();
    CHECK_EQ(loop.pacer.StalledFrames(), uint32_t{0});
}

static void testTheStallGuardNeedsEveryOneOfItsConditions() {
    // SupersonicApp fails a replay when TickPacer::ReplayIsStalled says so, and says so only when ALL of: stopped
    // for kReplayStallFrames in a row, nobody watching (--frames), and recorded ticks left. Each condition on its
    // own is what keeps a different run from failing: a person at a watched replay can resume it, a recording
    // that simply ended is idle (nothing is paused), and a short stop is a pause menu.
    constexpr uint32_t kStall = TickPacer::kReplayStallFrames;
    CHECK_MSG(TickPacer::ReplayIsStalled(kStall, true, 40, 120), "stopped long enough, unwatched, with ticks left: stalled");
    CHECK_MSG(TickPacer::ReplayIsStalled(kStall + 1000, true, 0, 1), "and for longer, and from the first tick, still");
    CHECK_MSG(!TickPacer::ReplayIsStalled(kStall - 1, true, 40, 120), "one frame short of the threshold is not");
    CHECK_MSG(!TickPacer::ReplayIsStalled(kStall, false, 40, 120), "a watched replay (no --frames) is never failed: a person can resume it");
    CHECK_MSG(!TickPacer::ReplayIsStalled(kStall, true, 120, 120), "a replay that has run every recorded tick is idle, not stalled");
    CHECK_MSG(!TickPacer::ReplayIsStalled(kStall, true, 200, 120), "and one past its end neither");
    CHECK_MSG(!TickPacer::ReplayIsStalled(0, true, 40, 120), "a run that is not stopped at all");
    CHECK_MSG(!TickPacer::ReplayIsStalled(kStall, true, 0, 0), "an empty recording has nothing left to run");
}

static void testOverlappingHitStopsTakeTheLongerAndNeverAdd() {
    TimeControl time;
    time.RequestHitStop(0.05f);
    time.RequestHitStop(0.08f);
    CHECK_NEAR(time.hitStopRemaining, 0.08f);
    time.RequestHitStop(0.05f);
    CHECK_NEAR(time.hitStopRemaining, 0.08f);

    TimeControl other;
    other.RequestHitStop(std::numeric_limits<float>::quiet_NaN());
    other.RequestHitStop(-1.0f);
    other.RequestHitStop(0.0f);
    other.RequestHitStop(-std::numeric_limits<float>::infinity());
    CHECK_NEAR(other.hitStopRemaining, 0.0f);
    other.RequestHitStop(std::numeric_limits<float>::infinity());
    CHECK_NEAR(other.hitStopRemaining, TimeControl::kMaxHitStopSeconds);
    other.RequestHitStop(500.0f);
    CHECK_NEAR(other.hitStopRemaining, TimeControl::kMaxHitStopSeconds);
    CHECK_MSG(other.Stopped(), "a pending hit-stop is a stop");
    CHECK_MSG(!other.Held(), "and is not a hold");

    // A stream of requests every frame, which is what a flamethrower's hit handler does, does not stack.
    Loop stream;
    for (int i = 0; i < 30; ++i) {
        stream.time.RequestHitStop(0.05f);
        stream.Frame(1.0f / 60.0f);
    }
    CHECK_MSG(stream.time.hitStopRemaining <= 0.05f, "never more than the longest request");
}

static void testPausedDiscardsQueuedInputAndHitStopKeepsIt() {
    // The rule the app applies (SupersonicApp::Run): a frame that will not run a tick drops the edges
    // nothing is coming to consume, and TimeControl::DiscardsQueuedInput says whether the dial is one of
    // the reasons. Paused is; a hit-stop and a scale of 0 are not.
    TimeControl time;
    CHECK_MSG(!time.DiscardsQueuedInput(), "running");
    time.paused = true;
    CHECK_MSG(time.DiscardsQueuedInput(), "paused discards");
    time.paused = false;
    time.RequestHitStop(0.1f);
    CHECK_MSG(!time.DiscardsQueuedInput() && time.Stopped(), "a hit-stop stops and keeps the input");
    time.hitStopRemaining = 0.0f;
    time.scale = 0.0f;
    CHECK_MSG(!time.DiscardsQueuedInput() && time.Stopped(), "so does a scale of 0");

    // Through the real latch.
    Input::ClearBindings();
    Input::BindActionKey("Fire", Key::Space);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
    Input::BeginTickInput();

    const auto oneFrame = [&](const TimeControl& dial) {
        RawInputState pressed{};
        pressed.keys[Key::Space] = true;
        Input::Update(pressed);                         // a press made while no tick is coming
        if (dial.DiscardsQueuedInput()) Input::DiscardPendingTickInput();
        Input::Update(RawInputState{});
        Input::BeginTickInput();                        // the first tick after
        return Input::TickWasPressed("Fire");
    };
    TimeControl pausedDial;
    pausedDial.paused = true;
    CHECK_MSG(!oneFrame(pausedDial), "a press made while paused does not reach the first tick after resume");

    // The pacer's per-frame flag the app reads for CLICKS, which are latched after the tick loop (and after the
    // layers' OnUpdate, which may have resumed the game earlier in the very frame the click that resumed it is
    // latched in): it is the state the frame BEGAN with, not the one it ended with.
    {
        Loop clicks;
        clicks.time.paused = true;
        clicks.Frame(1.0f / 60.0f);
        CHECK_MSG(clicks.pacer.FramePaused(), "a frame that began paused says so");
        clicks.time.SetPaused(false);                       // the pause menu's OnUpdate resumed it, later in that frame
        CHECK_MSG(clicks.pacer.FramePaused(), "and still does after the layers resumed the game within it");
        CHECK_MSG(!clicks.time.DiscardsQueuedInput(), "though the dial itself no longer discards: the two reads are different");
        clicks.Frame(1.0f / 60.0f);
        CHECK_MSG(!clicks.pacer.FramePaused(), "the next frame began running");
        clicks.time.SetPaused(true);                        // paused by a layer partway through a running frame
        CHECK_MSG(!clicks.pacer.FramePaused(), "a frame that began running does not say paused: the app's second read, of the dial, covers it");
        clicks.Frame(1.0f / 60.0f);
        CHECK_MSG(clicks.pacer.FramePaused(), "and the frame after does");

        // A hit-stop and a scale of 0 are not pauses, here either.
        Loop frozen;
        frozen.time.RequestHitStop(0.5f);
        frozen.time.scale = 0.0f;
        frozen.Frame(1.0f / 60.0f);
        CHECK_MSG(!frozen.pacer.FramePaused(), "a hit-stop and a scale of 0 keep the click, as they keep the key");
    }
    TimeControl frozenDial;
    frozenDial.RequestHitStop(0.1f);
    CHECK_MSG(oneFrame(frozenDial), "a press made during a hit-stop is buffered for the first tick after it");
    TimeControl zeroDial;
    zeroDial.scale = 0.0f;
    CHECK_MSG(oneFrame(zeroDial), "and so is one made at scale 0");
    Input::ClearBindings();
}

static void testASceneLoadRestoresRealTimeAndKeepsUnscaledSeconds() {
    entt::registry registry;
    TimeControl& time = TimeControl::Get(registry);
    CHECK_MSG(&TimeControl::Get(registry) == &time && TimeControl::Find(registry) == &time,
              "one dial per registry, found again");

    time.scale = 0.1f;
    time.paused = true;
    time.worldHeld = true;
    time.holdTicksRemaining = 7;
    time.hitStopRemaining = 0.4f;
    time.unscaledSeconds = 123.5;
    time.refusedRequests = 3;

    registry.ctx().emplace<SimulationClock>().heldTicks = 9;

    const std::string empty = SceneSerializer::SerializeToString(registry);
    const auto result = SceneSerializer::DeserializeFromString(registry, empty);
    CHECK_MSG(result.ok, result.message);
    CHECK_MSG(registry.ctx().get<SimulationClock>().heldTicks == 0, "the clock is a fresh one: no held ticks");

    const TimeControl& after = TimeControl::Get(registry);
    CHECK_NEAR(after.scale, 1.0f);
    CHECK_MSG(!after.paused && !after.worldHeld, "not paused, not held");
    CHECK_EQ(after.holdTicksRemaining, uint32_t{0});
    CHECK_NEAR(after.hitStopRemaining, 0.0f);
    CHECK_MSG(after.unscaledSeconds == 123.5, "unscaled seconds are the process's and are kept");
    CHECK_EQ(after.refusedRequests, uint32_t{3});

    // A registry that never had a dial does not get one from a load.
    entt::registry bare;
    CHECK(SceneSerializer::DeserializeFromString(bare, empty).ok);
    CHECK_MSG(TimeControl::Find(bare) == nullptr, "a load does not make a dial nobody asked for");
}

static void testASingleStepIsExactlyOneTickAtAnyDisplayRate() {
    // The editor's Step used to be "pause, then ask for one frame", and a frame owes a tick only if the
    // display is slow enough to have fed it one: at 144 Hz most presses ran none.
    const float deltas[] = {1.0f / 144.0f, 1.0f / 60.0f, 1.0f / 30.0f, 1.0f / 1000.0f, 0.0f};
    for (const float delta : deltas) {
        Loop loop;
        loop.Frame(0.4f / 60.0f);                              // some accumulated fraction
        const float before = loop.pacer.Accumulator();
        CHECK_EQ(loop.Frame(delta, {}, /*grant*/ true), 1);
        CHECK_MSG(std::fabs(loop.pacer.Accumulator() - before) < 1e-6f,
                  "the stepped tick is not paid for out of the time that was owed");
    }

    // Also while the game has paused itself, or a hit-stop is pending, or the scale is 0: Step overrides the
    // game's own stop for that one tick.
    {
        Loop loop;
        loop.time.SetPaused(true);
        CHECK_EQ(loop.Frame(1.0f / 144.0f, {}, true), 1);
        CHECK_EQ(loop.Frame(1.0f / 144.0f), 0);
        CHECK_EQ(loop.Frame(1.0f / 144.0f, {}, true), 1);
    }
    {
        Loop loop;
        loop.time.RequestHitStop(1.0f);
        CHECK_EQ(loop.Frame(1.0f / 60.0f, {}, true), 1);
        CHECK_MSG(loop.time.hitStopRemaining > 0.9f, "and the hit-stop it stepped over is still running");
    }
    {
        Loop loop;
        loop.time.SetScale(0.0f);
        CHECK_EQ(loop.Frame(1.0f / 30.0f, {}, true), 1);
    }

    // A stepped tick that asks for a hit-stop ends nothing further: it is one tick regardless.
    Loop loop;
    CHECK_EQ(loop.Frame(1.0f / 60.0f, [&](int, const TimeControl::TickPlan&) { loop.time.RequestHitStop(0.1f); }, true), 1);

    // The frame's engine animation advances by the tick that was stepped.
    Loop anim;
    anim.Frame(1.0f / 144.0f, {}, true);
    CHECK_NEAR(anim.time.worldDelta, anim.tick);

    // A stepped tick IS a tick, so it pays a counted hold down like any other (the hold is counted in ticks and the
    // editor walks through one a tick at a time): a hold of 5 asked for, then two Steps, leaves 3, held both times.
    Loop held;
    held.Frame(1.0f / 60.0f, [&](int, const TimeControl::TickPlan&) { held.time.RequestWorldHold(5); });
    CHECK_EQ(held.time.holdTicksRemaining, 5u);
    bool heldBoth = true;
    for (int stepNumber = 0; stepNumber < 2; ++stepNumber) {
        held.Frame(1.0f / 144.0f, [&](int, const TimeControl::TickPlan& plan) { heldBoth = heldBoth && plan.held; }, true);
    }
    CHECK_MSG(heldBoth, "a Step under a hold is a held tick");
    CHECK_EQ(held.time.holdTicksRemaining, 3u);
    CHECK_MSG(held.time.Held() && held.time.worldDelta == 0.0f, "and the hold is still in force, with the engine's animation frozen");
}

static void testThePlanSkipsExactlyTheSimulationSystemsWhileHeld() {
    TimeControl time;
    TimeControl::TickPlan open = time.Plan();
    CHECK_MSG(!open.held && open.runPhysics && open.runSprites && open.runScripts && open.updateContacts &&
                  open.runAnimation && open.runParticles,
              "not held: all six run");
    time.worldHeld = true;
    TimeControl::TickPlan held = time.Plan();
    CHECK_MSG(held.held && !held.runPhysics && !held.runSprites && !held.runScripts && !held.updateContacts &&
                  !held.runAnimation && !held.runParticles,
              "held: none of the six runs");
    time.worldHeld = false;
    time.holdTicksRemaining = 1;
    CHECK_MSG(time.Held() && !time.Plan().runPhysics, "a counted hold with a tick left is held too");
    time.holdTicksRemaining = 0;

    // A hold is not a stop: held ticks still run.
    time.worldHeld = true;
    CHECK_MSG(!time.Stopped(), "a hold is not Stopped(): held ticks run, which is its purpose");

    // The frame's per-frame animation freezes with the world, including on a frame in which a tick stopped it.
    Loop loop;
    loop.Frame(1.0f / 60.0f);
    CHECK_MSG(loop.time.worldDelta > 0.0f, "an ordinary frame feeds the world");
    loop.Frame(1.0f / 60.0f, [&](int, const TimeControl::TickPlan&) { loop.time.RequestHitStop(0.05f); });
    CHECK_MSG(loop.time.worldDelta == 0.0f, "a frame in which a tick asked for a hit-stop does not advance animation");
    Loop worldHeld;
    worldHeld.Frame(1.0f / 60.0f, [&](int, const TimeControl::TickPlan&) { worldHeld.time.SetWorldHeld(true); });
    CHECK_MSG(worldHeld.time.worldDelta == 0.0f, "nor does a frame that ends held");
    worldHeld.Frame(1.0f / 60.0f);
    CHECK_MSG(worldHeld.time.worldDelta == 0.0f && worldHeld.lastFrameTicks == 1, "the held frame ran its tick and froze the rest");
    worldHeld.Frame(1.0f / 60.0f, [&](int, const TimeControl::TickPlan&) { worldHeld.time.SetWorldHeld(false); });
    worldHeld.Frame(1.0f / 60.0f);
    CHECK_MSG(worldHeld.time.worldDelta > 0.0f, "released, animation runs again");

    // A counted hold's LAST held tick is a held frame too, though the hold has expired by the time the frame
    // ends: the animation must not run ahead of the world by that frame.
    Loop counted;
    counted.Frame(1.0f / 60.0f, [&](int, const TimeControl::TickPlan&) { counted.time.RequestWorldHold(2); });
    CHECK_MSG(counted.time.worldDelta == 0.0f, "the frame that asked ends with a hold in force");
    counted.Frame(1.0f / 60.0f);                         // held tick 1
    CHECK_MSG(counted.time.worldDelta == 0.0f && counted.time.Held(), "held");
    counted.Frame(1.0f / 60.0f);                         // held tick 2, the last: the count is 0 when it ends
    CHECK_MSG(!counted.time.Held(), "the hold has expired");
    CHECK_MSG(counted.time.worldDelta == 0.0f, "but this frame's tick was held, so the engine's animation still waits");
    counted.Frame(1.0f / 60.0f);
    CHECK_MSG(counted.time.worldDelta > 0.0f, "and the next frame runs everything");
}

namespace {

// What SupersonicApp::Run does with a tick's plan, in the order it does it (the app cannot be constructed by a
// suite; the real wiring is run by tools/verify-replay.sh on assets/scenes/TimeStutter.scene): physics, the
// clock - which counts a held tick too, and says it was held - then the scripts. A held tick skips the two
// systems the plan says it skips.
void tickLikeTheApp(entt::registry& registry, const TimeControl::TickPlan& plan) {
    auto& clock = registry.ctx().get<SimulationClock>();
    if (plan.runPhysics) PhysicsSystem::Update(registry, clock.fixedDelta);
    ++clock.tick;
    if (plan.held) ++clock.heldTicks;
    if (plan.runScripts) ScriptEngine::Update(registry, clock.fixedDelta);
}

entt::entity addOscillator(entt::registry& registry) {
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity, glm::vec3(0.0f, 1.0f, 0.0f));
    auto& script = registry.emplace<ScriptComponent>(entity);
    script.scriptName = "OscillatorScript";
    return entity;
}

} // namespace

static void testWorldHeldKeepsTheClockCountingAndScriptTimeStill() {
    ScriptEngine::RegisterBuiltInScripts();

    // 120 ticks, the world held for the 30 after tick 49: ticks 50 to 79 do not run scripts.
    entt::registry held;
    held.ctx().emplace<SimulationClock>().fixedDelta = 1.0f / 60.0f;
    const auto heldEntity = addOscillator(held);
    Loop loop;
    int tickNumber = 0;
    for (int frame = 0; frame < 120; ++frame) {
        loop.Frame(1.0f / 60.0f, [&](int, const TimeControl::TickPlan& plan) {
            ++tickNumber;
            tickLikeTheApp(held, plan);
            if (tickNumber == 49) loop.time.RequestWorldHold(30);
        });
    }
    CHECK_EQ(tickNumber, 120);
    const auto& clock = held.ctx().get<SimulationClock>();
    CHECK_EQ(clock.tick, uint64_t{120});
    CHECK_EQ(clock.heldTicks, uint64_t{30});
    CHECK_MSG(std::fabs(clock.WorldSeconds() - 90.0 * static_cast<double>(clock.fixedDelta)) < 1e-12,
              "the world's own clock stood still for the 30 held ticks");
    CHECK_MSG(clock.Seconds() > clock.WorldSeconds(), "while the simulation's clock kept counting");

    // The same script run for the 90 ticks that DID run it, with no hold at all.
    entt::registry reference;
    reference.ctx().emplace<SimulationClock>().fixedDelta = 1.0f / 60.0f;
    const auto referenceEntity = addOscillator(reference);
    for (int i = 0; i < 90; ++i) tickLikeTheApp(reference, TimeControl{}.Plan());

    const auto& a = held.get<ScriptComponent>(heldEntity);
    const auto& b = reference.get<ScriptComponent>(referenceEntity);
    CHECK_MSG(bitsOf(a.elapsed) == bitsOf(b.elapsed),
              "the script's elapsed time is what 90 ticks of it give, whatever stood between: " +
                  std::to_string(a.elapsed) + " against " + std::to_string(b.elapsed));
    CHECK_MSG(bitsOf(held.get<TransformComponent>(heldEntity).position.y) ==
                  bitsOf(reference.get<TransformComponent>(referenceEntity).position.y),
              "and so is its position: no phase jump across the hold");

    // At heldTicks 0 the world's clock IS the simulation's, to the bit: a script's elapsed does not move for
    // any game that never holds.
    SimulationClock plain;
    plain.fixedDelta = 1.0f / 60.0f;
    plain.tick = 123457;
    CHECK_MSG(bitsOf(plain.WorldSecondsF()) == bitsOf(plain.SecondsF()) &&
                  bitsOf(plain.WorldSeconds()) == bitsOf(plain.Seconds()),
              "WorldSeconds is Seconds when nothing was held");
}

static void testTheHoldIsStateAndNothingElseOfTheDialIs() {
    // The hold decides what a tick does and a later tick reads it, so it is in the hash; scale, pause, hit-stop
    // and the published deltas differ between a run and its replay (a hit-stop lasts a different number of
    // frames at 60 and 144 Hz), so they are not.
    entt::registry registry;
    buildWorld(registry);
    for (int i = 0; i < 30; ++i) tickWorld(registry);
    const uint64_t base = StateHash::Compute(registry);

    TimeControl& dial = TimeControl::Get(registry);
    CHECK_MSG(StateHash::Compute(registry) == base, "a dial at its defaults adds nothing to the hash");

    dial.scale = 0.25f;
    dial.paused = true;
    dial.hitStopRemaining = 0.3f;
    dial.unscaledDelta = 0.016f;
    dial.worldDelta = 0.004f;
    dial.effectiveScale = 0.0f;
    dial.unscaledSeconds = 99.0;
    dial.refusedRequests = 4;
    CHECK_MSG(StateHash::Compute(registry) == base, "scale, pause, hit-stop and what the pacer publishes are not state");
    dial.scale = 1.0f;
    dial.paused = false;
    dial.hitStopRemaining = 0.0f;

    dial.worldHeld = true;
    const uint64_t held = StateHash::Compute(registry);
    CHECK_MSG(held != base, "an indefinite hold is state");
    dial.worldHeld = false;
    dial.holdTicksRemaining = 3;
    const uint64_t counted = StateHash::Compute(registry);
    CHECK_MSG(counted != base && counted != held, "and so is a counted hold, and it is not the same state");
    dial.holdTicksRemaining = 4;
    CHECK_MSG(StateHash::Compute(registry) != counted, "by how many ticks remain");
    dial.holdTicksRemaining = 0;
    CHECK_MSG(StateHash::Compute(registry) == base, "released, the world hashes as it did");

    registry.ctx().get<SimulationClock>().heldTicks = 5;
    const uint64_t afterAHold = StateHash::Compute(registry);
    CHECK_MSG(afterAHold != base, "a run that has held hashes differently from one that never did: its world clock differs");
    registry.ctx().get<SimulationClock>().heldTicks = 6;
    CHECK_MSG(StateHash::Compute(registry) != afterAHold, "by how many ticks it held");
    registry.ctx().get<SimulationClock>().heldTicks = 0;
    CHECK_MSG(StateHash::Compute(registry) == base, "and a clock that never held folds nothing");

    // A registry with no dial and no clock at all is the world as every recording saw it.
    entt::registry bare;
    entt::registry bareWithDial;
    TimeControl::Get(bareWithDial);
    CHECK_MSG(StateHash::Compute(bare) == StateHash::Compute(bareWithDial), "a dial nobody touched is invisible");
}

static void testTheTimeStutterSceneLoadsWithItsConductorAndResavesToTheSameBytes() {
    // assets/scenes/TimeStutter.scene is what tools/verify-replay.sh records to show a run whose pacing keeps
    // changing reproduces itself, so it has to be what its comment says: a floor, three crates that fall, a
    // flipbook (the engine's own sprite clock, which a hold must stand still, and whose frame is hashed), and
    // one scripted entity with no body that paces time. And it is what the engine's own writer writes: loaded
    // and saved again the bytes are the file's, so the next person to open it in the editor and save it
    // changes nothing. Read from the repository root (this suite's working directory).
    entt::registry registry;
    const auto result = SceneSerializer::Deserialize(registry, "assets/scenes/TimeStutter.scene");
    CHECK_MSG(result.ok, result.message);
    if (!result.ok) return;

    int bodies = 0;
    int flipbooks = 0;
    for (const auto entity : registry.view<RigidBodyComponent>()) { (void)entity; ++bodies; }
    for (const auto entity : registry.view<SpriteAnimationComponent>()) { (void)entity; ++flipbooks; }
    CHECK_EQ(bodies, 3);
    CHECK_EQ(flipbooks, 1);

    const ScriptComponent* conductor = nullptr;
    for (const auto entity : registry.view<ScriptComponent>()) conductor = &registry.get<ScriptComponent>(entity);
    CHECK_MSG(conductor != nullptr && conductor->scriptName == "TimeStutterScript", "one scripted entity: the conductor");
    if (conductor == nullptr) return;
    const auto parameter = [&](const char* name) {
        for (const auto& [key, value] : conductor->parameters) if (key == name) return value;
        return -1.0f;
    };
    CHECK_MSG(parameter("hitStopEvery") == 30.0f && parameter("flipEvery") == 40.0f && parameter("holdAt") == 50.0f &&
                  parameter("holdTicks") == 30.0f && std::fabs(parameter("hitStopSeconds") - 0.08f) < 1e-6f,
              "a hit-stop every 30 ticks, the scale flipped every 40 and a 30-tick hold on tick 50: all three inside a "
              "180-frame run, the length tools/verify-replay.sh records by default");

    std::ifstream file("assets/scenes/TimeStutter.scene", std::ios::binary);
    std::string onDisk((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    // The writer emits LF and the repository stores LF (.gitattributes keeps *.scene LF on every checkout), but a
    // working copy made before that rule, on a machine whose git converts text files to CRLF, would otherwise
    // fail here for a reason that is not the scene's content. Line endings are not what this compares.
    onDisk.erase(std::remove(onDisk.begin(), onDisk.end(), '\r'), onDisk.end());
    CHECK_MSG(!onDisk.empty() && SceneSerializer::SerializeToString(registry) == onDisk,
              "the scene loads and re-saves to the same bytes");
}

namespace {

// What one random run of the property test saw.
struct PacedRun {
    std::vector<uint64_t> hashes;       // the state hash at every 60th tick
    uint64_t ticksRun{0};
    int stoppedFrames{0};               // frames on which the dial said Stopped() once the pacer had spent the hit-stop
    int stoppedFramesThatRanATick{0};   // ...and the pacer ran one anyway: a pacer that ignores the stop
    int framesOverTheBaseCap{0};        // frames that ran more than five ticks: a scale above 1 took effect
    int frameWithNoTickWhileRunning{0}; // frames that ran none with nothing stopped: slow motion took effect
    uint64_t droppedFrames{0};
    bool anyTickSawTheDial{false};      // a tick that was told it was held, or was not marked as running
};

// Runs the 20-seed experiment's one seed: a world driven through the real pacer with random frame deltas and random
// per-FRAME scale, pause and hit-stop requests. `body` is the tick, given the pacer's state as it stands inside the
// tick; the plain loop's `tickWorld` ignores it, and the negative control below does not.
PacedRun runPacedWorld(uint32_t seed, uint64_t kTicks, const std::function<void(entt::registry&, const TimeControl&)>& body) {
    static const float scales[] = {0.0f, 0.0625f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 16.0f};
    Lcg lcg(seed * 7919u);
    entt::registry world;
    buildWorld(world);
    Loop loop;
    PacedRun run;
    for (int frame = 0; frame < 200000 && run.ticksRun < kTicks; ++frame) {
        if (lcg.Next01() < 0.15f) loop.time.SetScale(scales[static_cast<int>(lcg.Next01() * 8.0f) % 8]);
        if (lcg.Next01() < 0.10f) loop.time.SetPaused(!loop.time.paused);
        if (lcg.Next01() < 0.05f) loop.time.RequestHitStop(lcg.Next01() * 0.2f);
        // Never leave it stopped for good: a real game resumes, and the test must end.
        if (loop.time.scale == 0.0f && lcg.Next01() < 0.3f) loop.time.SetScale(1.0f);
        if (loop.time.paused && lcg.Next01() < 0.3f) loop.time.SetPaused(false);

        float delta = 0.001f + lcg.Next01() * 0.039f;            // 1 to 40 ms
        if (lcg.Next01() < 0.05f) delta = 0.1f;                  // and now and then a hitch, clamped as the app does
        loop.pacer.BeginFrame(loop.time, delta, loop.tick);
        const bool stopped = loop.time.Stopped();                // once the hit-stop this frame spent is spent
        int inFrame = 0;
        while (run.ticksRun < kTicks && loop.pacer.NextTick()) {
            const TimeControl::TickPlan plan = loop.pacer.BeginTick();
            if (plan.held || !loop.time.inTick) run.anyTickSawTheDial = true;
            body(world, loop.time);
            ++run.ticksRun;
            ++inFrame;
            if (run.ticksRun % 60 == 0) run.hashes.push_back(StateHash::Compute(world));
            loop.pacer.EndTick();
        }
        loop.pacer.EndFrame();
        if (loop.pacer.Dropped() > 0.0) ++run.droppedFrames;
        if (stopped) {
            ++run.stoppedFrames;
            if (inFrame > 0) ++run.stoppedFramesThatRanATick;
        } else {
            if (inFrame > 5) ++run.framesOverTheBaseCap;
            if (inFrame == 0 && run.ticksRun < kTicks) ++run.frameWithNoTickWhileRunning;
        }
    }
    return run;
}

} // namespace

static void testTimeControlNeverChangesWhatATickDoes() {
    // WHAT THIS HOLDS, said exactly. A physics world driven through TickPacer with random frame deltas and random
    // per-frame scale, pause and hit-stop requests runs 600 ticks, and the state hash at every 60th is the plain
    // loop's, for twenty seeds. The tick body here is what the app hands a tick - the tick's own length, from the
    // clock, and nothing of the dial - so this is the claim "the pacer yields exactly N ticks of an identical
    // body, whatever the pacing", NOT "no body can notice pacing": nothing can stop a layer reading the dial
    // inside OnFixedUpdate (core/TimeControl.hpp says so), and that is what the NEGATIVE CONTROL below shows the
    // comparison would catch. The end-to-end evidence that a recording reproduces under another pacing is
    // tools/verify-replay.sh on assets/scenes/TimeStutter.scene, which runs the real loop. Holds are excluded
    // here: they legitimately change tick content and have their own tests.
    const uint64_t kTicks = 600;

    entt::registry plainWorld;
    buildWorld(plainWorld);
    std::vector<uint64_t> reference;
    for (uint64_t t = 1; t <= kTicks; ++t) {
        tickWorld(plainWorld);
        if (t % 60 == 0) reference.push_back(StateHash::Compute(plainWorld));
    }

    int disagreeing = 0;
    int stoppedFrames = 0;
    int stoppedAndRan = 0;
    int overTheBaseCap = 0;
    int slowFrames = 0;
    int sawTheDial = 0;
    uint64_t droppedFrames = 0;
    for (uint32_t seed = 1; seed <= 20; ++seed) {
        const PacedRun run = runPacedWorld(seed, kTicks, [](entt::registry& world, const TimeControl&) { tickWorld(world); });
        if (run.hashes != reference || run.ticksRun != kTicks) ++disagreeing;
        stoppedFrames += run.stoppedFrames;
        stoppedAndRan += run.stoppedFramesThatRanATick;
        overTheBaseCap += run.framesOverTheBaseCap;
        slowFrames += run.frameWithNoTickWhileRunning;
        droppedFrames += run.droppedFrames;
        if (run.anyTickSawTheDial) ++sawTheDial;
    }
    CHECK_MSG(disagreeing == 0, std::to_string(disagreeing) + " of 20 seeds hashed differently from the plain loop");

    // That the pacing was real, read from what the PACER did and not from what the test asked for: a pacer that
    // ignored the dial would run ticks on stopped frames, never exceed five a frame, and never skip a frame
    // that was not stopped.
    CHECK_MSG(stoppedFrames > 500, "time stopped often: " + std::to_string(stoppedFrames) + " frames");
    CHECK_MSG(stoppedAndRan == 0, "and the pacer ran no tick on a frame the dial had stopped: " + std::to_string(stoppedAndRan));
    CHECK_MSG(overTheBaseCap > 50, "a scale above 1 raised the per-frame ceiling past five on " + std::to_string(overTheBaseCap) + " frames");
    CHECK_MSG(slowFrames > 500, "slow motion skipped frames that were not stopped: " + std::to_string(slowFrames));
    CHECK_MSG(droppedFrames > 0, "and time was dropped on some frames: " + std::to_string(droppedFrames));
    CHECK_MSG(sawTheDial == 0, "no tick was handed a held plan, or ran outside the dial's tick");

    // THE NEGATIVE CONTROL: the same random pacing against a tick body that reads the dial, the one thing
    // OnFixedUpdate must not do. Its world must NOT match the plain loop's. If this comparison could not tell, the
    // zero above would prove nothing.
    int controlDisagreeing = 0;
    for (uint32_t seed = 1; seed <= 20; ++seed) {
        const PacedRun run = runPacedWorld(seed, kTicks, [](entt::registry& world, const TimeControl& time) {
            auto& clock = world.ctx().get<SimulationClock>();
            // A step that follows the scale: what a layer that scales its own motion by the dial would do.
            PhysicsSystem::Update(world, clock.fixedDelta * (time.effectiveScale > 0.0f ? time.effectiveScale : 1.0f));
            ++clock.tick;
        });
        if (run.hashes != reference) ++controlDisagreeing;
    }
    CHECK_MSG(controlDisagreeing >= 15, "a tick body that reads the dial is told apart from the plain loop on " +
                                            std::to_string(controlDisagreeing) + " of 20 seeds");
}

// --- the editor's time-scale slider ------------------------------------------

namespace {

// A context with no graphics backend, as tests/test_uilayer.cpp builds one: ImGui 1.92 builds glyphs on demand, so
// declaring RendererHasTextures is all a backend has to provide, and nothing is ever uploaded.
struct HeadlessImGui {
    HeadlessImGui() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 720.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
    }
    ~HeadlessImGui() { ImGui::DestroyContext(); }
    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;
};

// One frame with only the slider in a window of its own, as the toolbar draws it; the centre of the slider is
// returned so a click can be aimed at it. Returns whether the slider reported a change this frame.
bool sliderFrame(entt::registry& registry, ImVec2& centre) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f));
    ImGui::SetNextWindowSize(ImVec2(400.0f, 80.0f));
    ImGui::Begin("toolbar", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
    ImGui::SetNextItemWidth(110.0f);
    const bool changed = EditorLayer::DrawTimeScaleSlider(registry);
    const ImVec2 low = ImGui::GetItemRectMin();
    const ImVec2 high = ImGui::GetItemRectMax();
    centre = ImVec2((low.x + high.x) * 0.5f, (low.y + high.y) * 0.5f);
    ImGui::End();
    ImGui::Render();
    return changed;
}

// Ctrl+click the slider and TYPE `text` and Enter, one input event per frame as a person's hands would give them.
// Returns whether any frame of it reported a change.
bool typeIntoTheSlider(entt::registry& registry, const char* text) {
    ImGuiIO& io = ImGui::GetIO();
    bool changed = false;
    ImVec2 centre(0.0f, 0.0f);
    io.AddFocusEvent(true);
    changed |= sliderFrame(registry, centre);                 // lay it out, to know where it is
    io.AddMousePosEvent(centre.x, centre.y);
    changed |= sliderFrame(registry, centre);                 // hover
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    io.AddMouseButtonEvent(0, true);
    changed |= sliderFrame(registry, centre);                 // Ctrl+click: the text box opens
    io.AddMouseButtonEvent(0, false);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    changed |= sliderFrame(registry, centre);
    changed |= sliderFrame(registry, centre);
    io.AddInputCharactersUTF8(text);
    changed |= sliderFrame(registry, centre);                 // typed
    io.AddKeyEvent(ImGuiKey_Enter, true);
    changed |= sliderFrame(registry, centre);                 // Enter
    io.AddKeyEvent(ImGuiKey_Enter, false);
    changed |= sliderFrame(registry, centre);
    changed |= sliderFrame(registry, centre);
    return changed;
}

} // namespace

static void testTheToolbarSliderTakesATypedValueUpToTheDialsTop() {
    // The slider drags over 0 to 4 and its tooltip says a value up to 16 can be typed. It used to be built with
    // ImGuiSliderFlags_AlwaysClamp, which clamps TYPED input to the slider's own range, so the 16 the tooltip, the
    // ledger and the handoff all promised could not be typed and "16x on a heavy scene slows down instead of
    // freezing" had no path in the editor. The dial clamps to its own top (SetScale), and the slider must not clamp
    // sooner.
    HeadlessImGui imgui;
    entt::registry registry;
    TimeControl& dial = TimeControl::Get(registry);
    CHECK_EQ(dial.scale, 1.0f);

    CHECK_MSG(typeIntoTheSlider(registry, "16"), "typing 16 changes the scale");
    CHECK_MSG(dial.scale == 16.0f, "and it is 16, not the slider's 4: " + std::to_string(dial.scale));

    // The dial's own rules stand behind the box: past the top is the top, and 0 is allowed outside a tick.
    typeIntoTheSlider(registry, "100");
    CHECK_MSG(dial.scale == 16.0f, "100 is the dial's top: " + std::to_string(dial.scale));
    typeIntoTheSlider(registry, "0");
    CHECK_MSG(dial.scale == 0.0f, "0 stops the world, which the toolbar may do (it is outside a tick): " + std::to_string(dial.scale));
    typeIntoTheSlider(registry, "2.5");
    CHECK_MSG(dial.scale == 2.5f, "and an ordinary value is taken as typed: " + std::to_string(dial.scale));

    // Dragging is still the slider's: it ends at the slider's own end, 4, and a value the dial holds past that is
    // shown and left alone when nothing is touched.
    dial.scale = 16.0f;
    ImVec2 centre(0.0f, 0.0f);
    CHECK_MSG(!sliderFrame(registry, centre) && dial.scale == 16.0f, "a 16 the dial holds is shown, not pulled back to 4");
}

// --- the surface shaders' clock (HK9) ------------------------------------

static void testTheSurfaceClockFollowsTheWorldAndTheFrame() {
    PacerPump pump;
    SurfaceClock clock;
    const float step = 1.0f / 60.0f;
    for (int i = 0; i < 600; ++i) {
        pump.Frame(step, step);
        clock.Advance(pump.time.worldDelta, step);
    }
    CHECK_MSG(clock.world == 600.0 * static_cast<double>(step), "a fixed step: world time is exactly N steps");
    CHECK_MSG(clock.real == 600.0 * static_cast<double>(step), "and so is real time");

    pump.time.SetPaused(true);
    const double worldAtPause = clock.world;
    for (int i = 0; i < 60; ++i) {
        pump.Frame(step, step);
        clock.Advance(pump.time.worldDelta, step);
    }
    CHECK_MSG(clock.world == worldAtPause, "paused: the world's time stands still");
    CHECK_MSG(clock.real == 660.0 * static_cast<double>(step), "and real time goes on");

    SurfaceClock wrapping;
    wrapping.Advance(4095.5, 4095.0);
    wrapping.Advance(1.0, 1.0);
    CHECK_MSG(wrapping.world == 0.5 && wrapping.real == 0.0, "both wrap at 4096, keeping what is past it");

    wrapping.Advance(-1.0, std::numeric_limits<double>::quiet_NaN());
    wrapping.Advance(std::numeric_limits<double>::infinity(), -0.25);
    CHECK_MSG(wrapping.world == 0.5 && wrapping.real == 0.0, "a negative or non-finite delta advances nothing");

    entt::registry registry;
    SurfaceClock::Get(registry).Advance(1.0, 2.0);
    CHECK_MSG(SurfaceClock::Get(registry).world == 1.0 && SurfaceClock::Get(registry).real == 2.0, "one clock a registry");
}

// No suite constructs the app, so its one line is held as text: the world's seconds then the frame's, beside the animation advance.
static void testTheAppAdvancesTheSurfaceClockAsItDoesAnimation() {
    std::ifstream file("src/core/SupersonicApp.cpp", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const size_t animation = text.find("AnimationSystem::Advance(m_registry, *m_animationLibrary, timeControl.worldDelta)");
    const size_t clock = text.find("SurfaceClock::Get(m_registry).Advance(timeControl.worldDelta, deltaTime);");
    CHECK_MSG(animation != std::string::npos && clock != std::string::npos && clock > animation && clock - animation < 400,
              "the app advances the surface clock by the world's and the frame's seconds");
}

// A frame clock a tick could read would make a hash depend on the frame rate.
static void testNothingATickRunsNamesTheSurfaceClock() {
    for (const char* path : {"src/core/StateHash.cpp", "src/core/StateHash.hpp", "src/core/RecordingSession.cpp", "src/core/RecordingSession.hpp",
                             "src/core/ScriptPluginApi.h", "src/core/ScriptEngine.cpp", "src/core/SimulationDriver.cpp"}) {
        std::ifstream file(path, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        CHECK_MSG(!text.empty(), std::string(path) + " is read (the suite runs from the repository root)");
        CHECK_MSG(text.find("SurfaceClock") == std::string::npos && text.find("surfaceClock") == std::string::npos,
                  std::string(path) + " does not name the frame's surface clock");
    }
}

static void runTests() {
    testDefaultsFeedTheAccumulatorBitForBit();
    testAFrameAbandonedMidTickIsNeitherPaidForNorCounted();
    testTheCapWritesOffTheRestAndASceneLoadStartsFromAWholeTick();
    testHalfSpeedRunsHalfTheTicksAndEachTickIsTheSameTick();
    testScaleAboveOneRaisesTheCeilingAndDropsNothing();
    testASlowTickAtHighScaleEndsTheFrameInsteadOfFreezingIt();
    testPausedRunsNoTicksKeepsAlphaAndResumesWithoutABurst();
    testHitStopFreezesForTheRequestedUnscaledTimeAndLosesNoTime();
    testTheLeftoverOfTheFrameAHitStopEndsInIsFedToTheWorld();
    testTheTimeTheClampThrewAwayIsReportedInTheWorldsSeconds();
    testAHitStopRequestedInsideATickEndsTheFramesTicksThere();
    testAHoldRequestedInsideATickDoesNotEndTheFramesTicks();
    testACountedHoldExpiresByItselfAndHoldsExactlyThatManyTicks();
    testNoRequestCanStrandAReplay();
    testAFramePauseThatNothingResumesIsCountedAsAStall();
    testTheStallGuardNeedsEveryOneOfItsConditions();
    testOverlappingHitStopsTakeTheLongerAndNeverAdd();
    testPausedDiscardsQueuedInputAndHitStopKeepsIt();
    testASceneLoadRestoresRealTimeAndKeepsUnscaledSeconds();
    testASingleStepIsExactlyOneTickAtAnyDisplayRate();
    testThePlanSkipsExactlyTheSimulationSystemsWhileHeld();
    testWorldHeldKeepsTheClockCountingAndScriptTimeStill();
    testTheHoldIsStateAndNothingElseOfTheDialIs();
    testTheTimeStutterSceneLoadsWithItsConductorAndResavesToTheSameBytes();
    testTimeControlNeverChangesWhatATickDoes();
    testTheToolbarSliderTakesATypedValueUpToTheDialsTop();
    testTheSurfaceClockFollowsTheWorldAndTheFrame();
    testTheAppAdvancesTheSurfaceClockAsItDoesAnimation();
    testNothingATickRunsNamesTheSurfaceClock();
}

TEST_MAIN("test_timecontrol", 200)

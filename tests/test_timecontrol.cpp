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

#include "core/TickPacer.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>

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

// The real pacer, driven the way SupersonicApp drives it.
struct PacerPump {
    TickPacer pacer;
    uint64_t ticks{0};
    double dropped{0.0};
    float alpha{0.0f};

    void Frame(float delta, float gameTick) {
        pacer.BeginFrame(delta, gameTick);
        while (pacer.NextTick()) {
            ++ticks;
            pacer.EndTick();
        }
        pacer.EndFrame();
        dropped += pacer.Dropped();
        alpha = pacer.Alpha();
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
    // charged for the tick would leave a replay's last frame one tick short.
    TickPacer pacer;
    pacer.BeginFrame(3.0f / 60.0f, 1.0f / 60.0f);
    CHECK_MSG(pacer.NextTick(), "three ticks are owed");
    // ...the app breaks out here, without EndTick...
    pacer.EndFrame();
    CHECK_EQ(pacer.Ticks(), 0);
    CHECK_MSG(pacer.Accumulator() >= 3.0f / 60.0f - 1e-6f, "nothing was paid for the tick that never ran");
    CHECK_MSG(pacer.Dropped() == 0.0, "and nothing was written off: the cap was not reached");
}

static void testTheCapWritesOffTheRestAndASceneLoadStartsFromAWholeTick() {
    TickPacer pacer;
    pacer.BeginFrame(1.0f, 1.0f / 60.0f);
    int ran = 0;
    while (pacer.NextTick()) { pacer.EndTick(); ++ran; }
    pacer.EndFrame();
    CHECK_EQ(ran, TickPacer::kMaxTicksPerFrame);
    CHECK_MSG(pacer.Dropped() > 0.9, "the fifty-five ticks it could not run were counted");
    CHECK_MSG(pacer.Accumulator() == 0.0f, "and the accumulator was emptied");

    pacer.BeginFrame(0.5f / 60.0f, 1.0f / 60.0f);
    pacer.EndFrame();
    CHECK_MSG(pacer.Accumulator() > 0.0f, "half a tick is owed");
    pacer.Reset();
    CHECK_MSG(pacer.Accumulator() == 0.0f, "a scene load forgets it: the new level begins on a whole tick");
}

static void runTests() {
    testDefaultsFeedTheAccumulatorBitForBit();
    testAFrameAbandonedMidTickIsNeitherPaidForNorCounted();
    testTheCapWritesOffTheRestAndASceneLoadStartsFromAWholeTick();
}

TEST_MAIN("test_timecontrol", 12)

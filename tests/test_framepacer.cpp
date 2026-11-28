// Tests for the frame-rate cap: the schedule of frame starts (FramePacer) and the wait that keeps it (PreciseWait).
//
// What goes wrong here is quiet. A pacer that waits "one period from now" runs slower than its cap by whatever each wait
// overshoots; one that repays a hitch draws a burst of frames with no wait between them; a wait that can end early lets the
// loop run over the cap, and one that can run away hangs the game. The schedule is fed times, so it is exact; the wait is
// held to the clock from below only, because how late a machine wakes is the machine's business and a suite that bounded it
// would fail on a busy one.

#include "TestHarness.hpp"
#include "core/FramePacer.hpp"
#include "platform/PreciseWait.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>

using namespace Supersonic;

namespace {

constexpr double kExact = 1e-9;

bool near(double a, double b) {
    return std::fabs(a - b) < kExact;
}

// A loop on a stand-in clock: at `now` it asks, waits what it is told (waking `late` seconds after that), starts the frame,
// and the frame takes `work`. Returns when that frame started.
double runFrame(FramePacer& pacer, double& now, double work, double late = 0.0) {
    const double wait = pacer.SecondsToWait(now);
    const double started = now + wait + (wait > 0.0 ? late : 0.0);
    now = started + work;
    return started;
}

double secondsSince(std::chrono::steady_clock::time_point from) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
}

} // namespace

static void testWithNoCapThereIsNeverAWait() {
    FramePacer pacer;
    CHECK_EQ(pacer.Cap(), 0);
    for (int i = 0; i < 100; ++i) CHECK(pacer.SecondsToWait(5.0 + 0.001 * i) == 0.0);
    // Nor after one is taken off.
    pacer.SetCap(30);
    pacer.SecondsToWait(10.0);
    pacer.SetCap(0);
    CHECK(pacer.SecondsToWait(10.001) == 0.0);
}

static void testARequestIsMendedIntoACap() {
    CHECK_EQ(FramePacer::MendedCap(0), 0);
    CHECK_EQ(FramePacer::MendedCap(-30), 0);
    // Under the lowest cap the loop would throw simulation time away.
    CHECK_EQ(FramePacer::MendedCap(1), FramePacer::kLowestCapFps);
    CHECK_EQ(FramePacer::MendedCap(FramePacer::kLowestCapFps - 1), FramePacer::kLowestCapFps);
    CHECK_EQ(FramePacer::MendedCap(FramePacer::kLowestCapFps), FramePacer::kLowestCapFps);
    CHECK_EQ(FramePacer::MendedCap(30), 30);
    CHECK_EQ(FramePacer::MendedCap(240), 240);

    FramePacer pacer;
    pacer.SetCap(3);
    CHECK_EQ(pacer.Cap(), FramePacer::kLowestCapFps);
    pacer.SetCap(-1);
    CHECK_EQ(pacer.Cap(), 0);
}

static void testFramesStartOnAFixedSchedule() {
    FramePacer pacer;
    pacer.SetCap(30);
    const double period = 1.0 / 30.0;
    double now = 10.0;

    // The first frame goes at once: there is nothing to keep step with yet.
    CHECK(near(runFrame(pacer, now, 0.005), 10.0));
    for (int frame = 1; frame <= 300; ++frame) {
        CHECK(near(runFrame(pacer, now, 0.005), 10.0 + frame * period));
    }
}

static void testWakingLateDoesNotAddUp() {
    // Every wait ends 2 ms late. A pacer that counted from "now" would lose 2 ms a frame: 0.6 s over these 300.
    FramePacer pacer;
    pacer.SetCap(60);
    const double period = 1.0 / 60.0;
    double now = 0.0;
    runFrame(pacer, now, 0.004, 0.002);
    for (int frame = 1; frame <= 300; ++frame) {
        CHECK(near(runFrame(pacer, now, 0.004, 0.002), frame * period + 0.002));
    }
}

static void testALongFrameIsRepaidOutOfTheNextWait() {
    FramePacer pacer;
    pacer.SetCap(30);
    const double period = 1.0 / 30.0;
    double now = 0.0;
    runFrame(pacer, now, 0.005);                                   // starts 0
    CHECK(near(runFrame(pacer, now, 0.040), period));              // starts on time, then runs 40 ms: over its period
    CHECK(pacer.SecondsToWait(now) == 0.0);                        // 6.7 ms late: no wait...
    now += 0.005;
    CHECK(near(runFrame(pacer, now, 0.005), 3.0 * period));        // ...and the frame after is back on the schedule
}

static void testMoreThanAPeriodLateStartsAgainWithNoBurst() {
    FramePacer pacer;
    pacer.SetCap(30);
    const double period = 1.0 / 30.0;
    double now = 0.0;
    runFrame(pacer, now, 0.005);
    runFrame(pacer, now, 0.005);

    // A second goes by: a level load, a suspended phone. Thirty periods are not owed.
    now += 1.0;
    const double resumed = now;
    CHECK(pacer.SecondsToWait(now) == 0.0);
    now += 0.005;
    for (int frame = 1; frame <= 10; ++frame) {
        CHECK(near(runFrame(pacer, now, 0.005), resumed + frame * period));
    }
}

static void testACapTheLoopCannotReachNeverWaits() {
    // 144 asked of a loop that takes a 60 Hz display's 16.7 ms a frame.
    FramePacer pacer;
    pacer.SetCap(144);
    double now = 3.0;
    for (int i = 0; i < 600; ++i) {
        CHECK(pacer.SecondsToWait(now) == 0.0);
        now += 1.0 / 60.0;
    }
}

static void testADifferentCapStartsTheScheduleAgainAndTheSameOneDoesNot() {
    FramePacer pacer;
    pacer.SetCap(30);
    CHECK(pacer.SecondsToWait(0.0) == 0.0);
    CHECK(near(pacer.SecondsToWait(0.010), 1.0 / 30.0 - 0.010));

    // The same cap asked again keeps the schedule: a game that re-applies its settings every frame would otherwise never wait.
    pacer.SetCap(30);
    CHECK(near(pacer.SecondsToWait(0.040), 2.0 / 30.0 - 0.040));

    pacer.SetCap(60);
    CHECK(pacer.SecondsToWait(0.070) == 0.0);
    CHECK(near(pacer.SecondsToWait(0.075), 1.0 / 60.0 - 0.005));

    // Off and on again is a new schedule too.
    pacer.SetCap(0);
    pacer.SetCap(60);
    CHECK(pacer.SecondsToWait(9.0) == 0.0);
}

static void testNoWaitIsLongerThanOnePeriod() {
    const double period = 1.0 / 30.0;

    // A caller that asks and does not wait must not push the schedule further and further ahead.
    FramePacer impatient;
    impatient.SetCap(30);
    for (int i = 0; i < 50; ++i) CHECK(impatient.SecondsToWait(1.0 + 0.001 * i) <= period + kExact);

    // Nor a clock that went back.
    FramePacer pacer;
    pacer.SetCap(30);
    pacer.SecondsToWait(100.0);
    pacer.SecondsToWait(100.001);
    const double wait = pacer.SecondsToWait(2.0);
    CHECK(wait >= 0.0 && wait <= period + kExact);
}

static void testAWaitNeverEndsEarly() {
    PreciseWait wait;
    // Shorter than the spin, about a tick, a 60 and a 30 frame's.
    for (const double seconds : {0.0002, 0.001, 0.004, 0.0155, 1.0 / 60.0, 1.0 / 30.0}) {
        for (int i = 0; i < 4; ++i) {
            const auto from = std::chrono::steady_clock::now();
            wait.Wait(seconds);
            CHECK(secondsSince(from) >= seconds);
        }
    }
}

static void testAWaitThatIsNoWaitReturnsAndAHugeOneIsBounded() {
    PreciseWait wait;
    const auto from = std::chrono::steady_clock::now();
    for (int i = 0; i < 1000; ++i) {
        wait.Wait(0.0);
        wait.Wait(-1.0);
        wait.Wait(std::numeric_limits<double>::quiet_NaN());
    }
    // Three thousand calls that wait for nothing: far under a second on anything.
    CHECK(secondsSince(from) < 1.0);

    // A mistake of a thousand seconds must not hang the loop. The bound above is loose on purpose.
    const auto long_ = std::chrono::steady_clock::now();
    wait.Wait(1000.0);
    const double took = secondsSince(long_);
    CHECK(took >= PreciseWait::kLongestSeconds);
    CHECK(took < 30.0);
}

// The two together on the real clock, which is the loop's own arrangement. From below only: sixty frames of a 60 cap cannot
// take less than 59 periods, however fast the machine. How much more they take is printed for whoever reads the run, not
// checked.
static void testACappedLoopDoesNotRunOverItsCap() {
    FramePacer pacer;
    pacer.SetCap(60);
    PreciseWait wait;
    const auto origin = std::chrono::steady_clock::now();
    double first = 0.0;
    double previous = 0.0;
    double longest = 0.0;
    constexpr int kFrames = 120;
    for (int frame = 0; frame < kFrames; ++frame) {
        const double now = secondsSince(origin);
        wait.Wait(pacer.SecondsToWait(now));
        const double started = secondsSince(origin);
        if (frame == 0) {
            // The schedule starts at the reading the pacer was handed, so the span is measured from that one: from a second
            // reading, a thread set aside between the two would shorten it with the pacer in the right.
            first = now;
        } else {
            longest = std::max(longest, started - previous);
        }
        previous = started;
    }
    const double span = previous - first;
    CHECK(span >= (kFrames - 1) / 60.0 - 0.001);
    std::printf("  a 60 cap on the real clock: %d intervals in %.4f s (%.3f ms each, longest %.3f ms)\n", kFrames - 1,
                span, 1000.0 * span / (kFrames - 1), 1000.0 * longest);
}

static void runTests() {
    testWithNoCapThereIsNeverAWait();
    testARequestIsMendedIntoACap();
    testFramesStartOnAFixedSchedule();
    testWakingLateDoesNotAddUp();
    testALongFrameIsRepaidOutOfTheNextWait();
    testMoreThanAPeriodLateStartsAgainWithNoBurst();
    testACapTheLoopCannotReachNeverWaits();
    testADifferentCapStartsTheScheduleAgainAndTheSameOneDoesNot();
    testNoWaitIsLongerThanOnePeriod();
    testAWaitNeverEndsEarly();
    testAWaitThatIsNoWaitReturnsAndAHugeOneIsBounded();
    testACappedLoopDoesNotRunOverItsCap();
}

TEST_MAIN("test_framepacer", 500)

// Tests for command-line parsing.
//
// main() took no arguments at all, so the engine could only be run by a human
// closing a window: CI could prove the binary links and nothing further, and
// the validation layers could not run anywhere but a developer's desktop.
// A hand-rolled parser is also the classic place to read one past the end of
// argv, so the flag-with-no-value cases are pinned first.

#include "TestHarness.hpp"
#include "core/HeadlessRun.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/Log.hpp"
#include "platform/ExecutablePath.hpp"

#include <cmath>
#include <cstdlib>
#include <filesystem>

#include <initializer_list>
#include <locale>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {
LaunchOptions parse(std::initializer_list<const char*> args) {
    // argv[0] is the program name, which Parse must skip.
    std::vector<const char*> argv{"SupersonicEngine.exe"};
    for (const char* a : args) argv.push_back(a);
    return LaunchOptions::Parse(static_cast<int>(argv.size()), argv.data());
}

void setEnv(const char* name, const char* value) {
#if defined(_WIN32)
    _putenv_s(name, value != nullptr ? value : "");
#else
    if (value != nullptr) ::setenv(name, value, 1);
    else ::unsetenv(name);
#endif
}

std::size_t logWarnings() {
    std::size_t count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) count += entry.category == "Log" && entry.level == Log::Level::Warning ? 1u : 0u;
    return count;
}
} // namespace

static void testNoArgumentsIsTheInteractiveDefault() {
    const auto o = parse({});
    CHECK(o.ok);
    CHECK(!o.helpRequested);
    CHECK_EQ(o.maxFrames, 0);
    CHECK(o.scenePath.empty());
}

static void testFrameCountIsRead() {
    const auto o = parse({"--frames", "120"});
    CHECK(o.ok);
    CHECK_EQ(o.maxFrames, 120);
}

static void testZeroFramesStillMeansRunForever() {
    // Not an error: 0 is the documented "until the window closes" value, and
    // rejecting it would make the flag awkward to pass from a script.
    const auto o = parse({"--frames", "0"});
    CHECK(o.ok);
    CHECK_EQ(o.maxFrames, 0);
}

static void testScenePathIsRead() {
    const auto o = parse({"--scene", "assets/scenes/MainScene.scene"});
    CHECK(o.ok);
    CHECK(o.scenePath == "assets/scenes/MainScene.scene");
}

static void testFlagsCombine() {
    const auto o = parse({"--scene", "a.scene", "--frames", "3"});
    CHECK(o.ok);
    CHECK_EQ(o.maxFrames, 3);
    CHECK(o.scenePath == "a.scene");
}

static void testTrailingFlagWithNoValueIsRejected() {
    // The out-of-bounds read. Both of these used to be one argv[i + 1] away
    // from walking off the end of the array.
    const auto frames = parse({"--frames"});
    CHECK_MSG(!frames.ok, "--frames with no value must be rejected, not read past argv");
    CHECK(!frames.error.empty());

    const auto scene = parse({"--scene"});
    CHECK_MSG(!scene.ok, "--scene with no value must be rejected, not read past argv");
    CHECK(!scene.error.empty());
}

static void testNonNumericFrameCountIsRejected() {
    const auto o = parse({"--frames", "soon"});
    CHECK_MSG(!o.ok, "a non-numeric count must be rejected");
    CHECK_MSG(o.error.find("soon") != std::string::npos,
              "the message should quote what was actually passed");
}

static void testTrailingGarbageOnANumberIsRejected() {
    // strtol stops at the first non-digit and reports success, so "12frames"
    // would otherwise parse as 12 and silently do something else.
    const auto o = parse({"--frames", "12frames"});
    CHECK_MSG(!o.ok, "a number with a suffix must be rejected, not truncated");
}

static void testNegativeFrameCountIsRejected() {
    const auto o = parse({"--frames", "-1"});
    CHECK_MSG(!o.ok, "a negative count must be rejected");
}

static void testUnknownOptionIsRejected() {
    const auto o = parse({"--turbo"});
    CHECK_MSG(!o.ok, "an unrecognised option must fail rather than be ignored");
    CHECK_MSG(o.error.find("--turbo") != std::string::npos,
              "the message should name the option");
}

static void testHelpIsNotAnError() {
    // Folding --help into ok would make asking for help an error exit and
    // break any script that checks the status.
    for (const char* flag : {"--help", "-h"}) {
        const auto o = parse({flag});
        CHECK(o.helpRequested);
        CHECK_MSG(o.ok, "--help must not be reported as a parse failure");
    }
    CHECK(LaunchOptions::Usage() != nullptr);
}

static void testScreenshotPathIsRead() {
    const auto o = parse({"--screenshot", "shots/frame.png"});
    CHECK(o.ok);
    CHECK(o.screenshotPath == "shots/frame.png");

    // The same argv-overrun case as the other value-taking flags.
    const auto bare = parse({"--screenshot"});
    CHECK_MSG(!bare.ok, "--screenshot with no path must be rejected, not read past argv");

    // And it composes, because a capture is only useful with a frame count and
    // usually a chosen scene.
    const auto combined = parse({"--frames", "5", "--scene", "a.scene",
                                 "--screenshot", "out.png"});
    CHECK(combined.ok);
    CHECK_EQ(combined.maxFrames, 5);
    CHECK(combined.scenePath == "a.scene");
    CHECK(combined.screenshotPath == "out.png");
}


// --- --screenshot-every -----------------------------------------------------
//
// Several frames of one run, for any check of something that moves. The frame
// loop that acts on it needs a device, so what is pinned here is everything it
// is handed: which frames, under which names, and when the flag is refused.

static void testScreenshotEveryIsRead() {
    const auto o = parse({"--frames", "420", "--fixed-step", "--screenshot", "shots/run.png",
                          "--screenshot-every", "30"});
    CHECK_MSG(o.ok, o.error);
    CHECK_EQ(o.screenshotEvery, 30);
    CHECK(o.screenshotPath == "shots/run.png");
    CHECK_MSG(o.warnings.empty(), "a fixed-step run has nothing to warn about");

    // Not given is zero, and a plain run has no warnings to print.
    const auto plain = parse({"--frames", "420", "--screenshot", "shots/run.png"});
    CHECK(plain.ok);
    CHECK_EQ(plain.screenshotEvery, 0);
    CHECK_MSG(plain.warnings.empty(),
              "a --screenshot run without the new flag must not start warning");
}

static void testScreenshotEveryNeedsAScreenshotPath() {
    // The stamped names are made from that path; there is nothing to invent.
    const auto alone = parse({"--fixed-step", "--screenshot-every", "30"});
    CHECK_MSG(!alone.ok, "--screenshot-every without --screenshot is refused");
    CHECK_MSG(alone.error.find("--screenshot <path>") != std::string::npos,
              "and the message says what is missing: " + alone.error);

    // Checked after the loop, so the order the two were typed in is irrelevant.
    const auto before = parse({"--fixed-step", "--screenshot-every", "30", "--screenshot", "a.png"});
    const auto after = parse({"--fixed-step", "--screenshot", "a.png", "--screenshot-every", "30"});
    CHECK_MSG(before.ok, "the path may come after the flag: " + before.error);
    CHECK_MSG(after.ok, "or before it: " + after.error);
    CHECK_EQ(before.screenshotEvery, after.screenshotEvery);
}

static void testScreenshotEveryRefusesAnythingButACountOfAtLeastOne() {
    // Zero is what a script dividing a run length produces by accident, and
    // reading it as "never" would look like a capture that silently broke.
    for (const char* bad : {"0", "-1", "-30"}) {
        const auto o = parse({"--screenshot", "a.png", "--screenshot-every", bad});
        CHECK_MSG(!o.ok, std::string("'") + bad + "' is refused");
        CHECK_MSG(o.error.find(bad) != std::string::npos,
                  "and the message quotes it: " + o.error);
    }
    for (const char* bad : {"soon", "30f", "", "1.5", "1000001"}) {
        const auto o = parse({"--screenshot", "a.png", "--screenshot-every", bad});
        CHECK_MSG(!o.ok, std::string("'") + bad + "' is not a frame count");
    }
    CHECK_MSG(!parse({"--screenshot", "a.png", "--screenshot-every"}).ok,
              "and a bare flag is refused rather than read past argv");

    // The floor itself is a count: every frame.
    const auto every = parse({"--fixed-step", "--screenshot", "a.png", "--screenshot-every", "1"});
    CHECK_MSG(every.ok, every.error);
    CHECK_EQ(every.screenshotEvery, 1);
}

static void testScreenshotEveryWarnsOnTheRealClock() {
    // Accepted, since frames on the real clock are still pictures - but frame
    // N is then not N/60 s of game time, and that must not pass silently for a
    // measurement.
    const auto o = parse({"--frames", "60", "--screenshot", "a.png", "--screenshot-every", "10"});
    CHECK_MSG(o.ok, "a warning, not a refusal: " + o.error);
    CHECK_EQ(o.warnings.size(), std::size_t{1});
    CHECK_MSG(!o.warnings.empty() && o.warnings[0].find("--fixed-step") != std::string::npos,
              "naming the flag that would fix it");

    // The step given after the flag counts: the check is order-independent too.
    const auto late = parse({"--screenshot", "a.png", "--screenshot-every", "10", "--fixed-step"});
    CHECK(late.ok);
    CHECK_MSG(late.warnings.empty(), "--fixed-step after the flag still silences it");
}

static void testTheFramesCapturedOverARun() {
    // The acceptance run of the flag: 420 frames at N = 30 writes frames 30,
    // 60 ... 420 - fourteen, the last of them the same frame --screenshot writes.
    const auto o = parse({"--frames", "420", "--fixed-step", "--screenshot", "x.png",
                          "--screenshot-every", "30"});
    std::vector<long long> captured;
    for (long long frame = 0; frame <= 420; ++frame) {
        if (o.CapturesFrame(frame)) captured.push_back(frame);
    }
    CHECK_EQ(captured.size(), std::size_t{14});
    CHECK_MSG(!captured.empty() && captured.front() == 30, "the first is frame 30");
    CHECK_MSG(!captured.empty() && captured.back() == 420, "and the last is frame 420");

    // Never before anything is drawn, which 0 % N alone would ask for.
    CHECK_MSG(!o.CapturesFrame(0), "frame 0 is no frame");

    // Every frame at N = 1, and none from a run that never asked.
    const auto every = parse({"--fixed-step", "--screenshot", "x.png", "--screenshot-every", "1"});
    CHECK(every.CapturesFrame(1) && every.CapturesFrame(2) && every.CapturesFrame(3));
    const auto never = parse({"--frames", "420", "--screenshot", "x.png"});
    bool any = false;
    for (long long frame = 0; frame <= 420; ++frame) any = any || never.CapturesFrame(frame);
    CHECK_MSG(!any, "no --screenshot-every, no stamped frames");

    // And a count set without a path - which Parse refuses, but a caller can
    // build by hand - captures nothing rather than writing to "_f30".
    LaunchOptions handMade;
    handMade.screenshotEvery = 30;
    CHECK_MSG(!handMade.CapturesFrame(30), "no path, no capture");
}

static void testTheStampedNameSitsBeforeTheExtension() {
    const auto stamped = [](const char* path, long long frame) {
        LaunchOptions o;
        o.screenshotPath = path;
        o.screenshotEvery = 1;
        return o.ScreenshotPathForFrame(frame);
    };
    const auto expect = [&](const char* path, long long frame, const std::string& want) {
        const std::string got = stamped(path, frame);
        CHECK_MSG(got == want, std::string(path) + " at frame " + std::to_string(frame) +
                                   " -> '" + got + "', expected '" + want + "'");
    };

    expect("shots/run.png", 30, "shots/run_f30.png");
    expect("run.png", 420, "run_f420.png");
    // Not zero-padded: the capture scripts already file frames as _f420.
    expect("run.png", 5, "run_f5.png");
    // A name that already carries a frame keeps it and gains the stamp.
    expect("C:/out/1-01_level0_f420.png", 30, "C:/out/1-01_level0_f420_f30.png");
    // Only the last dot of the FILE name is the extension, never a directory's.
    expect("captures.v2/run", 60, "captures.v2/run_f60");
    expect("a/run.tar.png", 90, "a/run.tar_f90.png");
#if defined(_WIN32)
    // The separator the caller typed is kept, so the log names the file as asked.
    expect("C:\\out\\run.png", 30, "C:\\out\\run_f30.png");
#endif
}


// --- --fixed-step -----------------------------------------------------------
//
// The flag that makes a run reproduce. Its value is optional, which is the
// awkward part of any hand-rolled parser: an optional value has to be
// distinguished from the next flag without consuming it.

static void testFixedStepDefaultsToSixtyHertz() {
    const auto o = parse({"--fixed-step"});
    CHECK(o.ok);
    CHECK_MSG(std::fabs(o.fixedDelta - 1.0f / 60.0f) < 1e-9f,
              "the bare flag means a sixtieth: got " + std::to_string(o.fixedDelta));
}

static void testFixedStepTakesAnExplicitStep() {
    const auto o = parse({"--fixed-step", "0.02"});
    CHECK(o.ok);
    CHECK_MSG(std::fabs(o.fixedDelta - 0.02f) < 1e-6f,
              "an explicit step must be read: got " + std::to_string(o.fixedDelta));
}

static void testFixedStepDoesNotSwallowTheNextFlag() {
    // The case an optional value gets wrong. Consuming unconditionally turns
    // this into a complaint about a step of "--frames", and the frame count is
    // then lost as well.
    const auto o = parse({"--fixed-step", "--frames", "60"});
    CHECK_MSG(o.ok, "the next flag must not be eaten: " + o.error);
    CHECK_MSG(std::fabs(o.fixedDelta - 1.0f / 60.0f) < 1e-9f, "the step defaults");
    CHECK_MSG(o.maxFrames == 60, "and --frames still parses: got " +
                                     std::to_string(o.maxFrames));
}

static void testFixedStepRejectsNonsense() {
    CHECK_MSG(!parse({"--fixed-step", "0"}).ok, "a step of zero is not a step");
    CHECK_MSG(!parse({"--fixed-step", "-0.01"}).ok, "nor a negative one");
    CHECK_MSG(!parse({"--fixed-step", "5"}).ok,
              "nor five seconds, which is a mistake rather than a choice");
}

static void testTheRealClockIsTheDefault() {
    // A game that ignores how long a frame took plays in slow motion the moment
    // it drops below its target rate, so this must stay opt-in.
    const auto o = parse({"--frames", "10"});
    CHECK(o.ok);
    CHECK_MSG(o.fixedDelta == 0.0f, "without the flag the simulation follows the real clock");
}

// --- --record and --replay --------------------------------------------------

static void testRecordAndReplayTakePaths() {
    const auto recording = parse({"--record", "session.replay"});
    CHECK(recording.ok);
    CHECK(recording.recordPath == "session.replay");
    CHECK(recording.replayPath.empty());

    const auto replaying = parse({"--replay", "bug.replay"});
    CHECK(replaying.ok);
    CHECK(replaying.replayPath == "bug.replay");
    CHECK(replaying.recordPath.empty());

    CHECK_MSG(!parse({"--record"}).ok, "a path is not optional");
    CHECK_MSG(!parse({"--replay"}).ok, "for either of them");
}

static void testARecordLimitBoundsARecordingAndNeedsOne() {
    CHECK_MSG(parse({"--record", "a.replay"}).recordLimit == 0, "no limit unless one is asked for");
    const auto limited = parse({"--record", "a.replay", "--record-limit", "600"});
    CHECK_MSG(limited.ok && limited.recordLimit == 600, limited.error);
    CHECK_MSG(parse({"--record-limit", "600", "--record", "a.replay"}).ok, "in either order");
    CHECK(parse({"--record", "a.replay", "--record-limit", "4194304"}).ok);
    for (const char* bad : {"0", "-1", "4194305", "12x", ""}) {
        const auto refused = parse({"--record", "a.replay", "--record-limit", bad});
        CHECK_MSG(!refused.ok && refused.error.find("--record-limit") != std::string::npos, std::string("refused: '") + bad + "'");
    }
    const auto alone = parse({"--record-limit", "600"});
    CHECK_MSG(!alone.ok && alone.error.find("--record") != std::string::npos, "with nothing to limit it is refused");
    CHECK(!parse({"--record", "a.replay", "--record-limit"}).ok);
}

static void testRecordingAReplayIsRefused() {
    // Not resolved by picking one. A run being fed its input while writing that
    // input down produces a file that agrees with itself by construction - a
    // verification that passes without verifying anything, which is worse than
    // either flag simply failing.
    const auto both = parse({"--record", "out.replay", "--replay", "in.replay"});
    CHECK_MSG(!both.ok, "recording a replay is not a thing");

    // And the other way round, because the message must not depend on the order
    // the two were typed in.
    const auto reversed = parse({"--replay", "in.replay", "--record", "out.replay"});
    CHECK_MSG(!reversed.ok, "in either order");
    CHECK_MSG(both.error == reversed.error, "with the same message: " + both.error);
}

static void testAReplayCanBePinnedAndFramed() {
    // The combination a verification run actually uses: a recorded session,
    // a constant delta so the tick count is pinned, and a frame budget so it
    // exits by itself.
    const auto options = parse({"--replay", "bug.replay", "--fixed-step", "--frames", "600"});
    CHECK(options.ok);
    CHECK(options.replayPath == "bug.replay");
    CHECK_EQ(options.maxFrames, 600);
    CHECK_MSG(options.fixedDelta > 0.0f, "and the step is pinned");
}


// --- --state-dump and --state-dump-tick (HS17) -----------------------------

static void testTheStateDumpFlags() {
    const auto none = parse({"--replay", "bug.replay"});
    CHECK_MSG(none.ok && none.stateDumpPath.empty() && !none.stateDumpTick, "nothing is dumped unless asked");

    // At a replay's first divergence.
    const auto atDivergence = parse({"--replay", "bug.replay", "--state-dump", "here.dump"});
    CHECK_MSG(atDivergence.ok && atDivergence.stateDumpPath == "here.dump" && !atDivergence.stateDumpTick, atDivergence.error);

    // At a tick, in any run: the machine that does not diverge records or replays and writes the same tick.
    const auto atTick = parse({"--record", "a.replay", "--state-dump", "there.dump", "--state-dump-tick", "60"});
    CHECK_MSG(atTick.ok && atTick.stateDumpTick && *atTick.stateDumpTick == 60, atTick.error);
    const auto zero = parse({"--frames", "10", "--state-dump-tick", "0", "--state-dump", "zero.dump"});
    CHECK_MSG(zero.ok && zero.stateDumpTick && *zero.stateDumpTick == 0, "tick zero is a tick: " + zero.error);
    const auto headless = parse({"--headless", "--scene", "a.scene", "--replay", "f.replay", "--state-dump", "h.dump"});
    CHECK_MSG(headless.ok, "a run with no window dumps as well: " + headless.error);

    CHECK_MSG(!parse({"--replay", "bug.replay", "--state-dump"}).ok, "a path is not optional");
    CHECK_MSG(!parse({"--replay", "bug.replay", "--state-dump", ""}).ok, "nor empty");
    for (const char* bad : {"-1", "+1", "1.5", "1e3", " 1", "1 ", "", "soon", "0x10", "99999999999999999999999"}) {
        const auto options = parse({"--state-dump", "a.dump", "--state-dump-tick", bad});
        CHECK_MSG(!options.ok && options.error.find("--state-dump-tick") != std::string::npos, std::string("'") + bad + "' is refused by name: " + options.error);
    }
    CHECK_MSG(!parse({"--state-dump", "a.dump", "--state-dump-tick"}).ok, "a tick is not optional");

    // Refused where nothing would ever be written, naming what is missing.
    const auto noFile = parse({"--replay", "bug.replay", "--state-dump-tick", "4"});
    CHECK_MSG(!noFile.ok && noFile.error.find("--state-dump ") != std::string::npos, "a tick with no file: " + noFile.error);
    const auto noOccasion = parse({"--frames", "10", "--state-dump", "a.dump"});
    CHECK_MSG(!noOccasion.ok && noOccasion.error.find("--replay") != std::string::npos && noOccasion.error.find("--state-dump-tick") != std::string::npos,
              "a file with no tick and no replay: " + noOccasion.error);

    const std::string usage = LaunchOptions::Usage();
    CHECK_MSG(usage.find("--state-dump <path>") != std::string::npos && usage.find("--state-dump-tick <n>") != std::string::npos, "the usage text names both");
}

// --- --window: a size for one run ----------------------------------------

// --shadow-maps SUN[,LAMP] (HK5): the sun's shadow map size and, after a comma, the lamps', for one run; refused by the flag's name outside 16 to 4096.
static void testShadowMapSizesAreParsedAndRefusedByName() {
    const auto parse = [](std::initializer_list<const char*> args) {
        std::vector<const char*> argv{"engine"};
        argv.insert(argv.end(), args.begin(), args.end());
        return LaunchOptions::Parse(static_cast<int>(argv.size()), argv.data());
    };
    const auto none = parse({"--frames", "10"});
    CHECK(none.ok && none.shadowMapSun == 0 && none.shadowMapLamps == 0);
    const auto one = parse({"--shadow-maps", "3072"});
    CHECK_MSG(one.ok && one.shadowMapSun == 3072 && one.shadowMapLamps == 0, "one number is the sun's, and the lamps follow it: " + one.error);
    const auto two = parse({"--shadow-maps", "2048,512"});
    CHECK_MSG(two.ok && two.shadowMapSun == 2048 && two.shadowMapLamps == 512, two.error);
    const auto edges = parse({"--shadow-maps", "16,4096"});
    CHECK_MSG(edges.ok && edges.shadowMapSun == 16 && edges.shadowMapLamps == 4096, edges.error);
    for (const char* bad : {"15", "4097", "0", "2048,15", "2048,4097", "2048,0", "99999999999999999999", "", ",", "2048,", ",512", "2048,512,256", "-512", "+512",
                            " 512", "512 ", "1024x768", "big", "2048;512"}) {
        const auto options = parse({"--shadow-maps", bad});
        CHECK_MSG(!options.ok && options.error.find("--shadow-maps") != std::string::npos, std::string("'") + bad + "' is refused by name: " + options.error);
    }
    const auto bare = parse({"--shadow-maps"});
    CHECK_MSG(!bare.ok && bare.error.find("--shadow-maps") != std::string::npos, "a bare --shadow-maps is refused: " + bare.error);
}

// --shadow-casters POINTS[,SPOTS] (HK8): how many point lamps and spot lamps may cast, for one run, 0 to 4 each; one number is both kinds; refused by the flag's name.
static void testShadowCasterBudgetsAreParsedAndRefusedByName() {
    const auto parse = [](std::initializer_list<const char*> args) {
        std::vector<const char*> argv{"engine"};
        argv.insert(argv.end(), args.begin(), args.end());
        return LaunchOptions::Parse(static_cast<int>(argv.size()), argv.data());
    };
    const auto none = parse({"--frames", "10"});
    CHECK(none.ok && !none.shadowCasters.has_value());
    const auto one = parse({"--shadow-casters", "1"});
    CHECK_MSG(one.ok && one.shadowCasters == (ShadowCasterBudget{1, 1}), "one number is both kinds: " + one.error);
    const auto two = parse({"--shadow-casters", "2,0"});
    CHECK_MSG(two.ok && two.shadowCasters == (ShadowCasterBudget{2, 0}), "points first, then spots: " + two.error);
    const auto zero = parse({"--shadow-casters", "0"});
    CHECK_MSG(zero.ok && zero.shadowCasters == (ShadowCasterBudget{0, 0}), "0 is a budget, not an absent flag: " + zero.error);
    const auto swapped = parse({"--shadow-casters", "0,2"});
    CHECK_MSG(swapped.ok && swapped.shadowCasters == (ShadowCasterBudget{0, 2}), swapped.error);
    // Up to four of each (HK8 steps 2 and 3).
    const auto spots = parse({"--shadow-casters", "2,4"});
    CHECK_MSG(spots.ok && spots.shadowCasters == (ShadowCasterBudget{2, 4}), "four spot lamps: " + spots.error);
    const auto points = parse({"--shadow-casters", "4,3"});
    CHECK_MSG(points.ok && points.shadowCasters == (ShadowCasterBudget{4, 3}), "four point lamps: " + points.error);
    const auto both = parse({"--shadow-casters", "3"});
    CHECK_MSG(both.ok && both.shadowCasters == (ShadowCasterBudget{3, 3}), both.error);
    for (const char* bad : {"5", "2,5", "5,2", "5,0", "-1", "+1", " 1", "1 ", "", ",", "1,", ",1", "1,1,1", "1;1", "two", "1.5", "99999999999999999999"}) {
        const auto options = parse({"--shadow-casters", bad});
        CHECK_MSG(!options.ok && options.error.find("--shadow-casters") != std::string::npos, std::string("'") + bad + "' is refused by name: " + options.error);
    }
    const auto bare = parse({"--shadow-casters"});
    CHECK_MSG(!bare.ok && bare.error.find("--shadow-casters") != std::string::npos, "a bare --shadow-casters is refused: " + bare.error);
}

static void testAWindowSizeIsParsedBothWaysRoundIsSpelled() {
    const char* lower[] = {"engine", "--window", "1920x1080"};
    const auto a = LaunchOptions::Parse(3, lower);
    CHECK(a.ok);
    CHECK_EQ(a.windowWidth, uint32_t{1920});
    CHECK_EQ(a.windowHeight, uint32_t{1080});

    // Capital X too, because a size is a thing people type.
    const char* upper[] = {"engine", "--window", "800X600"};
    const auto b = LaunchOptions::Parse(3, upper);
    CHECK(b.ok);
    CHECK_EQ(b.windowWidth, uint32_t{800});
    CHECK_EQ(b.windowHeight, uint32_t{600});
}

static void testNoWindowFlagLeavesItToWhoeverElseHasAnOpinion() {
    // Zero is "not given", which is what lets the manifest - and failing that
    // the engine's default - answer instead. A flag that defaulted to 1280x720
    // here would silently outrank a game's own declared size.
    const char* argv[] = {"engine", "--frames", "10"};
    const auto options = LaunchOptions::Parse(3, argv);
    CHECK(options.ok);
    CHECK_EQ(options.windowWidth, uint32_t{0});
    CHECK_EQ(options.windowHeight, uint32_t{0});
}

static void testASizeThatIsAlmostRightIsRefusedRatherThanGuessed() {
    // The ones worth complaining about. "1920 x 1080" and "1920x1080x" both
    // contain the answer, and a parser that read them anyway would teach people
    // a spelling that stops working the day it is tightened.
    for (const char* bad : {"1920", "1920x", "x1080", "1920 x 1080", "1920x1080x",
                            "abcxdef", "-100x200", "1920x1080y"}) {
        const char* argv[] = {"engine", "--window", bad};
        const auto options = LaunchOptions::Parse(3, argv);
        CHECK_MSG(!options.ok, std::string("'") + bad + "' is refused");
        CHECK_MSG(options.error.find(bad) != std::string::npos,
                  std::string("and the message says what was given: ") + options.error);
    }

    // And the flag with nothing after it.
    const char* bare[] = {"engine", "--window"};
    CHECK_MSG(!LaunchOptions::Parse(2, bare).ok, "a bare --window is refused");
}

static void testASizeNobodyCouldUseIsRefused() {
    // Not clamped. A window of sixteen pixels is a typo, and opening one looks
    // like the engine failing rather than like the mistake it is.
    for (const char* bad : {"16x9", "1x1", "63x63"}) {
        const char* argv[] = {"engine", "--window", bad};
        CHECK_MSG(!LaunchOptions::Parse(3, argv).ok,
                  std::string("'") + bad + "' is too small");
    }

    // The other end, which is what an accidental extra digit looks like.
    const char* huge[] = {"engine", "--window", "99999x1080"};
    CHECK_MSG(!LaunchOptions::Parse(3, huge).ok, "and an implausible one is too");

    // The floor itself is accepted, or the boundary is off by one and nobody
    // would notice.
    const char* edge[] = {"engine", "--window", "64x64"};
    CHECK_MSG(LaunchOptions::Parse(3, edge).ok, "the smallest allowed size works");
}


// --- --fullscreen and --windowed: the mode for one run ------------------------

static void testNeitherModeFlagLeavesItToTheManifest() {
    const auto options = parse({"--frames", "60"});
    CHECK(options.ok);
    CHECK_MSG(!options.fullscreen && !options.windowed,
              "no flag, no opinion: the manifest answers");
}

static void testTheModeFlagsAreRead() {
    const auto full = parse({"--fullscreen"});
    CHECK(full.ok);
    CHECK(full.fullscreen);
    CHECK(!full.windowed);

    const auto windowed = parse({"--windowed"});
    CHECK(windowed.ok);
    CHECK(windowed.windowed);
    CHECK(!windowed.fullscreen);

    // Each takes no value, so the flag after it is still a flag.
    const auto capture = parse({"--windowed", "--window", "1024x768", "--frames", "300"});
    CHECK(capture.ok);
    CHECK(capture.windowed);
    CHECK_EQ(capture.windowWidth, uint32_t{1024});
    CHECK_EQ(capture.maxFrames, 300);
}

static void testFullscreenAndWindowedTogetherAreRefused() {
    // As --record with --replay: whichever won, the other was typed by somebody
    // expecting it to do something.
    const auto both = parse({"--fullscreen", "--windowed"});
    CHECK_MSG(!both.ok, "both at once is refused");

    const auto reversed = parse({"--windowed", "--fullscreen"});
    CHECK_MSG(!reversed.ok, "in either order");
    CHECK_MSG(both.error == reversed.error, "with the same message: " + both.error);
}


// --- --vulkan-1-0: a run as on a system that speaks only Vulkan 1.0 ------------

static void testTheVulkanOneZeroFlagIsRead() {
    const auto plain = parse({"--frames", "60"});
    CHECK(plain.ok);
    CHECK_MSG(!plain.vulkanOneZero, "off unless asked: every ordinary run asks for what it always asked");

    const auto asked = parse({"--vulkan-1-0", "--frames", "60"});
    CHECK_MSG(asked.ok, asked.error);
    CHECK(asked.vulkanOneZero);
    CHECK_EQ(asked.maxFrames, 60); // it takes no value, so the flag after it is still a flag
    CHECK_MSG(!asked.compactScene, "the two testing flags are apart");

    const auto compact = parse({"--compact-scene", "--frames", "5"});
    CHECK_MSG(compact.ok, compact.error);
    CHECK(compact.compactScene && !compact.vulkanOneZero);
    CHECK_EQ(compact.maxFrames, 5);
}

static void testAudioStatsIsAskedForByItsFlag() {
    // --audio-stats (S34): an [Audio] block at the end of a --frames run. Off unless asked, takes no value.
    const auto plain = parse({"--frames", "60"});
    CHECK(plain.ok && !plain.audioStats);
    const auto asked = parse({"--audio-stats", "--frames", "30", "--no-audio"});
    CHECK_MSG(asked.ok, asked.error);
    CHECK(asked.audioStats && asked.noAudio);
    CHECK_EQ(asked.maxFrames, 30);
    CHECK(!asked.gpuTimers && !asked.debugLabels);
    CHECK_MSG(std::string(LaunchOptions::Usage()).find("--audio-stats") != std::string::npos, "and the usage text names it");
}

static void testTheResourceReportIsAskedForByItsFlag() {
    // --report-resources (HU13): [Resources] lines at each change of the loaded world and at the end of a --frames run. Off unless asked, takes no value.
    const auto plain = parse({"--frames", "60"});
    CHECK(plain.ok && !plain.reportResources);
    const auto asked = parse({"--report-resources", "--frames", "30"});
    CHECK_MSG(asked.ok, asked.error);
    CHECK(asked.reportResources && !asked.audioStats);
    CHECK_EQ(asked.maxFrames, 30);
    const auto open = parse({"--report-resources"});   // a run with no --frames prints at each change of the world alone
    CHECK(open.ok && open.reportResources);
    CHECK_MSG(std::string(LaunchOptions::Usage()).find("--report-resources") != std::string::npos, "and the usage text names it");
}

static void testTheTwoPerformanceFlagsAreOffUnlessAsked() {
    // --gpu-timers (timestamp queries between the passes) and --debug-labels (names for a capture tool). Neither takes a value,
    // both are off in every ordinary run, and they are independent of each other and of the testing flags.
    const auto plain = parse({"--frames", "60"});
    CHECK(plain.ok);
    CHECK_MSG(!plain.gpuTimers && !plain.debugLabels, "off unless asked: no query pool, no instance extension");

    const auto timers = parse({"--gpu-timers", "--frames", "30"});
    CHECK_MSG(timers.ok, timers.error);
    CHECK(timers.gpuTimers && !timers.debugLabels);
    CHECK_EQ(timers.maxFrames, 30);   // it takes no value

    const auto labels = parse({"--debug-labels", "--frames", "30"});
    CHECK_MSG(labels.ok, labels.error);
    CHECK(labels.debugLabels && !labels.gpuTimers);
    CHECK_EQ(labels.maxFrames, 30);

    const auto both = parse({"--hidden", "--frames", "30", "--fixed-step", "--gpu-timers", "--debug-labels"});
    CHECK_MSG(both.ok, both.error);
    CHECK(both.gpuTimers && both.debugLabels && both.hidden);
    CHECK_MSG(std::string(LaunchOptions::Usage()).find("--gpu-timers") != std::string::npos &&
                  std::string(LaunchOptions::Usage()).find("--debug-labels") != std::string::npos,
              "and the usage text names them");
}

static void testTheDebugDrawFlagNamesWhatToDraw() {
    // --debug-draw <colliders,joints,contacts,hitboxes,ai|all>: the physics debug view (core/DebugDraw.hpp) and the AI overlay (core/AiDebug.hpp).
    // Off in every ordinary run; five switches, named in a comma list; and a list nobody can read is refused with the flag's name rather than drawn as "nothing".
    const auto plain = parse({"--frames", "60"});
    CHECK(plain.ok);
    CHECK_MSG(!plain.debugDrawColliders && !plain.debugDrawJoints && !plain.debugDrawContacts, "off unless asked");

    const auto two = parse({"--debug-draw", "colliders,joints", "--frames", "30"});
    CHECK_MSG(two.ok, two.error);
    CHECK(two.debugDrawColliders && two.debugDrawJoints && !two.debugDrawContacts);
    CHECK_EQ(two.maxFrames, 30);   // it took ONE value and no more

    const auto all = parse({"--debug-draw", "all"});
    CHECK_MSG(all.ok, all.error);
    CHECK(all.debugDrawColliders && all.debugDrawJoints && all.debugDrawContacts && all.debugDrawHitboxes && all.debugDrawAi);

    const auto agents = parse({"--debug-draw", "ai"});
    CHECK_MSG(agents.ok, agents.error);
    CHECK_MSG(agents.debugDrawAi && !agents.debugDrawColliders && !agents.debugDrawJoints && !agents.debugDrawContacts && !agents.debugDrawHitboxes && !plain.debugDrawAi,
              "the AI agents alone (HS9)");

    const auto zones = parse({"--debug-draw", "hitboxes"});
    CHECK_MSG(zones.ok, zones.error);
    CHECK_MSG(zones.debugDrawHitboxes && !zones.debugDrawColliders && !zones.debugDrawJoints && !zones.debugDrawContacts && !plain.debugDrawHitboxes,
              "the hit zones alone (HP7)");

    const auto contacts = parse({"--debug-draw", "contacts"});
    CHECK_MSG(contacts.ok, contacts.error);
    CHECK(!contacts.debugDrawColliders && !contacts.debugDrawJoints && contacts.debugDrawContacts);

    const auto reordered = parse({"--debug-draw", "contacts,colliders"});
    CHECK_MSG(reordered.ok && reordered.debugDrawColliders && reordered.debugDrawContacts && !reordered.debugDrawJoints,
              "the order of the words does not matter");

    const auto twice = parse({"--debug-draw", "colliders", "--debug-draw", "joints"});
    CHECK_MSG(twice.ok && twice.debugDrawColliders && twice.debugDrawJoints && !twice.debugDrawContacts, "given twice, the lists add up");

    // Refused, each with a message that names the flag: a missing value, an empty one, an empty word, an unknown word.
    const auto refuses = [](std::initializer_list<const char*> args, const std::string& mentions) {
        const auto o = parse(args);
        CHECK_MSG(!o.ok, "refused: " + (args.size() > 1 ? std::string(*(args.begin() + 1)) : std::string("(no value)")));
        CHECK_MSG(o.error.find("--debug-draw") != std::string::npos, "the message names the flag: " + o.error);
        if (!mentions.empty()) CHECK_MSG(o.error.find(mentions) != std::string::npos, "and the word at fault: " + o.error);
    };
    refuses({"--debug-draw"}, "");
    refuses({"--debug-draw", ""}, "");
    refuses({"--debug-draw", "colliders,,joints"}, "");
    refuses({"--debug-draw", "colliders,"}, "");
    refuses({"--debug-draw", "hulls"}, "hulls");
    refuses({"--debug-draw", "colliders,planes"}, "planes");
    refuses({"--debug-draw", "Colliders"}, "Colliders");   // spelled as the usage spells it

    CHECK_MSG(std::string(LaunchOptions::Usage()).find("--debug-draw") != std::string::npos, "and the usage text names it");
}

// --- --screenshot-ui: the frame as the window shows it -----------------------
//
// The readback itself needs a swapchain. What is pinned here is when it is
// asked for - which has to be known BEFORE a frame is drawn, since the copy is
// recorded into that frame - and under which names.

static void testThePresentAndLimitFlagsParseAndRefuseWhatTheyShould() {
    // --present <p>[,<q>] and --max-fps <n> (S9). Both are off in every ordinary run: today's present mode (Auto) and no limiter.
    const auto plain = parse({"--frames", "60"});
    CHECK(plain.ok);
    CHECK_MSG(!plain.presentGiven && plain.present == PresentPreference::Auto && !plain.presentSwitchGiven && plain.maxFps == 0,
              "the defaults are today's: Auto, no mid-run switch, no limit");

    for (const auto& [word, preference] : {std::pair<const char*, PresentPreference>{"auto", PresentPreference::Auto},
                                           {"vsync", PresentPreference::Vsync},
                                           {"adaptive", PresentPreference::Adaptive},
                                           {"uncapped", PresentPreference::Uncapped}}) {
        const auto o = parse({"--present", word});
        CHECK_MSG(o.ok && o.presentGiven && o.present == preference && !o.presentSwitchGiven, std::string("--present ") + word + ": " + o.error);
    }

    // A comma pair is "start with p, switch to q once", which needs a run that ends by itself and is long enough to switch in.
    const auto pair = parse({"--present", "vsync,uncapped", "--frames", "120"});
    CHECK_MSG(pair.ok && pair.present == PresentPreference::Vsync && pair.presentSwitchGiven && pair.presentSwitchTo == PresentPreference::Uncapped,
              pair.error);
    const auto flagsAfter = parse({"--frames", "6", "--present", "uncapped,auto"});
    CHECK_MSG(flagsAfter.ok && flagsAfter.present == PresentPreference::Uncapped && flagsAfter.presentSwitchTo == PresentPreference::Auto,
              "the order of the flags does not matter, and 6 frames is the least that can hold a switch: " + flagsAfter.error);

    const auto refuses = [](std::initializer_list<const char*> args, const std::string& mention) {
        const auto o = parse(args);
        CHECK_MSG(!o.ok, "refused: " + (args.size() > 0 ? std::string(*args.begin()) : std::string()) + " " + mention);
        if (!mention.empty()) CHECK_MSG(o.error.find(mention) != std::string::npos, "names what was wrong (" + mention + "): " + o.error);
        return o;
    };
    refuses({"--present"}, "--present");
    refuses({"--present", "mailbox"}, "mailbox");
    refuses({"--present", "Vsync"}, "Vsync");
    refuses({"--present", ""}, "--present");
    refuses({"--present", "vsync,"}, "--present");
    refuses({"--present", ",vsync"}, "--present");
    refuses({"--present", "vsync,uncapped,auto", "--frames", "60"}, "vsync,uncapped,auto");
    refuses({"--present", "vsync,fast", "--frames", "60"}, "fast");
    refuses({"--present", "vsync,uncapped"}, "--frames");               // nothing ends the run, so nothing says when to switch
    refuses({"--present", "vsync,uncapped", "--frames", "0"}, "--frames");
    refuses({"--present", "vsync,uncapped", "--frames", "5"}, "6");     // too short to hold a switch away from the first and last frames

    // --max-fps: 0 is off; 15 to 1000 limit; anything else is refused with the flag named and the range given.
    CHECK_MSG(parse({"--max-fps", "0"}).ok && parse({"--max-fps", "0"}).maxFps == 0, "0 is off");
    const auto low = parse({"--max-fps", "15"});
    CHECK_MSG(low.ok && low.maxFps == 15 && low.maxFpsGiven, low.error);
    const auto high = parse({"--max-fps", "1000"});
    CHECK_MSG(high.ok && high.maxFps == 1000, high.error);
    const auto sixty = parse({"--max-fps", "60", "--frames", "31", "--hidden"});
    CHECK_MSG(sixty.ok && sixty.maxFps == 60 && sixty.maxFrames == 31 && sixty.hidden, sixty.error);
    const auto zero = parse({"--max-fps", "0"});
    CHECK_MSG(zero.maxFpsGiven, "an explicit 0 is given: it turns a game's own limit off for the run");
    CHECK_MSG(!parse({"--frames", "9"}).maxFpsGiven, "and no flag is not given");
    for (const char* bad : {"5", "14", "1001", "100000", "abc", "60fps", "-1", "", "1.5"}) {
        const auto o = parse({"--max-fps", bad});
        CHECK_MSG(!o.ok, std::string("--max-fps ") + bad + " is refused");
        CHECK_MSG(o.error.find("--max-fps") != std::string::npos, std::string("and the message names the flag: ") + o.error);
    }
    refuses({"--max-fps"}, "--max-fps");

    // The usage text lists both, and the flags that were there parse as they did.
    const std::string usage = LaunchOptions::Usage();
    CHECK_MSG(usage.find("--present") != std::string::npos && usage.find("--max-fps") != std::string::npos, "Usage() names both");
    const auto old = parse({"--hidden", "--frames", "30", "--fixed-step", "--window", "640x360", "--scene", "a.scene"});
    CHECK_MSG(old.ok && old.maxFrames == 30 && old.hidden && old.fixedDelta > 0.0f && old.windowWidth == 640 && !old.presentGiven && old.maxFps == 0,
              "existing flags parse as before: " + old.error);
}

static void testAPresentSwitchAlwaysHasAFrameToHappenIn() {
    // --present a,b makes ONE switch, at the first frame at or after a third of the run that owes no capture and is not the
    // half-way frame (S9). A run whose every frame owed a capture used to reach the end having switched nothing, and exited 0
    // with a warning: the very case the 6-frame floor refuses ("a script that asked for one and got none would report a clean
    // exit having tested nothing"). It is refused at parse time, by the same rule the app switches by.
    const auto plain = parse({"--present", "auto,vsync", "--frames", "60"});
    CHECK_MSG(plain.ok && plain.PresentSwitchFrame() == 20, "a third of 60 frames, no capture owed: frame 20 (" + std::to_string(plain.PresentSwitchFrame()) + ")");
    const auto every5 = parse({"--present", "auto,vsync", "--frames", "60", "--fixed-step", "--screenshot", "x.png", "--screenshot-every", "5"});
    CHECK_MSG(every5.ok && every5.PresentSwitchFrame() == 21, "frame 20 owes a capture, so the switch moves to 21 (" + std::to_string(every5.PresentSwitchFrame()) + ")");
    CHECK_MSG(every5.CanSwitchPresentAt(21) && !every5.CanSwitchPresentAt(20) && !every5.CanSwitchPresentAt(30) && !every5.CanSwitchPresentAt(60),
              "not on a capture, not on the half-way frame (30), not on the last");
    const auto ui = parse({"--present", "auto,vsync", "--frames", "60", "--fixed-step", "--screenshot-ui", "u.png", "--screenshot-every", "5"});
    CHECK_MSG(ui.ok && ui.PresentSwitchFrame() == 21, "--screenshot-ui owes the same frames");
    const auto without = parse({"--frames", "60"});
    CHECK_MSG(without.PresentSwitchFrame() == 0 && !without.CanSwitchPresentAt(20), "no switch asked, no frame for one");

    // Every frame owing a capture leaves no frame: refused, naming the flag that did it and the one that asked.
    const auto refuses = [](std::initializer_list<const char*> args) {
        const auto o = parse(args);
        CHECK_MSG(!o.ok, "refused: a --present switch beside a capture on every frame");
        CHECK_MSG(o.error.find("--present") != std::string::npos && o.error.find("--screenshot-every") != std::string::npos,
                  "names both flags: " + o.error);
    };
    refuses({"--present", "auto,vsync", "--frames", "12", "--fixed-step", "--screenshot", "c.png", "--screenshot-every", "1"});
    refuses({"--present", "auto,vsync", "--frames", "12", "--fixed-step", "--screenshot-ui", "c.png", "--screenshot-every", "1"});
    refuses({"--screenshot", "c.png", "--screenshot-every", "1", "--fixed-step", "--frames", "600", "--present", "vsync,auto"});
    // And a run that is merely busy is not: every second frame leaves the others, a --present with one word has no switch to
    // lose, and a cadence with no capture path is a different refusal already.
    CHECK_MSG(parse({"--present", "auto,vsync", "--frames", "12", "--fixed-step", "--screenshot", "c.png", "--screenshot-every", "2"}).ok, "every 2nd frame leaves the odd ones");
    CHECK_MSG(parse({"--present", "vsync", "--frames", "12", "--fixed-step", "--screenshot", "c.png", "--screenshot-every", "1"}).ok, "one word has no switch to lose");

    // The bounded search is the whole search: for every length and cadence a run could have, the frame found is the first the full
    // scan from a third of the run to the second-to-last would find, and none where the full scan finds none.
    for (long long frames = 6; frames <= 120; ++frames) {
        for (long long every = 0; every <= 12; ++every) {
            for (int paths = 0; paths < 4; ++paths) {   // none, screenshot, screenshot-ui, both
                LaunchOptions o;
                o.presentSwitchGiven = true;
                o.maxFrames = static_cast<int>(frames);
                o.screenshotEvery = static_cast<int>(every);
                if (paths & 1) o.screenshotPath = "a.png";
                if (paths & 2) o.screenshotUiPath = "b.png";
                long long expected = 0;
                for (long long f = frames / 3; f < frames && expected == 0; ++f) {
                    if (f != frames / 2 && !o.CapturesFrame(f) && !o.CapturesUiFrame(f)) expected = f;
                }
                CHECK_MSG(o.PresentSwitchFrame() == expected, "frames " + std::to_string(frames) + " every " + std::to_string(every) + " paths " +
                                                                 std::to_string(paths) + ": found " + std::to_string(o.PresentSwitchFrame()) +
                                                                 ", the full scan " + std::to_string(expected));
            }
        }
    }
    // A hostile length does not make the parse slow: a billion frames of captures on every frame is refused at once.
    const auto huge = parse({"--present", "auto,vsync", "--frames", "999999999", "--fixed-step", "--screenshot", "c.png", "--screenshot-every", "1"});
    CHECK_MSG(!huge.ok, "a billion frames with a capture on each is refused, and did not take a billion steps to say so");
}

static void testTheCursorModeFlagNamesTheStartingRequest() {
    // --cursor-mode <normal|hidden|locked|confined> (S9): the cursor mode the run STARTS asking for, one INFO line in the app and
    // taking hold only while the window is focused and the host does not hold the pointer. Not --cursor, which Penumbra's own
    // developer flag already is. It is an initial request and not a pin: any later call by a game or a script wins.
    const auto plain = parse({"--frames", "10"});
    CHECK_MSG(plain.ok && !plain.cursorModeGiven, "not given unless asked");

    for (const auto& [word, mode] : {std::pair<const char*, CursorMode>{"normal", CursorMode::Normal},
                                     {"hidden", CursorMode::Hidden},
                                     {"locked", CursorMode::Locked},
                                     {"confined", CursorMode::Confined}}) {
        const auto o = parse({"--cursor-mode", word});
        CHECK_MSG(o.ok && o.cursorModeGiven && o.cursorMode == mode, std::string("--cursor-mode ") + word + ": " + o.error);
    }
    const auto combined = parse({"--scene", "a.scene", "--cursor-mode", "confined", "--frames", "5"});
    CHECK_MSG(combined.ok && combined.cursorMode == CursorMode::Confined && combined.maxFrames == 5, combined.error);

    for (const char* bad : {"free", "Confined", "", "capture", "disabled", "3"}) {
        const auto o = parse({"--cursor-mode", bad});
        CHECK_MSG(!o.ok, std::string("--cursor-mode '") + bad + "' is refused");
        CHECK_MSG(o.error.find("--cursor-mode") != std::string::npos, "and the message names the flag: " + o.error);
    }
    CHECK_MSG(!parse({"--cursor-mode"}).ok, "a bare flag is refused, not read past argv");
    const std::string usage = LaunchOptions::Usage();
    CHECK_MSG(usage.find("--cursor-mode") != std::string::npos, "Usage() names it");
    CHECK_MSG(!parse({"--cursor", "5,5"}).ok, "and it did not make --cursor a flag (that is a game's own)");
}

static void testScreenshotUiPathIsRead() {
    const auto o = parse({"--frames", "30", "--screenshot-ui", "shots/ui.png"});
    CHECK_MSG(o.ok, o.error);
    CHECK(o.screenshotUiPath == "shots/ui.png");
    CHECK_MSG(o.screenshotPath.empty(), "and it does not stand in for --screenshot");

    CHECK_MSG(!parse({"--screenshot-ui"}).ok, "a bare flag is refused rather than read past argv");
    CHECK_MSG(!parse({"--screenshot-ui", ""}).ok, "and so is an empty path");

    // Both at once, each to its own file: one run, the scene and the window.
    const auto both = parse({"--frames", "30", "--screenshot", "scene.png",
                             "--screenshot-ui", "window.png"});
    CHECK_MSG(both.ok, both.error);
    CHECK(both.screenshotPath == "scene.png" && both.screenshotUiPath == "window.png");

    // One file for both would keep whichever was written second.
    const auto same = parse({"--screenshot", "x.png", "--screenshot-ui", "x.png"});
    CHECK_MSG(!same.ok, "the same path for both is refused");
    CHECK_MSG(same.error.find("x.png") != std::string::npos, "naming it: " + same.error);
}

static void testScreenshotEveryStampsTheUiCaptureToo() {
    // Either path is enough for --screenshot-every; with only the UI one, the
    // scene capture is not written at all.
    const auto o = parse({"--frames", "90", "--fixed-step", "--screenshot-ui", "shots/ui.png",
                          "--screenshot-every", "30"});
    CHECK_MSG(o.ok, o.error);
    CHECK(o.CapturesUiFrame(30) && o.CapturesUiFrame(60) && o.CapturesUiFrame(90));
    CHECK_MSG(!o.CapturesUiFrame(0) && !o.CapturesUiFrame(45), "only the multiples, never frame 0");
    CHECK_MSG(!o.CapturesFrame(30), "no --screenshot, no scene capture");
    CHECK_MSG(o.UiScreenshotPathForFrame(30) == "shots/ui_f30.png",
              "stamped as the scene capture is: " + o.UiScreenshotPathForFrame(30));

    // With both, one frame gives two files named alike.
    const auto both = parse({"--fixed-step", "--screenshot", "run.png", "--screenshot-ui",
                             "run_ui.png", "--screenshot-every", "10"});
    CHECK_MSG(both.ok, both.error);
    CHECK(both.CapturesFrame(10) && both.CapturesUiFrame(10));
    CHECK(both.ScreenshotPathForFrame(10) == "run_f10.png");
    CHECK(both.UiScreenshotPathForFrame(10) == "run_ui_f10.png");
    CHECK(LaunchOptions::StampFrame("a/b.png", 7) == "a/b_f7.png");
}

static void testTheFramesTheSwapchainIsReadBackFor() {
    const auto countOver = [](const LaunchOptions& o, long long frames) {
        std::vector<long long> read;
        for (long long frame = 0; frame <= frames; ++frame) {
            if (o.ReadsBackSwapchain(frame)) read.push_back(frame);
        }
        return read;
    };

    // Every stamped frame, and the last is one of them: 14 copies in 420.
    const auto stamped = parse({"--frames", "420", "--fixed-step", "--screenshot-ui", "u.png",
                                "--screenshot-every", "30"});
    const auto a = countOver(stamped, 420);
    CHECK_EQ(a.size(), std::size_t{14});
    CHECK_MSG(!a.empty() && a.front() == 30 && a.back() == 420, "30 to 420");

    // A last frame that is not a multiple is read back as well, for the final
    // file: 30, 60, 90 and 100.
    const auto ragged = parse({"--frames", "100", "--fixed-step", "--screenshot-ui", "u.png",
                               "--screenshot-every", "30"});
    const auto b = countOver(ragged, 100);
    CHECK_EQ(b.size(), std::size_t{4});
    CHECK_MSG(!b.empty() && b.back() == 100, "the last frame, for <path> itself");

    // Without --screenshot-every, only the last frame.
    const auto last = countOver(parse({"--frames", "30", "--screenshot-ui", "u.png"}), 30);
    CHECK_EQ(last.size(), std::size_t{1});
    CHECK_MSG(!last.empty() && last.front() == 30, "frame 30 of 30");

    // And none at all for a run that did not ask, or has no last frame.
    CHECK_MSG(countOver(parse({"--frames", "30", "--screenshot", "s.png"}), 30).empty(),
              "--screenshot alone reads nothing back from the swapchain");
    CHECK_MSG(countOver(parse({"--screenshot-ui", "u.png"}), 500).empty(),
              "no --frames and no --screenshot-every, nothing to copy");
}

// --- What a capture run owes ------------------------------------------------
//
// Every way a capture fails only logs, so main() compares the files a run wrote
// with these. Without it a run whose PNG was never written exited 0, and a
// script found last week's file at the path it named.

static void testACaptureRunOwesEveryFileItNamed() {
    // Counted from the same predicates the loop asks, so the count and the
    // loop cannot drift apart: the stamped frames from 1 to maxFrames, then one
    // final file per path.
    const auto byTheLoop = [](const LaunchOptions& o) {
        long long files = 0;
        for (long long frame = 1; frame <= o.maxFrames; ++frame) {
            if (o.CapturesFrame(frame)) ++files;
            if (o.CapturesUiFrame(frame)) ++files;
        }
        if (o.maxFrames > 0 && !o.screenshotPath.empty()) ++files;
        if (o.maxFrames > 0 && !o.screenshotUiPath.empty()) ++files;
        return files;
    };

    const auto one = parse({"--frames", "30", "--screenshot", "a.png"});
    CHECK_EQ(one.CapturesOwed(), 1LL);

    const auto two = parse({"--frames", "30", "--screenshot", "a.png", "--screenshot-ui", "b.png"});
    CHECK_EQ(two.CapturesOwed(), 2LL);

    // 30 ... 420 is fourteen stamped files, and the final one besides.
    const auto every = parse({"--frames", "420", "--fixed-step", "--screenshot", "x.png",
                              "--screenshot-every", "30"});
    CHECK_EQ(every.CapturesOwed(), 15LL);
    CHECK_EQ(every.CapturesOwed(), byTheLoop(every));

    // A ragged last frame: 30, 60, 90, and the final at 100, for each path.
    const auto ragged = parse({"--frames", "100", "--fixed-step", "--screenshot", "x.png",
                               "--screenshot-ui", "u.png", "--screenshot-every", "30"});
    CHECK_EQ(ragged.CapturesOwed(), 8LL);
    CHECK_EQ(ragged.CapturesOwed(), byTheLoop(ragged));

    const auto uiOnly = parse({"--frames", "7", "--fixed-step", "--screenshot-ui", "u.png",
                               "--screenshot-every", "1"});
    CHECK_EQ(uiOnly.CapturesOwed(), 8LL);
    CHECK_EQ(uiOnly.CapturesOwed(), byTheLoop(uiOnly));

    // Nothing asked, nothing owed; and nothing without --frames, where the
    // person closing the window decides the last frame.
    CHECK_EQ(parse({"--frames", "30"}).CapturesOwed(), 0LL);
    CHECK_EQ(parse({"--screenshot", "a.png"}).CapturesOwed(), 0LL);
    CHECK_EQ(parse({"--fixed-step", "--screenshot", "a.png", "--screenshot-every", "10"})
                 .CapturesOwed(),
             0LL);
}

static void testARunThatWroteLessThanItOwedIsAFailure() {
    const auto o = parse({"--frames", "100", "--fixed-step", "--screenshot", "x.png",
                          "--screenshot-ui", "u.png", "--screenshot-every", "30"});
    CHECK_MSG(o.MissingCaptures(8).empty(), "all eight written is a pass");

    // One short - the UI capture of a frame the swapchain was rebuilt on, say.
    const std::string missing = o.MissingCaptures(7);
    CHECK_MSG(!missing.empty(), "one missing is a failure");
    CHECK_MSG(missing.find("1 of the 8") != std::string::npos, "and says how many: " + missing);
    CHECK_MSG(!o.MissingCaptures(0).empty(), "none written is a failure");

    // A run that asked for nothing, or has no last frame, fails on nothing.
    CHECK(parse({"--frames", "30"}).MissingCaptures(0).empty());
    CHECK(parse({"--screenshot", "a.png"}).MissingCaptures(0).empty());
}

static void testAReplayThatDivergedOrStalledIsAFailure() {
    // The one decision main() and a host that wraps SupersonicApp both make about a finished --replay run, so
    // that neither can drop a half of it: a replay that reproduced is not a failure; a divergence is; a replay
    // that a pause stopped (it never ran most of the recording) is, with its own sentence; and a divergence
    // is said first when both are true.
    CHECK_MSG(LaunchOptions::ReplayFailure(false, false).empty(), "a replay that reproduced and ran to its end is a pass");

    const std::string diverged = LaunchOptions::ReplayFailure(true, false);
    CHECK_MSG(diverged.find("did not reproduce") != std::string::npos, "a divergence fails: " + diverged);

    const std::string stalled = LaunchOptions::ReplayFailure(false, true);
    CHECK_MSG(!stalled.empty(), "a stalled replay fails");
    CHECK_MSG(stalled.find("stopped advancing") != std::string::npos && stalled.find("did not reproduce") == std::string::npos,
              "with its OWN sentence, not the divergence's: " + stalled);

    CHECK_MSG(LaunchOptions::ReplayFailure(true, true) == diverged, "both: the divergence, which the tick and hashes were printed for");
}

// --- --hidden: a run that never shows a window -------------------------------
//
// What lets a capture run on a desk somebody is using. The window it suppresses
// needs a device to exist, so what is pinned here is the flag: read, off by
// default, composing with the capture flags, and refused beside --fullscreen.

static void testHiddenIsOffUnlessAskedFor() {
    const auto plain = parse({"--frames", "60", "--windowed"});
    CHECK(plain.ok);
    CHECK_MSG(!plain.hidden, "every run shows its window unless told otherwise");

    const auto hidden = parse({"--hidden", "--frames", "30"});
    CHECK_MSG(hidden.ok, hidden.error);
    CHECK(hidden.hidden);
    CHECK_MSG(!hidden.fullscreen && !hidden.windowed,
              "and it sets neither mode flag: the app treats it as windowed itself");
}

static void testHiddenComposesWithACaptureRun() {
    // The command line stage 3's captures are taken with. --hidden takes no
    // value, so the flag after it is still a flag.
    const auto o = parse({"--hidden", "--fixed-step", "--window", "1920x1061", "--frames", "30",
                          "--screenshot", "C:/shots/a.png"});
    CHECK_MSG(o.ok, o.error);
    CHECK(o.hidden);
    CHECK_EQ(o.windowWidth, uint32_t{1920});
    CHECK_EQ(o.windowHeight, uint32_t{1061});
    CHECK_EQ(o.maxFrames, 30);
    CHECK(o.screenshotPath == "C:/shots/a.png");
    CHECK_MSG(o.warnings.empty(), "a framed, fixed-step hidden run has nothing to warn about");

    // --windowed says the same thing twice, which is not a contradiction.
    CHECK_MSG(parse({"--hidden", "--windowed", "--frames", "1"}).ok, "hidden beside windowed");
}

static void testNoAudioIsOffUnlessAskedForAndComposesWithTheOthers() {
    // --no-audio builds the audio engine headless (S10): off unless asked for, and it takes no value.
    CHECK_MSG(!parse({}).noAudio, "the engine plays aloud by default");
    const auto asked = parse({"--no-audio"});
    CHECK_MSG(asked.ok && asked.noAudio, "--no-audio is read");

    // Beside a capture run, which is what it is for, and beside --headless, which has no audio at all and where it changes nothing.
    const auto capture = parse({"--hidden", "--no-audio", "--frames", "30", "--fixed-step"});
    CHECK_MSG(capture.ok && capture.noAudio && capture.hidden && capture.maxFrames == 30, "it composes with a hidden capture run");
    const auto headless = parse({"--headless", "--frames", "30", "--no-audio"});
    CHECK_MSG(headless.ok && headless.noAudio && headless.headless, "and with --headless, which refuses nothing of it");

    CHECK_MSG(std::string(LaunchOptions::Usage()).find("--no-audio") != std::string::npos, "and the usage text names it");
}

static void testHiddenAndFullscreenTogetherAreRefused() {
    // A hidden window that went fullscreen would still switch the monitor it
    // is not shown on, which is the thing the flag exists to prevent.
    const auto both = parse({"--hidden", "--fullscreen", "--frames", "1"});
    CHECK_MSG(!both.ok, "both at once is refused");
    CHECK_MSG(both.error.find("--hidden") != std::string::npos &&
                  both.error.find("--fullscreen") != std::string::npos,
              "naming both flags: " + both.error);

    const auto reversed = parse({"--fullscreen", "--frames", "1", "--hidden"});
    CHECK_MSG(!reversed.ok, "in either order");
    CHECK_MSG(both.error == reversed.error, "with the same message: " + both.error);
}

static void testHiddenWithoutAFrameCountWarns() {
    // Accepted - a script may mean to stop it - but a hidden process nobody
    // meant to leave running has no window to close.
    const auto o = parse({"--hidden"});
    CHECK_MSG(o.ok, "a warning, not a refusal: " + o.error);
    CHECK_EQ(o.warnings.size(), std::size_t{1});
    CHECK_MSG(!o.warnings.empty() && o.warnings[0].find("--frames") != std::string::npos,
              "naming the flag that would end it");
}

// --- --headless: a run with no window, no device and no audio (HU17, C6) -------------------------------------------------
//
// The flag lives next to --hidden and is parsed here; what runs it is core/HeadlessRun.hpp (RunHeadless), whose decisions that a suite can
// hold without a world are pure functions held below: the verdict, the exit status, the note for a replay a --frames cut short, and the
// result line's grammar. The refusals are the flag's: each message names BOTH flags, in whichever order they were typed, because a refusal
// that names one of them sends the reader to the wrong half of the command line.

namespace {

// A run the parser accepts: a scene and a count, the minimum a headless command line is.
std::vector<const char*> headlessBase() { return {"--headless", "--scene", "a.scene", "--frames", "5"}; }

LaunchOptions parseVector(const std::vector<const char*>& args) {
    std::vector<const char*> argv{"SupersonicHeadless"};
    for (const char* a : args) argv.push_back(a);
    return LaunchOptions::Parse(static_cast<int>(argv.size()), argv.data());
}

} // namespace

static void testTheFontsFlagNamesATableForOneRun() {
    // --fonts <path> (S13): the table of UI font faces this run loads, over the manifest's key and the convention. Empty is not given.
    CHECK_MSG(parse({}).fontTable.empty(), "no flag, no table");
    const auto given = parse({"--fonts", "tests/fixtures/ui/fonts.json"});
    CHECK_MSG(given.ok && given.fontTable == "tests/fixtures/ui/fonts.json", "the path is read as written: " + given.error);
    const auto combined = parse({"--scene", "a.scene", "--fonts", "f.json", "--frames", "5", "--screenshot-ui", "u.png"});
    CHECK_MSG(combined.ok && combined.fontTable == "f.json" && combined.scenePath == "a.scene" && combined.maxFrames == 5 && combined.screenshotUiPath == "u.png",
              "it combines with the flags of a capture and takes nothing that is not its value: " + combined.error);

    const auto bare = parse({"--fonts"});
    CHECK_MSG(!bare.ok && bare.error.find("--fonts needs a path") != std::string::npos, "a trailing --fonts is refused by name: " + bare.error);
    const auto empty = parse({"--fonts", ""});
    CHECK_MSG(!empty.ok && empty.error.find("--fonts needs a path") != std::string::npos, "so is an empty path: " + empty.error);

    // A headless run draws nothing and has no font to load: it takes the flag and ignores it, rather than refusing a command line a script shares between modes.
    const auto headless = parse({"--headless", "--frames", "3", "--fonts", "f.json"});
    CHECK_MSG(headless.ok && headless.headless && headless.fontTable == "f.json", "--headless accepts it: " + headless.error);

    CHECK_MSG(std::string(LaunchOptions::Usage()).find("--fonts <path>") != std::string::npos, "the usage text names the flag");
}

static void testTheLanguageFlagAndTheStringCheckAreReadAsWritten() {
    // --language <tag|pseudo> (HU4): the language this run shows its strings in, over the system's and the player's choice.
    CHECK_MSG(parse({}).language.empty() && parse({}).checkStrings.empty(), "neither is given unless asked for");
    const auto given = parse({"--language", "pt-BR"});
    CHECK_MSG(given.ok && given.language == "pt-BR", "read as written: " + given.error);
    const auto pseudo = parse({"--language", "pseudo", "--scene", "a.scene", "--frames", "5"});
    CHECK_MSG(pseudo.ok && pseudo.language == "pseudo" && pseudo.scenePath == "a.scene", "pseudo is a language like any other: " + pseudo.error);
    for (const std::vector<const char*>& bad : {std::vector<const char*>{"--language"}, std::vector<const char*>{"--language", ""},
                                              std::vector<const char*>{"--language", "../de"}, std::vector<const char*>{"--language", "d e"}}) {
        const auto refused = parseVector(bad);
        CHECK_MSG(!refused.ok && refused.error.find("--language") != std::string::npos, "refused by name: " + refused.error);
    }
    const auto headless = parse({"--headless", "--frames", "3", "--language", "de"});
    CHECK_MSG(headless.ok && headless.language == "de", "a headless run takes it: " + headless.error);

    // --check-strings <folder> (HU4): the missing-key check, which runs no game.
    const auto check = parse({"--check-strings", "assets/lang"});
    CHECK_MSG(check.ok && check.checkStrings == "assets/lang", "the folder is read: " + check.error);
    CHECK_MSG(!parse({"--check-strings"}).ok, "a trailing --check-strings is refused");

    const std::string usage = LaunchOptions::Usage();
    CHECK_MSG(usage.find("--language <tag|pseudo>") != std::string::npos && usage.find("--check-strings <folder>") != std::string::npos, "the usage names both");

    // --ui-direction <ltr|rtl|language> (HU5): which way this run's HUD reads.
    CHECK(parse({}).uiDirection.empty());
    for (const char* word : {"ltr", "rtl", "language"}) {
        const auto read = parse({"--ui-direction", word});
        CHECK_MSG(read.ok && read.uiDirection == word, std::string(word) + ": " + read.error);
    }
    for (const std::vector<const char*>& bad : {std::vector<const char*>{"--ui-direction"}, std::vector<const char*>{"--ui-direction", "RTL"},
                                              std::vector<const char*>{"--ui-direction", "auto"}}) {
        const auto refused = parseVector(bad);
        CHECK_MSG(!refused.ok && refused.error.find("--ui-direction") != std::string::npos, "refused by name: " + refused.error);
    }
    CHECK(std::string(LaunchOptions::Usage()).find("--ui-direction <ltr|rtl|language>") != std::string::npos);
}

static void testHeadlessIsOffUnlessAskedForAndImpliesAFixedStep() {
    CHECK_MSG(!parse({"--frames", "5", "--hidden"}).headless, "no run is headless unless it says so");
    CHECK_MSG(!LaunchOptions{}.headless, "and a default LaunchOptions is not");

    const auto o = parseVector(headlessBase());
    CHECK_MSG(o.ok, o.error);
    CHECK(o.headless);
    CHECK_EQ(o.maxFrames, 5);
    CHECK_MSG(o.scenePath == "a.scene", "the scene is read as ever");
    CHECK_MSG(o.warnings.empty(), "a framed headless run has nothing to warn about");
    // THE STEP IS IMPLIED: a headless run has no clock to follow, so it is reproducible by construction, at 1/60 unless a step is given.
    CHECK_MSG(o.fixedDelta > 0.0f, "a headless run steps by a constant delta");
    CHECK_MSG(o.fixedDelta == 1.0f / 60.0f, "which is 1/60 when no step was given");

    // A step given in EITHER order is kept, whatever it is, and the bare flag is 1/60 as ever.
    auto before = headlessBase();
    before.insert(before.begin(), {"--fixed-step", "0.05"});
    const auto first = parseVector(before);
    CHECK_MSG(first.ok, first.error);
    CHECK_MSG(first.fixedDelta == 0.05f, "--fixed-step 0.05 before --headless keeps 0.05");
    auto after = headlessBase();
    after.insert(after.end(), {"--fixed-step", "0.04"});
    const auto second = parseVector(after);
    CHECK_MSG(second.ok, second.error);
    CHECK_MSG(second.fixedDelta == 0.04f, "--fixed-step 0.04 after it keeps 0.04");
    auto bare = headlessBase();
    bare.push_back("--fixed-step");
    CHECK_MSG(parseVector(bare).fixedDelta == 1.0f / 60.0f, "the bare --fixed-step is 1/60 as ever");
}

static void testHeadlessNeedsFramesOrAReplayAndARecordingNeedsFrames() {
    // Nobody is there to close a window, so a run that names neither a count nor a recording to play has no end.
    for (const auto& args : {std::vector<const char*>{"--headless"}, std::vector<const char*>{"--headless", "--scene", "a.scene"},
                             std::vector<const char*>{"--headless", "--scene", "a.scene", "--frames", "0"}}) {
        const auto o = parseVector(args);
        CHECK_MSG(!o.ok, "a headless run with no --frames and no --replay is refused");
        CHECK_MSG(o.error.find("--headless") != std::string::npos && o.error.find("--frames") != std::string::npos &&
                      o.error.find("--replay") != std::string::npos,
                  "naming the flag and both ways out of it: " + o.error);
        CHECK_MSG(o.error.find("nothing to close") != std::string::npos, "and why: " + o.error);
    }

    // A replay ends by itself, so it is enough; and --frames beside it is a PREFIX of the recording, which is accepted.
    const auto replay = parse({"--headless", "--scene", "a.scene", "--replay", "f.replay"});
    CHECK_MSG(replay.ok, replay.error);
    CHECK(replay.headless && replay.maxFrames == 0 && replay.replayPath == "f.replay");
    const auto prefix = parse({"--headless", "--scene", "a.scene", "--replay", "f.replay", "--frames", "3"});
    CHECK_MSG(prefix.ok, prefix.error);
    CHECK_EQ(prefix.maxFrames, 3);

    // A recording ends where the run does, so it needs a count; the existing rule that a run cannot record what it is fed stands.
    const auto record = parse({"--headless", "--scene", "a.scene", "--record", "r.replay"});
    CHECK_MSG(!record.ok, "--record without --frames is refused");
    CHECK_MSG(record.error.find("--record") != std::string::npos && record.error.find("--frames") != std::string::npos &&
                  record.error.find("--headless") != std::string::npos,
              "naming all three: " + record.error);
    const auto recordWithFrames = parse({"--headless", "--scene", "a.scene", "--record", "r.replay", "--frames", "180"});
    CHECK_MSG(recordWithFrames.ok, recordWithFrames.error);
    CHECK(recordWithFrames.recordPath == "r.replay");
    const auto both = parse({"--headless", "--scene", "a.scene", "--record", "a.replay", "--replay", "b.replay", "--frames", "5"});
    CHECK_MSG(!both.ok && both.error.find("--record") != std::string::npos && both.error.find("--replay") != std::string::npos,
              "--record and --replay together are still refused: " + both.error);
}

static void testHeadlessRefusesEveryFlagThatAsksForAWindowADeviceOrACaptureInEitherOrder() {
    struct Refused {
        const char* name;                       // what the message must name
        std::vector<const char*> args;          // the flag with the value it takes
    };
    const std::vector<Refused> refused = {
        {"--hidden", {"--hidden"}},
        {"--fullscreen", {"--fullscreen"}},
        {"--windowed", {"--windowed"}},
        {"--screenshot", {"--screenshot", "a.png"}},
        {"--screenshot-ui", {"--screenshot-ui", "a.png"}},
        {"--screenshot-every", {"--screenshot-every", "5"}},
        {"--vulkan-1-0", {"--vulkan-1-0"}},
        {"--compact-scene", {"--compact-scene"}},
        {"--shadow-maps", {"--shadow-maps", "512"}},
        {"--shadow-maps", {"--shadow-maps", "512,256"}},
        {"--shadow-casters", {"--shadow-casters", "1"}},
        {"--shadow-casters", {"--shadow-casters", "0"}},
        {"--gpu-timers", {"--gpu-timers"}},
        {"--audio-stats", {"--audio-stats"}},
        {"--report-resources", {"--report-resources"}},
        {"--debug-labels", {"--debug-labels"}},
        {"--debug-draw", {"--debug-draw", "contacts"}},
        {"--debug-draw", {"--debug-draw", "colliders"}},   // each of the four switches alone is a reason, not only the last one tested
        {"--debug-draw", {"--debug-draw", "joints"}},
        {"--debug-draw", {"--debug-draw", "hitboxes"}},
        {"--debug-draw", {"--debug-draw", "ai"}},
        {"--debug-draw", {"--debug-draw", "all"}},
        {"--present", {"--present", "vsync"}},
        {"--present", {"--present", "vsync,uncapped"}},   // a switch asks for --frames of 6 and the run has 5: the message must still be about --headless
        {"--max-fps", {"--max-fps", "60"}},
        {"--cursor-mode", {"--cursor-mode", "hidden"}},
    };
    for (const Refused& flag : refused) {
        auto headlessFirst = headlessBase();
        headlessFirst.insert(headlessFirst.end(), flag.args.begin(), flag.args.end());
        auto flagFirst = flag.args;
        const auto base = headlessBase();
        flagFirst.insert(flagFirst.end(), base.begin(), base.end());

        const auto a = parseVector(headlessFirst);
        const auto b = parseVector(flagFirst);
        const std::string label = std::string(flag.name);
        CHECK_MSG(!a.ok, "--headless then " + label + " is refused");
        CHECK_MSG(!b.ok, label + " then --headless is refused");
        // Each message names BOTH flags. --screenshot is a prefix of the two other capture flags, so the name is looked for whole
        // with the character that follows it (a space or a quote or the end), and the shorter flag's message must not be the longer's.
        const auto names = [&](const std::string& text, const std::string& flagName) {
            for (std::size_t at = text.find(flagName); at != std::string::npos; at = text.find(flagName, at + 1)) {
                const std::size_t end = at + flagName.size();
                if (end == text.size() || !(text[end] == '-' || (text[end] >= 'a' && text[end] <= 'z') || (text[end] >= '0' && text[end] <= '9'))) {
                    return true;
                }
            }
            return false;
        };
        CHECK_MSG(names(a.error, "--headless") && names(a.error, flag.name), label + " names both flags: " + a.error);
        CHECK_MSG(names(b.error, "--headless") && names(b.error, flag.name), label + " in the other order names both: " + b.error);
        CHECK_MSG(a.error == b.error, label + ": the message does not depend on the order they were typed in");
    }

    // What is NOT refused: the virtual view's size, the scene, a step, a replay and a record; and --import-assets, which main() acts on
    // for a line that parses and then exits, so nothing beside it is a problem of its own.
    const auto window = parseVector({"--headless", "--scene", "a.scene", "--frames", "5", "--window", "640x360"});
    CHECK_MSG(window.ok, window.error);
    CHECK_MSG(window.windowWidth == 640 && window.windowHeight == 360, "--window WxH is accepted and read: it is the virtual view");
    const auto importing = parseVector({"--headless", "--import-assets", "--scene", "a.scene", "--frames", "5"});
    CHECK_MSG(importing.ok && importing.importAssets, "--import-assets beside it is not refused: " + importing.error);
    const auto importingAlone = parseVector({"--headless", "--import-assets"});
    CHECK_MSG(importingAlone.importAssets, "and is read even where the rest of the line is refused (main() looks at `ok` before it acts on it)");
    CHECK_MSG(importingAlone.error.find("--import-assets") == std::string::npos, "never named as the problem: " + importingAlone.error);

    // The refusal is the flag's alone: the same lines without --headless parse as they always did.
    CHECK_MSG(parse({"--hidden", "--scene", "a.scene", "--frames", "5"}).ok, "--hidden alone is as it was");
    CHECK_MSG(parse({"--frames", "5", "--present", "vsync", "--max-fps", "60"}).ok, "and so are the present flags");
}

static void testUsageListsHeadlessAndSaysImportAssetsIsNotRefusedBesideIt() {
    const std::string usage = LaunchOptions::Usage();
    const std::size_t at = usage.find("--headless");
    CHECK_MSG(at != std::string::npos, "Usage lists the flag");
    CHECK_MSG(usage.find("--import-assets is not refused") != std::string::npos, "and says that --import-assets is not refused beside it");
    CHECK_MSG(usage.find("exit", at) != std::string::npos && usage.find("[Headless]") != std::string::npos, "and what a run answers with");
}

static void testAFailedParseOfAHeadlessCommandLineExitsTwoAndAnyOtherOne() {
    const auto exitOf = [](std::initializer_list<const char*> args) {
        std::vector<const char*> argv{"SupersonicHeadless"};
        for (const char* a : args) argv.push_back(a);
        return LaunchOptions::UsageErrorExit(static_cast<int>(argv.size()), argv.data());
    };
    // `--bogus --headless` stops at the bogus option, so the options a failed parse hands back do not know the flag was there.
    CHECK_MSG(!parse({"--bogus", "--headless"}).headless, "the parse stops at the first bad option: it cannot say --headless was given");
    CHECK_EQ(exitOf({"--bogus", "--headless"}), 2);
    CHECK_EQ(exitOf({"--headless", "--bogus"}), 2);
    CHECK_EQ(exitOf({"--headless"}), 2);                                  // refused after the loop: nothing to close
    CHECK_EQ(exitOf({"--frames", "--headless"}), 2);                      // `--frames` takes `--headless` as its value: it is among the arguments
    // A usage error of the plain engine stays 1, as every command-line error is.
    CHECK_EQ(exitOf({"--bogus"}), 1);
    CHECK_EQ(exitOf({"--frames"}), 1);
    CHECK_EQ(exitOf({}), 1);
    CHECK_EQ(exitOf({"--hidden", "--fullscreen"}), 1);
    // Spelled exactly: a near miss is a different (bogus) option, and the run it was meant for never started either way.
    CHECK_EQ(exitOf({"--Headless"}), 1);
    CHECK_EQ(exitOf({"--headless-ish"}), 1);
    CHECK_EQ(exitOf({"-headless"}), 1);
    // A null entry in argv (which Parse reads as empty) is skipped, not dereferenced.
    const char* withNull[] = {"SupersonicHeadless", nullptr, "--headless"};
    CHECK_EQ(LaunchOptions::UsageErrorExit(3, withNull), 2);
    const char* onlyNull[] = {"SupersonicHeadless", nullptr};
    CHECK_EQ(LaunchOptions::UsageErrorExit(2, onlyNull), 1);
    CHECK_EQ(LaunchOptions::UsageErrorExit(0, nullptr), 1);
}

static void testASupersonicAppRefusesAHeadlessRunWithASentenceThatSaysWhatToDo() {
    CHECK_MSG(LaunchOptions::AppRefusal(LaunchOptions{}).empty(), "no flag, no refusal");
    CHECK_MSG(LaunchOptions::AppRefusal(parse({"--hidden", "--frames", "5"})).empty(), "and --hidden is the app's own");
    LaunchOptions headless;
    headless.headless = true;
    CHECK_MSG(LaunchOptions::AppRefusal(headless) ==
                  "--headless needs a SimulationHost: this program constructs a SupersonicApp; SupersonicEngine and SupersonicHeadless "
                  "route it, a game's main calls RunHeadless",
              "the sentence a game whose main catches std::exception exits 1 with: " + LaunchOptions::AppRefusal(headless));
    CHECK_MSG(LaunchOptions::AppRefusal(parseVector(headlessBase())) == LaunchOptions::AppRefusal(headless), "a parsed one is refused the same");
}

static void testARunAPersonPlaysSwitchesTheDecodeCacheOnAndACapturedOrReproducedOneDoesNot() {
    CHECK_MSG(LaunchOptions{}.wantsPrefetch(), "a plain run switches the decode cache on (X4)");
    CHECK_MSG(parse({"--scene", "assets/scenes/MainScene.scene", "--frames", "60"}).wantsPrefetch(), "and so does a --frames run of a scene");
    CHECK_MSG(!parse({"--hidden", "--frames", "5"}).wantsPrefetch(), "a --hidden capture does not");
    CHECK_MSG(!parse({"--frames", "5", "--fixed-step", "--scene", "assets/scenes/MainScene.scene", "--replay", "session.replay"}).wantsPrefetch(), "a --replay does not");
    CHECK_MSG(parse({"--record", "session.replay"}).wantsPrefetch(), "a --record does: nothing a prefetch does is in what is recorded");
    LaunchOptions headless;
    headless.headless = true;
    CHECK_MSG(!headless.wantsPrefetch(), "and a --headless run does not");
}

static void testOnlyARunAPersonWatchesLoadsEnvironmentsInTheBackground() {
    // S21 A2: an HDRI loaded in a job arrives whenever the job ends, so a run whose pictures or recording must reproduce (and a capture nobody sees) keeps the
    // synchronous load, which draws the environment from its first frame.
    CHECK_MSG(LaunchOptions{}.loadsEnvironmentsInBackground() && !LaunchOptions{}.reproducible(), "a plain run: the editor, or a game being played");
    CHECK_MSG(parse({"--scene", "assets/scenes/MainScene.scene"}).loadsEnvironmentsInBackground(), "and with a scene named");
    const std::initializer_list<std::pair<const char*, LaunchOptions>> reproducible = {
        {"--frames", parse({"--frames", "60"})},
        {"--fixed-step", parse({"--fixed-step"})},
        {"--screenshot", parse({"--screenshot", "shot.png"})},
        {"--screenshot-ui", parse({"--screenshot-ui", "ui.png"})},
        {"--screenshot-every", parse({"--screenshot", "shot.png", "--screenshot-every", "5"})},
        {"--record", parse({"--record", "session.replay"})},
        {"--replay", parse({"--frames", "5", "--fixed-step", "--scene", "assets/scenes/MainScene.scene", "--replay", "session.replay"})},
    };
    for (const auto& [flag, options] : reproducible) {
        CHECK_MSG(options.reproducible(), std::string(flag) + " is a run that must reproduce");
        CHECK_MSG(!options.loadsEnvironmentsInBackground(), std::string(flag) + " loads its environment on the frame that asks");
    }
    LaunchOptions everyNth;
    everyNth.screenshotEvery = 5;
    CHECK_MSG(everyNth.reproducible(), "a stamped capture alone counts too");
    CHECK_MSG(!parse({"--hidden"}).loadsEnvironmentsInBackground(), "a hidden window is a capture with nobody to watch it fill in");
    LaunchOptions headless;
    headless.headless = true;
    CHECK_MSG(!headless.loadsEnvironmentsInBackground(), "and a headless run has no renderer to load anything into");
}

static void testARunThatTakesAPictureLeavesTheMaterialsAlone() {
    // The mid-run self-check rewrites materials (two half transparent, one emissive) so that a --frames run draws the blended and bright passes. A picture of the
    // scene must be of the scene, so a run that was asked for one does not: it was the "cream cube" of the editor viewport.
    CHECK_MSG(parse({"--frames", "12"}).restylesMaterialsForSelfCheck(), "the run CI makes under validation");
    CHECK_MSG(parse({"--scene", "assets/scenes/MainScene.scene", "--frames", "12"}).restylesMaterialsForSelfCheck(), "and of a named scene");
    CHECK_MSG(parse({"--hidden", "--frames", "12", "--fixed-step", "--record", "session.replay"}).restylesMaterialsForSelfCheck(), "a recording takes no picture");
    CHECK_MSG(!LaunchOptions{}.restylesMaterialsForSelfCheck(), "a run a person ends is not a self-check");
    const std::initializer_list<std::pair<const char*, LaunchOptions>> pictures = {
        {"--screenshot", parse({"--frames", "12", "--screenshot", "shot.png"})},
        {"--screenshot-ui", parse({"--frames", "12", "--screenshot-ui", "ui.png"})},
        {"--screenshot-every", parse({"--frames", "12", "--screenshot", "shot.png", "--screenshot-every", "1"})},
    };
    for (const auto& [flag, options] : pictures) {
        CHECK_MSG(!options.restylesMaterialsForSelfCheck(), std::string(flag) + " is a picture of the scene as it is");
    }
}

static void testTheVerdictOfAHeadlessRunIsAPureFunctionOfWhatItKnew() {
    HeadlessFacts ran;
    ran.framesGiven = true;
    ran.framesAsked = 100;
    ran.framesRun = 100;
    ran.ticksReached = 100;
    // A run that ran its frames is ok, replayed or not.
    CHECK_MSG(HeadlessVerdict(ran) == HeadlessResult::Ok, "100 of 100 frames: ok");
    HeadlessFacts replaying = ran;
    replaying.replaying = true;
    replaying.recordedTicks = 100;
    CHECK_MSG(HeadlessVerdict(replaying) == HeadlessResult::Ok, "a replay that ran all its ticks: ok");

    // diverged first, then stalled, then short
    HeadlessFacts diverged = replaying;
    diverged.diverged = true;
    CHECK_MSG(HeadlessVerdict(diverged) == HeadlessResult::Diverged, "a divergence");
    diverged.stalled = true;
    diverged.quit = true;
    CHECK_MSG(HeadlessVerdict(diverged) == HeadlessResult::Diverged, "is said first when the replay also stalled (as ReplayFailure says it)");
    HeadlessFacts stalled = replaying;
    stalled.stalled = true;
    stalled.quit = true;      // the stall guard sets the quit latch, and that is not a QUIT of the game's
    stalled.framesRun = 60;
    stalled.ticksReached = 40;
    CHECK_MSG(HeadlessVerdict(stalled) == HeadlessResult::Stalled, "a stalled replay, which also left by the quit latch, is stalled and not short");

    // SHORT: ended by a quit that is not the stall guard, before the frames asked for ...
    HeadlessFacts quitEarly = ran;
    quitEarly.quit = true;
    quitEarly.framesRun = 40;
    quitEarly.ticksReached = 40;
    CHECK_MSG(HeadlessVerdict(quitEarly) == HeadlessResult::Short, "a quit at frame 40 of 100 is short");
    quitEarly.framesRun = 100;
    quitEarly.ticksReached = 100;
    CHECK_MSG(HeadlessVerdict(quitEarly) == HeadlessResult::Ok, "a quit in the last frame lost nothing");
    // ... or, with no --frames, before the recording's last tick.
    HeadlessFacts noFrames;
    noFrames.replaying = true;
    noFrames.recordedTicks = 180;
    noFrames.quit = true;
    noFrames.framesRun = 40;
    noFrames.ticksReached = 40;
    CHECK_MSG(HeadlessVerdict(noFrames) == HeadlessResult::Short, "a replay quit at tick 40 of 180 is short");
    noFrames.ticksReached = 180;
    noFrames.framesRun = 180;
    CHECK_MSG(HeadlessVerdict(noFrames) == HeadlessResult::Ok, "and one that quit at its last tick is not");
    noFrames.quit = false;
    noFrames.ticksReached = 180;
    CHECK_MSG(HeadlessVerdict(noFrames) == HeadlessResult::Ok, "a replay that ended by its own exhaustion is ok");

    // A PREFIX by --frames is the windowed rule: every checkpoint inside it was compared, so it is a pass.
    HeadlessFacts prefix = replaying;
    prefix.recordedTicks = 180;
    prefix.framesAsked = 100;
    prefix.framesRun = 100;
    prefix.ticksReached = 100;
    CHECK_MSG(HeadlessVerdict(prefix) == HeadlessResult::Ok, "--frames 100 of a 180-tick replay is ok");
    // Without a quit nothing cut a run short, whatever the counts say.
    HeadlessFacts fewer = ran;
    fewer.framesRun = 10;
    CHECK_MSG(HeadlessVerdict(fewer) == HeadlessResult::Ok, "fewer frames with no quit is not short: nothing ended it");

    // The names a script greps and the status it reads.
    CHECK_MSG(std::string(HeadlessResultName(HeadlessResult::Ok)) == "ok", "ok");
    CHECK_MSG(std::string(HeadlessResultName(HeadlessResult::Diverged)) == "diverged", "diverged");
    CHECK_MSG(std::string(HeadlessResultName(HeadlessResult::Stalled)) == "stalled", "stalled");
    CHECK_MSG(std::string(HeadlessResultName(HeadlessResult::Short)) == "short", "short");
    CHECK_EQ(HeadlessExitCode(HeadlessResult::Ok), 0);
    CHECK_EQ(HeadlessExitCode(HeadlessResult::Diverged), 1);
    CHECK_EQ(HeadlessExitCode(HeadlessResult::Stalled), 1);
    CHECK_EQ(HeadlessExitCode(HeadlessResult::Short), 1);

    // LaunchOptions::ReplayFailure is NOT extended: a person closing a windowed replay still exits 0, as today.
    CHECK_MSG(LaunchOptions::ReplayFailure(false, false).empty(), "the windowed rule has no `short`");
}

static void testAReplayCutShortByFramesSaysWhichTicksItDidNotRun() {
    HeadlessFacts prefix;
    prefix.replaying = true;
    prefix.framesGiven = true;
    prefix.framesAsked = 100;
    prefix.framesRun = 100;
    prefix.ticksReached = 100;
    prefix.recordedTicks = 180;
    const std::string note = HeadlessCutShortNote(prefix);
    CHECK_MSG(note.find("[Headless]") == 0, "one line for the stderr, led by the tag: " + note);
    CHECK_MSG(note.find("--frames 100") != std::string::npos && note.find("tick 100 of 180") != std::string::npos &&
                  note.find("100 to 179") != std::string::npos,
              "naming the flag, where it stopped and the ticks not run: " + note);
    CHECK_MSG(note.find('\n') == std::string::npos, "and it is one line: " + note);

    HeadlessFacts whole = prefix;
    whole.ticksReached = 180;
    CHECK_MSG(HeadlessCutShortNote(whole).empty(), "a replay that ran to its end has nothing to say");
    HeadlessFacts notReplaying = prefix;
    notReplaying.replaying = false;
    CHECK_MSG(HeadlessCutShortNote(notReplaying).empty(), "and a run that replays nothing has none");
    HeadlessFacts quit = prefix;
    quit.quit = true;
    CHECK_MSG(HeadlessCutShortNote(quit).empty(), "a quit is `short`'s to say, in the result line, and not a note");
}

static void testTheResultLineHasOneGrammarAScriptCanGrep() {
    HeadlessSummary summary;
    summary.scene = "assets/scenes/MainScene.scene";
    summary.step = 1.0f / 60.0f;
    summary.frames = 180;
    summary.ticks = 180;
    summary.hasRecorded = true;
    summary.recorded = 180;
    summary.hash = 0x146038be260a03e0ull;
    summary.result = HeadlessResult::Ok;
    CHECK_MSG(FormatHeadlessLine(summary) ==
                  "[Headless] scene=assets/scenes/MainScene.scene step=0.0166666675 frames=180 ticks=180 recorded=180 "
                  "hash=146038be260a03e0 result=ok",
              "the line, field for field: " + FormatHeadlessLine(summary));

    // The hash is sixteen lowercase hex digits, zero-padded, as the replay file writes a checkpoint and every pin in check.sh.
    HeadlessSummary small = summary;
    small.hash = 0x1ull;
    small.hasRecorded = false;
    small.result = HeadlessResult::Short;
    small.step = 0.04f;
    small.ticks = 12;
    small.frames = 12;
    CHECK_MSG(FormatHeadlessLine(small) ==
                  "[Headless] scene=assets/scenes/MainScene.scene step=0.0399999991 frames=12 ticks=12 recorded=- "
                  "hash=0000000000000001 result=short",
              "a zero-padded hash, `-` for a run that holds no recording, and the step with the digits a float needs: " +
                  FormatHeadlessLine(small));
    HeadlessSummary big = summary;
    big.hash = 0xdeadbeefcafef00dull;
    big.result = HeadlessResult::Diverged;
    CHECK_MSG(FormatHeadlessLine(big).find("hash=deadbeefcafef00d result=diverged") != std::string::npos, "lowercase");
    // The step reads back as the float it was: the digits are enough for `--fixed-step <s>` to reproduce it.
    CHECK_MSG(std::strtof("0.0166666675", nullptr) == 1.0f / 60.0f, "0.0166666675 is 1/60 as a float");
}

namespace {

// A locale as a German or a French user's machine has: a comma for the decimal point, and the thousands set apart. A stream made while it is the global one writes 1234567 as
// 1.234.567 and 0.5 as 0,5, unless it was told otherwise.
struct GroupingPunct : std::numpunct<char> {
    char do_decimal_point() const override { return ','; }
    char do_thousands_sep() const override { return '.'; }
    std::string do_grouping() const override { return "\3"; }
};

} // namespace

static void testTheLineAndTheNoteAreTheSameInEveryLocale() {
    // A script greps the line for `frames=1234567` and feeds `step=` back to `--fixed-step`: neither may follow the machine's locale. (An ostringstream takes the GLOBAL one when it is
    // made, so both functions say they are in the classic one, and this case makes it a different one around them.)
    const std::locale before = std::locale::global(std::locale(std::locale::classic(), new GroupingPunct));
    HeadlessSummary summary;
    summary.scene = "assets/scenes/MainScene.scene";
    summary.step = 1.0f / 60.0f;
    summary.frames = 1234567;
    summary.ticks = 1234567;
    summary.hasRecorded = true;
    summary.recorded = 2345678;
    summary.hash = 0x146038be260a03e0ull;
    summary.result = HeadlessResult::Ok;
    const std::string line = FormatHeadlessLine(summary);
    HeadlessFacts prefix;
    prefix.replaying = true;
    prefix.framesGiven = true;
    prefix.framesAsked = 1234567;
    prefix.framesRun = 1234567;
    prefix.ticksReached = 1234567;
    prefix.recordedTicks = 2345678;
    const std::string note = HeadlessCutShortNote(prefix);
    std::locale::global(before);
    CHECK_MSG(line == "[Headless] scene=assets/scenes/MainScene.scene step=0.0166666675 frames=1234567 ticks=1234567 recorded=2345678 hash=146038be260a03e0 result=ok",
              "the line is as it is in the classic locale, whatever the global one was: " + line);
    CHECK_MSG(note.find("--frames 1234567 ended the replay at tick 1234567 of 2345678") != std::string::npos && note.find("tick(s) 1234567 to 2345677 were not run") != std::string::npos,
              "and so is the note: " + note);
}


static void testUserDataFlagIsMadeAbsoluteAndAppliedWithoutClearing() {
    // --user-data <dir> (S20): where the player's files live for this run, over the platform's folder. Made absolute when parsed (before anything moves the working
    // directory), accepted beside --headless, and handed on by ApplyUserDataRoot - which never clears what somebody else set.
    const auto none = parse({"--frames", "2"});
    CHECK(none.ok && none.userDataRoot.empty());
#if defined(_WIN32)
    const char* const whole = "C:\\ss_player";   // "/tmp/..." names no drive there, so it is not absolute
#else
    const char* const whole = "/tmp/ss_player";
#endif
    const auto absolute = parse({"--user-data", whole});
    CHECK_MSG(absolute.ok && absolute.userDataRoot == whole, "an absolute path is kept as written: " + absolute.error + " " + absolute.userDataRoot);
    const auto relative = parse({"--user-data", "profile_two"});
    CHECK_MSG(relative.ok && std::filesystem::path(relative.userDataRoot).is_absolute(), "a relative one is made absolute: " + relative.userDataRoot);
    CHECK_MSG(std::filesystem::path(relative.userDataRoot).filename() == "profile_two", "against the working directory: " + relative.userDataRoot);

    const auto bare = parse({"--user-data"});
    CHECK_MSG(!bare.ok && bare.error.find("--user-data needs a folder") != std::string::npos, "a trailing --user-data is refused by name: " + bare.error);
    const auto empty = parse({"--user-data", ""});
    CHECK_MSG(!empty.ok && empty.error.find("--user-data needs a folder") != std::string::npos, "so is an empty one: " + empty.error);

    const auto headless = parse({"--headless", "--frames", "3", "--user-data", whole});
    CHECK_MSG(headless.ok && headless.userDataRoot == whole, "a headless run takes it: " + headless.error);
    CHECK_MSG(std::string(LaunchOptions::Usage()).find("--user-data <dir>") != std::string::npos, "the usage text names the flag");

    SetUserDataRoot({});
    none.ApplyUserDataRoot();
    CHECK_MSG(UserDataRoot().empty(), "nothing given, nothing set");
    SetUserDataRoot("/tmp/ss_other");
    none.ApplyUserDataRoot();
    CHECK_MSG(UserDataRoot() == "/tmp/ss_other", "and what another caller set is not cleared");
    absolute.ApplyUserDataRoot();
    CHECK_MSG(UserDataRoot() == whole, "given, it is the one in force");
    absolute.ApplyUserDataRoot();
    CHECK(UserDataRoot() == whole);
    SetUserDataRoot({});
}

static void testLogLevelFlagAndEnvironmentSetTheThreshold() {
    // --log-level <spec> and SUPERSONIC_LOG_LEVEL (S29): the flag over the environment, both read by ApplyLogLevels; a bad flag is a usage error, a bad environment one
    // warning. The suite's levels are put back to the default at the end.
    using Log::Level;
    ::test::ScopedUnsetEnv ambient("SUPERSONIC_LOG_LEVEL");

    const auto none = parse({"--frames", "2"});
    CHECK(none.ok && none.logLevel.empty());
    const auto good = parse({"--log-level", "warn,Vulkan=trace"});
    CHECK_MSG(good.ok && good.logLevel == "warn,Vulkan=trace", "a good spec is kept: " + good.error);
    const auto bad = parse({"--log-level", "loud"});
    CHECK_MSG(!bad.ok && bad.error.find("--log-level") != std::string::npos && bad.error.find("loud") != std::string::npos,
              "a bad spec is a usage error naming the flag and the word: " + bad.error);
    const auto bare = parse({"--log-level"});
    CHECK_MSG(!bare.ok && bare.error.find("--log-level needs") != std::string::npos, "a trailing --log-level: " + bare.error);
    const auto empty = parse({"--log-level", ""});
    CHECK_MSG(!empty.ok && empty.error.find("--log-level") != std::string::npos, "an empty one: " + empty.error);
    const auto headless = parse({"--headless", "--frames", "3", "--log-level", "info"});
    CHECK_MSG(headless.ok && headless.logLevel == "info", "a headless run takes it: " + headless.error);
    CHECK_MSG(std::string(LaunchOptions::Usage()).find("--log-level <spec>") != std::string::npos, "the usage text names the flag");

    // Nothing given, nothing set: a game that set its own levels keeps them.
    Log::LevelSpec mine;
    mine.base = Level::Error;
    Log::SetLevels(mine);
    none.ApplyLogLevels();
    CHECK_MSG(!Log::Enabled(Level::Warning, "x"), "no flag, no variable: the levels are left as they were");
    Log::SetLevels(Log::LevelSpec{});
    good.ApplyLogLevels();
    CHECK_MSG(!Log::Enabled(Level::Info, "x") && Log::Enabled(Level::Trace, "Vulkan"), "the flag's spec is in force");

    setEnv("SUPERSONIC_LOG_LEVEL", "error");
    Log::SetLevels(Log::LevelSpec{});
    none.ApplyLogLevels();
    CHECK_MSG(!Log::Enabled(Level::Warning, "x") && Log::Enabled(Level::Error, "x"), "the variable alone");
    good.ApplyLogLevels();
    CHECK_MSG(Log::Enabled(Level::Warning, "x") && !Log::Enabled(Level::Info, "x"), "the flag over the variable");

    setEnv("SUPERSONIC_LOG_LEVEL", "everything");
    Log::SetLevels(Log::LevelSpec{});
    Log::Clear();
    none.ApplyLogLevels();
    none.ApplyLogLevels();
    CHECK_MSG(Log::Enabled(Level::Trace, "x"), "a bad variable is ignored");
    CHECK_MSG(logWarnings() == 1, "and says so once: " + std::to_string(logWarnings()));
    good.ApplyLogLevels();
    CHECK_MSG(!Log::Enabled(Level::Info, "x"), "with a good flag over it, the flag holds");

    // A refused command line applies nothing.
    setEnv("SUPERSONIC_LOG_LEVEL", "error");
    Log::SetLevels(Log::LevelSpec{});
    bad.ApplyLogLevels();
    CHECK_MSG(Log::Enabled(Level::Trace, "x"), "a refused command line applies nothing");

    setEnv("SUPERSONIC_LOG_LEVEL", nullptr);
    Log::SetLevels(Log::LevelSpec{});
    Log::Clear();
}

static void testFailOnEnsureIsOffUnlessAsked() {
    // --fail-on-ensure (S29): a --frames or headless run whose ENSURE failed exits non-zero only with it.
    CHECK(!parse({"--frames", "2"}).failOnEnsure);
    const auto asked = parse({"--frames", "2", "--fail-on-ensure"});
    CHECK_MSG(asked.ok && asked.failOnEnsure, asked.error);
    const auto headless = parse({"--headless", "--frames", "3", "--fail-on-ensure"});
    CHECK_MSG(headless.ok && headless.failOnEnsure, "a headless run takes it: " + headless.error);
    CHECK_MSG(std::string(LaunchOptions::Usage()).find("--fail-on-ensure") != std::string::npos, "the usage text names the flag");
}

static void testWhichRunsAreCappedAndWhichMustReproduce() {
    // A game's frame-rate cap is applied to a run a person plays...
    CHECK(!parse({}).IsReproducibleRun() && parse({}).AllowsFrameCap());
    CHECK(parse({"--window", "1280x720", "--windowed"}).AllowsFrameCap());
    CHECK(parse({"--fullscreen"}).AllowsFrameCap());
    CHECK(parse({"--scene", "a.scene"}).AllowsFrameCap());

    // ...never to one that is measured or compared, whichever of the flags makes it so...
    const auto reproducible = [](const LaunchOptions& o) { return o.ok && o.IsReproducibleRun() && !o.AllowsFrameCap(); };
    CHECK(reproducible(parse({"--frames", "10"})));
    CHECK(reproducible(parse({"--fixed-step"})));
    CHECK(reproducible(parse({"--screenshot", "a.png"})));
    CHECK(reproducible(parse({"--screenshot-ui", "a.png"})));
    CHECK(reproducible(parse({"--screenshot", "a.png", "--screenshot-every", "30"})));
    CHECK(reproducible(parse({"--record", "a.replay"})));
    CHECK(reproducible(parse({"--replay", "a.replay"})));

    // ...nor to one nobody is watching, which need not reproduce.
    const auto hidden = parse({"--hidden"});
    CHECK(hidden.ok && !hidden.IsReproducibleRun() && !hidden.AllowsFrameCap());
}

static void runTests() {
    testWhichRunsAreCappedAndWhichMustReproduce();
    // "Nothing given, nothing set" is a statement about a process with no SUPERSONIC_USER_DATA: an ambient one is taken away for the run and put back.
    ::test::ScopedUnsetEnv ambientOverride("SUPERSONIC_USER_DATA");
    testRecordAndReplayTakePaths();
    testARecordLimitBoundsARecordingAndNeedsOne();
    testRecordingAReplayIsRefused();
    testAReplayCanBePinnedAndFramed();
    testFixedStepDefaultsToSixtyHertz();
    testFixedStepTakesAnExplicitStep();
    testFixedStepDoesNotSwallowTheNextFlag();
    testFixedStepRejectsNonsense();
    testTheRealClockIsTheDefault();
    testScreenshotPathIsRead();
    testScreenshotEveryIsRead();
    testScreenshotEveryNeedsAScreenshotPath();
    testScreenshotEveryRefusesAnythingButACountOfAtLeastOne();
    testScreenshotEveryWarnsOnTheRealClock();
    testTheFramesCapturedOverARun();
    testTheStampedNameSitsBeforeTheExtension();
    testNoArgumentsIsTheInteractiveDefault();
    testFrameCountIsRead();
    testZeroFramesStillMeansRunForever();
    testScenePathIsRead();
    testFlagsCombine();
    testTrailingFlagWithNoValueIsRejected();
    testNonNumericFrameCountIsRejected();
    testTrailingGarbageOnANumberIsRejected();
    testNegativeFrameCountIsRejected();
    testUnknownOptionIsRejected();
    testHelpIsNotAnError();

    testShadowMapSizesAreParsedAndRefusedByName();
    testShadowCasterBudgetsAreParsedAndRefusedByName();
    testAWindowSizeIsParsedBothWaysRoundIsSpelled();
    testNoWindowFlagLeavesItToWhoeverElseHasAnOpinion();
    testASizeThatIsAlmostRightIsRefusedRatherThanGuessed();
    testASizeNobodyCouldUseIsRefused();

    testNeitherModeFlagLeavesItToTheManifest();
    testTheModeFlagsAreRead();
    testFullscreenAndWindowedTogetherAreRefused();
    testTheVulkanOneZeroFlagIsRead();
    testAudioStatsIsAskedForByItsFlag();
    testTheResourceReportIsAskedForByItsFlag();
    testTheTwoPerformanceFlagsAreOffUnlessAsked();
    testTheDebugDrawFlagNamesWhatToDraw();
    testThePresentAndLimitFlagsParseAndRefuseWhatTheyShould();
    testAPresentSwitchAlwaysHasAFrameToHappenIn();
    testTheCursorModeFlagNamesTheStartingRequest();

    testTheFontsFlagNamesATableForOneRun();
    testTheLanguageFlagAndTheStringCheckAreReadAsWritten();

    testHiddenIsOffUnlessAskedFor();
    testNoAudioIsOffUnlessAskedForAndComposesWithTheOthers();
    testHiddenComposesWithACaptureRun();
    testHiddenAndFullscreenTogetherAreRefused();
    testHiddenWithoutAFrameCountWarns();

    testScreenshotUiPathIsRead();
    testScreenshotEveryStampsTheUiCaptureToo();
    testTheFramesTheSwapchainIsReadBackFor();

    testACaptureRunOwesEveryFileItNamed();
    testARunThatWroteLessThanItOwedIsAFailure();
    testAReplayThatDivergedOrStalledIsAFailure();

    testHeadlessIsOffUnlessAskedForAndImpliesAFixedStep();
    testHeadlessNeedsFramesOrAReplayAndARecordingNeedsFrames();
    testHeadlessRefusesEveryFlagThatAsksForAWindowADeviceOrACaptureInEitherOrder();
    testUsageListsHeadlessAndSaysImportAssetsIsNotRefusedBesideIt();
    testTheStateDumpFlags();
    testAFailedParseOfAHeadlessCommandLineExitsTwoAndAnyOtherOne();
    testASupersonicAppRefusesAHeadlessRunWithASentenceThatSaysWhatToDo();
    testTheVerdictOfAHeadlessRunIsAPureFunctionOfWhatItKnew();
    testAReplayCutShortByFramesSaysWhichTicksItDidNotRun();
    testTheResultLineHasOneGrammarAScriptCanGrep();
    testTheLineAndTheNoteAreTheSameInEveryLocale();
    testUserDataFlagIsMadeAbsoluteAndAppliedWithoutClearing();
    testARunAPersonPlaysSwitchesTheDecodeCacheOnAndACapturedOrReproducedOneDoesNot();
    testOnlyARunAPersonWatchesLoadsEnvironmentsInTheBackground();
    testARunThatTakesAPictureLeavesTheMaterialsAlone();
    testLogLevelFlagAndEnvironmentSetTheThreshold();
    testFailOnEnsureIsOffUnlessAsked();
}

// The floor is the count (6576 on Linux since S29 added --fail-on-ensure, four checks; 6572 since S29 added the log-level case, fifteen checks; 6557 since X4 step 3 added the decode-cache case, six checks; one more under Windows, where the separator case runs): a suite whose floor sits two orders of magnitude under what it makes lets a whole
// case fall out of runTests() and stay green, which is what a floor of 202 did for the ten headless cases of HU17's C6. Raised in step with the cases, never lowered.
// (HK5 step 5: --shadow-maps and its headless refusal; the count is 6621 on Linux.) (HK8 step 1: --shadow-casters and its headless refusal; 6653.)
// (S21 and HS17 merged: the background-load case and --state-dump with its tick; 6700.) (--record-limit and its refusals; 6755.)
// (HK8 step 2: --shadow-casters takes up to four spot lamps, three more checks, 6758.)
// (HK8 step 3: --shadow-casters takes up to four point lamps, one more check, 6759.)
TEST_MAIN("test_launchoptions", 6771)
